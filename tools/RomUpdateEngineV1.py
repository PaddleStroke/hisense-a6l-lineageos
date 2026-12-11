"""A6L "preserve userdata" update engine (agent update-keepdata, 29 Sep 2026). Device-independent like RomFlashEngineV1:
the same code runs over EDL/Firehose (Write-LaptopRomUpdateV1.py), over adb in the V74 diagnostic recovery
(RomUpdateAdbV1.AdbRecoveryDevice) and against a virtual eMMC file (tests). No retries: any failed check stops the run.

modes
  backup-only  rehearsal: every check of an update (GPT, vbmeta/devinfo, BCB, predecessor = the installed build,
               data compatibility of the new build, plan allowlist), full backup of boot/dtbo/vendor/system (+ second
               read of boot/dtbo), invariant-region hashes; NO program; optional full userdata copy; power reset.
  update       verify installed-image identity and compatibility, then write boot, dtbo, vendor, system ONLY (never userdata/metadata/persist/EFS/misc/recovery/
               vbmeta/devinfo/GPT), full readback of every written range, re-hash the invariant regions (must be
               byte-identical to the pre-write hashes), power off.
               r6b (30 Sep 2026): only the partitions that CHANGED are written: a partition whose new image is byte-identical
               to the installed (previous-kit) image, and whose head was just read back as that image, is left untouched
               (report 'unchanged_skipped'); --reflash writes all four again.
  rollback     from an update capture: write the four saved partitions back (keeps data), readback, invariants, reset.
  wipe_data=True (user-build-20261012/wipe-mode, --wipe-data; update and backup-only only): the data-compatibility
               rule becomes RomUpdateLayoutV1.wipe_compat (only the platform-certificate and /data-format problems of a
               test-keys <-> release-keys switch are accepted, plus the build type/tags change), and AFTER the images are
               written and read back, the first MiB of metadata and of userdata is zeroed and read back (= zero hash),
               so the first boot formats both. update+wipe is hash-only (no snapshot: an image-only rollback over a
               wiped /data is meaningless; the rollback is the previous kit with --wipe-data). Every other check is
               unchanged: GPT/identity, vbmeta/devinfo/BCB, predecessor, plan allowlist, readback, invariant regions
               (metadata and userdata-head minus their zeroed first MiB).
Development CLI updates default to hash-only verification: no old partition snapshots are saved.
The engine API keeps its snapshot default for existing callers. Explicit snapshot/backup-only modes
retain partition copies; snapshot rollback requires such a capture. Reverse a hash-only development
update by staging the retained old images against the installed build. Each mode writes its records
into its own capture directory; nothing is ever overwritten.

Identity (review of 11 Dec 2026, work plan steps 1-2): the device object must carry the identity record its transport
read from the phone (RomIdentityV1: eMMC serial in the diagnostic recovery, chip serial in EDL); without one no mode
starts. The record is written into report.json and backup-manifest.json. A rollback, a resumed rollback and a resumed
update refuse a capture whose record names another phone; a capture without a record (older tools) needs
legacy_serial = the connected phone's own serial (the worker's --legacy-capture-serial).
Partition table (step 3): besides the byte comparison with the kit's copy, both table copies must be self-consistent
and equal to the model table of all 59 partitions (RomModelLayoutV1). Done here when the kit's RomFlashEngineV1 is
the older one that stops at the byte comparison (the per-round kits keep their 2 Oct copy of it).
"""
import hashlib
import json
import os
from pathlib import Path

import RomFlashLayoutV1 as L
import RomFlashEngineV1 as E
import RomUpdateLayoutV1 as U
import RomIdentityV1 as I
import RomModelLayoutV1 as M

StopRun = E.StopRun


def _identity(dev, report, save):
    """The connected phone's identity record into the report, or StopRun (no device access yet, nothing written)."""
    try:
        identity = I.device_identity(dev)
    except I.IdentityStop as e:
        raise StopRun('%s (nothing read, nothing written)' % e)
    report['identity'] = identity
    save()
    return identity


def _same_phone(found, identity, what, legacy_serial):
    try:
        return I.check_capture(found, identity, what, legacy_serial)
    except I.IdentityStop as e:
        raise StopRun(str(e))


def _checked(writes, wipe=False):
    try:
        U.check_update_plan(writes, wipe=wipe) if wipe else U.check_update_plan(writes)
        if hasattr(L, 'check_plan'):   # kits staged before bug hunt round 2 (kit-r5) lack it; check_update_plan is stricter
            L.check_plan(writes)
    except ValueError as e:
        raise StopRun(str(e))


def load_payloads(images):
    """images: {'boot','dtbo','system','vendor'} -> (path, nbytes, sha256). Hash check before any device access."""
    if set(images) != set(U.UPDATE_WRITABLE):
        raise StopRun('update needs exactly boot, dtbo, vendor, system payloads')
    pinned_chunks = {}
    for name, (path, nbytes, digest) in images.items():
        if Path(path).stat().st_size != nbytes:
            raise StopRun('payload hash/size differs before any device access: ' + name)
        whole = hashlib.sha256()
        chunks = []
        for block in E.file_stream(path, nbytes):
            whole.update(block)
            chunks.append(hashlib.sha256(block).digest())
        if whole.hexdigest() != digest:
            raise StopRun('payload hash/size differs before any device access: ' + name)
        pinned_chunks[name] = chunks
    return pinned_chunks


def _checked_stream(path, nbytes, chunks, label):
    for block, digest in zip(E.file_stream(path, nbytes), chunks, strict=True):
        if hashlib.sha256(block).digest() != digest:
            raise StopRun('payload changed after validation: ' + label)
        yield block


def identify(backup_files, prev_images, new_images):
    """Which build is on the phone: compare the head of each saved partition with the image lengths of the previous
    kit (the build that must be installed) and of the new kit. -> {'boot': 'prev'|'new'|'other', ...}"""
    state = {}
    for name in U.UPDATE_WRITABLE:
        f = backup_files[name]
        got = set()
        for tag, imgs in (('prev', prev_images), ('new', new_images)):
            _, nbytes, digest = imgs[name]
            if L.sha256_file(f, nbytes) == digest:
                got.add(tag)
        state[name] = 'prev' if 'prev' in got else ('new' if 'new' in got else 'other')
    return state


def _pre_checks(s, kit_expected):
    E.check_disk_identity(s, kit_expected)
    if 'gpt_model' not in s.report:      # older RomFlashEngineV1 in the kit: it compared the bytes and the 15 partitions only
        try:
            s.report['gpt_model'] = M.check_tables((s.capture / 'gpt-primary.bin').read_bytes(),
                                                   (s.capture / 'gpt-tail.bin').read_bytes())
        except ValueError as e:
            raise StopRun('partition table check: %s' % e)
        s.save()
    _, vb = s.read_region('vbmeta-check', *L.PARTITIONS['vbmeta'])
    if vb != L.VBMETA_STOCK:
        raise StopRun('vbmeta differs from the bootloader-tested stock vbmeta')
    _, di = s.read_region('devinfo-check', *L.PARTITIONS['devinfo'])
    if di != L.DEVINFO_UNLOCKED:
        raise StopRun('devinfo differs from the verified unlocked baseline')
    bcb_path, _ = s.read_region('misc-check', *L.PARTITIONS['misc'])
    bcb = bcb_path.read_bytes()[:4096]
    if hashlib.sha256(bcb).hexdigest() not in (L.EMPTY_BCB, L.BOOTLOADER_BCB):
        raise StopRun('unknown boot message in misc (pending recovery command?); not updating over it')
    for n in ('vbmeta-check', 'devinfo-check', 'misc-check'):
        os.remove(s.capture / f'{n}.bin')


def hash_invariants(s, suffix, wipe=False):
    out = {}
    for label, (start, sectors) in (U.invariant_regions(wipe=True) if wipe else U.invariant_regions()).items():
        out[label] = s.hash_region('inv-' + label, start, sectors, suffix)
    return out


def run_update(dev, capture, images, prev_images, prev_compat, new_compat, kit_expected, report, save, mode='update',
               userdata_full=False, reflash=False, power_after=None, backup_policy='snapshot', wipe_data=False,
               resume_update=None, legacy_serial=None):
    """images/prev_images: {'boot','dtbo','system','vendor'} -> (path, nbytes, sha256) of the new kit / of the build that
    must be on the phone (prev_images paths are only used for their (nbytes, sha256); the files need not exist).
    legacy_serial: only for resume_update of a capture without an identity record (see the module docstring)."""
    if mode not in ('update', 'backup-only'):
        raise StopRun('unknown mode ' + repr(mode))
    if backup_policy not in ('snapshot', 'hash-only'):
        raise StopRun('unknown backup policy')
    if backup_policy == 'hash-only' and (mode != 'update' or userdata_full):
        raise StopRun('hash-only is for development updates without a userdata backup')
    if wipe_data is not False and wipe_data is not True:
        raise StopRun('wipe_data must be a bool')
    if wipe_data and mode == 'update' and backup_policy != 'hash-only':
        raise StopRun('wipe-data updates are hash-only (rollback = the previous kit with --wipe-data)')
    if resume_update is not None and (mode != 'update' or backup_policy != 'hash-only'):
        raise StopRun('resuming an update requires update mode and hash-only backup policy')
    s = E.Session(dev, capture, report, save)
    report['mode'] = mode
    report['backup_policy'] = backup_policy
    if wipe_data:
        report['wipe_data'] = True
    phone = _identity(dev, report, save)     # the connected phone's identity record ('identity' below is the image kit's)
    # ---- offline checks (no device access) ----
    pinned_chunks = load_payloads(images)
    if wipe_data:
        problems, waived = U.wipe_compat(prev_compat, new_compat)
    else:
        problems, waived = U.compat_problems(prev_compat, new_compat), None
    report['compat'] = {'prev': prev_compat.get('system_fingerprint'), 'new': new_compat.get('system_fingerprint'),
                        'problems': problems}
    if wipe_data:
        report['compat']['waived_by_wipe'] = waived
    save()
    if problems:
        raise StopRun(('wipe-data refused: ' if wipe_data else 'new build cannot boot the existing /data: ') + '; '.join(problems))
    sizes = {k: v[1] for k, v in images.items()}
    writes = U.wipe_writes(sizes) if wipe_data else U.update_writes(sizes)
    _checked(writes, wipe=wipe_data)
    identity = {kind: {name: list(kit[name][1:]) for name in U.UPDATE_WRITABLE}
                for kind, kit in (('prev', prev_images), ('new', images))}
    report['update_images'] = identity
    interrupted = set()
    if resume_update is not None:
        prior = json.loads((Path(resume_update) / 'report.json').read_text())
        report['resume_identity'] = _same_phone(prior.get('identity'), phone, 'the interrupted update capture', legacy_serial)
        if (prior.get('mode') != 'update' or prior.get('backup_policy') != 'hash-only'
                or bool(prior.get('wipe_data')) != wipe_data or prior.get('update_images') != identity
                or not prior.get('predecessor_verified') or not prior.get('gpt_verified')
                or not prior.get('invariants_before') or prior.get('power')):
            raise StopRun('resume requires an interrupted hash-only update of the same image kit and wipe mode')
        for label, start, sectors in writes:
            if label in U.WIPE_ZERO:
                continue
            entry = prior.get('writes', {}).get(label, {})
            old_state = prior.get('predecessor', {}).get(label)
            wrote = (entry.get('attempted')
                     and (entry.get('start_sector'), entry.get('sectors'), entry.get('expected_sha256'))
                     == (start, sectors, images[label][2]))
            if (not entry.get('readback_verified')
                    and (old_state == 'interrupted-write' or (wrote and old_state in ('prev', 'new')))):
                interrupted.add(label)
        report['resume_update'] = str(resume_update)
        reflash = True
    report['plan'] = [list(w) for w in writes] if mode == 'update' else []
    report['plan_if_update'] = [list(w) for w in writes]
    save()
    # ---- device: identity + state (reads only) ----
    _pre_checks(s, kit_expected)
    inv_before = hash_invariants(s, '-before', wipe=wipe_data)
    if resume_update is not None and inv_before != prior['invariants_before']:
        raise StopRun('protected regions changed since the interrupted update')
    report['invariants_before'] = inv_before
    save()
    wipe_heads_before = {}
    if wipe_data:      # hash only (no bytes kept): what the two MiB that will be zeroed hold now
        for label, (start, sectors) in U.wipe_zero_ranges().items():
            wipe_heads_before[label] = s.hash_region(label, start, sectors, '-before')
        report['wipe_heads_before'] = wipe_heads_before
        save()
    backups, files = {}, {}
    head_hashes = {}
    if backup_policy == 'snapshot':
        for name in U.UPDATE_BACKUP:
            path, digest = s.read_region(name, *L.PARTITIONS[name])
            backups[name], files[name] = digest, path
            print('backup ' + name + ' ' + digest[:16], flush=True)
        for name in ('boot', 'dtbo'):
            out, digest = s.read_region(name, *L.PARTITIONS[name], '-second-read')
            os.remove(out)
            if digest != backups[name]:
                raise StopRun('second read differs (unstable transfer?): ' + name)
        state = identify(files, prev_images, images)
    else:
        state = {}
        for name in U.UPDATE_WRITABLE:
            got, cache = set(), {}
            for tag, kit in (('prev', prev_images), ('new', images)):
                _, nbytes, expected = kit[name]
                if nbytes <= 0 or nbytes % L.SECTOR or nbytes > L.PARTITIONS[name][1] * L.SECTOR:
                    raise StopRun('invalid installed-image length: ' + name)
                if nbytes not in cache:
                    cache[nbytes] = s.hash_region(name+'-head-'+str(nbytes), L.PARTITIONS[name][0], nbytes // L.SECTOR)
                if cache[nbytes] == expected:
                    got.add(tag)
            state[name] = 'prev' if 'prev' in got else ('new' if 'new' in got else 'other')
            if state[name] == 'other' and name in interrupted:
                state[name] = 'interrupted-write'
            head_hashes[name] = cache
            print('installed image checked (no snapshot) ' + name, flush=True)
    report['predecessor'] = state
    save()
    # r6b: a partition identical in both kits identifies as 'prev'; it says nothing about which build is installed
    same = {n for n in U.UPDATE_WRITABLE if images[n][1:] == prev_images[n][1:]}
    if set(v for n, v in state.items() if n not in same) == {'new'} and not reflash:
        raise StopRun('the new build is already installed (use --reflash to write it again)')
    if not reflash and set(state.values()) != {'prev'}:
        raise StopRun('installed build is not the expected previous kit build: %s (stock phones and unknown builds '
                      'need the wipe install)' % state)
    if reflash and not set(state.values()) <= {'prev', 'new', 'interrupted-write'}:
        raise StopRun('--reflash only over the previous or the new kit build: %s' % state)
    if userdata_full:
        path, digest = s.read_region('userdata-full', *U.userdata_full())
        backups['userdata-full'] = digest
        print('backup userdata-full ' + digest[:16], flush=True)
    manifest = {'kind': 'rom-update' if backup_policy == 'snapshot' else 'rom-update-hashes',
                'backup_policy': backup_policy, 'backups': backups, 'image_head_hashes': head_hashes,
                'layout': {n: list(L.PARTITIONS[n]) for n in U.UPDATE_BACKUP},
                'predecessor': state, 'prev_compat': prev_compat, 'new_compat': new_compat,
                'invariants_before': inv_before, 'identity': phone}
    if wipe_data:
        manifest['wipe_data'] = True
        manifest['wipe_heads_before'] = wipe_heads_before
    if userdata_full:
        manifest['layout']['userdata-full'] = list(U.userdata_full())
    (Path(capture) / 'backup-manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    report['backup_complete'] = backup_policy == 'snapshot'
    report['predecessor_verified'] = True
    save()
    if mode == 'backup-only':
        inv_after = hash_invariants(s, '-after', wipe=wipe_data)
        report['invariants_unchanged'] = inv_after == inv_before
        save()
        if inv_after != inv_before:
            raise StopRun('invariant regions changed during a read-only session: %s' % [k for k in inv_after if inv_after[k] != inv_before[k]])
        report['rehearsal_passed'] = True
        save()
        dev.power(power_after or 'reset')
        report['power'] = power_after or 'reset'
        save()
        return
    # ---- writes: boot, dtbo, vendor, system only; r6b: only those that change ----
    unchanged = [n for n in U.UPDATE_WRITABLE if not reflash and state[n] == 'prev'
                 and images[n][1:] == prev_images[n][1:]]
    zero_writes = [w for w in writes if w[0] in U.WIPE_ZERO]
    writes = [w for w in writes if w[0] not in unchanged and w[0] not in U.WIPE_ZERO]
    if bool(zero_writes) != wipe_data or (wipe_data and [w[0] for w in zero_writes] != list(U.wipe_zero_ranges())):
        raise StopRun('internal: zero ranges in the plan do not match the wipe-data flag')
    report['unchanged_skipped'] = unchanged
    report['plan'] = [list(w) for w in writes + zero_writes]
    save()
    for n in unchanged:
        print('unchanged (not written) ' + n, flush=True)
    for label, start, sectors in writes:
        U.check_update_plan([(label, start, sectors)])
        path, nbytes, digest = images[label]
        s.program(label, start, sectors, _checked_stream(path, nbytes, pinned_chunks[label], label), digest)
        print('written ' + label, flush=True)
    for label, start, sectors in writes:
        s.verify_written(label, start, sectors, images[label][2])
        print('readback ok ' + label, flush=True)
    if wipe_data:      # only after every image is written AND read back
        for label, start, sectors in zero_writes:
            U.check_update_plan([(label, start, sectors)], wipe=True)
            s.program(label, start, sectors, E.zero_stream(sectors * L.SECTOR), E.zero_sha(sectors * L.SECTOR))
            print('zeroed ' + label, flush=True)
        for label, start, sectors in zero_writes:
            s.verify_written(label, start, sectors, E.zero_sha(sectors * L.SECTOR))
            print('readback ok ' + label, flush=True)
        report['wipe_zero_verified'] = True
    report['readback_verified'] = True
    save()
    inv_after = hash_invariants(s, '-after', wipe=wipe_data)
    report['invariants_after'] = inv_after
    report['invariants_unchanged'] = inv_after == inv_before
    save()
    if inv_after != inv_before:
        raise StopRun('protected regions changed: %s (do not boot; inspect)' % [k for k in inv_after if inv_after[k] != inv_before[k]])
    dev.power(power_after or 'off')
    report['power'] = power_after or 'off'
    save()


def run_rollback(dev, capture, update_capture, kit_expected, report, save, power_after=None, resume_rollback=None,
                 legacy_serial=None):
    """Write back the four partitions saved by an `update` run (keeps data). Allowed only when every partition holds
    either the update's new image (readback-verified) or the saved bytes, or it was attempted but not verified by that
    update (failed transfer). The snapshot must be the connected phone's own (identity record; legacy_serial: see the
    module docstring)."""
    s = E.Session(dev, capture, report, save)
    report['mode'] = 'rollback'
    identity = _identity(dev, report, save)
    src = Path(update_capture)
    manifest_path, update_report_path = src / 'backup-manifest.json', src / 'report.json'
    manifest = json.loads(manifest_path.read_text())
    if manifest.get('kind') != 'rom-update':
        raise StopRun('capture has no partition snapshots; stage the retained old images against the installed build')
    urep = json.loads(update_report_path.read_text())
    if manifest.get('kind') != 'rom-update' or urep.get('mode') != 'update':
        raise StopRun('not an update capture')
    report['snapshot_identity'] = _same_phone(manifest.get('identity'), identity, 'the update snapshot', legacy_serial)
    if urep.get('identity') != manifest.get('identity'):
        raise StopRun('the update capture\'s report and manifest do not name the same phone; not rolling back')
    save()
    if manifest.get('wipe_data') or urep.get('wipe_data'):
        raise StopRun('wipe-data capture: an image-only rollback cannot boot the wiped /data; flash the previous kit with --wipe-data')
    if manifest.get('layout', {}).get('boot') is None or any(manifest['layout'][n] != list(L.PARTITIONS[n]) for n in U.UPDATE_BACKUP):
        raise StopRun('capture layout differs from this tool\'s layout; not rolling back')
    for n in U.UPDATE_BACKUP:
        f = src / f'{n}.bin'
        if f.stat().st_size != L.PARTITIONS[n][1] * L.SECTOR or L.sha256_file(f) != manifest['backups'][n]:
            raise StopRun('saved partition differs from its manifest: ' + n)
    report['backup_files_verified'] = True
    save()
    writes = U.rollback_writes()
    _checked(writes)
    source = {p.name: L.sha256_file(p) for p in (manifest_path, update_report_path)}
    report['rollback_source'] = source
    attempted = set()
    if resume_rollback is not None:
        prior = json.loads((Path(resume_rollback) / 'report.json').read_text())
        report['resume_identity'] = _same_phone(prior.get('identity'), identity, 'the interrupted rollback capture', legacy_serial)
        if (prior.get('mode') != 'rollback' or prior.get('rollback_source') != source
                or not prior.get('gpt_verified') or prior.get('invariants_before') is None
                or prior.get('readback_verified')):
            raise StopRun('resume requires an incomplete rollback of the same snapshot')
        for label, start, sectors in writes:
            entry = prior.get('writes', {}).get(label, {})
            previous_state = prior.get('state', {}).get(label)
            wrote = (entry.get('attempted')
                     and (entry.get('start_sector'), entry.get('sectors'), entry.get('expected_sha256'))
                     == (start, sectors, manifest['backups'][label]))
            if (not entry.get('readback_verified')
                    and (previous_state == 'failed-rollback'
                         or (wrote and previous_state in ('saved', 'update', 'failed-write')))):
                attempted.add(label)
        if not attempted:
            raise StopRun('resume report has no attempted, unverified rollback writes')
        report['resume_rollback'] = str(resume_rollback)
    report['plan'] = [list(w) for w in writes]
    save()
    _pre_checks(s, kit_expected)
    inv_before = hash_invariants(s, '-before')
    if resume_rollback is not None and inv_before != prior['invariants_before']:
        raise StopRun('protected regions changed since the interrupted rollback')
    report['invariants_before'] = inv_before
    if inv_before != manifest.get('invariants_before'):
        report['invariants_differ_from_update'] = [k for k in inv_before if inv_before[k] != manifest.get('invariants_before', {}).get(k)]
    save()
    state = {}
    for name in U.UPDATE_BACKUP:
        path, digest = s.read_region(name, *L.PARTITIONS[name], '-now')
        w = urep.get('writes', {}).get(name, {})
        head = L.sha256_file(path, w['sectors'] * L.SECTOR) if w.get('sectors') else None
        os.remove(path)
        if digest == manifest['backups'][name]:
            state[name] = 'saved'
        elif w.get('attempted') and head == w.get('expected_sha256'):
            state[name] = 'update'
        elif w.get('attempted') and not w.get('readback_verified'):
            state[name] = 'failed-write'
        elif name in attempted:
            state[name] = 'failed-rollback'
        else:
            state[name] = 'other'
    report['state'] = state
    save()
    if 'other' in state.values():
        raise StopRun('partition content is neither the saved nor the update build: %s' % state)
    for label, start, sectors in writes:
        U.check_update_plan([(label, start, sectors)])
        s.program(label, start, sectors, E.file_stream(src / f'{label}.bin', sectors * L.SECTOR), manifest['backups'][label])
        print('restored ' + label, flush=True)
    for label, start, sectors in writes:
        s.verify_written(label, start, sectors, manifest['backups'][label])
        print('readback ok ' + label, flush=True)
    report['readback_verified'] = True
    save()
    inv_after = hash_invariants(s, '-after')
    report['invariants_unchanged'] = inv_after == inv_before
    save()
    if inv_after != inv_before:
        raise StopRun('protected regions changed during the rollback: %s' % [k for k in inv_after if inv_after[k] != inv_before[k]])
    dev.power(power_after or 'reset')
    report['power'] = power_after or 'reset'
    save()
