#!/usr/bin/env python3
"""cpufreq-20261007 DTB + boot repack (WSL). Offline only; no phone, no flashing.

1. cpp + dtc -@ the overlays dt/a6l-cpufreq-osm.dtso and device/hisense/a6l/kernel/a6l-thermal-cooling-v75.dtso,
   fdtoverlay them onto a COPY of the installed DTB 2777829f, add /chosen/hisense,a6l-cpufreq = "osm-20261007",
   and check (decompiled, sorted diff) that the only changes are additions (new nodes/properties) plus the new
   CPU-node properties; read back every CPU OPP and compare it with the stock OSM rows of speed bins 0/1.
2. Repack the installed boot f517fef5 with that DTB using the exact method of
   pm-async-race-20261006/package-cci-dtb-boot.py / venus-impl-20261006/tools/build-dtb-boot.py: first prove the
   method rebuilds f517fef5 byte-for-byte, then swap only the appended DTB, round-trip unpack, check Image, ramdisk
   and mkbootimg args are unchanged.
"""
from pathlib import Path
import difflib, gzip, importlib.util, json, re, shutil, subprocess, sys

X = Path(__file__).resolve().parents[1]                      # cpufreq-20261007
REPO = Path('/mnt/c/Users/Pierre/Desktop/A6L')
CCI = REPO / 'firmware/extracted/pm-async-race-20261006'
INSTALLED = CCI / 'boot-cci-mmssclk.img'
INSTALLED_SHA = 'f517fef56fa6abf9af4d29673087b1c8a7a374317e774c1f10f4fc986dfb03a5'
IMAGE_SHA = '1bb823c8c05bb715f4c86ccc7f35809622f295ff531a3ccf93995106fdcb21b9'
BASE_DTB = CCI / 'test/dtb/dtb-31ded744-cci-mmssclk.dtb'
BASE_DTB_SHA = '2777829f01f1d2caddd8c4ba81a6f381a47dc5c8bb74b4346bedac152144901f'
KINC = Path('/home/a6l/kernel/a6l-rom-r5-src')               # read-only: dt-bindings headers
W = Path('/home/a6l/cpufreq-work-20261007/boot-work')
helper = REPO / 'firmware/extracted/rom-r7c-20261004/pm-retention-review/pm-debug-boot-candidate/prepare-offline.py'
spec = importlib.util.spec_from_file_location('boot_tools', helper); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)
OVERLAYS = [X / 'dt/a6l-cpufreq-osm.dtso', REPO / 'device/hisense/a6l/kernel/a6l-thermal-cooling-v75.dtso']
MARK = 'osm-20261007'


def run(*a): return subprocess.check_output([str(x) for x in a], stderr=subprocess.STDOUT).decode()
def dts(p): return run('dtc', '-q', '-s', '-I', 'dtb', '-O', 'dts', p)


def build_dtb(base, variant):
    cur = base
    out = {}
    for src in OVERLAYS:
        name = src.stem
        clean = W / (name + '.dtso'); clean.write_text(src.read_text().replace('\r', ''))
        pp = W / (name + '.pp'); dtbo = W / (name + '.dtbo')
        run('cpp', '-nostdinc', '-undef', '-D__DTS__', '-x', 'assembler-with-cpp', '-I', KINC / 'include',
            '-I', KINC / 'arch/arm64/boot/dts', '-I', KINC / 'scripts/dtc/include-prefixes', clean, '-o', pp)
        run('dtc', '-@', '-q', '-I', 'dts', '-O', 'dtb', '-o', dtbo, pp)
        nxt = W / (variant + '-' + name + '.merged.dtb')
        run('fdtoverlay', '-i', cur, '-o', nxt, dtbo)
        shutil.copy(dtbo, X / 'dt' / dtbo.name)
        out[name] = m.sha(dtbo.read_bytes())
        cur = nxt
    final = X / ('dt/dtb-2777829f-' + ('venus-cx-vote-' if 'venus' in variant else '') + 'cpufreq-osm.dtb')
    shutil.copy(cur, final)
    run('fdtput', '-t', 's', final, '/chosen', 'hisense,a6l-cpufreq', MARK)
    return final, out


def check_dtb(base, new):
    b, n = dts(base).splitlines(), dts(new).splitlines()
    removed = [l for l in difflib.unified_diff(b, n, lineterm='', n=0) if l.startswith('-') and not l.startswith('---')]
    # removals allowed only where dtc re-renders a property that the overlay REPLACED; none expected here
    assert not removed, removed[:10]
    g = lambda p, prop, t='s': run('fdtget', '-t', t, new, p, prop).strip()
    assert g('/soc@0/cpufreq@179c1000', 'compatible') == 'qcom,sdm660-cpufreq-hw'
    assert g('/soc@0/power-controller@179c8000', 'compatible').split() == ['qcom,sdm660-cprh', 'qcom,cprh']
    assert g('/chosen', 'hisense,a6l-cpufreq') == MARK
    # cpu@0.. = silver = pwrcl domain 0 / thread 0; cpu@100.. = gold = perfcl domain 1 / thread 1
    for cpu, dom in (('cpu@0', 0), ('cpu@1', 0), ('cpu@2', 0), ('cpu@3', 0),
                     ('cpu@100', 1), ('cpu@101', 1), ('cpu@102', 1), ('cpu@103', 1)):
        pd = g('/cpus/' + cpu, 'power-domains', 'x').split(); fd = g('/cpus/' + cpu, 'qcom,freq-domain', 'x').split()
        assert int(pd[1], 16) == dom and int(fd[1], 16) == dom, (cpu, pd, fd)
    # every CPU OPP vs the stock rows
    stock = REPO.joinpath('firmware/extracted/device-trees/stock-00.dts').read_text()
    report = {}
    for cl in ('pwrcl', 'perfcl'):
        node = f'/opp-table-{cl}'
        subs = run('fdtget', '-l', new, node).split()
        got = {0: [], 1: []}
        for s in subs:
            p = f'{node}/{s}'
            hz = int(g(p, 'opp-hz', 'x').split()[1], 16) if len(g(p, 'opp-hz', 'x').split()) == 2 else int(g(p, 'opp-hz', 'x'), 16)
            mask = int(g(p, 'opp-supported-hw', 'x'), 16)
            ov = int(g(p, 'qcom,pll-override', 'x'), 16); sp = int(g(p, 'qcom,spare-data', 'x'), 16)
            ph = int(g(p, 'required-opps', 'x'), 16)
            lvl = None
            for c in range(1, 9):
                if int(run('fdtget', '-t', 'x', new, f'/opp-table-cprh/opp-{c}', 'phandle').strip(), 16) == ph:
                    lvl = c
            for bn in (0, 1):
                if mask & (1 << bn):
                    got[bn].append((hz, ov, sp, lvl))
        for bn in (0, 1):
            v = [int(t, 16) for t in re.search(r'qcom,%s-speedbin%d-v0 = <([^>]*)>;' % (cl, bn), stock).group(1).split()]
            want = [(v[i], v[i + 2], v[i + 3], v[i + 4]) for i in range(0, len(v), 5)]
            assert sorted(got[bn]) == want, (cl, bn, sorted(got[bn]), want)
            report[f'{cl}-bin{bn}'] = len(want)
    return report


VENUS_DTB = REPO / 'firmware/extracted/venus-impl-20261006/dt/dtb-2777829f-venus-cx-vote.dtb'
VENUS_DTB_SHA = '209dfd65b4f7d0b4c026d71b97cdfad67c2da51ea626c6918b2c6bde9a90f2ed'   # = boot cdcce6ac (Venus stage A, passed)
# variant -> (base DTB, pinned sha, output). PRIMARY = combined with the Venus DT that is installed now (cdcce6ac).
VARIANTS = {
    'cpufreq-osm-venus': (VENUS_DTB, VENUS_DTB_SHA, 'boot-cpufreq-osm-venus.img'),
    'cpufreq-osm': (BASE_DTB, BASE_DTB_SHA, 'boot-cpufreq-osm.img'),
}


def main():
    if W.exists():
        shutil.rmtree(W)
    W.mkdir(parents=True)
    reports = {v: one(v, *a) for v, a in VARIANTS.items()}
    (X / 'boot' / 'boot-report.json').write_text(json.dumps(reports, indent=2) + '\n')
    print(json.dumps(reports, indent=1))
    print('A6L_CPUFREQ_BOOT_PASS')


def one(variant, bpath, bsha, outname):
    old = m.pin(INSTALLED, INSTALLED_SHA)
    base = W / (variant + '-base.dtb'); base.write_bytes(m.pin(bpath, bsha))
    newdtb_path, dtbos = build_dtb(base, variant)
    opp_report = check_dtb(base, newdtb_path)
    if 'venus' in variant:
        assert run('fdtget', newdtb_path, '/soc@0/video-codec@cc00000', 'status').strip() == 'okay'
        assert run('fdtget', newdtb_path, '/soc@0/clock-controller@c8c0000', 'power-domains').split()[1] == '0'
    newdtb_path.with_suffix('.dts.diff').write_text('\n'.join(difflib.unified_diff(
        dts(base).splitlines(), dts(newdtb_path).splitlines(), bpath.name, newdtb_path.name, lineterm='', n=3)) + '\n')

    W2 = W / variant
    W2.mkdir()
    args = m.unpack(INSTALLED, W2 / 'installed-unpacked')
    payload = (W2 / 'installed-unpacked/kernel').read_bytes()
    image, dtb, _ = m.split_payload(payload, IMAGE_SHA)
    assert m.sha(dtb) == BASE_DTB_SHA
    ramdisk = (W2 / 'installed-unpacked/ramdisk').read_bytes()

    def build(d, label):
        kp = W / (label + '-Image.gz-dtb'); kp.write_bytes(gzip.compress(image, mtime=0) + d)
        newargs = list(args); newargs[newargs.index('--kernel') + 1] = str(kp)
        body = W / (label + '-body.img')
        m.call(sys.executable, m.PACK / 'mkbootimg.py', *newargs, '--output', body)
        b = bytearray(body.read_bytes()); b[28:32] = old[28:32]
        assert len(b) < m.SIZE
        body.unlink()
        return bytes(b) + bytes(m.SIZE - len(b))

    assert build(dtb, 'reproduce-installed') == old           # method check: f517fef5 byte-for-byte
    newdtb = newdtb_path.read_bytes()
    boot = build(newdtb, 'candidate')
    after = m.layout(boot)
    assert boot[after['ramdisk_offset']:after['ramdisk_offset'] + after['ramdisk_size']] == ramdisk
    dest = X / 'boot' / outname; dest.write_bytes(boot)
    rt = m.unpack(dest, W2 / 'candidate-unpacked')
    assert m.normalize_args(rt) == m.normalize_args(args)
    rtimage, rtdtb, _ = m.split_payload((W2 / 'candidate-unpacked/kernel').read_bytes(), IMAGE_SHA)
    assert rtimage == image and rtdtb == newdtb and (W2 / 'candidate-unpacked/ramdisk').read_bytes() == ramdisk
    lo, la = m.layout(old), after
    hdr_diff = [i for i in range(1648) if old[i] != boot[i]]
    r = dict(passed=True, flashed=False, base_boot_sha256=INSTALLED_SHA, boot=str(dest.relative_to(X)),
             boot_sha256=m.sha(boot), Image_sha256=IMAGE_SHA, installed_dtb_sha256=BASE_DTB_SHA,
             base_dtb=str(bpath.relative_to(REPO)), base_dtb_sha256=bsha,
             new_dtb_sha256=m.sha(newdtb), dtbo_sha256=dtbos, ramdisk_sha256=m.sha(ramdisk), only_dtb_changed=True,
             method_reproduces_installed_boot_exactly=True, cmdline_unchanged=True, image_unchanged=True,
             kernel_size_old_new=[lo['kernel_size'], la['kernel_size']], header_bytes_changed=hdr_diff,
             dt_marker=MARK, opp_rows_checked_vs_stock=opp_report)
    for p in W.glob('*Image.gz-dtb'):
        p.unlink()
    return r


main()
