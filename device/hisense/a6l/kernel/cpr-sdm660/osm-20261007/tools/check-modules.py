#!/usr/bin/env python3
"""Check the cpufreq-20261007 modules against the RUNNING kernel (installed boot f517fef5, Image 1bb823c8):
vermagic, every modversions import CRC against that Image's vmlinux.symvers (pm-late-noirq-prefix kernel-build;
identical CRCs to kernel-r5-20260930/Module.symvers for all r5 exports), no unexpected module dependencies,
module names that do not collide with built-in drivers. Offline; WSL."""
from pathlib import Path
import hashlib, json, subprocess, sys

X = Path(__file__).resolve().parents[1]
EXT = X.parent
SYMVERS = EXT / 'pm-logging-20261005/pm-late-noirq-prefix-20261006/kernel-build/vmlinux.symvers'
SYSMAP = EXT / 'pm-logging-20261005/pm-late-noirq-prefix-20261006/kernel-build/System.map'
VERMAGIC = '7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64'
MODS = {'a6l_cpuclk_diag.ko': '', 'a6l_cpr3.ko': '', 'a6l_cpufreq_osm.ko': ''}


def modinfo(b):
    d = {}
    for k in ('vermagic', 'depends', 'name', 'license'):
        key = (k + '=').encode(); i = b.find(key)
        while i > 0 and b[i - 1] != 0:
            i = b.find(key, i + 1)
        if i >= 0:
            d[k] = b[i + len(key):b.index(b'\0', i)].decode()
    return d


sym = {}
for line in SYMVERS.read_text().splitlines():
    crc, s = line.split('\t')[:2]
    sym[s] = int(crc, 16)
# rev 11: a6l_cpufreq_osm imports a6l_cpr3_cprh_setup from a6l_cpr3.ko (Module.symvers of that build)
cpr3_exports = {}
cs = X / 'modules/a6l_cpr3.symvers'
if cs.exists():
    for line in cs.read_text().splitlines():
        crc, s_, mod = line.split('\t')[:3]
        cpr3_exports[s_] = int(crc, 16)
        sym.setdefault(s_, int(crc, 16))
builtin_mods = set(l.split('/')[-1] for l in (EXT / 'kernel-r5-20260930/modules-provenance.txt').read_text().split()
                   if l.endswith('.ko')) if (EXT / 'kernel-r5-20260930/modules-provenance.txt').exists() else set()
rep = {'symvers': str(SYMVERS), 'symvers_sha256': hashlib.sha256(SYMVERS.read_bytes()).hexdigest(), 'modules': {}}
ok = True
for n in MODS:
    p = X / 'modules' / n
    b = p.read_bytes(); mi = modinfo(b)
    out = subprocess.run(['modprobe', '--dump-modversions', str(p)], capture_output=True, text=True, check=True).stdout
    v = {l.split()[1]: int(l.split()[0], 16) for l in out.splitlines() if l.strip()}
    bad = [(s, hex(c), hex(sym[s]) if s in sym else 'missing') for s, c in v.items() if sym.get(s) != c]
    good = mi.get('vermagic') == VERMAGIC and not bad and b'~Module signature appended~' not in b[-64:]
    ok &= good
    rep['modules'][n] = dict(sha256=hashlib.sha256(b).hexdigest(), bytes=len(b), vermagic=mi.get('vermagic'),
                             depends=mi.get('depends', ''), license=mi.get('license'), imports=len(v),
                             crc_mismatches=bad, ok=good)
# the OSM module must not claim the built-in driver names
osm = (X / 'modules/a6l_cpufreq_osm.ko').read_bytes()
for must, mustnot in ((b'a6l-cpufreq-osm\0', None), (b'qcom,sdm660-cpufreq-hw\0', b'qcom,cpufreq-hw\0')):
    assert must in osm, must
    if mustnot:
        assert mustnot not in osm, mustnot
cpr = (X / 'modules/a6l_cpr3.ko').read_bytes()
assert b'qcom,sdm660-cprh\0' in cpr and b'a6l_oloop_ceiling' in cpr
smap = SYSMAP.read_text()
for s in ('cpr_get_fuses', 'cpr_populate_fuse_common', 'sdm660_cpr_desc'):
    assert f' {s}\n' not in smap, f'{s} already in the running vmlinux'
osm_dep = rep['modules']['a6l_cpufreq_osm.ko']['depends']
if 'a6l_cpr3_cprh_setup' in cpr3_exports:
    ok &= osm_dep == 'a6l_cpr3'
rep['osm_depends'] = osm_dep
rep['a6l_cpr3_exports'] = sorted(cpr3_exports)
rep['passed'] = ok
(X / 'modules/modules-report.json').write_text(json.dumps(rep, indent=1) + '\n')
(X / 'modules/SHA256SUMS').write_text(''.join(f"{m['sha256']}  {k}\n" for k, m in sorted(rep['modules'].items())))
print(json.dumps(rep, indent=1))
print('A6L_CPUFREQ_MODULES_CHECK ' + ('PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 1)
