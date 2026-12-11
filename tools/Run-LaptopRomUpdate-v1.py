#!/usr/bin/env python3
"""A6L "preserve userdata" update coordinator (agent update-keepdata, 29 Sep 2026). ATTENDED ONLY for a real run: start it
through Launch-RomUpdateV1.py. --dry-run is offline (no adb, no USB) and may run any time.

usage (in the kit dir on the laptop):
  python3 Run-LaptopRomUpdate-v1.py --mode backup-only --transport adb-recovery --dry-run    # offline, prints the plan
  python3 Launch-RomUpdateV1.py --mode backup-only --transport adb-recovery [--enter-recovery]  # rehearsal, no write
  python3 Launch-RomUpdateV1.py --mode update --transport adb-recovery [--enter-recovery]
  python3 Launch-RomUpdateV1.py --mode rollback --transport adb-recovery --update-capture capture-rom-update-update-<t>/edl
  --transport edl [--already-in-edl]: EDL/Firehose (entry from LineageOS via `adb reboot edl` is UNPROVEN on our kernel;
                                      --already-in-edl = Pierre put the phone in EDL by another way)
Steps: worker --dry-run (tool/image/compat hashes, compat rules, plan allowlist) -> phone state (LineageOS fingerprint
= the installed build, battery) -> transport entry -> worker (backup, [write boot/dtbo/vendor/system only], readback,
protected regions re-hashed) -> host resume. Capture: capture-rom-update-<mode>-<UTC>/ (never reused, never deleted).

wipe-data (user-build-20261012/wipe-mode; test-keys <-> release-keys switch, ERASES /data):
  python3 Launch-RomUpdateV1.py --mode update --wipe-data --confirm-wipe <LineageOS serial> --transport adb-recovery \
          --backup-policy hash-only --enter-recovery
  Extra coordinator checks: --confirm-wipe must equal the expected LineageOS serial; the run must START in LineageOS
  (exactly one adb device, that serial, state 'device', running fingerprint/date = the kit's predecessor, battery >= 50 %)
  with no diagnostic recovery already on adb, so the recovery that appears is that phone; in the recovery, the
  battery capacity (when the recovery kernel exposes it) must be >= 50 % and androidboot.serialno (when present on its
  cmdline) must equal the same serial. The worker then runs with --wipe-data.
  Resume after a wipe run that stopped with the phone still in the recovery (images read back, zeroing not finished):
  ... --wipe-data --confirm-wipe <serial> --reflash --from-recovery (instead of --enter-recovery). Then exactly one adb
  device must be connected, the diagnostic recovery, and its cmdline serialno and battery capacity become REQUIRED
  (present, = serial, >= 50 %); the worker's --reflash only accepts partitions holding the previous or the new images.

identity (review of 11 Dec 2026, work plan steps 1-2; RomIdentityV1.py), in EVERY mode, keep-data updates included:
  * exactly one phone may be attached: adb rows of any state, EDL devices and fastboot devices are counted together;
    an adb row with an empty serial is refused; checked at the start and again right before the worker starts;
  * the worker gets --expect-serial <the expected LineageOS serial>: in the diagnostic recovery it reads the eMMC's own
    serial from sysfs (after loading the eMMC driver) and refuses another phone, or a phone whose serial it cannot read.
    The androidboot.serialno checks of the wipe and resume modes above are unchanged;
  * rollback, --resume-rollback and --resume-update refuse a capture that names another phone. A capture made by tools
    older than 11 Dec 2026 has no identity record and is refused unless --legacy-capture-serial <serial of the
    connected phone> is passed (the worker then requires the connected phone to have that serial). The same option is
    needed for a capture made over the other transport (recovery capture, EDL rollback): they share no serial.
"""
import argparse
from datetime import datetime, timezone
import json, os, re, subprocess, sys, time
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))
import RomIdentityV1 as I
LINEAGE_SERIAL = '1e529013'          # ro.serialno from the ABL (same as stock; confirm at the first attended run)
RECOVERY_SERIAL = 'HLTE730T-PROBE'   # V74 diagnostic recovery adbd
ADB = '/usr/bin/adb'


def usb(vid, pid):
    found = []
    for item in Path('/sys/bus/usb/devices').glob('*'):
        try:
            if (item / 'idVendor').read_text().strip() == vid and (item / 'idProduct').read_text().strip() == pid:
                found.append(item.name)
        except OSError:
            pass
    return found


def worker_argv(a, output=None, dry=False):
    argv = ['/usr/bin/python3', str(ROOT / 'Write-LaptopRomUpdateV1.py'), '--mode', a.mode, '--transport', a.transport]
    if a.backup_policy:
        argv += ['--backup-policy', a.backup_policy]
    if a.wipe_data:
        argv.append('--wipe-data')
    if a.resume_rollback:
        argv += ['--resume-rollback', str(a.resume_rollback)]
    if a.resume_update:
        argv += ['--resume-update', str(a.resume_update)]
    if dry:
        return argv + ['--dry-run']
    argv += ['--output', str(output)]
    if a.transport == 'adb-recovery':
        argv += ['--expect-serial', LINEAGE_SERIAL]      # compared with the eMMC serial read in the recovery
    if a.legacy_capture_serial:
        argv += ['--legacy-capture-serial', a.legacy_capture_serial]
    if a.update_capture:
        argv += ['--update-capture', str(a.update_capture)]
    if a.userdata_full:
        argv.append('--userdata-full')
    if a.reflash:
        argv.append('--reflash')
    return argv


def wipe_args_error(a):
    """None, or why the wipe-data arguments are refused (checked before anything else, dry run included)."""
    if not a.wipe_data:
        return '--confirm-wipe/--from-recovery without --wipe-data' if a.confirm_wipe or a.from_recovery else None
    if a.transport != 'adb-recovery' or a.mode not in ('update', 'backup-only'):
        return '--wipe-data needs --transport adb-recovery and --mode update|backup-only'
    if a.mode == 'update':
        if a.confirm_wipe != LINEAGE_SERIAL:
            return '--wipe-data --mode update erases /data: pass --confirm-wipe %s (the expected phone serial)' % LINEAGE_SERIAL
        if a.from_recovery and (a.enter_recovery or not (a.reflash or a.resume_update)):
            return '--from-recovery resumes a stopped wipe: use --reflash or --resume-update, without --enter-recovery'
        if not a.enter_recovery and not a.from_recovery:
            return '--wipe-data --mode update must start from LineageOS: pass --enter-recovery'
        if a.backup_policy not in (None, 'hash-only') or a.userdata_full:
            return '--wipe-data updates are hash-only'
    return None


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--mode', choices=('update', 'backup-only', 'rollback'), required=True)
    ap.add_argument('--transport', choices=('edl', 'adb-recovery'), required=True)
    ap.add_argument('--already-in-edl', action='store_true')
    ap.add_argument('--enter-recovery', action='store_true', help='adb-recovery: `adb reboot recovery` from LineageOS first')
    ap.add_argument('--update-capture', type=Path)
    ap.add_argument('--resume-rollback', type=Path, help='capture-rom-update-rollback-*/edl from an interrupted rollback')
    ap.add_argument('--resume-update', type=Path, help='capture-rom-update-update-*/edl from an interrupted hash-only update')
    ap.add_argument('--userdata-full', action='store_true')
    ap.add_argument('--reflash', action='store_true')
    ap.add_argument('--backup-policy', choices=('hash-only', 'snapshot'),
                    help='update defaults to hashes without development snapshots; backup-only retains snapshots')
    ap.add_argument('--dry-run', action='store_true')
    ap.add_argument('--wipe-data', action='store_true', help='ERASES /data: see the docstring (wipe-data)')
    ap.add_argument('--confirm-wipe', metavar='SERIAL', help='with --wipe-data --mode update: the expected phone serial')
    ap.add_argument('--from-recovery', action='store_true', help='with --wipe-data --reflash: resume a stopped wipe run')
    ap.add_argument('--legacy-capture-serial', metavar='SERIAL',
                    help='rollback/resume from a capture without an identity record: the serial of the connected phone')
    a = ap.parse_args()
    if a.legacy_capture_serial is not None and a.mode != 'rollback' and not a.resume_update:
        ap.error('--legacy-capture-serial is for a rollback or a resume (the modes that use an earlier capture)')
    if a.resume_update and (a.mode != 'update' or a.transport != 'adb-recovery' or a.enter_recovery
                            or a.backup_policy == 'snapshot' or a.userdata_full):
        ap.error('--resume-update requires an interrupted hash-only update with the phone already in adb-recovery')
    err = wipe_args_error(a)
    if err:
        ap.error(err)
    wipe = a.wipe_data and a.mode == 'update'
    if a.dry_run:
        r = subprocess.run(worker_argv(a, dry=True), capture_output=True, text=True)
        print(r.stdout, end='')
        print(json.dumps({'would': ['check LineageOS state (%s, fingerprint = installed build, battery >= 50 %%)' % LINEAGE_SERIAL,
                                    'enter ' + ('EDL' if a.transport == 'edl' else 'the V74 diagnostic recovery (%s)' % RECOVERY_SERIAL),
                                    'run the worker: ' + ' '.join(worker_argv(a, 'capture-rom-update-%s-<utc>/edl' % a.mode)[1:])]
                          + (['WIPE: zero the first MiB of metadata and userdata of %s after the images are read back' % LINEAGE_SERIAL]
                             if wipe else [])}, indent=2))
        return r.returncode
    import fcntl, pwd, socket
    if (os.geteuid() == 0 or pwd.getpwuid(os.getuid()).pw_name != 'pierrelouis'
            or socket.gethostname().split('.')[0] != 'system76-pc'):
        ap.error('This coordinator requires the configured user on the established laptop')
    stamp = datetime.now(timezone.utc).strftime('%Y%m%dT%H%M%SZ')
    capture = ROOT / f'capture-rom-update-{a.mode}-{stamp}'
    capture.mkdir(mode=0o700, exist_ok=False)
    report = {'scope': f'rom-update {a.mode} via {a.transport}', 'started_utc': datetime.now(timezone.utc).isoformat(),
              'commands': [], 'services_restored': False}
    paused = False
    code = 1

    def save():
        t = capture / 'session.json.tmp'; t.write_text(json.dumps(report, indent=2) + '\n'); t.replace(capture / 'session.json')

    def run(argv, required=True, timeout=10):
        e = {'argv': argv}; report['commands'].append(e); save()
        try:
            r = subprocess.run(argv, capture_output=True, text=True, timeout=timeout)
            e.update(exit=r.returncode, stdout=r.stdout[-4000:], stderr=r.stderr[-4000:])
        except subprocess.TimeoutExpired:
            e.update(exit=None, stdout='', stderr='timeout')
        save()
        if required and e['exit'] != 0:
            raise RuntimeError('command failed: ' + ' '.join(argv))
        return e

    def adb_rows():
        """Every row of `adb devices` as (serial, state); a row with an empty serial is kept (and refused later)."""
        return I.parse_adb_devices(run([ADB, 'devices'], required=False)['stdout'])

    def adb_serials():
        # adb lists the V74/V75 diagnostic recovery as state 'recovery', LineageOS as 'device' (fix 30 Sep: 'recovery' was ignored)
        return [s for s, state in adb_rows() if s and state in ('device', 'recovery')]

    lineage = ('adb', LINEAGE_SERIAL, 'device')
    recovery = [('adb', RECOVERY_SERIAL, 'recovery'), ('adb', RECOVERY_SERIAL, 'device')]

    def one_phone(allowed, what, settle=0):
        """Exactly one phone attached (adb rows + EDL + fastboot devices), and it is one of `allowed`. settle: seconds
        to let the adb list catch up after the phone changed mode (its old row may linger for a moment)."""
        deadline = time.monotonic() + settle
        while True:
            rows = adb_rows()
            report['adb_devices_all'] = [list(r) for r in rows]
            save()
            try:
                return I.require_one_phone(rows, allowed, edl=usb('05c6', '9008'), fastboot=usb('18d1', 'd00d'), what=what)
            except I.IdentityStop:
                if time.monotonic() >= deadline:
                    raise
                time.sleep(.5)

    coordination_lock = None
    try:
        coordination_lock = os.open(Path.home() / '.a6l-rom-coordinator.lock',
                                    os.O_WRONLY | os.O_CREAT | os.O_NOFOLLOW, 0o600)
        fcntl.flock(coordination_lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        if not all(w in run(['/usr/bin/gnome-session-inhibit', '--list'])['stdout'] for w in ['A6L-rom-update', 'suspend', 'idle']):
            raise RuntimeError('requires the desktop idle/suspend inhibitor (use Launch-RomUpdateV1.py)')
        dry = run(worker_argv(a, dry=True), required=False, timeout=900)
        report['dry_run'] = json.loads(dry['stdout']) if dry['stdout'].strip().startswith('{') else dry['stdout']
        if dry['exit'] != 0:
            raise RuntimeError('worker dry run failed: see session.json dry_run')
        need = 12 + (120 if a.userdata_full else 0)
        st = os.statvfs(ROOT); free = st.f_bavail * st.f_frsize / 1e9
        report['free_gb'] = free
        if free < need:
            raise RuntimeError(f'need >= {need} GB free for the backup')
        compat = {k: json.loads((ROOT / 'update' / f).read_text()) for k, f in (('prev', 'prev-rom-update-compat.json'), ('new', 'rom-update-compat.json'))}
        if a.transport == 'edl':
            one_phone([('edl', None, '')] if a.already_in_edl else [lineage], 'start of the run')
        else:
            one_phone([lineage] + recovery, 'start of the run')
        serials = adb_serials()
        report['adb_serials'] = serials
        in_lineage = LINEAGE_SERIAL in serials
        if wipe or a.resume_update:
            if wipe:
                report['wipe_data'] = True
            listed = [l.split() for l in run([ADB, 'devices'], required=False)['stdout'].splitlines()[1:] if l.strip()]
            report['adb_devices_all'] = listed
            want = [[RECOVERY_SERIAL, 'recovery']] if a.from_recovery or a.resume_update else [[LINEAGE_SERIAL, 'device']]
            if listed != want:
                raise RuntimeError('exactly one adb device must be connected: %s (got %s)' % (want, listed))
        if in_lineage:
            fp = run([ADB, '-s', LINEAGE_SERIAL, 'shell', 'getprop', 'ro.system.build.fingerprint'], timeout=5)['stdout'].strip()
            report['running_fingerprint'] = fp
            date = run([ADB, '-s', LINEAGE_SERIAL, 'shell', 'getprop', 'ro.system.build.date.utc'], timeout=5)['stdout'].strip()
            report['running_build_date_utc'] = date
            # eng builds share one fingerprint (eng.root): the build date tells r5 from r6. The partition hashes read by
            # the worker are the real identity check; this only stops early with the phone untouched.
            if a.mode != 'rollback' and (fp, date) != (compat['prev']['system_fingerprint'], compat['prev']['build_date_utc']):
                raise RuntimeError('running build %r/%s is not the installed build the kit expects (%r/%s)' % (
                    fp, date, compat['prev']['system_fingerprint'], compat['prev']['build_date_utc']))
            bat = run([ADB, '-s', LINEAGE_SERIAL, 'shell', 'dumpsys', 'battery'])['stdout']
            m = re.search(r'^\s*level:\s*(\d+)\s*$', bat, re.M)
            if not m or int(m.group(1)) < 50:
                raise RuntimeError('battery must be >= 50 %')
        if a.transport == 'edl':
            if not a.already_in_edl:
                if not in_lineage:
                    raise RuntimeError('phone not in LineageOS with adb (%s); use --already-in-edl if it is in EDL' % LINEAGE_SERIAL)
                if (Path('/sys/bus/usb/devices/3-2') / 'serial').read_text().strip() != LINEAGE_SERIAL:
                    raise RuntimeError('phone is not on the established physical port 3-2')
            state = json.loads(run(['/usr/bin/sudo', '-n', '/usr/local/sbin/a6l-host-control', 'status'])['stdout'])
            if state['owned_pause'] is not None:
                raise RuntimeError('an earlier host pause needs inspection/cleanup')
            paused = True
            run(['/usr/bin/sudo', '-n', '/usr/local/sbin/a6l-host-control', 'pause'])
            if not a.already_in_edl:
                run([ADB, '-s', LINEAGE_SERIAL, 'reboot', 'edl'], required=False)
                t0 = time.monotonic()
                while not usb('05c6', '9008') and time.monotonic() - t0 < 45:
                    time.sleep(.25)
            if usb('05c6', '9008') != ['3-2']:
                raise RuntimeError('no EDL device on port 3-2 (EDL entry from LineageOS is unproven: the kernel may have '
                                   'rebooted normally). Use --transport adb-recovery, or --already-in-edl after a hardware EDL entry')
            one_phone([('edl', '3-2', '')], 'before the EDL worker', settle=5)
        else:
            if RECOVERY_SERIAL not in serials:
                if not (a.enter_recovery and in_lineage):
                    raise RuntimeError('phone not in the V74 diagnostic recovery (%s); boot it (fastboot menu -> Recovery) '
                                       'or pass --enter-recovery from LineageOS' % RECOVERY_SERIAL)
                run([ADB, '-s', LINEAGE_SERIAL, 'reboot', 'recovery'], required=False)
                t0 = time.monotonic()
                while RECOVERY_SERIAL not in adb_serials() and time.monotonic() - t0 < 150:
                    time.sleep(2)
                if RECOVERY_SERIAL not in adb_serials():
                    raise RuntimeError('V74 recovery adb did not appear within 150 s')
            one_phone(recovery, 'before the adb-recovery worker', settle=5)
            img = run([ADB, '-s', RECOVERY_SERIAL, 'shell', "/system/bin/toybox cat /proc/device-tree/chosen/hisense,a6l-image"],
                      required=False)['stdout'].strip('\x00\r\n ')
            report['recovery_image'] = img
            if wipe or a.resume_update:
                if adb_serials() != [RECOVERY_SERIAL]:
                    raise RuntimeError('wipe-data: expected only %s on adb after the reboot' % RECOVERY_SERIAL)
                cmdline = run([ADB, '-s', RECOVERY_SERIAL, 'shell', '/system/bin/toybox cat /proc/cmdline'])['stdout']
                m = re.search(r'(?:^|\s)androidboot\.serialno=(\S+)', cmdline)
                report['recovery_serialno'] = m.group(1) if m else None
                if (a.from_recovery or a.resume_update) and not m:
                    raise RuntimeError('no androidboot.serialno on the recovery cmdline')
                if m and m.group(1) != LINEAGE_SERIAL:
                    raise RuntimeError('wipe-data: recovery androidboot.serialno %s != %s' % (m.group(1), LINEAGE_SERIAL))
                cap = run([ADB, '-s', RECOVERY_SERIAL, 'shell', '/system/bin/toybox cat /sys/class/power_supply/battery/capacity'],
                          required=False)['stdout'].strip()
                report['recovery_battery'] = int(cap) if cap.isdigit() else None
                if (a.from_recovery or a.resume_update) and not cap.isdigit():
                    raise RuntimeError('battery capacity not readable in the recovery')
                if cap.isdigit() and int(cap) < 50:
                    raise RuntimeError('wipe-data: battery %s %% in recovery (needs >= 50 %%)' % cap)
                save()
        bound = 10900 if a.userdata_full else 5500
        with (capture / 'worker.log').open('x') as log:
            r = subprocess.run(['/usr/bin/timeout', '--signal=TERM', '--kill-after=5s', f'{bound}s'] + worker_argv(a, capture / 'edl'),
                               stdout=log, stderr=subprocess.STDOUT, timeout=bound + 20)
        report['worker_exit'] = r.returncode; save()
        try:      # the identity record the worker read from the phone, also in this session report
            report['identity'] = json.loads((capture / 'edl' / 'report.json').read_text()).get('identity')
        except (OSError, ValueError):
            report['identity'] = None
        save()
        if r.returncode:
            raise RuntimeError(f'{a.mode} stopped: keep USB connected, do not retry; inspect {capture.name}/edl/report.json')
        print({'backup-only': 'Rehearsal passed, nothing written. Phone reset.',
               'update': ('Update written and read back, metadata/userdata heads zeroed and read back, other protected regions '
                          'unchanged. Phone off: press Power; the first boot formats /metadata and /data (longer boot).')
                         if wipe else 'Update written and read back, protected regions unchanged. Phone off: press Power.',
               'rollback': 'Previous build written back and read back. Phone reset.'}[a.mode], flush=True)
        code = 0
    except (Exception, KeyboardInterrupt) as e:
        report['error'] = str(e); print(str(e), flush=True)
    finally:
        restored = not paused
        if paused:
            t0 = time.monotonic()
            while usb('05c6', '9008') and time.monotonic() - t0 < 30:
                time.sleep(.25)
            try:
                run(['/usr/bin/sudo', '-n', '/usr/local/sbin/a6l-host-control', 'resume'])
                restored = json.loads(run(['/usr/bin/sudo', '-n', '/usr/local/sbin/a6l-host-control', 'status'])['stdout'])['owned_pause'] is None
            except Exception as e:   # noqa: BLE001
                report.setdefault('cleanup_errors', []).append(str(e))
        report['services_restored'] = restored
        report['finished_utc'] = datetime.now(timezone.utc).isoformat(); save()
        if coordination_lock is not None:
            os.close(coordination_lock)
    print(json.dumps({k: report.get(k) for k in ('error', 'worker_exit', 'services_restored')}, indent=2))
    return 0 if code == 0 and report['services_restored'] else 1


if __name__ == '__main__':
    raise SystemExit(main())
