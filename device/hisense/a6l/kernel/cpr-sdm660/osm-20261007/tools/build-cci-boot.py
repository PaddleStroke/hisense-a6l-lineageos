#!/usr/bin/env python3
"""boot-cpufreq-osm-venus-cci.img (WSL, offline): installed boot f517fef5 with only the appended DTB replaced by
  2777829f + camera CCI clock ORDER (workspace a6l-camera-v75.dtso, hw-isp patch 0203) + venus-cx-vote + a6l-cpufreq-osm
  + a6l-thermal-cooling-v75.

Why not re-apply the whole camera overlay: 2777829f was produced by editing the decompiled DT (pm-async-race), and the
camera overlay is already merged in it; re-applying all of it would duplicate nodes/phandles. Instead:
 1. compile the workspace camera overlay and its git-HEAD version and prove that their only difference is the
    clocks/clock-names of the &cci fragment (comments aside);
 2. take exactly those two properties from the workspace file into a one-node overlay and apply it to 2777829f;
    check the new cci list is a permutation of the old one with every name still paired with the same clock;
 3. apply venus-cx-vote (proving 2777829f + it == 209dfd65 byte-for-byte), a6l-cpufreq-osm, a6l-thermal-cooling-v75,
    the /chosen marker; the result must differ from 9850e29c (boot-cpufreq-osm-venus.img DTB) only in the cci
    clocks/clock-names;
 4. byte-exact repack (method first rebuilds f517fef5 byte-for-byte; Image, ramdisk, cmdline unchanged)."""
from pathlib import Path
import difflib, gzip, importlib.util, json, re, shutil, subprocess, sys

X = Path(__file__).resolve().parents[1]
REPO = Path('/mnt/c/Users/Pierre/Desktop/A6L')
CCI = REPO / 'firmware/extracted/pm-async-race-20261006'
INSTALLED = CCI / 'boot-cci-mmssclk.img'
INSTALLED_SHA = 'f517fef56fa6abf9af4d29673087b1c8a7a374317e774c1f10f4fc986dfb03a5'
IMAGE_SHA = '1bb823c8c05bb715f4c86ccc7f35809622f295ff531a3ccf93995106fdcb21b9'
BASE_DTB = CCI / 'test/dtb/dtb-31ded744-cci-mmssclk.dtb'
BASE_DTB_SHA = '2777829f01f1d2caddd8c4ba81a6f381a47dc5c8bb74b4346bedac152144901f'
VENUS_DTB_SHA = '209dfd65b4f7d0b4c026d71b97cdfad67c2da51ea626c6918b2c6bde9a90f2ed'
PREV = X / 'dt/dtb-2777829f-venus-cx-vote-cpufreq-osm.dtb'
PREV_SHA = '9850e29c0b423634fec40a13ed37f6708deebe0fb3446c65ac799baced8b788d'
CAM = REPO / 'device/hisense/a6l/kernel/a6l-camera-v75.dtso'
CAM_REL = 'device/hisense/a6l/kernel/a6l-camera-v75.dtso'
VENUS_OVL = REPO / 'firmware/extracted/venus-impl-20261006/dt/venus-cx-vote.dtso'
OVLS = [X / 'dt/a6l-cpufreq-osm.dtso', REPO / 'device/hisense/a6l/kernel/a6l-thermal-cooling-v75.dtso']
KINC = Path('/home/a6l/kernel/a6l-rom-r5-src')               # read-only: dt-bindings headers
W = Path('/home/a6l/cpufreq-work-20261007/cci-work')
MARK = 'osm-20261007'
CCI_NODE = '/soc@0/cci@ca0c000'
helper = REPO / 'firmware/extracted/rom-r7c-20261004/pm-retention-review/pm-debug-boot-candidate/prepare-offline.py'
spec = importlib.util.spec_from_file_location('boot_tools', helper); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)


def run(*a, **k): return subprocess.check_output([str(x) for x in a], stderr=subprocess.STDOUT, **k).decode()
def dts(p): return run('dtc', '-q', '-s', '-I', 'dtb', '-O', 'dts', p)


def dtbo(src_text, name):
    clean = W / (name + '.dtso'); clean.write_text(src_text.replace('\r', ''))
    pp = W / (name + '.pp'); out = W / (name + '.dtbo')
    run('cpp', '-nostdinc', '-undef', '-D__DTS__', '-x', 'assembler-with-cpp', '-I', KINC / 'include',
        '-I', KINC / 'arch/arm64/boot/dts', '-I', KINC / 'scripts/dtc/include-prefixes', clean, '-o', pp)
    run('dtc', '-@', '-q', '-I', 'dts', '-O', 'dtb', '-o', out, pp)
    return out


def apply(cur, ovl, name):
    nxt = W / (name + '.dtb'); run('fdtoverlay', '-i', cur, '-o', nxt, ovl); return nxt


def changed_lines(a, b):
    return [l for l in difflib.unified_diff(dts(a).splitlines(), dts(b).splitlines(), lineterm='', n=0)
            if l[:1] in '+-' and not l.startswith(('+++', '---'))]


def cci_pairs(dtb):
    clk = [int(v, 16) for v in run('fdtget', '-t', 'x', dtb, CCI_NODE, 'clocks').split()]
    names = run('fdtget', dtb, CCI_NODE, 'clock-names').split()
    assert len(clk) == 2 * len(names), (clk, names)
    return [(names[i], (clk[2 * i], clk[2 * i + 1])) for i in range(len(names))]


def main():
    if W.exists():
        shutil.rmtree(W)
    W.mkdir(parents=True)
    rep = {}
    # 1. workspace vs HEAD camera overlay: only the &cci clocks/clock-names may differ
    new_src = CAM.read_text()
    old_src = run('git', '-C', REPO, 'show', 'HEAD:' + CAM_REL)
    assert old_src.replace('\r', '') != new_src.replace('\r', ''), 'workspace camera overlay has no change vs HEAD'
    d = changed_lines(dtbo(old_src, 'camera-head'), dtbo(new_src, 'camera-workspace'))
    assert d and all(re.match(r'^[+-]\s*(clocks|clock-names) = ', l) for l in d), d
    assert sum(l.startswith('+') for l in d) == 2 and sum(l.startswith('-') for l in d) == 2, d
    rep['camera_overlay_dtbo_diff_head_vs_workspace'] = d
    # 2. the &cci clocks/clock-names of the workspace file, as a one-node overlay
    blk = re.search(r'\n&cci \{(.*?)\n\};', new_src.replace('\r', ''), re.S).group(1)
    blk = re.sub(r'/\*.*?\*/', '', blk, flags=re.S)
    props = re.findall(r'\n\s*((?:clocks|clock-names)\s*=.*?;)', blk, re.S)
    assert [p.split('=')[0].strip() for p in props] == ['clocks', 'clock-names'], props
    incl = ''.join(l + '\n' for l in new_src.replace('\r', '').splitlines() if l.startswith('#include'))
    mini = incl + '/dts-v1/;\n/plugin/;\n\n&cci {\n\t' + '\n\t'.join(props) + '\n};\n'
    (X / 'dt/a6l-cci-clock-order.dtso').write_text('// GENERATED by tools/build-cci-boot.py from the workspace ' + CAM_REL +
                                                    ' (hw-isp 0203): &cci clocks/clock-names only\n' + mini)
    base = W / 'base-2777829f.dtb'; base.write_bytes(m.pin(BASE_DTB, BASE_DTB_SHA))
    b1 = apply(base, dtbo(mini, 'a6l-cci-clock-order'), 'base-cci')
    d1 = changed_lines(base, b1)
    assert all(re.match(r'^[+-]\s*(clocks|clock-names) = ', l) for l in d1) and len(d1) == 4, d1
    old_p, new_p = cci_pairs(base), cci_pairs(b1)
    assert sorted(old_p) == sorted(new_p), (old_p, new_p)               # same name<->clock pairs, permuted
    assert [n for n, _ in new_p] == ['mnoc_ahb', 'smmu_ahb', 'smmu_axi', 'camss_ahb', 'camss_top_ahb', 'cci_ahb', 'cci'], new_p
    rep['cci_before'] = old_p; rep['cci_after'] = new_p
    # 3. venus (method check against 209dfd65), cpufreq, thermal, marker
    vdtbo = dtbo(VENUS_OVL.read_text(), 'venus-cx-vote')
    assert m.sha(apply(base, vdtbo, 'venus-check').read_bytes()) == VENUS_DTB_SHA, 'venus overlay does not reproduce 209dfd65'
    cur = apply(b1, vdtbo, 'base-cci-venus')
    for src in OVLS:
        cur = apply(cur, dtbo(src.read_text(), src.stem), 'step-' + src.stem)
    final = X / 'dt/dtb-2777829f-cci-venus-cx-vote-cpufreq-osm.dtb'
    shutil.copy(cur, final)
    run('fdtput', '-t', 's', final, '/chosen', 'hisense,a6l-cpufreq', MARK)
    prev = W / 'prev.dtb'; prev.write_bytes(m.pin(PREV, PREV_SHA))
    d2 = changed_lines(prev, final)
    assert all(re.match(r'^[+-]\s*(clocks|clock-names) = ', l) for l in d2) and len(d2) == 4, d2
    full = '\n'.join(difflib.unified_diff(dts(prev).splitlines(), dts(final).splitlines(),
                                          prev.name + ' (9850e29c)', final.name, lineterm='', n=3)) + '\n'
    (X / 'dt/dtb-cci-vs-9850e29c.dts.diff').write_text(full)
    rep['dtb_diff_vs_9850e29c'] = d2
    # 4. byte-exact repack
    old = m.pin(INSTALLED, INSTALLED_SHA)
    args = m.unpack(INSTALLED, W / 'installed-unpacked')
    image, dtb, _ = m.split_payload((W / 'installed-unpacked/kernel').read_bytes(), IMAGE_SHA)
    assert m.sha(dtb) == BASE_DTB_SHA
    ramdisk = (W / 'installed-unpacked/ramdisk').read_bytes()

    def build(dd, label):
        kp = W / (label + '-Image.gz-dtb'); kp.write_bytes(gzip.compress(image, mtime=0) + dd)
        a = list(args); a[a.index('--kernel') + 1] = str(kp)
        body = W / (label + '-body.img')
        m.call(sys.executable, m.PACK / 'mkbootimg.py', *a, '--output', body)
        b = bytearray(body.read_bytes()); b[28:32] = old[28:32]
        assert len(b) < m.SIZE
        body.unlink(); kp.unlink()
        return bytes(b) + bytes(m.SIZE - len(b))

    assert build(dtb, 'reproduce-installed') == old
    newdtb = final.read_bytes()
    boot = build(newdtb, 'candidate')
    dest = X / 'boot/boot-cpufreq-osm-venus-cci.img'; dest.write_bytes(boot)
    rt = m.unpack(dest, W / 'candidate-unpacked')
    assert m.normalize_args(rt) == m.normalize_args(args)
    rti, rtd, _ = m.split_payload((W / 'candidate-unpacked/kernel').read_bytes(), IMAGE_SHA)
    assert rti == image and rtd == newdtb and (W / 'candidate-unpacked/ramdisk').read_bytes() == ramdisk
    rep.update(passed=True, flashed=False, boot=str(dest.relative_to(X)), boot_sha256=m.sha(boot),
               base_boot_sha256=INSTALLED_SHA, Image_sha256=IMAGE_SHA, ramdisk_sha256=m.sha(ramdisk),
               installed_dtb_sha256=BASE_DTB_SHA, new_dtb_sha256=m.sha(newdtb), prev_dtb_sha256=PREV_SHA,
               camera_overlay_workspace_sha256=m.sha(CAM.read_bytes()),
               method_reproduces_installed_boot_exactly=True, only_dtb_changed=True, image_unchanged=True,
               cmdline_unchanged=True, venus_overlay_reproduces_209dfd65=True,
               header_bytes_changed=[i for i in range(1648) if old[i] != boot[i]])
    (X / 'boot/boot-report-cci.json').write_text(json.dumps(rep, indent=2) + '\n')
    print(json.dumps(rep, indent=1))
    print('A6L_CPUFREQ_CCI_BOOT_PASS')


main()
