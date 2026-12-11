#!/usr/bin/env python3
"""Isolated Image-only build of the late/noirq PM prefix candidate (run in WSL as root).

No packaging, phone, adb/fastboot, SSH or flashing.  Follows build-pm-prefix-kernel.py:
same isolated source cache and lock as the installed prefix kernel, a NEW clone of its output,
every temporarily written source byte/mode/mtime restored, accepted outputs hashed before/after.
Additionally takes kernel-source-exclusive.lock, first proves the clone reproduces the installed
prefix Image byte-for-byte, and then builds the candidate delta.
"""
from pathlib import Path
import fcntl, hashlib, json, os, shutil, struct, subprocess, time

A = Path(__file__).resolve().parent
R = A.parent
PREFIX = R / 'pm-ordinary-prefix-candidate-20261005'
V2 = R / 'usb-ep0-start-only-v2'
PARENT = R / 'usb-parent-context-candidate'
W = Path('/home/a6l/pm-retention-work')
SRC = W / 'pm-debug-kernel-20261004/source'          # isolated source cache used for the installed prefix Image
CACHE = W / 'pm-debug-kernel-20261004/out-pm-debug'   # accepted PM-debug output (read-only)
PRIOR = W / 'pm-prefix-kernel-20261005/out-prefix'    # installed prefix Image output (read-only, cloned)
NEWWORK = W / 'pm-late-noirq-kernel-20261006'
OUT = NEWWORK / 'out-ln'
CANON = Path('/home/a6l/kernel/a6l-rom-r5-src')        # canonical source: read-only here
CANON_OUT = Path('/home/a6l/kernel/out-a6l-rom-r5p')   # accepted output: read-only here
TOOL = Path('/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin')
VENDOR = Path('/home/a6l/android/a6l-lineage24/out/target/product/a6l/vendor/lib/modules')
K = A / 'kernel-build'
PRIOR_IMAGE = '5acabc3bd2578d18364a60512c42fea311101b6b2adf0bb9053f740498ddf20c'
CONFIG = '832da3c0f5a50a0b7dad9e3f8fe1a232e01f7929f4ec9f25566042e8b4f56d45'
SYMVERS = '83d17fed87b7f8c9ee6f3c91b3f703eb7511696af80747d1e5fa24be6a9fd6cb'
RELEASE = '7.2.3-a6l-probe+'
VERMAGIC = '7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64'
MAIN, SUSP, HDR = 'drivers/base/power/main.c', 'kernel/power/suspend.c', 'include/linux/a6l_pm_prefix.h'
GADGET, LEGACY = 'drivers/usb/dwc3/gadget.c', 'drivers/usb/dwc3/dwc3-qcom-legacy.c'


def sha(p):
    h = hashlib.sha256()
    with Path(p).open('rb') as f:
        for b in iter(lambda: f.read(1 << 20), b''):
            h.update(b)
    return h.hexdigest()


def save(name, obj):
    (K / name).write_text(json.dumps(obj, indent=2) + '\n')


def inventory(root):
    return {str(q.relative_to(root)): sha(q) for q in sorted(root.rglob('*')) if q.is_file() and not q.is_symlink()}


def statpin(root, rels):
    out = {}
    for rel in rels:
        q = root / rel
        out[rel] = None if not q.exists() else {'sha256': sha(q), 'mtime_ns': q.stat().st_mtime_ns, 'mode': q.stat().st_mode}
    return out


# ---------------- pins ----------------
pins = json.loads((A / 'source-pins.json').read_text())
for rel, pin in pins['candidate'].items():
    assert sha(A / 'source' / rel) == pin, rel
for rel, pin in pins['baseline'].items():
    assert sha(A / 'baseline' / rel) == pin, rel
    assert sha(PREFIX / 'source' / rel) == pin, 'baseline must be the installed prefix source: ' + rel
assert json.loads((A / 'fixture-receipt.json').read_text())['passed']
assert sha(PREFIX / 'manifest.json') == 'b9eec5870a81404501daadba13df5dc2bbbca15d800d1fe6a79ec62345123f49'
prior_receipt = json.loads((R / 'pm-ordinary-prefix-kernel-build-20261005/build-receipt.json').read_text())
assert prior_receipt['outputs']['Image']['sha256'] == PRIOR_IMAGE
assert not NEWWORK.exists() and not K.exists(), 'refusing to reuse an existing output/artifact'

lock1 = (W / 'kernel-source-exclusive.lock').open('a+'); fcntl.flock(lock1, fcntl.LOCK_EX | fcntl.LOCK_NB)
lock2 = (W / 'pm-debug-kernel-20261004/incremental-build.lock').open('a+'); fcntl.flock(lock2, fcntl.LOCK_EX | fcntl.LOCK_NB)

assert sha(PRIOR / 'arch/arm64/boot/Image') == PRIOR_IMAGE
assert sha(PRIOR / '.config') == sha(CACHE / '.config') == CONFIG
assert sha(PRIOR / 'vmlinux.symvers') == sha(CACHE / 'vmlinux.symvers') == SYMVERS
K.mkdir()
NEWWORK.mkdir()

# prefix = exact inputs of the installed Image 5acabc3b; candidate = prefix + late/noirq delta
prefix_files = {MAIN: PREFIX / 'source' / MAIN, SUSP: PREFIX / 'source' / SUSP, HDR: PREFIX / 'source' / HDR,
                GADGET: V2 / 'source' / GADGET, LEGACY: PARENT / 'dwc3-qcom-legacy.c'}
assert {r: sha(q) for r, q in prefix_files.items()} == prior_receipt['candidate_source_sha256']
candidate_files = {MAIN: A / 'source' / MAIN, SUSP: A / 'source' / SUSP, HDR: A / 'source' / HDR}
baselines = {MAIN: PREFIX / 'baseline' / MAIN, SUSP: PREFIX / 'baseline' / SUSP, HDR: None,
             GADGET: V2 / 'baseline' / GADGET, LEGACY: PARENT / 'baseline-dwc3-qcom-legacy.c'}
original = {}
for rel, base in baselines.items():
    q = SRC / rel
    if base is None:
        assert not q.exists(); original[rel] = None
    else:
        assert q.read_bytes() == base.read_bytes(), rel
        st = q.stat(); original[rel] = (q.read_bytes(), st.st_mode, st.st_atime_ns, st.st_mtime_ns)
        assert sha(CANON / rel) == sha(q), 'source cache differs from canonical: ' + rel
canon_before = statpin(CANON, list(baselines))
receipt = {'passed': False, 'phone_operations': False, 'packaging_performed': False, 'configuration_changes': False,
           'started_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
           'source_tree_used': str(SRC), 'canonical_source_read_only': str(CANON),
           'source_tree_note': 'Same isolated source cache and lock as build-pm-prefix-kernel.py (byte-identical to canonical; the cloned output was built against this path). The canonical tree is never written.',
           'new_output': str(OUT), 'cloned_from': str(PRIOR), 'prior_Image_sha256': PRIOR_IMAGE,
           'candidate_source_sha256': {r: sha(q) for r, q in candidate_files.items()},
           'locks': [str(W / 'kernel-source-exclusive.lock'), str(W / 'pm-debug-kernel-20261004/incremental-build.lock')]}
inv_before = {'accepted_cache': inventory(CACHE), 'prior_clone': inventory(PRIOR), 'accepted_output': inventory(CANON_OUT)}
save('protected-inventories-before.json', inv_before)

env = os.environ.copy(); env['PATH'] = str(TOOL) + ':' + env['PATH']
env.update(KBUILD_BUILD_USER='a6l', KBUILD_BUILD_HOST='a6l-build', KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC', KBUILD_BUILD_VERSION='3')
cmd = ['make', '-C', str(SRC), 'ARCH=arm64', 'LLVM=1', 'LOCALVERSION=+', 'O=' + str(OUT), '-j12', 'Image']
receipt['command'] = cmd
receipt['build_environment'] = {k: env[k] for k in ['KBUILD_BUILD_USER', 'KBUILD_BUILD_HOST', 'KBUILD_BUILD_TIMESTAMP', 'KBUILD_BUILD_VERSION']}
receipt['path_prefix'] = str(TOOL)


def buildid(vmlinux):
    t = subprocess.run([str(TOOL / 'llvm-readelf'), '-n', str(vmlinux)], capture_output=True, text=True, check=True).stdout
    ids = [l.split()[-1] for l in t.splitlines() if 'Build ID:' in l]
    assert len(ids) == 1
    return bytes.fromhex(ids[0])


def make(log):
    with (K / log).open('w') as f:
        r = subprocess.run(cmd, env=env, stdout=f, stderr=subprocess.STDOUT)
    assert r.returncode == 0, 'build failed: ' + log
    return [l.split()[1] for l in (K / log).read_text().splitlines() if l.startswith('  CC ')]


try:
    subprocess.run(['cp', '-a', '--reflink=auto', str(PRIOR), str(OUT)], check=True)
    (OUT / 'Makefile').write_text('# Isolated clone wrapper\nexport KBUILD_OUTPUT = ' + str(OUT) + '\ninclude ' + str(SRC / 'Makefile') + '\n')
    # 1) Reproduce the installed prefix Image in the clone from its exact inputs.
    for rel, q in prefix_files.items():
        (SRC / rel).write_bytes(q.read_bytes())
    cc = make('build-reproduce.log')
    assert sorted(cc) == sorted(['kernel/power/suspend.o', 'drivers/base/power/main.o', 'drivers/usb/dwc3/gadget.o', 'drivers/usb/dwc3/dwc3-qcom-legacy.o']), cc
    receipt['reproduce'] = {'compiled': cc, 'Image_sha256': sha(OUT / 'arch/arm64/boot/Image')}
    # Objects embed the O= path only in DWARF, so the 20-byte NT_GNU_BUILD_ID differs; everything else must match.
    rep, pri = (OUT / 'arch/arm64/boot/Image').read_bytes(), (PRIOR / 'arch/arm64/boot/Image').read_bytes()
    bid_new, bid_old = buildid(OUT / 'vmlinux'), buildid(PRIOR / 'vmlinux')
    at = pri.find(bid_old)
    assert len(rep) == len(pri) and at > 0 and pri.find(bid_old, at + 1) < 0 and rep[at:at + 20] == bid_new
    assert rep[:at] + rep[at + 20:] == pri[:at] + pri[at + 20:], 'clone does not reproduce the installed prefix Image'
    assert (OUT / 'System.map').read_bytes() == (PRIOR / 'System.map').read_bytes()
    for o in cc:
        subprocess.run([str(TOOL / 'llvm-objcopy'), '--strip-debug', str(OUT / o), '/tmp/ln-a.o'], check=True)
        subprocess.run([str(TOOL / 'llvm-objcopy'), '--strip-debug', str(PRIOR / o), '/tmp/ln-b.o'], check=True)
        assert Path('/tmp/ln-a.o').read_bytes() == Path('/tmp/ln-b.o').read_bytes(), o
    receipt['reproduce'].update(identical_to_installed_prefix_Image=True, exact_except_gnu_build_id=True,
                                build_id_offset=at, build_id_installed=bid_old.hex(), build_id_reproduced=bid_new.hex(),
                                System_map_identical=True, stripped_objects_identical=cc)
    # 2) Candidate: only the three PM files change.
    for rel, q in candidate_files.items():
        (SRC / rel).write_bytes(q.read_bytes())
    cc = make('build.log')
    assert sorted(cc) == sorted(['kernel/power/suspend.o', 'drivers/base/power/main.o']), cc
    receipt['compiled'] = cc
    receipt['build_exit'] = 0
    assert sha(OUT / '.config') == CONFIG, 'unexpected config delta'
    assert sha(OUT / 'certs/signing_key.x509') == sha(PRIOR / 'certs/signing_key.x509')
    release = (OUT / 'include/config/kernel.release').read_text().strip(); assert release == RELEASE
    assert sha(OUT / 'vmlinux.symvers') == SYMVERS, 'export ABI changed'
    assert not (OUT / 'Module.symvers').exists()
    vml = (OUT / 'vmlinux').read_bytes()
    for s in (b'suspend.a6l_prefix_late_noirq\0', b'suspend.a6l_prefix_callbacks\0', b'A6L_PM_LN begin limit=%u'):
        assert s in vml, s
    smap = (OUT / 'System.map').read_text().split('\n')
    syms = {l.split()[2] for l in smap if len(l.split()) == 3}
    for s in ('a6l_pm_prefix_begin_late_noirq', '__param_a6l_prefix_late_noirq', '__param_a6l_prefix_callbacks', 'a6l_pm_prefix_begin', 'a6l_pm_prefix_end'):
        assert s in syms, s
    save('parameter-registration-audit.json', {'passed': True, 'compiled_modname': 'suspend',
         'compiled_parameter_names': ['suspend.a6l_prefix_callbacks', 'suspend.a6l_prefix_late_noirq'],
         'expected_sysfs_paths': ['/sys/module/suspend/parameters/a6l_prefix_callbacks', '/sys/module/suspend/parameters/a6l_prefix_late_noirq'],
         'system_map_symbols': sorted(s for s in syms if 'a6l' in s),
         'suspend_o_sha256': sha(OUT / 'kernel/power/suspend.o'), 'main_o_sha256': sha(OUT / 'drivers/base/power/main.o'),
         'physical_sysfs_registration_pending': True})
    for name, rel in [('Image', 'arch/arm64/boot/Image'), ('vmlinux.symvers', 'vmlinux.symvers'), ('System.map', 'System.map'),
                      ('config', '.config'), ('compile.h', 'include/generated/compile.h'), ('utsrelease.h', 'include/generated/utsrelease.h')]:
        shutil.copyfile(OUT / rel, K / name)
        receipt.setdefault('outputs', {})[name] = {'sha256': sha(K / name), 'bytes': (K / name).stat().st_size}
    receipt.update(kernel_release=release, config_sha256=CONFIG, config_delta=[], export_CRCs_exact=True, signing_key_exact=True)
    receipt['passed'] = True
finally:
    for rel, entry in original.items():
        q = SRC / rel
        if entry is None:
            if q.exists():
                q.unlink()
        else:
            data, mode, atime, mtime = entry
            q.write_bytes(data); os.chmod(q, mode); os.utime(q, ns=(atime, mtime))
    receipt['isolated_source_restored'] = all(
        (not (SRC / rel).exists()) if e is None else ((SRC / rel).read_bytes() == e[0] and (SRC / rel).stat().st_mtime_ns == e[3] and (SRC / rel).stat().st_mode == e[1])
        for rel, e in original.items())
    d = subprocess.run(['diff', '-rq', '--no-dereference', str(SRC), str(CANON)], capture_output=True, text=True)
    receipt['source_cache_identical_to_canonical_after'] = d.returncode == 0 and not d.stdout
    receipt['canonical_touched_paths_unchanged'] = statpin(CANON, list(baselines)) == canon_before
    inv_after = {'accepted_cache': inventory(CACHE), 'prior_clone': inventory(PRIOR), 'accepted_output': inventory(CANON_OUT)}
    receipt['protected_outputs_unchanged'] = {k: inv_after[k] == inv_before[k] for k in inv_before}
    receipt['protected_files_checked'] = {k: len(v) for k, v in inv_before.items()}
    receipt['finished_utc'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
    receipt['passed'] = receipt['passed'] and receipt['isolated_source_restored'] and receipt['source_cache_identical_to_canonical_after'] \
        and receipt['canonical_touched_paths_unchanged'] and all(receipt['protected_outputs_unchanged'].values())
    save('build-receipt.json', receipt)
    assert receipt['isolated_source_restored'] and receipt['canonical_touched_paths_unchanged'] and all(receipt['protected_outputs_unchanged'].values())
    assert receipt['source_cache_identical_to_canonical_after']


# ---------------- read-only ABI audit (same method as audit-pm-prefix-kernel.py) ----------------
def table(f):
    return {v[1]: {'crc': int(v[0], 16), 'provider': v[2]} for l in f.read_text().splitlines() if len(v := l.split()) >= 3}


def sections(f):
    data = f.read_bytes(); assert data[:6] == b'\x7fELF\x02\x01'
    off = struct.unpack_from('<Q', data, 40)[0]; size, count, index = struct.unpack_from('<HHH', data, 58)
    hs = [struct.unpack_from('<IIQQQQIIQQ', data, off + i * size) for i in range(count)]; h = hs[index]; names = data[h[4]:h[4] + h[5]]
    return {names[x[0]:].split(b'\0', 1)[0].decode(): data[x[4]:x[4] + x[5]] for x in hs}


after = table(OUT / 'vmlinux.symvers'); before = table(PRIOR / 'vmlinux.symvers'); retained = table(CANON_OUT / 'vmlinux.symvers')
errors, mods, core = [], [], 0
for f in sorted(VENDOR.glob('*.ko')):
    sec = sections(f)
    magic = [x[9:].decode() for x in sec.get('.modinfo', b'').split(b'\0') if x.startswith(b'vermagic=')]
    assert len(magic) == 1
    if magic[0] != VERMAGIC:
        errors.append({'module': f.name, 'vermagic': magic})
    v = sec.get('__versions', b''); assert len(v) % 64 == 0
    checked, other = [], []
    for i in range(0, len(v), 64):
        crc = struct.unpack_from('<Q', v, i)[0]; name = v[i + 8:i + 64].split(b'\0', 1)[0].decode()
        if name in after:
            checked.append(name); core += 1
            if after[name]['crc'] != crc:
                errors.append({'module': f.name, 'symbol': name, 'import': hex(crc), 'kernel': hex(after[name]['crc'])})
        else:
            other.append(name)
    mods.append({'module': f.name, 'sha256': sha(f), 'vermagic': magic[0], 'core_imports_checked': len(checked), 'module_only_imports': len(other)})
assert mods and not errors, errors
assert (OUT / 'vmlinux.symvers').read_bytes() == (PRIOR / 'vmlinux.symvers').read_bytes() == (CACHE / 'vmlinux.symvers').read_bytes()
assert all(k in after and v['crc'] == after[k]['crc'] for k, v in retained.items())
abi = {'passed': True, 'vmlinux_symvers_identical_to_installed_prefix': True, 'vmlinux_symvers_sha256': sha(OUT / 'vmlinux.symvers'),
       'core_export_count': len(after), 'new_exports': sorted(set(after) - set(before)), 'removed_exports': sorted(set(before) - set(after)),
       'accepted_output_exports_checked': len(retained), 'module_count': len(mods), 'core_import_checks': core, 'module_errors': errors,
       'modules': mods, 'config_delta': [], 'config_sha256': CONFIG,
       'limits': 'Image-only target emits vmlinux.symvers, not Module.symvers. Product vendor modules core imports and vermagic checked; module-to-module imports are untouched.'}
assert not abi['new_exports'] and not abi['removed_exports']
save('abi-audit.json', abi)
receipt['abi_audit_sha256'] = sha(K / 'abi-audit.json'); receipt['abi_module_count'] = len(mods); receipt['abi_core_import_checks'] = core
save('build-receipt.json', receipt)
print(json.dumps({k: v for k, v in receipt.items() if k not in ('outputs',)}, indent=2)); print(json.dumps(receipt['outputs'], indent=2))
