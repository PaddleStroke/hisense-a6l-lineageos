#!/usr/bin/env python3
"""Host test (agent update-keepdata, 29 Sep 2026): "preserve userdata" update / backup-only rehearsal / rollback on a MINI
virtual eMMC (same partition names, synthetic GPT with valid CRCs; RomFlashLayoutV1 scaled down), over the file device AND
over the adb-recovery transport driven through a fake `adb` (real subprocess path, GNU dd on backing files).
No USB, no phone, no firmware files. usage: python3 tools/tests/test-rom-update-keepdata.py   -> ROM_UPDATE_TESTS PASS
Review of 11 Dec 2026, work plan steps 1-3 (fixtures in rom_test_fixtures.py; every refusal is asserted as ZERO writes):
  * identity in the diagnostic recovery: one adb device only, eMMC serial read from the fake sysfs after the driver is
    loaded, required and compared with the expected serial; empty serial, no serial file, no eMMC, two devices and
    another phone are refused; the path and the masked value are in the report
  * identity records: rollback and resume refuse another phone's capture; captures without a record need legacy_serial
  * partition table: the update refuses a table that is not the model's even when the kit's expected bytes equal it
  * old kit base: the whole file runs once more in a child process with A6L_ROM_BASE=tests/fixtures/kit-base-20261002,
    the RomFlashLayoutV1/RomFlashEngineV1 that the per-round kits carry (they are copied from kit to kit, not from the
    repository), to show that the update tools enforce all of the above without help from the newer install engine
"""
import argparse, hashlib, importlib.util, json, os, random, shutil, struct, subprocess, sys, tempfile, zlib
from pathlib import Path
TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))
BASE = os.environ.get('A6L_ROM_BASE')          # directory of an older RomFlashLayoutV1.py + RomFlashEngineV1.py (a kit's base)
if BASE:
    sys.path.insert(0, BASE)
import RomFlashLayoutV1 as L
import RomFlashEngineV1 as E
import RomUpdateLayoutV1 as U
import RomUpdateEngineV1 as UE
import RomUpdateAdbV1 as A
import RomIdentityV1 as I
import RomModelLayoutV1 as M
import rom_test_fixtures as F

OLD_BASE = not hasattr(E, 'check_model_table')
assert bool(BASE) == OLD_BASE, 'A6L_ROM_BASE must name an engine older than 11 Dec 2026 (and only then)'
if OLD_BASE:
    # The older engine's file device knows nothing of identity. On the laptop the transport objects get their record
    # from the update worker (Write-LaptopRomUpdateV1); here the test is the transport.
    class _IdentifiedFileDevice(E.FileDevice):
        def __init__(self, path, fail_program_at=None, identity=None):
            super().__init__(path, fail_program_at)
            self.identity = identity if identity is not None else F.identity(F.SERIAL_A)
    E.FileDevice = _IdentifiedFileDevice

REAL = {k: tuple(v) for k, v in L.PARTITIONS.items()}
# ---- real-geometry static checks first (before the layout is scaled down) ----------------------------------------------
results = {}


def check(name, fn):
    if BASE and name == 'old_kit_base_whole_suite':      # the child run on the old kit base does not start another one
        return
    try:
        fn(); results[name] = 'pass'; print('PASS', name, flush=True)
    except Exception as e:   # noqa: BLE001 - any exception is a failed case
        results[name] = 'FAIL %r' % e; print('FAIL', name, repr(e), flush=True)


def t_real_plan():
    sizes = {'boot': 64 << 20, 'dtbo': 8 << 20, 'system': 1741045760, 'vendor': 174190592}   # kit-r5 sizes
    w = U.update_writes(sizes)
    assert [x[0] for x in w] == ['boot', 'dtbo', 'vendor', 'system'] and L.check_plan(w)
    for label, st, n in w:
        assert st == REAL[label][0] and n <= REAL[label][1]
    assert U.rollback_writes() == [(n, *REAL[n]) for n in ('boot', 'dtbo', 'vendor', 'system')]
    inv = U.invariant_regions()
    for n in U.NEVER_WRITE:
        if n != 'userdata':
            assert inv[n] == REAL[n], n
    for label, st, n in w:   # no update write overlaps an invariant region
        for r, (s2, n2) in inv.items():
            assert not (st < s2 + n2 and s2 < st + n), (label, r)


check('real_geometry_plan', t_real_plan)

# ---- mini layout -----------------------------------------------------------------------------------------------------------
NAMES = ['fsg', 'dtbo', 'boot', 'recovery', 'fsc', 'modemst1', 'modemst2', 'system', 'vendor', 'persist', 'misc', 'devinfo',
         'vbmeta', 'metadata', 'userdata']
SIZES = {'userdata': 4096, 'fsc': 2, 'devinfo': 8, 'misc': 16, 'system': 256, 'vendor': 128}
parts, lba = {}, 2048
for n in NAMES:
    parts[n] = (lba, SIZES.get(n, 64)); lba += SIZES.get(n, 64) + 8
TOTAL = lba + 2048
# partitions the tools never name (the phone has 44 of them): one after userdata, one in the first sectors of the tail region
EXTRA = [('cache', lba + 8, 64), ('grow', TOTAL - 44, 10)]
TABLE = [(n, *parts[n]) for n in NAMES] + EXTRA
L.PARTITIONS.clear(); L.PARTITIONS.update(parts)
L.DISK_BYTES = TOTAL * 512
L.GPT_TAIL = (TOTAL - 44, 44)
L.USERDATA_HEAD_ZERO, L.USERDATA_HEAD_BACKUP, L.USERDATA_TAIL_BACKUP, L.USERDATA_FOOTER, L.METADATA_HEAD_ZERO = 32, 256, 64, 8, 16
L.PROGRAMMABLE = tuple(dict.fromkeys(('boot', 'dtbo', 'vendor', 'system', 'metadata', 'userdata') + L.ROM_MAY_WRITE))


M.MODEL = F.mini_model(TABLE, TOTAL)      # the model table of the mini eMMC


def gpt():
    return F.build_gpt(TABLE, TOTAL)[0]


work = Path(tempfile.mkdtemp(prefix='a6l-updtest-'))
rnd = random.Random(11)
KIT = dict(zip(('primary', 'tail'), F.build_gpt(TABLE, TOTAL)))     # both table copies, valid (11 Dec: the tail was random bytes)
STOCK = work / 'stock.img'
with open(STOCK, 'wb') as f:
    f.truncate(TOTAL * 512); f.write(KIT['primary'])
    for n in NAMES:
        st, cnt = parts[n]; f.seek(st * 512)
        f.write(bytes(cnt * 512) if n == 'misc' else rnd.randbytes(cnt * 512))
    f.seek(L.GPT_TAIL[0] * 512); f.write(KIT['tail'])


def rsha(disk, st, cnt):
    with open(disk, 'rb') as f:
        f.seek(st * 512); return hashlib.sha256(f.read(cnt * 512)).hexdigest()


L.VBMETA_STOCK = rsha(STOCK, *parts['vbmeta']); L.DEVINFO_UNLOCKED = rsha(STOCK, *parts['devinfo'])
STOCK_PINS = {n: rsha(STOCK, *parts[n]) for n in ('system', 'vendor', 'dtbo')}


def make_images(tag, sizes):
    out = {}
    for n in ('boot', 'dtbo', 'vendor', 'system'):
        p = work / f'{tag}-{n}.img'; p.write_bytes(rnd.randbytes(sizes[n] * 512))
        out[n] = (p, sizes[n] * 512, hashlib.sha256(p.read_bytes()).hexdigest())
    return out


PREV = make_images('prev', {'boot': 64, 'dtbo': 64, 'vendor': 96, 'system': 200})     # boot/dtbo = full partition like the kit
NEW = make_images('new', {'boot': 64, 'dtbo': 64, 'vendor': 80, 'system': 230})
COMPAT = {'system_fingerprint': 'Android/generic_system/generic:17/CP2A/eng.root:userdebug/test-keys', 'sdk': 37,
          'security_patch': '2026-09-01', 'vendor_security_patch': '2026-09-01', 'platform_cert_sha256': 'c8a2' * 16,
          'data_fs': 'ext4', 'data_encryption': 'none', 'build_type': 'userdebug', 'build_date_utc': '1'}
PREV_C = dict(COMPAT, build_date_utc='1790684811')
NEW_C = dict(COMPAT, build_date_utc='1790700000')


def installed_disk(name):
    """Stock mini disk -> rom install (the wipe installer) with PREV -> 'ROM ran': /data full of user files, metadata,
    modem EFS and persist changed. Returns the disk path."""
    disk = work / f'{name}.img'
    shutil.copyfile(STOCK, disk)
    cap = work / f'{name}-install'; cap.mkdir()
    E.run_install(E.FileDevice(disk), cap, PREV, STOCK_PINS, KIT, {}, lambda: None)
    r = random.Random(name)
    with open(disk, 'r+b') as f:
        for n in ('userdata', 'metadata', 'modemst1', 'persist'):
            st, cnt = parts[n]; f.seek(st * 512); f.write(r.randbytes(cnt * 512))
    return disk


def snap(disk):
    s = {n: rsha(disk, *parts[n]) for n in NAMES}
    s['gpt-primary'] = rsha(disk, *L.GPT_PRIMARY); s['gpt-tail'] = rsha(disk, *L.GPT_TAIL)
    return s


def cap(name):
    c = work / name; c.mkdir(); return c


def progs(dev):
    return [x for x in dev.log if x[0] == 'program']


def upd(dev, c, **k):
    rep = {}
    kw = dict(images=NEW, prev_images=PREV, prev_compat=PREV_C, new_compat=NEW_C)
    kw.update({x: k.pop(x) for x in list(k) if x in kw})
    UE.run_update(dev, c, kw['images'], kw['prev_images'], kw['prev_compat'], kw['new_compat'], KIT, rep, lambda: None, **k)
    return rep


def head_sha(disk, name, nbytes):
    return rsha(disk, parts[name][0], nbytes // 512)


PROTECTED = [n for n in NAMES if n not in U.UPDATE_WRITABLE] + ['gpt-primary', 'gpt-tail']


SEQ = [0]


def t_update_keeps_data():
    SEQ[0] += 1
    disk = installed_disk('upd%d' % SEQ[0]); before = snap(disk)
    dev = E.FileDevice(disk); c = cap('upd%d-run' % SEQ[0]); r = upd(dev, c)
    assert r['readback_verified'] and r['invariants_unchanged'] and r['power'] == 'off', r
    assert r['predecessor'] == {n: 'prev' for n in U.UPDATE_WRITABLE}, r['predecessor']
    assert [(p[1], p[2]) for p in progs(dev)] == [(s, n) for _, s, n in U.update_writes({k: v[1] for k, v in NEW.items()})]
    after = snap(disk)
    for n in PROTECTED:
        assert after[n] == before[n], 'protected region changed: ' + n
    for n in U.UPDATE_WRITABLE:
        assert head_sha(disk, n, NEW[n][1]) == NEW[n][2], n
    m = json.loads((c / 'backup-manifest.json').read_text())
    for n in U.UPDATE_WRITABLE:
        assert m['backups'][n] == before[n], n
    (c / 'report.json').write_text(json.dumps(r))
    return disk, c, before


def t_update_writes_only_changed():
    """r6b: a partition whose new image equals the installed one is not written (r6 -> r6b: dtbo unchanged)."""
    disk = installed_disk('uoc'); before = snap(disk)
    new = dict(NEW, dtbo=PREV['dtbo'])
    dev = E.FileDevice(disk); r = upd(dev, cap('uoc-run'), images=new)
    assert r['readback_verified'] and r['invariants_unchanged'] and r['power'] == 'off', r
    assert r['unchanged_skipped'] == ['dtbo'] and [p[0] for p in r['plan']] == ['boot', 'vendor', 'system'], r
    wr = U.update_writes({k: v[1] for k, v in new.items()})
    assert [(p[1], p[2]) for p in progs(dev)] == [(s, n) for l, s, n in wr if l != 'dtbo'], progs(dev)
    after = snap(disk)
    assert after['dtbo'] == before['dtbo']
    for n in ('boot', 'vendor', 'system'):
        assert head_sha(disk, n, new[n][1]) == new[n][2], n
    # same kit again without --reflash: recognised as already installed (dtbo, identical in both kits, is neutral)
    try:
        upd(E.FileDevice(disk), cap('uoc-again'), images=new)
        raise AssertionError('second update accepted')
    except E.StopRun as e:
        assert 'already installed' in str(e), str(e)
    # --reflash writes all four again
    dev2 = E.FileDevice(disk); r2 = upd(dev2, cap('uoc-reflash'), images=new, reflash=True)
    assert r2['unchanged_skipped'] == [] and len(progs(dev2)) == 4, r2


def t_backup_only():
    disk = installed_disk('bo'); before = snap(disk)
    dev = E.FileDevice(disk); r = upd(dev, cap('bo-run'), mode='backup-only', userdata_full=True)
    assert r['rehearsal_passed'] and r['power'] == 'reset' and r['plan'] == [] and len(r['plan_if_update']) == 4, r
    assert not progs(dev) and [x for x in dev.log if x[0] == 'power'] == [('power', 'reset')]
    assert snap(disk) == before
    assert L.sha256_file(work / 'bo-run' / 'userdata-full.bin') == before['userdata']


def t_rollback():
    disk, c, before = t_update_keeps_data()
    with open(disk, 'r+b') as f:   # the new build ran: user data changes after the update
        st, _ = parts['userdata']; f.seek(st * 512 + 4096); f.write(b'new-build-user-data' * 10)
    mid = snap(disk)
    dev = E.FileDevice(disk); r = {}
    UE.run_rollback(dev, cap('rb-run'), c, KIT, r, lambda: None)
    assert r['readback_verified'] and r['invariants_unchanged'] and r['power'] == 'reset', r
    assert r['state'] == {n: 'update' for n in U.UPDATE_WRITABLE}, r['state']
    after = snap(disk)
    for n in U.UPDATE_WRITABLE:
        assert after[n] == before[n], n
    for n in PROTECTED:
        assert after[n] == mid[n], n


def t_rollback_after_failed_update():
    disk = installed_disk('fail'); before = snap(disk)
    dev = E.FileDevice(disk, fail_program_at=3); c = cap('fail-run'); r = {}
    try:
        UE.run_update(dev, c, NEW, PREV, PREV_C, NEW_C, KIT, r, lambda: None)
        raise AssertionError('injected failure not propagated')
    except E.StopRun as e:
        assert 'injected' in str(e)
    assert not [x for x in dev.log if x[0] == 'power']
    (c / 'report.json').write_text(json.dumps(dict(r, mode='update')))
    r2 = {}
    UE.run_rollback(E.FileDevice(disk), cap('fail-rb'), c, KIT, r2, lambda: None)
    assert r2['state'] == {'boot': 'update', 'dtbo': 'update', 'vendor': 'saved', 'system': 'saved'}, r2['state']
    assert snap(disk) == before


def t_resume_rollback():
    disk, source, before = t_update_keeps_data()
    interrupted = cap('rb-interrupted')
    report = {}

    class InterruptedDevice(E.FileDevice):
        def program(self, start, sectors, stream):
            first = next(iter(stream))[:L.SECTOR]
            super().program(start, 1, iter([first]))
            raise E.StopRun('injected partial rollback write')

    try:
        UE.run_rollback(InterruptedDevice(disk), interrupted, source, KIT, report, lambda: None)
        raise AssertionError('interrupted rollback reported success')
    except E.StopRun as error:
        assert 'injected' in str(error), error
    (interrupted / 'report.json').write_text(json.dumps(report))
    dev = E.FileDevice(disk)
    try:
        UE.run_rollback(dev, cap('rb-without-receipt'), source, KIT, {}, lambda: None)
        raise AssertionError('partial partition accepted without a resume record')
    except E.StopRun as error:
        assert 'neither the saved nor the update' in str(error) and not progs(dev)
    report = {}
    UE.run_rollback(dev, cap('rb-resumed'), source, KIT, report, lambda: None,
                    resume_rollback=interrupted)
    assert report['state']['boot'] == 'failed-rollback'
    assert report['readback_verified'] and snap(disk) == before


def refused(name, expect, disk=None, **k):
    disk = disk or installed_disk('ref-' + name)
    before = snap(disk)
    dev = E.FileDevice(disk)
    try:
        upd(dev, cap('ref-' + name + '-run'), **k)
    except E.StopRun as e:
        assert expect in str(e), (name, str(e))
        assert not progs(dev), (name, progs(dev))
        assert snap(disk) == before, name
        return dev
    raise AssertionError('accepted: ' + name)


def t_refusals():
    stock = work / 'ref-stock.img'; shutil.copyfile(STOCK, stock)
    refused('stock', 'not the expected previous kit build', disk=stock)
    refused('cert', 'signing certificate', new_compat=dict(NEW_C, platform_cert_sha256='ff' * 32))
    refused('fbe', 'encryption differs', new_compat=dict(NEW_C, data_encryption='fileencryption=aes-256-xts'))
    refused('patch', 'security patch goes down', new_compat=dict(NEW_C, security_patch='2026-08-01'))
    refused('vpatch', 'vendor security patch', new_compat=dict(NEW_C, vendor_security_patch='2025-01-01'))
    refused('sdk', 'SDK level', new_compat=dict(NEW_C, sdk=36))
    refused('missing', 'compat field missing', new_compat={k: v for k, v in NEW_C.items() if k != 'data_fs'})
    bad = dict(NEW); p, n, _ = bad['boot']; bad['boot'] = (p, n, '0' * 64)
    d = refused('payload', 'payload hash', images=bad)
    assert d.log == [], d.log                     # nothing at all sent to the device
    d = installed_disk('ref-bcb')
    with open(d, 'r+b') as f:
        f.seek(parts['misc'][0] * 512); f.write(b'boot-recovery'.ljust(32, b'\0'))
    refused('bcb', 'unknown boot message', disk=d)
    d = installed_disk('ref-vbmeta')
    with open(d, 'r+b') as f:
        f.seek(parts['vbmeta'][0] * 512); f.write(b'AVB0')
    refused('vbmeta', 'vbmeta differs', disk=d)
    d = installed_disk('ref-gpt')
    with open(d, 'r+b') as f:
        f.seek(L.GPT_TAIL[0] * 512); f.write(b'X')
    refused('gpt', 'GPT differs', disk=d)
    # already on the new build: refused without --reflash, accepted with it
    d, _, _ = t_update_keeps_data()
    refused('same', 'already installed', disk=d)
    r = upd(E.FileDevice(d), cap('reflash-run'), reflash=True)
    assert r['readback_verified'] and r['predecessor'] == {n: 'new' for n in U.UPDATE_WRITABLE}


def t_plan_allowlist():
    for n in U.NEVER_WRITE:
        for w in [(n, *parts[n]), ('boot', *parts[n]), ('boot', parts[n][0], 1)]:
            try:
                U.check_update_plan([w])
            except ValueError:
                continue
            raise AssertionError('update plan accepted %s' % (w,))
    bad = [('boot', parts['boot'][0] + 1, 8), ('boot', parts['boot'][0], parts['boot'][1] + 1), ('dtbo', *parts['boot']),
           ('boot', 0, 34), ('boot', parts['boot'][0], 0), ('system', parts['system'][0], parts['system'][1] + 20)]
    for w in bad:
        try:
            U.check_update_plan([w])
        except ValueError:
            continue
        raise AssertionError('update plan accepted %s' % (w,))
    try:
        U.check_update_plan([('boot', *parts['boot']), ('boot', *parts['boot'])]); raise AssertionError('duplicate accepted')
    except ValueError:
        pass
    # rollback refuses a capture whose layout differs / a non-update capture
    disk, c, _ = t_update_keeps_data()
    m = json.loads((c / 'backup-manifest.json').read_text()); keep = json.dumps(m)
    m['layout']['boot'] = list(parts['userdata']); (c / 'backup-manifest.json').write_text(json.dumps(m))
    dev = E.FileDevice(disk)
    try:
        UE.run_rollback(dev, cap('rb-layout'), c, KIT, {}, lambda: None); raise AssertionError('edited layout accepted')
    except E.StopRun:
        assert dev.log == []
    finally:
        (c / 'backup-manifest.json').write_text(keep)


def t_worker_guard():
    spec = importlib.util.spec_from_file_location('wu', TOOLS / 'Write-LaptopRomUpdateV1.py'); w = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(w)
    for n in U.NEVER_WRITE:
        try:
            w.UpdateGuard().set_plan({parts[n]}); raise AssertionError('guard plan accepted ' + n)
        except ValueError:
            pass
    g = w.UpdateGuard()
    plan = {(s, c) for _, s, c in U.update_writes({k: v[1] for k, v in NEW.items()})}
    g.set_plan(plan)
    st, c = sorted(plan)[0]
    g.programs = {(st, c)}
    assert g.check(L.program_xml(st, c)) == 'program'
    # even if the base plan/transfer contained metadata, the update guard refuses the XML
    g2 = w.UpdateGuard(); g2.plan = g2.update_plan = frozenset({parts['metadata']}); g2.programs = {parts['metadata']}
    try:
        g2.check(L.program_xml(*parts['metadata'])); raise AssertionError('metadata program accepted')
    except ValueError:
        pass


OLD_V1_WORKER = """
# minimal stand-in for the kit-r5 Write-LaptopRomV1.py (pre bug hunt round 2): no set_plan, self-registering programs
import xml.etree.ElementTree as ET
LOADER_HASH = IDENTITY = None
class Guard:
    def __init__(self):
        self.reads = set(); self.programs = set(); self.power = None
    def check(self, data):
        n = ET.fromstring(data)[0]
        if n.tag == 'program' and (int(n.get('start_sector')), int(n.get('num_partition_sectors'))) not in self.programs:
            raise ValueError('Program outside the registered plan')
        return n.tag
class FirehoseDevice:
    pass
"""


def t_worker_guard_old_base():
    """kit-r5 carries the pre-bug-hunt Write-LaptopRomV1 (Guard without set_plan, programs self-registered)."""
    d = work / 'oldkit'; d.mkdir()
    for t in ('RomFlashLayoutV1.py', 'RomFlashEngineV1.py', 'RomUpdateLayoutV1.py', 'RomUpdateEngineV1.py', 'Write-LaptopRomUpdateV1.py'):
        shutil.copyfile(TOOLS / t, d / t)
    (d / 'Write-LaptopRomV1.py').write_text(OLD_V1_WORKER)
    spec = importlib.util.spec_from_file_location('wu_old', d / 'Write-LaptopRomUpdateV1.py'); w = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(w)
    assert not hasattr(w.W.Guard, 'set_plan')
    g = w.UpdateGuard()
    g.programs = {parts['userdata']}          # what the old FirehoseDevice.program does just before sending
    try:
        g.check(L.program_xml(*parts['userdata'])); raise AssertionError('old base: unplanned program accepted')
    except ValueError:
        pass
    plan = {(s, c) for _, s, c in U.update_writes({k: v[1] for k, v in NEW.items()})}
    g.set_plan(plan)
    st, c = sorted(plan)[0]; g.programs = {(st, c)}
    assert g.check(L.program_xml(st, c)) == 'program'
    g.programs = {parts['metadata']}
    try:
        g.check(L.program_xml(*parts['metadata'])); raise AssertionError('old base: metadata program accepted')
    except ValueError:
        pass
    g.programs = {parts['boot']}              # a planned partition start but not the planned length
    try:
        g.check(L.program_xml(parts['boot'][0], 8)); raise AssertionError('old base: unplanned boot range accepted')
    except ValueError:
        pass


FAKE_ADB = r'''#!/usr/bin/env python3
import os, subprocess, sys, time
root = os.environ['FAKE_ROOT']
a = sys.argv[1:]
if a == ['devices']:        # 11 Dec: the device list. FAKE_DEVICES = rows 'serial<TAB>state' joined by ';' ('' = no device);
    rows = os.environ.get('FAKE_DEVICES')      # default: one device, FAKE_SERIAL (FAKE_SERIAL='' = a row with an EMPTY serial)
    if rows is None:
        rows = os.environ.get('FAKE_SERIAL', 'HLTE730T-PROBE') + '\trecovery'
    with open(root + '/adb.log', 'a') as f:
        f.write('devices\n')
    print('List of devices attached')
    for row in rows.split(';'):
        if row:
            print(row)
    print()
    sys.exit(0)
assert a[0] == '-s' and a[1] == os.environ.get('FAKE_SERIAL', 'HLTE730T-PROBE'), a
kind, cmd = a[2], a[3]
with open(root + '/adb.log', 'a') as f:
    f.write(kind + ' ' + ' '.join(a[3:]) + '\n')
os.makedirs(root + '/tmp', exist_ok=True)
if kind == 'push':          # r6c: adb push <local> <remote>; FAKE_PUSH_CORRUPT=1 flips one byte on the "phone" side
    assert a[4].startswith('/tmp/'), a
    data = bytearray(open(a[3], 'rb').read())
    if os.environ.get('FAKE_PUSH_CORRUPT') == '1' and data:
        data[-1] ^= 0xff
    open(root + a[4], 'wb').write(data)
    sys.exit(0)
assert kind in ('shell', 'exec-out'), 'transport must not use ' + kind
if kind == 'exec-out' and os.environ.get('FAKE_HANG_READ') == '1':
    time.sleep(60)
cmd = cmd.replace('/system/bin/toybox ', '').replace('/tmp/', root + '/tmp/')
for p in ('/sys/class/block', '/dev/block', '/proc/device-tree', '/proc/modules'):
    cmd = cmd.replace(p, root + p)
cmd = cmd.replace('/proc/sys/vm/drop_caches', root + '/drop_caches')
pre = ('mknod() { ln -sf "$FAKE_ROOT/backing/$3_$4" "$1"; }; blockdev() { :; }; '
       'insmod() { echo "sdhci_msm 1 0" >> "$FAKE_ROOT/proc/modules"; }; reboot() { echo reset >> "$FAKE_ROOT/power.log"; }; '
       'poweroff() { echo off >> "$FAKE_ROOT/power.log"; }; '
       # 11 Dec: the fake phone's `sync` did a real sync of the whole host, which took over a minute (and failed the
       # transport's 60 s bound) whenever something else was writing on this machine; the backing files need none
       'sync() { :; }; ')
sys.exit(subprocess.run(['bash', '-c', pre + cmd]).returncode)
'''


def fake_recovery(disk, geometry_bug=None, serial=F.SERIAL_A, serial_file=None, emmc=True, loaded=False):
    """loaded: the eMMC driver is already in the kernel (saves the fake's real 6 s wait after insmod). serial: the eMMC serial the fake sysfs shows as .../mmcblk1/device/serial ('0x' + 8 digits, as the kernel prints
    it); None = no such file; serial_file = its exact content instead. emmc=False: no eMMC device at all (the driver
    found no card): only a RAM disk is listed."""
    root = work / ('fake-' + disk.stem); (root / 'backing').mkdir(parents=True); (root / 'dev/block').mkdir(parents=True)
    (root / 'proc/device-tree/chosen').mkdir(parents=True); (root / 'proc/modules').write_text('sdhci_msm 1 0\n' if loaded else '')
    (root / 'proc/device-tree/chosen/hisense,a6l-image').write_bytes(b'v74\0')
    sysb = root / 'sys/class/block'
    adb = root / 'adb'; adb.write_text(FAKE_ADB); adb.chmod(0o755)
    os.environ['FAKE_ROOT'] = str(root)
    if not emmc:
        d = sysb / 'ram0'; d.mkdir(parents=True)
        (d / 'dev').write_text('1:0\n'); (d / 'size').write_text('8192\n'); (d / 'uevent').write_text('DEVTYPE=disk\nDEVNAME=ram0\n')
        return root, adb
    d = sysb / 'mmcblk1'; d.mkdir(parents=True)
    (d / 'dev').write_text('179:0\n'); (d / 'size').write_text('%d\n' % TOTAL); (d / 'uevent').write_text('DEVTYPE=disk\nDEVNAME=mmcblk1\n')
    (d / 'device').mkdir(); (d / 'device/name').write_text('MINI00\n'); (d / 'device/manfid').write_text('0x000015\n')
    if serial_file is not None:
        (d / 'device/serial').write_text(serial_file)
    elif serial is not None:
        (d / 'device/serial').write_text('0x%s\n' % serial)
    shutil.copyfile(disk, root / 'backing/179_0')
    for i, n in enumerate(NAMES, 1):
        st, cnt = parts[n]
        if n == geometry_bug:
            st += 8
        p = sysb / f'mmcblk1p{i}'; p.mkdir()
        (p / 'dev').write_text(f'179:{i}\n'); (p / 'size').write_text(f'{cnt}\n'); (p / 'start').write_text(f'{st}\n')
        (p / 'uevent').write_text(f'DEVTYPE=partition\nPARTN={i}\nPARTNAME={n}\n')
        with open(disk, 'rb') as f:
            f.seek(parts[n][0] * 512); (root / f'backing/179_{i}').write_bytes(f.read(cnt * 512))
    return root, adb


def fake_snap(root):
    return {n: hashlib.sha256((root / f'backing/179_{i}').read_bytes()).hexdigest() for i, n in enumerate(NAMES, 1)}


def t_adb_transport(backup_policy='snapshot'):
    tag = 'adb' if backup_policy == 'snapshot' else 'adbhash'
    disk = installed_disk(tag)
    root, adb = fake_recovery(disk)
    before = fake_snap(root)
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb))
    assert dev.preflight() == 'mmcblk1'
    assert '179_0' in os.readlink(root / 'dev/block/a6lupd/disk')
    r = upd(dev, cap(tag+'-bo'), mode='backup-only')
    assert r['rehearsal_passed'] and fake_snap(root) == before and not progs(dev)
    c = cap(tag+'-upd')
    r = upd(dev, c, backup_policy=backup_policy)
    assert r['readback_verified'] and r['invariants_unchanged'], r
    if backup_policy == 'hash-only':
        assert not r['backup_complete']
        assert all(not (c/(n+'.bin')).exists() for n in U.UPDATE_WRITABLE)
        assert any(row[0] == 'hash' for row in dev.log)
    after = fake_snap(root)
    for n in NAMES:
        if n in U.UPDATE_WRITABLE:
            assert hashlib.sha256((root / f'backing/179_{NAMES.index(n) + 1}').read_bytes()[:NEW[n][1]]).hexdigest() == NEW[n][2], n
        else:
            assert after[n] == before[n], 'adb transport changed ' + n
    assert (root / 'power.log').read_text().split() == ['reset', 'off']
    log = (root / 'adb.log').read_text()
    assert 'of=/dev/block/a6lupd/disk' not in log and 'of=/dev/block/a6lupd/userdata' not in log
    assert 'exec-in' not in log, 'r6c: programs never stream through adb exec-in (it truncated the tail on the phone)'
    assert log.count('push ') >= 3 and 'conv=notrunc' in log, 'programs = push + on-phone dd'
    n0 = log.count('push ')
    for name in ('userdata', 'metadata', 'persist', 'misc', 'recovery'):
        try:
            dev.program(parts[name][0], parts[name][1], iter([bytes(parts[name][1] * 512)])); raise AssertionError('adb program ' + name)
        except A.AdbStop:
            pass
    assert (root / 'adb.log').read_text().count('push ') == n0, 'a refused program reached adb'


def t_adb_chunked_program():
    """r6c: multi-chunk program (tiny CHUNK) lands byte-exact; a chunk corrupted in transit is refused before its dd."""
    disk = installed_disk('adbchunk')
    root, adb = fake_recovery(disk)
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb))
    dev.preflight()
    old_chunk = A.CHUNK
    try:
        A.CHUNK = 1 << 20
        vi = NAMES.index('vendor') + 1
        n = parts["vendor"][1] * 512                     # 64 KiB in the mini layout: one 1 MiB chunk
        payload = bytes(random.Random(7).getrandbits(8) for _ in range(n))
        # stream in odd-sized pieces: the device re-chunks
        pieces = [payload[i:i + 3001] for i in range(0, n, 3001)]
        dev.program(parts['vendor'][0], parts['vendor'][1], iter(pieces))
        assert (root / f'backing/179_{vi}').read_bytes()[:n] == payload
        left = sorted(x.name for x in (root / 'tmp').glob('a6l-upd-chunk*'))
        assert left == [], 'chunk left on the phone: %s' % left
        pushed = [l.split()[-1] for l in (root / 'adb.log').read_text().splitlines() if l.startswith('push ')]
        assert pushed and set(pushed) == {dev.remote_chunk}, 'chunks go to this device object\'s own name: %s' % set(pushed)
        assert dev.remote_chunk.startswith('/tmp/a6l-upd-chunk-') and len(dev.remote_chunk) == len('/tmp/a6l-upd-chunk-') + 32
        assert A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb)).remote_chunk != dev.remote_chunk, 'chunk name is not unique'
        # several chunks: shrink CHUNK below the payload (must stay MiB aligned -> emulate with MIB = 4 KiB)
        old_mib = A.MIB
        A.MIB, A.CHUNK = 4096, 16384
        try:
            payload2 = bytes(random.Random(8).getrandbits(8) for _ in range(n))
            dev.program(parts['vendor'][0], parts['vendor'][1], iter([payload2[i:i + 5000] for i in range(0, n, 5000)]))
            assert (root / f'backing/179_{vi}').read_bytes()[:n] == payload2
            assert sum(1 for l in (root / 'adb.log').read_text().splitlines() if l.startswith('push ')) >= 1 + n // 16384
            before = (root / f'backing/179_{vi}').read_bytes()
            os.environ['FAKE_PUSH_CORRUPT'] = '1'
            try:
                dev.program(parts['vendor'][0], parts['vendor'][1], iter([payload])); raise AssertionError('corrupt push accepted')
            except A.AdbStop as e:
                assert 'differs on the phone' in str(e), e
            finally:
                os.environ.pop('FAKE_PUSH_CORRUPT', None)
            assert (root / f'backing/179_{vi}').read_bytes() == before, 'a corrupted chunk was written'
            try:
                dev.program(parts['vendor'][0], parts['vendor'][1], iter([payload[:-512]])); raise AssertionError('short accepted')
            except A.AdbStop as e:
                assert 'shorter' in str(e), e
        finally:
            A.MIB = old_mib
    finally:
        A.CHUNK = old_chunk


def t_adb_geometry_refused():
    disk = installed_disk('adbgeo')
    root, adb = fake_recovery(disk, geometry_bug='vendor')
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb))
    try:
        dev.preflight(); raise AssertionError('geometry mismatch accepted')
    except A.AdbStop as e:
        assert 'geometry differs for vendor' in str(e), e
    assert not (root / 'dev/block/a6lupd').exists()


def t_worker_dry_run():
    kit = work / 'kit'; (kit / 'images').mkdir(parents=True); (kit / 'update').mkdir()
    (kit / 'layouts').mkdir()
    shared = ('RomIdentityV1.py', 'RomModelLayoutV1.py', 'layouts/' + M.MODEL_FILE.name)
    for t in ('RomFlashLayoutV1.py', 'RomFlashEngineV1.py', 'Write-LaptopRomV1.py', 'RomUpdateLayoutV1.py', 'RomUpdateEngineV1.py',
              'RomUpdateAdbV1.py', 'Write-LaptopRomUpdateV1.py') + shared:
        src = Path(BASE) / t if BASE and (Path(BASE) / t).is_file() else TOOLS / t      # old kit base: its own engine + layout
        shutil.copyfile(src, kit / t)
    def pins(imgs, tag):
        return {'rom': tag, 'images': {n: {'file': Path(p).name, 'bytes': b, 'sha256': s} for n, (p, b, s) in imgs.items()}}
    for n, (p, _, _) in NEW.items():
        shutil.copyfile(p, kit / 'images' / Path(p).name)
    (kit / 'images/rom-v1-pins.json').write_text(json.dumps(pins(NEW, 'new')))
    (kit / 'update/prev-rom-v1-pins.json').write_text(json.dumps(pins(PREV, 'prev')))
    (kit / 'update/rom-update-compat.json').write_text(json.dumps(dict(NEW_C, images={n: v[2] for n, v in NEW.items()})))
    (kit / 'update/prev-rom-update-compat.json').write_text(json.dumps(dict(PREV_C, images={n: v[2] for n, v in PREV.items()})))
    sha = lambda p: hashlib.sha256(Path(p).read_bytes()).hexdigest()
    pinned = {t: sha(kit / t) for t in [x for x in os.listdir(kit) if x.endswith('.py')] + [shared[2]]}

    def write_pins(files):
        (kit / 'update/rom-update-tools.json').write_text(json.dumps({'files': files}))
        (kit / 'update/SHA256SUMS').write_text(''.join(f'{sha(kit / "update" / f)}  {f}\n' for f in sorted(os.listdir(kit / 'update'))
                                                       if f != 'SHA256SUMS'))

    def dry():
        return subprocess.run([sys.executable, str(kit / 'Write-LaptopRomUpdateV1.py'), '--mode', 'update', '--dry-run'],
                              capture_output=True, text=True, env={k: v for k, v in os.environ.items() if not k.startswith('A6L_ROM_')})

    # 11 Dec: a kit that does not pin the identity module, the model checks or the model table is refused
    for name in shared:
        write_pins({t: d for t, d in pinned.items() if t != name})
        r = dry()
        assert r.returncode == 1 and 'does not pin ' + name in r.stdout, (name, r.stdout, r.stderr)
    write_pins(pinned)
    r = dry()
    out = json.loads(r.stdout)
    assert r.returncode == 0 and out['passed'] and [p[0] for p in out['plan']] == ['boot', 'dtbo', 'vendor', 'system'], (r.stdout, r.stderr)
    assert out['model_table']['partitions'] == 59 and out['model_table']['model'] == 'HLTE730T', out['model_table']
    # a changed model table file -> refused (it is pinned like a tool)
    keep = (kit / shared[2]).read_bytes()
    (kit / shared[2]).write_bytes(keep.replace(b'"sectors": 131072', b'"sectors": 131073', 1))
    assert (kit / shared[2]).read_bytes() != keep
    r = dry()
    assert r.returncode == 1 and 'tool differs' in r.stdout and shared[2] in r.stdout, r.stdout
    (kit / shared[2]).write_bytes(keep)
    # tampered tool -> refused
    with open(kit / 'RomUpdateLayoutV1.py', 'a') as f:
        f.write('\n# tamper\n')
    r = subprocess.run([sys.executable, str(kit / 'Write-LaptopRomUpdateV1.py'), '--mode', 'update', '--dry-run'], capture_output=True, text=True)
    assert r.returncode == 1 and 'tool differs' in r.stdout, r.stdout


def t_hash_only_update():
    disk = installed_disk('hash-only'); before = snap(disk)
    dev = E.FileDevice(disk); c = cap('hash-only-run')
    r = upd(dev, c, backup_policy='hash-only')
    assert r['readback_verified'] and r['invariants_unchanged'] and r['predecessor_verified']
    assert r['backup_complete'] is False and r['backup_policy'] == 'hash-only'
    assert all(not (c / (n+'.bin')).exists() for n in U.UPDATE_WRITABLE)
    manifest = json.loads((c/'backup-manifest.json').read_text())
    assert manifest['kind'] == 'rom-update-hashes' and manifest['backups'] == {}
    after = snap(disk)
    assert all(before[n] == after[n] for n in PROTECTED)
    assert all(head_sha(disk,n,NEW[n][1]) == NEW[n][2] for n in U.UPDATE_WRITABLE)
    rollback_dev = E.FileDevice(disk)
    try:
        UE.run_rollback(rollback_dev, cap('hash-only-rollback'), c, KIT, {}, lambda:None)
        raise AssertionError('hash manifest accepted as a rollback snapshot')
    except E.StopRun:
        assert not progs(rollback_dev)


def t_hash_only_unknown_refused():
    disk = installed_disk('hash-bad')
    with disk.open('r+b') as f:
        f.seek(parts['vendor'][0]*L.SECTOR); f.write(b'bad head')
    dev = E.FileDevice(disk)
    try:
        upd(dev, cap('hash-bad-run'), backup_policy='hash-only')
        raise AssertionError('unknown installed image accepted')
    except E.StopRun as error:
        assert 'expected previous' in str(error) and not progs(dev)


def t_adb_hash_requires_exact_stream():
    root, adb = fake_recovery(installed_disk('adb-short-read'))
    os.environ['FAKE_ROOT'] = str(root)
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb))
    dev.preflight()
    node, start, sectors = dev.parts['persist']
    backing = (root / node.lstrip('/')).resolve()
    assert dev.hash_region(start, sectors) == L.sha256_file(backing)
    with backing.open('r+b') as f:
        f.truncate(backing.stat().st_size - L.SECTOR)
    for missing in (False, True):
        if missing:
            backing.unlink()
        try:
            dev.hash_region(start, sectors)
            raise AssertionError('accepted failed or short device read')
        except A.AdbStop as error:
            assert 'read range' in str(error)


def t_adb_read_deadline():
    root, adb = fake_recovery(installed_disk('adb-stalled-read'))
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb), timeout=1)
    dev.preflight()
    _, start, sectors = dev.parts['persist']
    os.environ['FAKE_HANG_READ'] = '1'
    try:
        dev.read(start, sectors, root / 'stalled.bin')
        raise AssertionError('stalled device stream reported success')
    except A.AdbStop as error:
        assert 'timed out' in str(error), error
    finally:
        os.environ.pop('FAKE_HANG_READ', None)


def t_resume_hash_only_update():
    disk = installed_disk('resume-hash-only')
    before = snap(disk)
    interrupted = cap('resume-hash-interrupted')
    report = {}

    class InterruptedDevice(E.FileDevice):
        def program(self, start, sectors, stream):
            if start == L.PARTITIONS['vendor'][0]:
                first = next(iter(stream))[:L.SECTOR]
                super().program(start, 1, iter([first]))
                raise E.StopRun('injected partial update write')
            return super().program(start, sectors, stream)

    try:
        UE.run_update(InterruptedDevice(disk), interrupted, NEW, PREV, PREV_C, NEW_C, KIT, report,
                      lambda: None, backup_policy='hash-only')
        raise AssertionError('interrupted update reported success')
    except E.StopRun as error:
        assert 'injected' in str(error), error
    (interrupted / 'report.json').write_text(json.dumps(report))
    dev = E.FileDevice(disk)
    try:
        upd(dev, cap('resume-hash-unqualified'), backup_policy='hash-only', reflash=True)
        raise AssertionError('partial partition accepted without a resume record')
    except E.StopRun as error:
        assert 'only over the previous or the new kit build' in str(error) and not progs(dev)
    report = upd(dev, cap('resume-hash-verified'), backup_policy='hash-only', resume_update=interrupted)
    assert report['predecessor']['vendor'] == 'interrupted-write'
    assert report['readback_verified'] and report['invariants_unchanged']
    assert all(head_sha(disk, n, NEW[n][1]) == NEW[n][2] for n in U.UPDATE_WRITABLE)
    assert all(snap(disk)[n] == before[n] for n in PROTECTED)


def t_image_replacement_after_validation():
    disk = installed_disk('payload-race')
    before = snap(disk)
    source, size, digest = NEW['boot']
    payload = work / 'mutable-boot.img'
    shutil.copyfile(source, payload)
    images = dict(NEW, boot=(payload, size, digest))

    class ReplacePayload(E.FileDevice):
        def read(self, start, sectors, out_path):
            payload.write_bytes(b'X' * size)
            return super().read(start, sectors, out_path)

    try:
        upd(ReplacePayload(disk), cap('payload-race-run'), images=images, backup_policy='hash-only')
        raise AssertionError('mutated payload was accepted')
    except E.StopRun as error:
        assert 'payload changed after validation' in str(error), error
    assert snap(disk) == before


# ---- 11 Dec 2026: identity (work plan steps 1-2) and model table (step 3) -----------------------------------------------
SERIAL_PATH = '/sys/class/block/mmcblk1/device/serial'


def load_tool(name, tag):
    spec = importlib.util.spec_from_file_location(tag, TOOLS / name); m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def adb_log(root):
    return (root / 'adb.log').read_text().splitlines() if (root / 'adb.log').exists() else []


def recovery_untouched(root, before, dev=None, nodes=False):
    """'refused' = zero writes over adb: no chunk pushed, no dd to a block node, the backing files identical; and,
    unless nodes=True, not even the block nodes were made."""
    log = adb_log(root)
    assert not [l for l in log if l.startswith('push ') or 'of=/dev/block' in l], log
    assert before is None or fake_snap(root) == before, 'the phone changed'
    assert dev is None or F.writes(dev) == 0, dev.log
    assert nodes or not (root / 'dev/block/a6lupd').exists(), 'block nodes were made before the phone was identified'


def must_stop(fn, *expect):
    try:
        fn()
    except E.StopRun as e:
        assert all(x in str(e) for x in expect), (expect, str(e))
        return str(e)
    raise AssertionError('accepted; expected a refusal with %s' % (expect,))


def no_write(dev, disk, before):
    """'refused' = zero writes on the file device: nothing programmed, no byte written, no power command, same disk."""
    assert F.writes(dev) == 0 and getattr(dev, 'written_bytes', 0) == 0, dev.log
    assert not [x for x in dev.log if x[0] == 'power'], dev.log
    assert snap(disk) == before, 'the disk changed'


def other(disk, serial=F.SERIAL_B):
    return E.FileDevice(disk, identity=F.identity(serial))


def t_adb_identity():
    """Good case: one device, the eMMC serial is read AFTER the driver is loaded and BEFORE any node is made; what was
    read is in the report (path, shape, masked value) and the record is in the update's report and manifest."""
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_id')
    root, adb = fake_recovery(installed_disk('adbid'))
    rep = {}
    dev = WU.adb_recovery_device(rep, lambda: None, F.SERIAL_A, adb=str(adb))
    want = {'version': 1, 'source': 'recovery-sysfs', 'emmc_serial': F.SERIAL_A, 'recovery_image': 'v74'}
    assert dev.identity == want and rep['identity'] == want and rep['adb_disk'] == 'mmcblk1', rep
    assert rep['identity_probe'] == {'path': SERIAL_PATH, 'present': True, 'length': 10, 'shape': '0xhhhhhhhh',
                                     'masked': '0x..01'}, rep['identity_probe']
    assert rep['adb_devices'] == [['HLTE730T-PROBE', 'recovery']], rep['adb_devices']
    log = adb_log(root)
    at = lambda text: next(i for i, l in enumerate(log) if text in l)
    assert log[0] == 'devices' and at('insmod /sdhci-msm.ko') < at(SERIAL_PATH) < at('mknod'), log
    for same in (F.SERIAL_A.upper(), '0x' + F.SERIAL_A, '0X' + F.SERIAL_A.upper()):      # as the bootloader / as sysfs writes it
        I.require_expected(dev.identity['emmc_serial'], same, 'test')
    c = cap('adbid-upd')
    r = upd(dev, c, backup_policy='hash-only')
    assert r['readback_verified'] and r['invariants_unchanged'] and r['identity'] == want and F.writes(dev) > 0, r
    assert r['gpt_verified'] and r['gpt_model']['matches_model'], r
    assert json.loads((c / 'backup-manifest.json').read_text())['identity'] == want


def t_adb_wrong_phone_refused():
    """A keep-data update did not check which phone was in the recovery (its adb serial is the same on every phone)."""
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_wrong')
    root, adb = fake_recovery(installed_disk('adbwrong'), serial=F.SERIAL_B, loaded=True)
    before = fake_snap(root); rep = {}
    msg = must_stop(lambda: WU.adb_recovery_device(rep, lambda: None, F.SERIAL_A, adb=str(adb)), 'not the expected phone')
    assert F.SERIAL_A not in msg and F.SERIAL_B not in msg, 'serials are masked in messages: ' + msg
    assert 'identity' not in rep and rep['identity_probe']['present'] and rep['identity_probe']['masked'] == '0x..02', rep
    recovery_untouched(root, before, nodes=True)
    # the engine refuses a device object that carries no record (a transport whose identification was skipped)
    dev = A.AdbRecoveryDevice('HLTE730T-PROBE', adb=str(adb))
    must_stop(lambda: upd(dev, cap('adbwrong-noid'), backup_policy='hash-only'), 'identity of the connected phone', 'nothing read')
    recovery_untouched(root, before, dev, nodes=True)
    for bad in ({}, {'version': 1, 'source': 'recovery-sysfs'}, {'version': 1, 'source': 'recovery-sysfs', 'emmc_serial': ''}):
        dev.identity = bad
        must_stop(lambda: upd(dev, cap('adbwrong-bad-%d' % len(os.listdir(work))), backup_policy='hash-only'), 'nothing read')
        must_stop(lambda: UE.run_rollback(dev, cap('adbwrong-rb-%d' % len(os.listdir(work))), work, KIT, {}, lambda: None), 'nothing read')
    recovery_untouched(root, before, dev, nodes=True)


def t_adb_serial_unreadable_refused():
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_noserial')
    cases = [('none', dict(serial=None), 'has no readable ' + SERIAL_PATH),
             ('empty', dict(serial_file=''), 'the serial is empty'),
             ('zero', dict(serial_file='0x00000000\n'), 'placeholder'),
             ('ones', dict(serial_file='0xffffffff\n'), 'placeholder'),
             ('text', dict(serial_file='serialnumber\n'), 'not a 32-bit hexadecimal eMMC serial'),
             ('long', dict(serial_file='0x1234567890\n'), 'not a 32-bit hexadecimal eMMC serial')]
    for name, how, expect in cases:
        root, adb = fake_recovery(installed_disk('adbser-' + name), loaded=True, **how)
        before = fake_snap(root); rep = {}
        try:
            WU.adb_recovery_device(rep, lambda: None, F.SERIAL_A, adb=str(adb)); raise AssertionError('accepted: ' + name)
        except A.AdbStop as e:
            assert 'phone identity' in str(e) and expect in str(e), (name, str(e))
            if name == 'none':
                assert 'manfid' in str(e) and 'name' in str(e), 'the message says what the directory holds: %s' % e
        probe = rep['identity_probe']
        assert probe['path'] == SERIAL_PATH and probe['present'] is (name != 'none'), probe
        assert 'identity' not in rep and 'adb_disk' not in rep, rep
        recovery_untouched(root, before)                       # not even the block nodes


def t_adb_no_emmc_refused():
    """This recovery's kernel has no eMMC until /sdhci-msm.ko has found the card: a clear refusal, not a crash."""
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_noemmc')
    root, adb = fake_recovery(work / 'noemmc.img', emmc=False)
    rep = {}
    try:
        WU.adb_recovery_device(rep, lambda: None, F.SERIAL_A, adb=str(adb)); raise AssertionError('accepted without an eMMC')
    except A.AdbStop as e:
        assert 'no eMMC in the diagnostic recovery' in str(e) and '/sdhci-msm.ko' in str(e) and 'ram0' in str(e), e
    assert 'sdhci_msm' in (root / 'proc/modules').read_text(), 'the driver load was not attempted before giving up'
    assert rep['identity_probe'] is None and 'identity' not in rep, rep
    recovery_untouched(root, None)
    for disk in (None, '', 'ram0', 'sda', 'mmcblk1p3'):       # the serial read itself refuses anything but an eMMC disk
        try:
            I.recovery_emmc_serial(lambda cmd: 'A6L_EMMC_SERIAL|0x%s|\n' % F.SERIAL_A, disk); raise AssertionError(disk)
        except I.IdentityStop as e:
            assert 'no eMMC disk' in str(e), e


def t_adb_device_list_refused():
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_list')
    root, adb = fake_recovery(installed_disk('adblist'), loaded=True)
    before = fake_snap(root)

    def refused(env, *expect, serial=F.SERIAL_A):
        (root / 'adb.log').unlink(missing_ok=True)
        os.environ.update(env)
        try:
            msg = must_stop(lambda: WU.adb_recovery_device({}, lambda: None, serial, adb=str(adb)), *expect)
        finally:
            for k in env:
                os.environ.pop(k, None)
        assert all(l == 'devices' for l in adb_log(root)), 'a device was addressed: %s' % adb_log(root)
        recovery_untouched(root, before)
        return msg

    refused({'FAKE_SERIAL': ''}, 'EMPTY serial')
    msg = refused({'FAKE_DEVICES': 'HLTE730T-PROBE\trecovery;A6LTEST0001\tdevice'}, 'exactly one phone must be attached, found 2')
    assert 'A6LTEST0001' not in msg and 'A6..01' in msg, msg
    refused({'FAKE_DEVICES': 'HLTE730T-PROBE\trecovery;HLTE730T-PROBE\trecovery'}, 'found 2')
    refused({'FAKE_DEVICES': 'HLTE730T-PROBE\trecovery;\tdevice'}, 'EMPTY serial')
    refused({'FAKE_DEVICES': ''}, 'found 0')
    for row in ('A6LTEST0001\tdevice', 'A6LTEST0001\trecovery', 'HLTE730T-PROBE\tunauthorized', 'HLTE730T-PROBE\toffline'):
        refused({'FAKE_DEVICES': row}, 'not the expected one in the expected mode')
    for missing in (None, '', '   '):
        refused({}, 'needs --expect-serial', serial=missing)
        assert adb_log(root) == [], 'adb was started without an expected serial'
    for placeholder in ('00000000', 'unknown', 'HLTE730T-PROBE'):      # an expected serial that names no phone
        (root / 'adb.log').unlink(missing_ok=True)
        try:
            WU.adb_recovery_device({}, lambda: None, placeholder, adb=str(adb)); raise AssertionError(placeholder)
        except E.StopRun as e:
            assert 'placeholder' in str(e) or 'hexadecimal' in str(e), e
        recovery_untouched(root, before, nodes=True)
    # the same parser, on what adb prints when its server starts, and on no list at all
    rows = I.parse_adb_devices('* daemon not running; starting now at tcp:5037\n* daemon started successfully\n'
                               'List of devices attached\nA6LTEST0001\tdevice\n\n')
    assert rows == [('A6LTEST0001', 'device')], rows
    for text in ('', 'error: cannot connect to daemon\n'):
        try:
            I.parse_adb_devices(text); raise AssertionError('no device list accepted')
        except I.IdentityStop:
            pass
    # one phone in every mode: an EDL or fastboot device counts like an adb row
    rec = [('adb', 'HLTE730T-PROBE', 'recovery')]
    assert I.require_one_phone([('HLTE730T-PROBE', 'recovery')], rec) == rec[0]
    assert I.require_one_phone([], [('edl', '3-2', '')], edl=['3-2']) == ('edl', '3-2', '')
    for k in (dict(edl=['3-2']), dict(fastboot=['3-1']), dict(edl=['3-2'], fastboot=['3-1'])):
        try:
            I.require_one_phone([('HLTE730T-PROBE', 'recovery')], rec, **k); raise AssertionError(k)
        except I.IdentityStop as e:
            assert 'exactly one phone' in str(e), e
    for k in (dict(edl=['3-2', '3-4']), dict(edl=['3-4']), dict(fastboot=['3-2'])):
        try:
            I.require_one_phone([], [('edl', '3-2', '')], **k); raise AssertionError(k)
        except I.IdentityStop:
            pass
    # worker command line: the option for old captures is refused where no earlier capture is used
    r = subprocess.run([sys.executable, str(TOOLS / 'Write-LaptopRomUpdateV1.py'), '--mode', 'update',
                        '--legacy-capture-serial', F.SERIAL_A], capture_output=True, text=True)
    assert r.returncode == 2 and 'rollback or a resume' in r.stderr, r.stderr


def t_coordinator_worker_argv():
    """The coordinator hands the worker the serial the phone in the recovery must have, in every adb-recovery mode."""
    RU = load_tool('Run-LaptopRomUpdate-v1.py', 'ru_argv')

    def ns(**k):
        base = dict(mode='update', transport='adb-recovery', backup_policy='hash-only', wipe_data=False, resume_rollback=None,
                    resume_update=None, legacy_capture_serial=None, update_capture=None, userdata_full=False, reflash=False)
        base.update(k)
        return argparse.Namespace(**base)

    out = Path('capture-x/edl')
    for a in (ns(), ns(wipe_data=True), ns(mode='backup-only', backup_policy=None), ns(reflash=True),
              ns(mode='rollback', backup_policy=None, update_capture=Path('u/edl'))):
        argv = RU.worker_argv(a, out)
        assert argv[argv.index('--expect-serial') + 1] == RU.LINEAGE_SERIAL
        assert argv[2:4] == ['--mode', a.mode] and argv[1].endswith('Write-LaptopRomUpdateV1.py')   # per-round scripts look for this
    # the constant is a serial the recovery check can compare (8 hexadecimal digits, no placeholder)
    assert I.emmc_serial(RU.LINEAGE_SERIAL, 'constant') == RU.LINEAGE_SERIAL.lower(), 'constant is not a comparable serial'
    assert '--expect-serial' not in RU.worker_argv(ns(transport='edl'), out)
    assert '--expect-serial' not in RU.worker_argv(ns(), dry=True)
    argv = RU.worker_argv(ns(mode='rollback', legacy_capture_serial=F.SERIAL_A, update_capture=Path('u/edl')), out)
    assert argv[argv.index('--legacy-capture-serial') + 1] == F.SERIAL_A
    assert '--legacy-capture-serial' not in RU.worker_argv(ns(), out)


def t_rollback_other_phone_refused():
    disk, c, before = t_update_keeps_data()
    mid = snap(disk)
    mine = E.FileDevice(disk).identity
    assert json.loads((c / 'backup-manifest.json').read_text())['identity'] == mine
    assert json.loads((c / 'report.json').read_text())['identity'] == mine
    dev = other(disk); r = {}
    msg = must_stop(lambda: UE.run_rollback(dev, cap('rb-other'), c, KIT, r, lambda: None),
                    'the update snapshot belongs to ANOTHER phone', 'nothing is written')
    assert F.SERIAL_B not in msg and mine['emmc_serial'] not in msg, 'serials are masked in messages: ' + msg
    assert dev.log == [] and r['identity']['emmc_serial'] == F.SERIAL_B, (dev.log, r)
    no_write(dev, disk, mid)
    dev = other(disk)        # the option for old captures does not overrule a record that names another phone
    must_stop(lambda: UE.run_rollback(dev, cap('rb-other-legacy'), c, KIT, {}, lambda: None, legacy_serial=F.SERIAL_B),
              'ANOTHER phone')
    assert dev.log == []
    no_write(dev, disk, mid)
    # the phone on another connection (EDL shows the chip serial, the capture holds the eMMC serial): they share no
    # serial, so the rollback needs the explicit option naming the CONNECTED phone's serial
    edl = I.edl_identity({'serial': '0xabc12345', 'hwid': '0x0', 'pkhash': 'ab' * 32})
    dev = E.FileDevice(disk, identity=edl)
    must_stop(lambda: UE.run_rollback(dev, cap('rb-edl'), c, KIT, {}, lambda: None), 'share no serial', '--legacy-capture-serial')
    assert dev.log == []
    no_write(dev, disk, mid)
    for wrong in (mine['emmc_serial'], F.SERIAL_B, '0xabc12346', ''):
        dev = E.FileDevice(disk, identity=edl)
        must_stop(lambda: UE.run_rollback(dev, cap('rb-edl-%d' % len(os.listdir(work))), c, KIT, {}, lambda: None,
                                          legacy_serial=wrong), '--legacy-capture-serial')
        assert dev.log == []
        no_write(dev, disk, mid)
    assert 'accepted by --legacy-capture-serial' in I.check_capture(mine, edl, 'snapshot', legacy_serial='0xABC12345')
    rp = c / 'report.json'; keep = rp.read_text()       # report and manifest of one capture must name the same phone
    rp.write_text(json.dumps(dict(json.loads(keep), identity=F.identity(F.SERIAL_C))))
    dev = E.FileDevice(disk)
    must_stop(lambda: UE.run_rollback(dev, cap('rb-mixed'), c, KIT, {}, lambda: None), 'do not name the same phone')
    no_write(dev, disk, mid)
    rp.write_text(keep)
    r = {}; UE.run_rollback(E.FileDevice(disk), cap('rb-own'), c, KIT, r, lambda: None)      # the phone's own snapshot
    assert r['readback_verified'] and r['snapshot_identity'].startswith('same phone'), r
    assert all(snap(disk)[n] == before[n] for n in U.UPDATE_WRITABLE)


class PartialVendorWrite(E.FileDevice):
    def program(self, start, sectors, stream):
        if start == L.PARTITIONS['vendor'][0]:
            first = next(iter(stream))[:L.SECTOR]
            super().program(start, 1, iter([first]))
            raise E.StopRun('injected partial update write')
        return super().program(start, sectors, stream)


def t_resume_other_phone_refused():
    """An interrupted hash-only update of phone A is not resumed on phone B; a capture without a record needs the option."""
    disk = installed_disk('resume-other'); interrupted = cap('resume-other-interrupted'); report = {}
    must_stop(lambda: UE.run_update(PartialVendorWrite(disk), interrupted, NEW, PREV, PREV_C, NEW_C, KIT, report, lambda: None,
                                    backup_policy='hash-only'), 'injected')
    (interrupted / 'report.json').write_text(json.dumps(report))
    mid = snap(disk)
    dev = other(disk)
    must_stop(lambda: upd(dev, cap('resume-other-b'), backup_policy='hash-only', resume_update=interrupted),
              'the interrupted update capture belongs to ANOTHER phone')
    assert dev.log == []
    no_write(dev, disk, mid)
    legacy = dict(report); legacy.pop('identity')
    (interrupted / 'report.json').write_text(json.dumps(legacy))
    dev = E.FileDevice(disk)
    must_stop(lambda: upd(dev, cap('resume-legacy-none'), backup_policy='hash-only', resume_update=interrupted),
              'the interrupted update capture has no identity record', 'older than 11 Dec 2026', '--legacy-capture-serial')
    assert dev.log == []
    no_write(dev, disk, mid)
    for wrong in (F.SERIAL_C, '', 'unknown'):
        dev = E.FileDevice(disk)
        must_stop(lambda: upd(dev, cap('resume-legacy-wrong-%d' % len(os.listdir(work))), backup_policy='hash-only',
                              resume_update=interrupted, legacy_serial=wrong), '--legacy-capture-serial')
        assert dev.log == []
        no_write(dev, disk, mid)
    dev = E.FileDevice(disk)
    r = upd(dev, cap('resume-legacy-ok'), backup_policy='hash-only', resume_update=interrupted,
            legacy_serial=dev.identity['emmc_serial'])
    assert r['readback_verified'] and r['predecessor']['vendor'] == 'interrupted-write', r
    assert 'accepted by --legacy-capture-serial' in r['resume_identity'], r['resume_identity']


def t_resume_rollback_other_phone_refused():
    disk, source, before = t_update_keeps_data()
    interrupted = cap('rbo-interrupted'); report = {}

    class InterruptedDevice(E.FileDevice):
        def program(self, start, sectors, stream):
            first = next(iter(stream))[:L.SECTOR]
            super().program(start, 1, iter([first]))
            raise E.StopRun('injected partial rollback write')

    must_stop(lambda: UE.run_rollback(InterruptedDevice(disk), interrupted, source, KIT, report, lambda: None), 'injected')
    mid = snap(disk)
    # the interrupted rollback's own record names another phone than the one connected now
    (interrupted / 'report.json').write_text(json.dumps(dict(report, identity=F.identity(F.SERIAL_C))))
    dev = E.FileDevice(disk)
    must_stop(lambda: UE.run_rollback(dev, cap('rbo-mixed'), source, KIT, {}, lambda: None, resume_rollback=interrupted),
              'the interrupted rollback capture belongs to ANOTHER phone')
    no_write(dev, disk, mid)
    (interrupted / 'report.json').write_text(json.dumps(report))
    dev = other(disk)                                   # phone B with phone A's captures
    must_stop(lambda: UE.run_rollback(dev, cap('rbo-b'), source, KIT, {}, lambda: None, resume_rollback=interrupted),
              'ANOTHER phone')
    assert dev.log == []
    no_write(dev, disk, mid)
    r = {}; UE.run_rollback(E.FileDevice(disk), cap('rbo-resumed'), source, KIT, r, lambda: None, resume_rollback=interrupted)
    assert r['readback_verified'] and r['resume_identity'].startswith('same phone') and snap(disk) == before, r


def t_legacy_update_capture_needs_option():
    """An update capture made before 11 Dec 2026 has no identity record: rollback refused, the message names the option."""
    disk, c, before = t_update_keeps_data()
    mid = snap(disk)
    for f in ('backup-manifest.json', 'report.json'):
        d = json.loads((c / f).read_text()); d.pop('identity'); (c / f).write_text(json.dumps(d))
    dev = E.FileDevice(disk)
    must_stop(lambda: UE.run_rollback(dev, cap('rb-legacy-none'), c, KIT, {}, lambda: None),
              'the update snapshot has no identity record', 'older than 11 Dec 2026', '--legacy-capture-serial')
    assert dev.log == []
    no_write(dev, disk, mid)
    for wrong in (F.SERIAL_C, '', 'unknown', 'HLTE730T-PROBE', '0x00000000'):
        dev = E.FileDevice(disk)
        must_stop(lambda: UE.run_rollback(dev, cap('rb-legacy-wrong-%d' % len(os.listdir(work))), c, KIT, {}, lambda: None,
                                          legacy_serial=wrong), '--legacy-capture-serial')
        assert dev.log == []
        no_write(dev, disk, mid)
    dev = E.FileDevice(disk); r = {}
    UE.run_rollback(dev, cap('rb-legacy-ok'), c, KIT, r, lambda: None, legacy_serial='0x' + dev.identity['emmc_serial'].upper())
    assert r['readback_verified'] and 'accepted by --legacy-capture-serial' in r['snapshot_identity'], r
    assert all(snap(disk)[n] == before[n] for n in U.UPDATE_WRITABLE)


def t_update_table_not_the_model_refused():
    """Step 3 through the update engine: the kit's expected bytes EQUAL the phone's and the 15 partitions the tools use
    are in place, yet the table is not the model's -> refused after reading the two table regions, nothing else."""
    def refused(name, expect, **k):
        k.setdefault('disk_sectors', TOTAL); k.setdefault('layout', TABLE)
        ph = F.make_phone(work / ('tbl-%s.img' % name), **k)
        sha = hashlib.sha256(Path(ph['path']).read_bytes()).hexdigest()
        dev = E.FileDevice(ph['path'], identity=ph['identity']); r = {}
        must_stop(lambda: UE.run_update(dev, cap('tbl-' + name), NEW, PREV, PREV_C, NEW_C, ph['kit'], r, lambda: None,
                                        backup_policy='hash-only'), 'partition table check', expect)
        assert [x[0] for x in dev.log] == ['read', 'read'], dev.log
        assert F.writes(dev) == 0 and hashlib.sha256(Path(ph['path']).read_bytes()).hexdigest() == sha

    refused('moved', 'moved or resized: cache', layout=[(n, s + (8 if n == 'cache' else 0), c) for n, s, c in TABLE])
    refused('extra', 'extra: oem', layout=TABLE + [('oem', EXTRA[0][1] + 80, 64)])
    refused('missing', 'missing: grow', layout=TABLE[:-1])
    refused('nobackup', 'no partition table header in the backup copy', backup=False)
    big = TOTAL + 4096
    ph = F.make_phone(work / 'tbl-bigger.img', disk_sectors=big, layout=TABLE[:-1] + [('grow', big - 44, 10)])
    with open(ph['path'], 'rb') as f:
        f.seek(L.GPT_TAIL[0] * 512); tail_as_read = f.read(L.GPT_TAIL[1] * 512)
    dev = E.FileDevice(ph['path'], identity=ph['identity'])
    must_stop(lambda: UE.run_update(dev, cap('tbl-bigger'), NEW, PREV, PREV_C, NEW_C, dict(ph['kit'], tail=tail_as_read), {},
                                    lambda: None, backup_policy='hash-only'), 'partition table check', 'another disk size')
    assert F.writes(dev) == 0
    # another unit of the model (other identifiers) passes the table checks with a kit made from itself; with the first
    # phone's kit the byte comparison still refuses it (in addition, never instead)
    ph = F.make_phone(work / 'tbl-unit-b.img', serial=F.SERIAL_B, guid_seed=3, disk_sectors=TOTAL, layout=TABLE)
    dev = E.FileDevice(ph['path'], identity=ph['identity']); r = {}
    msg = must_stop(lambda: UE.run_update(dev, cap('tbl-unit-b'), NEW, PREV, PREV_C, NEW_C, ph['kit'], r, lambda: None,
                                          backup_policy='hash-only'))
    assert 'partition table check' not in msg and r['gpt_verified'] and r['gpt_model']['matches_model'], (msg, r)
    assert F.writes(dev) == 0
    dev = E.FileDevice(ph['path'], identity=ph['identity'])
    must_stop(lambda: UE.run_update(dev, cap('tbl-unit-b-kit-a'), NEW, PREV, PREV_C, NEW_C, KIT, {}, lambda: None,
                                    backup_policy='hash-only'), 'GPT differs')
    assert F.writes(dev) == 0


def t_adb_wipe_data_update_identified():
    """A wipe-data update over the diagnostic recovery (the next kind of run on the test phone): the phone is identified
    first, the record is in the report and the manifest, and only the two heads are zeroed besides the four images."""
    WU = load_tool('Write-LaptopRomUpdateV1.py', 'wu_wipe')
    disk = installed_disk('adbwipe')          # the fake recovery works on copies: this file keeps the state before the run
    root, adb = fake_recovery(disk, loaded=True)
    before = fake_snap(root); rep = {}
    dev = WU.adb_recovery_device(rep, lambda: None, F.SERIAL_A, wipe_data=True, adb=str(adb))
    new_c = dict(NEW_C, platform_cert_sha256='ab12' * 16, build_type='user', build_tags='release-keys',
                 data_formattable=True, metadata_formattable=True)
    c = cap('adbwipe-upd')
    r = upd(dev, c, new_compat=new_c, backup_policy='hash-only', wipe_data=True)
    assert r['readback_verified'] and r['wipe_zero_verified'] and r['invariants_unchanged'] and r['power'] == 'off', r
    assert r['identity'] == rep['identity'] and r['identity']['emmc_serial'] == F.SERIAL_A, r['identity']
    m = json.loads((c / 'backup-manifest.json').read_text())
    assert m['identity'] == rep['identity'] and m['wipe_data'] is True, m
    after = fake_snap(root)
    for name, sectors in (('metadata', L.METADATA_HEAD_ZERO), ('userdata', L.USERDATA_HEAD_ZERO)):
        data = (root / f'backing/179_{NAMES.index(name) + 1}').read_bytes()
        assert data[:sectors * 512] == bytes(sectors * 512) and after[name] != before[name], name + ' head not zeroed'
        with open(disk, 'rb') as f:                                       # the rest of the partition is untouched
            f.seek(parts[name][0] * 512 + sectors * 512)
            assert data[sectors * 512:] == f.read((parts[name][1] - sectors) * 512), name + ' changed beyond its head'
    for n in NAMES:
        if n not in U.UPDATE_WRITABLE and n not in ('metadata', 'userdata'):
            assert after[n] == before[n], 'wipe-data update changed ' + n
    # the same run with another phone in the recovery never starts
    root2, adb2 = fake_recovery(installed_disk('adbwipe-b'), serial=F.SERIAL_B, loaded=True)
    before2 = fake_snap(root2)
    must_stop(lambda: WU.adb_recovery_device({}, lambda: None, F.SERIAL_A, wipe_data=True, adb=str(adb2)), 'not the expected phone')
    recovery_untouched(root2, before2, nodes=True)


def t_old_kit_base():
    """The per-round kits keep the RomFlashLayoutV1/RomFlashEngineV1 of their template kit (copied from kit to kit since
    2 Oct 2026, not taken from the repository): everything above must hold with THAT engine under the update tools."""
    base = Path(__file__).resolve().parent / 'fixtures' / 'kit-base-20261002'
    pinned = {'RomFlashEngineV1.py': '487a429e06128c3ba3084fbd311e20632493c2704f08965cd7c1d955d0b27184',
              'RomFlashLayoutV1.py': 'ff884880bbf5d0023ea6306fba7a4f76c81c79926e3c06a7f66ad83f5cfa0ea2'}
    for name, digest in pinned.items():      # the hashes the kits staged up to 11 Dec 2026 pin for these two files
        assert hashlib.sha256((base / name).read_bytes().replace(b'\r\n', b'\n')).hexdigest() == digest, 'fixture changed: ' + name
    r = subprocess.run([sys.executable, str(Path(__file__).resolve())], capture_output=True, text=True, timeout=1800,
                       env=dict(os.environ, A6L_ROM_BASE=str(base)))
    lines = r.stdout.splitlines() or ['']
    assert r.returncode == 0 and lines[-1].startswith('ROM_UPDATE_TESTS PASS '), (lines[-1][:1500], r.stderr[-800:])
    child = json.loads(lines[-1].split(' ', 2)[2])
    assert set(child) == set(results) and all(v == 'pass' for v in child.values()), sorted(set(child) ^ set(results))


check('hash_only_update_keeps_data_without_snapshots', t_hash_only_update)
check('hash_only_unknown_image_refused', t_hash_only_unknown_refused)
check('update_keeps_data_and_protected_regions', lambda: t_update_keeps_data() and None)
check('update_writes_only_changed', t_update_writes_only_changed)
check('backup_only_rehearsal_no_write', t_backup_only)
check('rollback_keeps_data', t_rollback)
check('rollback_after_failed_update', t_rollback_after_failed_update)
check('rollback_resumes_with_recorded_partial_write', t_resume_rollback)
check('refusals_without_any_write', t_refusals)
check('plan_allowlist', t_plan_allowlist)
check('worker_update_guard', t_worker_guard)
check('worker_update_guard_old_base', t_worker_guard_old_base)
check('adb_transport_update', t_adb_transport)
check('adb_transport_hash_only_update', lambda: t_adb_transport('hash-only'))
check('adb_chunked_program', t_adb_chunked_program)
check('adb_geometry_refused', t_adb_geometry_refused)
check('adb_hash_requires_exact_stream', t_adb_hash_requires_exact_stream)
check('adb_read_deadline', t_adb_read_deadline)
check('hash_only_update_resumes_partial_write', t_resume_hash_only_update)
check('image_replacement_after_validation_refused', t_image_replacement_after_validation)
check('worker_dry_run', t_worker_dry_run)
check('adb_identity_read_after_driver_and_reported', t_adb_identity)
check('adb_wrong_phone_in_recovery_refused_no_write', t_adb_wrong_phone_refused)
check('adb_serial_missing_or_placeholder_refused_no_write', t_adb_serial_unreadable_refused)
check('adb_no_emmc_refused_no_write', t_adb_no_emmc_refused)
check('adb_empty_serial_or_two_devices_refused_no_write', t_adb_device_list_refused)
check('coordinator_passes_expected_serial', t_coordinator_worker_argv)
check('rollback_of_another_phones_snapshot_refused_no_write', t_rollback_other_phone_refused)
check('resume_update_on_another_phone_refused_no_write', t_resume_other_phone_refused)
check('resume_rollback_on_another_phone_refused_no_write', t_resume_rollback_other_phone_refused)
check('legacy_update_capture_needs_explicit_option', t_legacy_update_capture_needs_option)
check('update_table_not_the_model_refused_no_write', t_update_table_not_the_model_refused)
check('adb_wipe_data_update_identified', t_adb_wipe_data_update_identified)
check('old_kit_base_whole_suite', t_old_kit_base)
shutil.rmtree(work, ignore_errors=True)
print('ROM_UPDATE_TESTS', 'PASS' if all(v == 'pass' for v in results.values()) else 'FAIL', json.dumps(results))
sys.exit(0 if all(v == 'pass' for v in results.values()) else 1)
