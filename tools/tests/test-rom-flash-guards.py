#!/usr/bin/env python3
"""Host test (bug hunt round2 install-tools, 29 Sep 2026): rom-v1 engine/worker guards on a MINI virtual eMMC.
No USB, no phone, no firmware files: the layout module is scaled down (same partition names, synthetic GPT with valid CRCs),
so install -> restore runs in a second. Covers:
  * restore refuses a manifest whose recorded layout differs (userdata=original took its write ranges from it) - no write
  * restore refuses a backup file whose length differs from its restore range BEFORE any write (was: mid-transfer failure
    after earlier partitions were overwritten)
  * check_plan: writes outside one programmable partition (vbmeta, straddling) refused
  * worker Guard/FirehoseDevice: program outside the fixed plan refused with nothing sent; plan fixed once; no plan = no program
Review of 11 Dec 2026, work plan steps 1-3 (fixtures in rom_test_fixtures.py; every refusal is asserted as ZERO writes):
  * identity: a device without an identity record is refused; the record is in the report and the backup manifest;
    restore refuses phone A's backup on phone B; a backup without a record needs legacy_serial naming the connected phone
  * partition table: the model file lists 59 partitions and equals the layout module for its 15; a moved partition
    outside the 15, an extra partition, a missing or damaged backup table and another disk size are refused even when
    the kit's expected bytes equal the phone's; another unit's identifiers still fail the byte comparison
usage: python3 tools/tests/test-rom-flash-guards.py      (A6L_ENGINE=<old RomFlashEngineV1.py> to run the engine cases pre-fix)
"""
import hashlib, importlib.util, json, os, random, struct, sys, tempfile, zlib
from pathlib import Path
TOOLS = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import RomFlashLayoutV1 as L
import RomIdentityV1 as I
import RomModelLayoutV1 as M
import rom_test_fixtures as F
if os.environ.get('A6L_ENGINE'):
    spec = importlib.util.spec_from_file_location('RomFlashEngineV1', os.environ['A6L_ENGINE'])
    E = importlib.util.module_from_spec(spec); spec.loader.exec_module(E)
else:
    import RomFlashEngineV1 as E

# ---- the real model table against the real layout module (before the layout is scaled down) --------------------------------
REAL = {k: tuple(v) for k, v in L.PARTITIONS.items()}
try:
    REAL_MODEL = M.load_model()
    M.check_model_against_layout(REAL_MODEL)
    REAL_MODEL_ERROR = None
except ValueError as error:
    REAL_MODEL, REAL_MODEL_ERROR = None, error

# ---- mini layout ---------------------------------------------------------------------------------------------------------
NAMES = ['fsg', 'dtbo', 'boot', 'recovery', 'fsc', 'modemst1', 'modemst2', 'system', 'vendor', 'persist', 'misc', 'devinfo',
         'vbmeta', 'metadata', 'userdata']
SIZES = {'userdata': 4096, 'fsc': 2, 'devinfo': 8, 'misc': 16}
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


M.MODEL = F.mini_model(TABLE, TOTAL)      # the model table of the mini eMMC (the real one is checked above)


def gpt():
    return F.build_gpt(TABLE, TOTAL)[0]


results = {}


def check(name, fn):
    try:
        fn(); results[name] = 'pass'; print('PASS', name, flush=True)
    except Exception as e:   # noqa: BLE001 - any exception is a failed case
        results[name] = 'FAIL %r' % e; print('FAIL', name, repr(e), flush=True)


work = Path(tempfile.mkdtemp(prefix='a6l-flashguard-'))
disk = work / 'emmc.img'
rnd = random.Random(5)
with open(disk, 'wb') as f:
    f.truncate(TOTAL * 512); f.write(gpt())
    for n in NAMES:
        st, cnt = parts[n]; f.seek(st * 512)
        f.write(bytes(cnt * 512) if n == 'misc' else rnd.randbytes(cnt * 512))


def psha(st, cnt):
    with open(disk, 'rb') as f:
        f.seek(st * 512); return hashlib.sha256(f.read(cnt * 512)).hexdigest()


L.VBMETA_STOCK = psha(*parts['vbmeta']); L.DEVINFO_UNLOCKED = psha(*parts['devinfo'])
before = {n: psha(*parts[n]) for n in NAMES}
imgs = {}
for n in ('boot', 'dtbo', 'vendor', 'system'):
    p = work / f'{n}.img'; p.write_bytes(rnd.randbytes(16 * 512)); imgs[n] = (p, 16 * 512, hashlib.sha256(p.read_bytes()).hexdigest())
pins = {n: before[n] for n in ('system', 'vendor', 'dtbo')}
kit = dict(zip(('primary', 'tail'), F.build_gpt(TABLE, TOTAL)))     # both table copies, valid (11 Dec: the tail was zeroes)
with open(disk, 'r+b') as f:
    f.seek(L.GPT_TAIL[0] * 512); f.write(kit['tail'])


def cap(name):
    c = work / name; c.mkdir(); return c


def programs(dev):
    return [x for x in dev.log if x[0] == 'program']


def t_install_restore_ok():
    dev = E.FileDevice(disk); E.run_install(dev, cap('install'), imgs, pins, kit, {}, lambda: None)
    with open(disk, 'r+b') as f:
        f.seek(parts['modemst1'][0] * 512); f.write(b'rom' * 100)
    dev = E.FileDevice(disk); r = {}; E.run_restore(dev, cap('restore'), work / 'install', kit, r, lambda: None)
    assert r['readback_verified'] and r['rom_changed'] == ['metadata', 'modemst1'], r.get('rom_changed')
    after = {n: psha(*parts[n]) for n in NAMES if n != 'userdata'}
    assert all(after[n] == before[n] for n in after), [n for n in after if after[n] != before[n]]


def tamper_manifest(fn):
    m = json.loads((work / 'install/backup-manifest.json').read_text()); old = json.dumps(m)
    fn(m); (work / 'install/backup-manifest.json').write_text(json.dumps(m))
    return old


def t_manifest_layout_refused():
    # userdata=original wrote userdata-head/tail at the ranges RECORDED in the manifest: a stale/edited layout that points
    # userdata-head at the boot partition must not reach the disk
    old = tamper_manifest(lambda m: m['layout'].__setitem__('userdata-head', [parts['boot'][0], L.USERDATA_HEAD_BACKUP]))
    boot_before = psha(*parts['boot'])
    try:
        dev = E.FileDevice(disk)
        try:
            E.run_restore(dev, cap('restore-layout'), work / 'install', kit, {}, lambda: None, userdata='original')
        except E.StopRun as e:
            assert not programs(dev), 'refused only after writing: %s' % programs(dev)
            assert 'layout' in str(e) or 'not inside' in str(e) or 'length' in str(e), e
            return
        raise AssertionError('restore used the manifest layout: boot now %s (was %s)' % (psha(*parts['boot'])[:12], boot_before[:12]))
    finally:
        (work / 'install/backup-manifest.json').write_text(old)


def t_short_backup_refused_before_write():
    # dtbo.bin shorter than the dtbo partition, manifest hash consistent (e.g. a layout change between install and restore)
    b = work / 'install/dtbo.bin'; keep = b.read_bytes(); b.write_bytes(keep[:-512])
    old = tamper_manifest(lambda m: m['backups'].__setitem__('dtbo', hashlib.sha256(keep[:-512]).hexdigest()))
    try:
        dev = E.FileDevice(disk)
        try:
            E.run_restore(dev, cap('restore-short'), work / 'install', kit, {}, lambda: None)
        except E.StopRun:
            assert not programs(dev), 'failed only after %d program(s) had started: %s' % (len(programs(dev)), programs(dev))
            return
        raise AssertionError('short backup accepted')
    finally:
        b.write_bytes(keep); (work / 'install/backup-manifest.json').write_text(old)


def t_check_plan():
    for bad in [('x', *parts['vbmeta']), ('x', *parts['recovery']), ('x', parts['boot'][0] + 60, 16), ('x', 0, 34),
                ('x', parts['boot'][0], 0)]:
        try:
            L.check_plan([bad])
        except ValueError:
            continue
        raise AssertionError('check_plan accepted %s' % (bad,))
    assert L.check_plan(L.restore_writes(set(L.ROM_MAY_WRITE)))


def t_worker_plan():
    spec = importlib.util.spec_from_file_location('w', TOOLS / 'Write-LaptopRomV1.py'); w = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(w)
    g = w.Guard()
    xml_boot = L.program_xml(*parts['boot'])
    g.programs = {parts['boot']}
    try:
        g.check(xml_boot); raise AssertionError('program accepted with no fixed plan')
    except ValueError:
        pass
    plan = w.plan_for_mode('install', {k: v for k, v in imgs.items()})
    g.set_plan(plan)
    try:
        g.set_plan(plan | {parts['vbmeta']}); raise AssertionError('plan replaced')
    except ValueError:
        pass
    sent = []

    class Cfg: MaxPayloadSizeToTargetInBytes = 1048576

    class FH:
        cfg = Cfg(); cdc = None
        def xmlsend(self, data):
            g.check(data); sent.append(data); raise RuntimeError('stop after the guard (test)')
    dev = w.FirehoseDevice(FH(), g, {}, {}, lambda: None)
    try:
        dev.program(*parts['recovery'], iter([bytes(512)])); raise AssertionError('program outside the plan accepted')
    except E.StopRun:
        pass
    except Exception as e:   # the worker module has its own engine import
        assert type(e).__name__ == 'StopRun', e
    assert not sent, sent
    st, n = sorted(plan)[0]
    try:
        dev.program(st, n, iter([bytes(n * 512)]))
    except RuntimeError:
        pass
    assert len(sent) == 1 and 'start_sector="%d"' % st in sent[0], sent
    r = w.plan_for_mode('restore', {}, 'original')
    assert L.backup_regions()['userdata-head'] in r and parts['vbmeta'] not in r and parts['recovery'] not in r
    # 11 Dec: the Sahara answer is the EDL identity (chip serial required); an old backup's own report cannot be overruled
    sahara = {'serial': '0xABC12345', 'hwid': '0x000cc0e100000000', 'pkhash': 'ab' * 32}
    ident = I.edl_identity(sahara)
    assert ident == {'version': 1, 'source': 'edl-sahara', 'chip_serial': '0xabc12345', 'hwid': sahara['hwid'], 'pkhash': sahara['pkhash']}
    for bad in (None, {}, {'serial': ''}, {'serial': None, 'hwid': 'x'}, {'serial': '0x00000000'}):
        try:
            I.edl_identity(bad); raise AssertionError('EDL identity without a chip serial accepted: %r' % (bad,))
        except I.IdentityStop:
            pass
    old = work / 'old-backup'; old.mkdir()
    assert 'no readable report' in w.legacy_backup_names_phone(old, ident)
    (old / 'report.json').write_text(json.dumps({'scope': 'x'}))
    assert 'no Sahara answer' in w.legacy_backup_names_phone(old, ident)
    (old / 'report.json').write_text(json.dumps({'sahara': sahara}))
    assert 'names the connected phone' in w.legacy_backup_names_phone(old, ident)
    (old / 'report.json').write_text(json.dumps({'sahara': dict(sahara, serial='0xabc12346')}))
    try:
        w.legacy_backup_names_phone(old, ident); raise AssertionError('another chip\'s old backup accepted')
    except Exception as e:   # the worker module has its own engine import
        assert type(e).__name__ == 'StopRun' and 'names another chip' in str(e) and '0xabc12346' not in str(e), e
    # a chip-serial record and an eMMC-serial record: same key compared, other phone refused, no common key refused
    assert I.check_capture(ident, ident, 'backup').startswith('same phone')
    for found in (I.edl_identity(dict(sahara, serial='0xabc12346')), F.identity(F.SERIAL_A)):
        try:
            I.check_capture(found, ident, 'backup'); raise AssertionError('accepted %r' % (found,))
        except I.IdentityStop:
            pass
    assert 'accepted by' in I.check_capture(None, ident, 'backup', legacy_serial='0xABC12345')


# ---- 11 Dec 2026: identity (steps 1-2) and model table (step 3) -----------------------------------------------------------
def untouched(dev, path=None, sha=None):
    """'refused' = zero writes: nothing programmed, no byte written, and (when given) the file is byte-identical."""
    assert F.writes(dev) == 0 and dev.written_bytes == 0, ('written', dev.writes, dev.written_bytes, programs(dev))
    assert not [x for x in dev.log if x[0] == 'power'], dev.log
    if path is not None:
        assert hashlib.sha256(Path(path).read_bytes()).hexdigest() == sha, 'the disk changed'


def stopped(fn, *expect):
    try:
        fn()
    except E.StopRun as e:
        assert all(x in str(e) for x in expect), (expect, str(e))
        return str(e)
    raise AssertionError('accepted; expected a refusal with %s' % (expect,))


def t_identity_recorded():
    m = json.loads((work / 'install/backup-manifest.json').read_text())
    assert m['identity'] == {'version': 1, 'source': 'file-device', 'emmc_serial': E.FILE_DEVICE_SERIAL}, m.get('identity')
    r = {}; dev = E.FileDevice(disk, identity=F.identity(F.SERIAL_A))
    assert dev.identity['emmc_serial'] == F.SERIAL_A
    # a device nobody identified: refused before anything is read
    for bad in (None, {}, {'version': 1, 'source': 'x'}, {'version': 1, 'source': 'x', 'emmc_serial': ''},
                {'version': 1, 'source': 'x', 'emmc_serial': '00000000'}, {'version': 2, 'source': 'x', 'emmc_serial': F.SERIAL_A}):
        dev = E.FileDevice(disk); dev.identity = bad
        stopped(lambda: E.run_install(dev, cap('noid-%d' % len(os.listdir(work))), imgs, pins, kit, r, lambda: None), 'nothing read')
        assert dev.log == [], dev.log
        untouched(dev)
        dev = E.FileDevice(disk); dev.identity = bad
        stopped(lambda: E.run_restore(dev, cap('noid-%d' % len(os.listdir(work))), work / 'install', kit, {}, lambda: None), 'nothing read')
        assert dev.log == [], dev.log
        untouched(dev)


def t_restore_other_phone_refused():
    """The restore writes the modem calibration partitions: phone A's backup must not reach phone B."""
    sha = hashlib.sha256(disk.read_bytes()).hexdigest()
    for userdata in ('zero', 'original'):
        dev = E.FileDevice(disk, identity=F.identity(F.SERIAL_B)); r = {}
        msg = stopped(lambda: E.run_restore(dev, cap('restore-b-' + userdata), work / 'install', kit, r, lambda: None,
                                            userdata=userdata), 'ANOTHER phone', 'nothing is written')
        assert E.FILE_DEVICE_SERIAL not in msg and F.SERIAL_B not in msg, 'serials are masked in messages: ' + msg
        assert dev.log == [] and r['identity']['emmc_serial'] == F.SERIAL_B, (dev.log, r)
        untouched(dev, disk, sha)
    # the option for old captures does not overrule a record that names another phone
    dev = E.FileDevice(disk, identity=F.identity(F.SERIAL_B))
    stopped(lambda: E.run_restore(dev, cap('restore-b-legacy'), work / 'install', kit, {}, lambda: None,
                                  legacy_serial=F.SERIAL_B), 'ANOTHER phone')
    untouched(dev, disk, sha)
    # a backup made over another connection shares no serial with the phone: nothing shows it is the same one
    old = tamper_manifest(lambda m: m.__setitem__('identity', {'version': 1, 'source': 'edl-sahara', 'chip_serial': '0xabc12345'}))
    try:
        dev = E.FileDevice(disk)
        stopped(lambda: E.run_restore(dev, cap('restore-other-link'), work / 'install', kit, {}, lambda: None),
                'share no serial', '--legacy-capture-serial')
        assert dev.log == []
        untouched(dev, disk, sha)
        for wrong in (F.SERIAL_B, '0xabc12345', '', 'unknown'):       # the option must name the CONNECTED phone
            dev = E.FileDevice(disk)
            stopped(lambda: E.run_restore(dev, cap('restore-other-link-%d' % len(os.listdir(work))), work / 'install', kit, {},
                                          lambda: None, legacy_serial=wrong), '--legacy-capture-serial')
            assert dev.log == []
            untouched(dev, disk, sha)
        assert 'share no serial; accepted by --legacy-capture-serial' in I.check_capture(
            {'version': 1, 'source': 'edl-sahara', 'chip_serial': '0xabc12345'}, E.FileDevice(disk).identity, 'backup',
            legacy_serial=E.FILE_DEVICE_SERIAL)
        tamper_manifest(lambda m: m.__setitem__('identity', {'version': 1, 'source': 'file-device'}))
        dev = E.FileDevice(disk)
        stopped(lambda: E.run_restore(dev, cap('restore-bad-record'), work / 'install', kit, {}, lambda: None), 'names no serial')
        untouched(dev, disk, sha)
    finally:
        (work / 'install/backup-manifest.json').write_text(old)


def t_legacy_backup_needs_option():
    """A backup made before 11 Dec 2026 has no identity record: refused, the message names the option; with the option
    the connected phone must have exactly that serial."""
    sha = hashlib.sha256(disk.read_bytes()).hexdigest()
    old = tamper_manifest(lambda m: m.pop('identity'))
    try:
        dev = E.FileDevice(disk)
        msg = stopped(lambda: E.run_restore(dev, cap('legacy-none'), work / 'install', kit, {}, lambda: None),
                      'no identity record', '--legacy-capture-serial')
        assert 'older than 11 Dec 2026' in msg, msg
        assert dev.log == []
        untouched(dev, disk, sha)
        for wrong in (F.SERIAL_B, '', '   ', 'unknown', '00000000', 'not-a-serial'):
            dev = E.FileDevice(disk)
            stopped(lambda: E.run_restore(dev, cap('legacy-wrong-%d' % len(os.listdir(work))), work / 'install', kit, {},
                                          lambda: None, legacy_serial=wrong), '--legacy-capture-serial')
            assert dev.log == []
            untouched(dev, disk, sha)
        dev = E.FileDevice(disk); r = {}
        E.run_restore(dev, cap('legacy-ok'), work / 'install', kit, r, lambda: None, legacy_serial='0x' + E.FILE_DEVICE_SERIAL.upper())
        assert r['readback_verified'] and 'accepted by --legacy-capture-serial' in r['backup_identity'], r
    finally:
        (work / 'install/backup-manifest.json').write_text(old)


def phone(name, **k):
    k.setdefault('disk_sectors', TOTAL); k.setdefault('layout', TABLE)
    return F.make_phone(work / (name + '.img'), **k)


def table_refused(name, expect, ph, with_kit=None):
    """Install on the fake phone `ph` with a kit whose expected table bytes EQUAL the phone's (so the byte comparison
    passes): the model/self-consistency check must refuse, with zero writes."""
    sha = hashlib.sha256(Path(ph['path']).read_bytes()).hexdigest()
    dev = E.FileDevice(ph['path'], identity=ph['identity']); r = {}
    stopped(lambda: E.run_install(dev, cap('table-' + name), imgs, pins, with_kit or ph['kit'], r, lambda: None), *expect)
    assert 'gpt_verified' not in r, r
    untouched(dev, ph['path'], sha)
    return dev


def t_model_table():
    assert REAL_MODEL_ERROR is None, REAL_MODEL_ERROR
    assert len(REAL_MODEL['partitions']) == 59 and REAL_MODEL['entry_slots'] == 60, len(REAL_MODEL['partitions'])
    by_name = {p['name']: (p['start'], p['sectors']) for p in REAL_MODEL['partitions']}
    assert len(REAL) == 15 and all(by_name[n] == REAL[n] for n in REAL), 'model file differs from RomFlashLayoutV1.PARTITIONS'
    assert REAL_MODEL['disk_bytes'] == 125074145280 and len(by_name) == 59
    assert set(REAL_MODEL) == {'model', 'storage', 'source', 'sector_bytes', 'disk_bytes', 'entry_slots', 'entry_bytes',
                               'first_usable_lba', 'last_usable_lba', 'primary_entries_lba', 'backup_entries_lba',
                               'partitions'}, 'the model file holds nothing unique to one phone'
    # the mini table passes, and another unit of the model (other identifiers) passes with a kit made from itself
    assert M.check_tables(kit['primary'], kit['tail'])['partitions'] == len(TABLE)
    other = phone('unit-b', serial=F.SERIAL_B, guid_seed=7)
    dev = E.FileDevice(other['path'], identity=other['identity']); r = {}
    E.check_disk_identity(E.Session(dev, cap('unit-b-check'), r, lambda: None), other['kit'])
    assert r['gpt_verified'] and r['gpt_model']['matches_model'] and r['gpt_model']['partitions'] == len(TABLE), r
    # ... but NOT with the kit of the first phone: the byte comparison still applies (in addition, never instead)
    table_refused('other-guids', ('GPT differs',), other, with_kit=kit)
    # a model table that disagrees with the layout module is refused before the phone's table is even looked at
    keep = M.MODEL
    try:
        M.MODEL = F.mini_model([(n, s + (8 if n == 'boot' else 0), c) for n, s, c in TABLE], TOTAL)
        table_refused('model-vs-layout', ('partition table check', 'model table and layout module differ for boot'), phone('unit-c'))
    finally:
        M.MODEL = keep


def t_table_moved_outside_the_15():
    moved = [(n, s + (8 if n == 'cache' else 0), c) for n, s, c in TABLE]
    table_refused('moved', ('partition table check', 'moved or resized: cache'), phone('moved', layout=moved))
    resized = [(n, s, c - (2 if n == 'grow' else 0)) for n, s, c in TABLE]
    table_refused('resized', ('partition table check', 'moved or resized: grow'), phone('resized', layout=resized))
    swapped = TABLE[:-2] + [TABLE[-1], TABLE[-2]]
    table_refused('slot', ('partition table check', 'other slot: cache'), phone('slot', layout=swapped))
    missing = TABLE[:-2] + [None, TABLE[-1]]
    table_refused('missing', ('partition table check', 'missing: cache'), phone('missing', layout=missing))


def t_table_extra_partition():
    extra = TABLE + [('oem', EXTRA[0][1] + 80, 64)]
    table_refused('extra', ('partition table check', 'extra: oem'), phone('extra', layout=extra))


def t_table_bad_backup():
    # no backup table at all (what the fixtures had before 11 Dec: a tail of zeroes)
    table_refused('no-backup', ('partition table check', 'no partition table header in the backup copy'),
                  phone('no-backup', backup=False))

    def damaged(name, change, *expect):
        ph = phone('bad-' + name)
        tail = bytearray(ph['kit']['tail']); change(tail)
        with open(ph['path'], 'r+b') as f:
            f.seek(L.GPT_TAIL[0] * 512); f.write(tail)
        table_refused('bad-' + name, ('partition table check',) + expect, ph, with_kit=dict(ph['kit'], tail=bytes(tail)))

    def flip(offset):
        return lambda tail: tail.__setitem__(offset, tail[offset] ^ 1)

    entries = (44 - 33) * 512
    damaged('entry', flip(entries + 40), 'backup table entries checksum is wrong')
    damaged('header', flip(len(kit['tail']) - 512 + 40), 'backup table header checksum is wrong')

    def other_entries(tail):          # a backup that is valid in itself but describes another table
        _, t2 = F.build_gpt([(n, s + (8 if n == 'cache' else 0), c) for n, s, c in TABLE], TOTAL)
        tail[:] = t2
    damaged('other-table', other_entries, 'primary and backup table differ')
    # a damaged PRIMARY is refused too (by the layout check that was there before)
    ph = phone('bad-primary')
    prim = bytearray(ph['kit']['primary']); prim[1024 + 40] ^= 1
    with open(ph['path'], 'r+b') as f:
        f.write(prim)
    sha = hashlib.sha256(Path(ph['path']).read_bytes()).hexdigest()
    dev = E.FileDevice(ph['path'], identity=ph['identity'])
    try:
        E.run_install(dev, cap('table-bad-primary'), imgs, pins, dict(ph['kit'], primary=bytes(prim)), {}, lambda: None)
        raise AssertionError('damaged primary table accepted')
    except (E.StopRun, ValueError) as e:
        assert 'CRC' in str(e) or 'checksum' in str(e), e
    untouched(dev, ph['path'], sha)


def t_table_other_disk_size():
    """Same partitions on a bigger eMMC: its backup table is not where the layout module reads the tail."""
    big = TOTAL + 4096
    ph = phone('bigger', disk_sectors=big, layout=TABLE[:-1] + [('grow', big - 44, 10)])
    with open(ph['path'], 'rb') as f:
        f.seek(L.GPT_TAIL[0] * 512); tail_as_read = f.read(L.GPT_TAIL[1] * 512)
    table_refused('bigger', ('partition table check', 'another disk size'), ph, with_kit=dict(ph['kit'], tail=tail_as_read))


check('install_restore_ok', t_install_restore_ok)
check('identity_record_required_and_recorded', t_identity_recorded)
check('restore_of_another_phones_backup_refused_no_write', t_restore_other_phone_refused)
check('legacy_backup_needs_explicit_option', t_legacy_backup_needs_option)
check('model_table_file_and_in_addition_to_byte_compare', t_model_table)
check('table_moved_partition_outside_the_15_refused_no_write', t_table_moved_outside_the_15)
check('table_extra_partition_refused_no_write', t_table_extra_partition)
check('table_bad_backup_refused_no_write', t_table_bad_backup)
check('table_other_disk_size_refused_no_write', t_table_other_disk_size)
check('manifest_layout_refused_no_write', t_manifest_layout_refused)
check('short_backup_refused_before_any_write', t_short_backup_refused_before_write)
check('check_plan', t_check_plan)
check('worker_fixed_plan', t_worker_plan)
import shutil; shutil.rmtree(work, ignore_errors=True)
ok = all(v == 'pass' for v in results.values())
print('ROM_FLASH_GUARDS', 'PASS' if ok else 'FAIL', json.dumps(results))
sys.exit(0 if ok else 1)
