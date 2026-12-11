"""A6L update transport over adb in the V74 DIAGNOSTIC RECOVERY (agent update-keepdata, 29 Sep 2026). ATTENDED ONLY.

Why: EDL entry from LineageOS is unproven (our kernel has no `reboot edl`, flash-20260924 §5), while `adb reboot recovery`
/ fastboot menu -> Recovery boots the V74 diagnostic recovery, which has adbd (serial HLTE730T-PROBE), toybox and
/sdhci-msm.ko (eMMC = mmcblk1 on that kernel, no ueventd: block nodes must be created by hand).

Same device interface as RomFlashEngineV1.FileDevice / the Firehose device (read / program / power), so the update engine
and all its checks are identical. Extra guards here:
  * the eMMC disk is the one whose partitions carry every layout PARTNAME; each partition's sysfs start/size must equal
    the layout (= the verified 14 Sep GPT) before any node is created; nodes are made in /dev/block/a6lupd from the
    verified major:minor only;
  * reads map to one partition node (or the whole disk only for the GPT regions); programs must START at a partition start,
    pass RomUpdateLayoutV1.check_update_plan (boot/dtbo/vendor/system only) and are written through that partition's
    node - a whole-disk node is never opened for writing;
  * programs go in chunks of <= 256 MiB: `adb push` of the chunk to /tmp (adb's sync protocol, checksummed per packet), the
    chunk's sha256 recomputed ON THE PHONE and compared, then `toybox dd if=<chunk> of=<partition node> seek=<MiB offset>
    conv=notrunc` and the written range read back and hashed on the phone (r6c: `adb exec-in 'toybox cat > node'` silently
    dropped the last ~125 KB of vendor and system on the attended 30 Sep run; the chunked push + dd is the method that
    restored them, .relay/tmp/pushwrite.sh);
  * after each program: sync + blockdev --flushbufs + drop_caches, so the readback comes from the eMMC, not the page cache.
  * wipe-data (user-build-20261012/wipe-mode): only a device constructed with wipe_data=True (the worker sets it from
    --wipe-data) also accepts the two RomUpdateLayoutV1.wipe_zero_ranges() (first MiB of metadata / userdata, exact
    start and length), and only with an all-zero payload; every other metadata/userdata range is still refused.
    Neither metadata nor userdata may be mounted in the recovery (/proc/self/mountinfo, by major:minor): checked at
    preflight and again right before each zero write (a mounted ext4 could write its superblock back over the zeroes).
  * identity (review of 11 Dec 2026, work plan step 1): the adb serial HLTE730T-PROBE names the recovery IMAGE and is the
    same on every phone, so the preflight also reads the eMMC's own serial number from sysfs
    (/sys/class/block/<eMMC disk>/device/serial, RomIdentityV1.recovery_emmc_serial) and REQUIRES it: a missing path,
    an empty or a placeholder value stops the preflight before any block node is made. This recovery's kernel has no
    eMMC device until /sdhci-msm.ko is loaded, so the read comes after that step and after the disk was found; "no
    eMMC disk at all" has its own message. The record is kept in self.identity (the engines require it) and the path,
    the value's shape and its masked form in self.identity_probe (the worker puts both in the report). Whether the
    serial is the EXPECTED phone's is checked by the worker (Write-LaptopRomUpdateV1.adb_recovery_device).
    self.writes counts the chunks sent to a partition node, so that "refused" can be asserted as "zero writes".
"""
import hashlib
import os
import re
import select
import subprocess
import tempfile
import time
import uuid
from pathlib import Path

import RomFlashLayoutV1 as L
import RomUpdateLayoutV1 as U
import RomIdentityV1 as I

T = '/system/bin/toybox'
NODES = '/dev/block/a6lupd'
MIB = 1 << 20
CHUNK = 256 * MIB                 # r6c: push chunk size (the V75 recovery /tmp is RAM: one chunk at a time)
_SHA = re.compile(r'\b([0-9a-f]{64})\b')


class AdbStop(Exception):
    pass


class AdbRecoveryDevice:
    def __init__(self, serial, adb='/usr/bin/adb', expected_image='v74', timeout=3600, wipe_data=False):
        self.adb = [adb, '-s', serial]
        self.wipe_data = wipe_data is True
        self.expected_image = expected_image
        self.timeout = timeout
        self.remote_chunk = '/tmp/a6l-upd-chunk-' + uuid.uuid4().hex
        self.log = []
        self.parts = None      # name -> (node, start, sectors)
        self.disk = None
        self.identity = None          # set by preflight: the phone's identity record (eMMC serial from sysfs)
        self.identity_probe = None    # what the preflight read for it: path, shape, masked value
        self.writes = 0               # chunks sent to a partition node

    # -- helpers --
    def shell(self, cmd, timeout=60):
        r = subprocess.run(self.adb + ['shell', cmd], capture_output=True, text=True, timeout=timeout)
        return r.returncode, r.stdout.replace('\r\n', '\n'), r.stderr

    def must(self, cmd, timeout=60):
        rc, out, err = self.shell(cmd, timeout)
        if rc != 0:
            raise AdbStop('remote command failed (%s): %s %s' % (rc, cmd[:120], err[-300:]))
        return out

    def preflight(self):
        """Identify the recovery, load the eMMC driver if needed, verify the partition geometry, create the nodes."""
        img = self.must(f"{T} cat /proc/device-tree/chosen/hisense,a6l-image 2>/dev/null | {T} tr -d '\\000'; echo").strip()
        if self.expected_image and img != self.expected_image:
            raise AdbStop('not the %s diagnostic recovery (image=%r)' % (self.expected_image, img))
        self.must(f'{T} grep -q "^sdhci_msm " /proc/modules || {{ {T} insmod /sdhci-msm.ko && {T} sleep 6; }}', timeout=60)
        out = self.must(f'for b in /sys/class/block/*; do n=${{b##*/}}; '
                        f'echo "B|$n|$({T} cat $b/dev)|$({T} cat $b/size)|$({T} cat $b/start 2>/dev/null)|'
                        f'$({T} grep ^PARTNAME= $b/uevent 2>/dev/null)|$({T} grep ^DEVTYPE= $b/uevent)"; done')
        rows = []
        for line in out.splitlines():
            if not line.startswith('B|'):
                continue
            _, name, dev, size, start, pn, dt = (line.split('|') + [''] * 7)[:7]
            rows.append({'name': name, 'dev': dev.strip(), 'size': int(size or 0), 'start': int(start) if start.strip() else None,
                         'partname': pn.split('=', 1)[1].strip() if '=' in pn else '', 'devtype': dt.split('=', 1)[-1].strip()})
        disks = {}
        for r in rows:
            if r['devtype'] == 'partition' and r['partname'] in L.PARTITIONS:
                disk = r['name'].rsplit('p', 1)[0]
                disks.setdefault(disk, {})[r['partname']] = r
        full = [d for d, p in disks.items() if set(p) == set(L.PARTITIONS)]
        if not disks:
            raise AdbStop('no eMMC in the diagnostic recovery: no block device carries a partition of the layout after '
                          'loading /sdhci-msm.ko and waiting 6 s (this kernel has no eMMC until that driver has found '
                          'the card). The phone cannot be identified and nothing is read or written; block devices '
                          'seen: %s' % (sorted(r['name'] for r in rows)[:12] or 'none'))
        if len(full) != 1:
            raise AdbStop('expected exactly one disk carrying every layout partition, got %s' % sorted(disks))
        d = full[0]
        disk_row = [r for r in rows if r['name'] == d and r['devtype'] == 'disk']
        if len(disk_row) != 1 or disk_row[0]['size'] * L.SECTOR != L.DISK_BYTES:
            raise AdbStop('eMMC disk size differs from the layout')
        parts = {}
        for name, (start, sectors) in L.PARTITIONS.items():
            r = disks[d][name]
            if (r['start'], r['size']) != (start, sectors):
                raise AdbStop('sysfs geometry differs for %s: %s != %s' % (name, (r['start'], r['size']), (start, sectors)))
            parts[name] = (r['dev'], start, sectors)
        # identity, before any node exists: the eMMC is there now (driver loaded, disk found, geometry verified)
        try:
            serial, self.identity_probe = I.recovery_emmc_serial(self.must, d, T)
            self.identity = I.record('recovery-sysfs', emmc=serial, recovery_image=img or None)
        except I.IdentityStop as e:
            self.identity_probe = getattr(e, 'probe', None) or {'path': I.SYSFS_SERIAL % d, 'present': False}
            raise AdbStop('phone identity: %s' % e)
        mk = [f'{T} mkdir -p {NODES}']
        for name, (dev, _, _) in parts.items():
            ma, mi = dev.split(':')
            mk.append(f'{T} rm -f {NODES}/{name}; {T} mknod {NODES}/{name} b {int(ma)} {int(mi)}')
        ma, mi = disk_row[0]['dev'].split(':')
        mk.append(f'{T} rm -f {NODES}/disk; {T} mknod {NODES}/disk b {int(ma)} {int(mi)}')
        self.must(' && '.join(mk))
        self.parts = {n: (f'{NODES}/{n}', s, c) for n, (_, s, c) in parts.items()}
        self.devnums = {n: dev for n, (dev, _, _) in parts.items()}
        if self.wipe_data:
            self.assert_unmounted(tuple(U.WIPE_ZERO.values()))
        self.disk = f'{NODES}/disk'
        self.log.append(('preflight', d))
        return d

    def _map_read(self, start, sectors):
        for node, ps, pn in self.parts.values():
            if ps <= start and start + sectors <= ps + pn:
                return node, (start - ps) * L.SECTOR
        for gs, gn in (L.GPT_PRIMARY, L.GPT_TAIL):
            if gs <= start and start + sectors <= gs + gn:
                return self.disk, start * L.SECTOR
        raise AdbStop('read outside every partition and the GPT: %d+%d' % (start, sectors))

    # -- device interface --
    def hash_region(self, start, sectors):
        """On-phone readback hash; same verified read ranges, no host snapshot."""
        if self.parts is None:
            raise AdbStop('preflight not done')
        node, off = self._map_read(start, sectors)
        n = sectors * L.SECTOR
        self.log.append(('hash', start, sectors))
        return self._hash_exact(node, off, n, 'read range')

    def _hash_exact(self, node, off, n, what):
        # Check the producer's status and count the exact stream being hashed.
        # The FIFO keeps large reads off both the host and the recovery ramdisk.
        cmd = (
            f'set -o pipefail || exit; dir=$({T} mktemp -d /tmp/a6l-hash.XXXXXXXX) || exit; '
            f'trap \'{T} rm -rf "$dir"\' EXIT; '
            f'{T} mkfifo "$dir/count" || exit; '
            f'{T} wc -c < "$dir/count" > "$dir/bytes" & counter=$!; '
            f'{T} dd if={node} bs={MIB} iflag=skip_bytes,count_bytes skip={off} count={n} 2>/dev/null '
            f'| {T} tee "$dir/count" | {T} sha256sum || {{ kill "$counter" 2>/dev/null; wait "$counter"; exit 1; }}; '
            f'wait "$counter" && read -r bytes < "$dir/bytes" && [ "$bytes" = {n} ]'
        )
        return self._remote_sha(cmd, what)

    def read(self, start, sectors, out_path):
        if self.parts is None:
            raise AdbStop('preflight not done')
        node, off = self._map_read(start, sectors)
        n = sectors * L.SECTOR
        self.log.append(('read', start, sectors))
        # attended fix 30 Sep 2026: `adb exec-out` is a raw stream that also carries the recovery shell's own stderr. The V74/V75
        # recovery has no /linkerconfig/ld.config.txt, so /system/bin/sh prints two linker warning lines (205 bytes) BEFORE
        # the data. toybox prints a marker after the shell has started; everything up to and including it is dropped.
        mark = b'A6L_READ_BEGIN_5f2c9e'
        p = subprocess.Popen(self.adb + ['exec-out', f'{T} printf {mark.decode()}; {T} dd if={node} bs={MIB} '
                                         f'iflag=skip_bytes,count_bytes skip={off} count={n} 2>/dev/null'],
                             stdout=subprocess.PIPE)
        deadline = time.monotonic() + self.timeout

        def read_chunk(size):
            remaining = deadline - time.monotonic()
            if remaining <= 0 or not select.select([p.stdout], [], [], remaining)[0]:
                raise AdbStop('read timed out: %d+%d' % (start, sectors))
            return os.read(p.stdout.fileno(), size)

        got = 0
        try:
            with open(out_path, 'wb') as f:
                head = b''
                while mark not in head:
                    b = read_chunk(4096)
                    if not b or len(head) > 65536:
                        raise AdbStop('read: stream marker not found: %d+%d %r' % (start, sectors, head[:200]))
                    head += b
                data = head[head.index(mark) + len(mark):]
                while True:
                    if data:
                        if got + len(data) > n:
                            raise AdbStop('read exceeded requested length: %d+%d' % (start, sectors))
                        f.write(data)
                        got += len(data)
                    data = read_chunk(MIB)
                    if not data:
                        break
            rc = p.wait(timeout=max(0, deadline - time.monotonic()))
        except BaseException:
            p.kill()
            p.wait()
            raise
        finally:
            p.stdout.close()
        if rc != 0 or got != n or Path(out_path).stat().st_size != n:
            raise AdbStop('read failed or short: %d+%d (got %d)' % (start, sectors, got))

    def check_program(self, start, sectors):
        """-> (partition name, zero_only). Transport allowlist of one program range (no adb: also used by the dry run)."""
        if self.parts is None:
            raise AdbStop('preflight not done')
        hit = [n for n, (_, ps, _) in self.parts.items() if ps == start]
        if len(hit) != 1:
            raise AdbStop('program does not start at a partition start: %d' % start)
        name = hit[0]
        zero = [label for label, r in U.wipe_zero_ranges().items() if r == (start, sectors)] if self.wipe_data else []
        try:
            if zero:
                U.check_update_plan([(zero[0], start, sectors)], wipe=True)
            else:
                U.check_update_plan([(name, start, sectors)])
        except ValueError as e:
            raise AdbStop(str(e))
        return name, bool(zero)

    def program(self, start, sectors, stream):
        name, zero_only = self.check_program(start, sectors)
        if zero_only:
            self.assert_unmounted((name,))
            stream = self._zeros_only(stream)
        node = self.parts[name][0]
        n = sectors * L.SECTOR
        self.log.append(('program', start, sectors))
        # r6c: chunked push + on-phone sha + dd seek (see the module docstring). Chunks start at MiB multiples of the
        # partition, so `seek` counts 1 MiB blocks; the last chunk may be shorter (dd writes the partial record).
        sent = 0
        buf = bytearray()
        with tempfile.TemporaryDirectory(prefix='a6l-upd-') as td:
            local = os.path.join(td, 'chunk')
            it = iter(stream)
            done = False
            while not done:
                while len(buf) < CHUNK:
                    try:
                        b = next(it)
                    except StopIteration:
                        done = True
                        break
                    if sent + len(buf) + len(b) > n:
                        raise AdbStop('payload longer than the programmed range')
                    buf += b
                if not buf:
                    break
                chunk, buf = bytes(buf[:CHUNK]), bytearray(buf[CHUNK:])
                self._write_chunk(node, sent, chunk, local)
                sent += len(chunk)
            while buf:          # the iterator ended with more than one chunk buffered
                chunk, buf = bytes(buf[:CHUNK]), bytearray(buf[CHUNK:])
                self._write_chunk(node, sent, chunk, local)
                sent += len(chunk)
        if sent != n:
            raise AdbStop('payload shorter than the programmed range (%d of %d bytes)' % (sent, n))
        self.must(f'{T} sync && {T} blockdev --flushbufs {node} && echo 3 > /proc/sys/vm/drop_caches')

    def assert_unmounted(self, names):
        devs = getattr(self, 'devnums', None)
        if not devs:
            raise AdbStop('preflight not done')
        want = {devs[n].strip() for n in names}
        out = self.must(f'{T} cat /proc/self/mountinfo')
        hit = [l for l in out.splitlines() if len(l.split()) > 2 and l.split()[2] in want]
        if not out.strip() or hit:
            raise AdbStop('wipe-data: %s mounted in the recovery (or mountinfo unreadable): %s' % (list(names), hit[:2]))
        self.log.append(('unmounted', tuple(names)))

    @staticmethod
    def _zeros_only(stream):
        for b in stream:
            if b.count(0) != len(b):
                raise AdbStop('wipe range payload is not all zeroes; nothing more sent')
            yield b

    def _remote_sha(self, cmd, what):
        rc, out, err = self.shell(cmd, timeout=600)
        m = _SHA.search(out)
        if rc != 0 or not m:
            raise AdbStop('%s: no sha256 from the phone (rc %s): %r %r' % (what, rc, out[-200:], err[-200:]))
        return m.group(1)

    def _write_chunk(self, node, off, chunk, local):
        if off % MIB:
            raise AdbStop('chunk offset not MiB aligned: %d' % off)
        want = hashlib.sha256(chunk).hexdigest()
        with open(local, 'wb') as f:
            f.write(chunk)
        self.log.append(('chunk', node, off, len(chunk)))
        remote = self.remote_chunk
        try:
            r = subprocess.run(self.adb + ['push', local, remote], capture_output=True, text=True, timeout=self.timeout)
            if r.returncode != 0:
                raise AdbStop('adb push of the chunk at %d failed (%s): %s' % (off, r.returncode, (r.stderr or r.stdout)[-300:]))
            got = self._remote_sha(f'{T} sha256sum {remote}', 'pushed chunk')
            size = self.must(f'{T} stat -c %s {remote}').strip().splitlines()[-1:]
            if got != want or size != [str(len(chunk))]:
                raise AdbStop('pushed chunk at %d differs on the phone (sha %s != %s, size %s != %d); nothing written for it'
                              % (off, got[:16], want[:16], size, len(chunk)))
            self.writes += 1
            self.must(f'{T} dd if={remote} of={node} bs={MIB} seek={off // MIB} conv=notrunc 2>/dev/null', timeout=600)
            back = self._hash_exact(node, off, len(chunk), 'written range')
            if back != want:
                raise AdbStop('written range at %d reads back %s, expected %s' % (off, back[:16], want[:16]))
        except BaseException:
            try:
                self.shell(f'{T} rm -f {remote}', timeout=5)
            except (OSError, subprocess.SubprocessError):
                pass
            raise
        self.must(f'{T} rm -f {remote}')

    def power(self, value):
        action = {'off': 'poweroff', 'reset': 'reboot'}.get(value)
        if action is None:
            raise AdbStop('power value not permitted: %r' % value)
        self.log.append(('power', value))
        rc, out, err = self.shell(
            f'{T} sync && {{ echo A6L_POWER_REQUEST; {T} {action}; '
            'rc=$?; echo A6L_POWER_EXIT:$rc; exit "$rc"; }', timeout=30)
        if rc == 0 and 'A6L_POWER_REQUEST' in out.splitlines():
            return
        if 'A6L_POWER_REQUEST' in out.splitlines() and 'A6L_POWER_EXIT:' not in out:
            # A successful reboot can disconnect the shell before it returns an exit status.
            devices = subprocess.run([self.adb[0], 'devices'], capture_output=True, text=True, timeout=10)
            rows = devices.stdout.splitlines()
            if (devices.returncode == 0 and rows and rows[0] == 'List of devices attached'
                    and not any(row.split()[:1] == [self.adb[2]] for row in rows[1:])):
                return
        raise AdbStop(f'recovery {action} failed ({rc}): {out[-200:]} {err[-200:]}')
