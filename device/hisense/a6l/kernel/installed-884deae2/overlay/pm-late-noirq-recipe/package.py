#!/usr/bin/env python3
"""Package the late/noirq prefix Image exactly like the installed boot image d1ecec46 (run in WSL).

Only the kernel Image changes: same appended DTB, ramdisk, cmdline, header fields and size.
First proves the method reproduces the installed d1ecec46 byte-for-byte from the installed
prefix Image.  Offline only: no staging, phone, adb/fastboot or flashing.
"""
from pathlib import Path
import gzip, hashlib, importlib.util, json, shutil, sys
A = Path(__file__).resolve().parent
R = A.parent
REPO = Path('/mnt/c/Users/Pierre/Desktop/A6L')
INSTALLED_BOOT = R / 'pm-prefix-boot-candidate/boot-pm-prefix.img'
INSTALLED_BOOT_SHA = 'd1ecec46e10d1bf072f3ac91192e1b01cefe7d4354d4eaa4877a8fa84e75c33f'
PRIOR_IMAGE = R / 'pm-ordinary-prefix-kernel-build-20261005/Image'
PRIOR_IMAGE_SHA = '5acabc3bd2578d18364a60512c42fea311101b6b2adf0bb9053f740498ddf20c'
DTB_SHA = '31ded744dbd8459e075677273ae04bdec9c0a12945bc51c5a50986ddb4a53a16'
K = A / 'kernel-build'
P = A / 'boot-package'
helper = REPO / 'firmware/extracted/rom-r7c-20261004/pm-retention-review/pm-debug-boot-candidate/prepare-offline.py'
spec = importlib.util.spec_from_file_location('boot_tools', helper); m = importlib.util.module_from_spec(spec); spec.loader.exec_module(m)

receipt = json.loads((K / 'build-receipt.json').read_text())
assert receipt['passed'] and receipt['isolated_source_restored'] and all(receipt['protected_outputs_unchanged'].values())
assert receipt['reproduce']['identical_to_installed_prefix_Image']
assert json.loads((K / 'abi-audit.json').read_text())['passed']
image = m.pin(K / 'Image', receipt['outputs']['Image']['sha256'])
prior = m.pin(PRIOR_IMAGE, PRIOR_IMAGE_SHA)
old = m.pin(INSTALLED_BOOT, INSTALLED_BOOT_SHA)
assert image != prior
assert not P.exists(); P.mkdir()
before = m.layout(old)
args = m.unpack(INSTALLED_BOOT, P / 'installed-unpacked')
payload = (P / 'installed-unpacked/kernel').read_bytes()
assert payload == old[before['kernel_offset']:before['kernel_offset'] + before['kernel_size']]
oldimage, dtb, _ = m.split_payload(payload, PRIOR_IMAGE_SHA)
assert oldimage == prior and m.sha(dtb) == DTB_SHA
ramdisk = (P / 'installed-unpacked/ramdisk').read_bytes()
assert ramdisk == old[before['ramdisk_offset']:before['ramdisk_offset'] + before['ramdisk_size']]


def build(img, label):
    kp = P / (label + '-Image.gz-dtb'); kp.write_bytes(gzip.compress(img, mtime=0) + dtb)
    newargs = list(args); newargs[newargs.index('--kernel') + 1] = str(kp)
    assert m.normalize_args(newargs) == m.normalize_args(args)
    body = P / (label + '-body.img')
    m.call(sys.executable, m.PACK / 'mkbootimg.py', *newargs, '--output', body)
    b = bytearray(body.read_bytes()); b[28:32] = old[28:32]   # retained second-load address bytes
    assert len(b) < m.SIZE
    return bytes(b) + bytes(m.SIZE - len(b))


# 1) Method check: the installed boot image is reproduced exactly from the installed prefix Image.
assert build(prior, 'reproduce-installed') == old
# 2) Candidate.
boot = build(image, 'candidate')
after = m.layout(boot)
a = bytearray(old[:before['header_size']]); c = bytearray(boot[:after['header_size']])
diff_offsets = [i for i in range(before['header_size']) if a[i] != c[i]]
for s, e in [(8, 12), (576, 608)]:
    a[s:e] = c[s:e] = bytes(e - s)
assert a == c, 'only kernel_size and legacy SHA1 id may differ in the header'
assert boot[after['ramdisk_offset']:after['ramdisk_offset'] + after['ramdisk_size']] == ramdisk
dest = A / 'boot-pm-late-noirq.img'; dest.write_bytes(boot)
rt = m.unpack(dest, P / 'candidate-unpacked')
assert m.normalize_args(rt) == m.normalize_args(args)
rtimage, rtdtb, _ = m.split_payload((P / 'candidate-unpacked/kernel').read_bytes(), m.sha(image))
assert rtimage == image and rtdtb == dtb and (P / 'candidate-unpacked/ramdisk').read_bytes() == ramdisk
target = P / 'candidate-roundtrip.img'; m.call(sys.executable, m.PACK / 'mkbootimg.py', *rt, '--output', target)
rb = bytearray(target.read_bytes()); rb[28:32] = boot[28:32]
assert bytes(rb) + bytes(m.SIZE - len(rb)) == boot
shutil.copyfile(K / 'Image', A / 'Image')
for f in P.glob('*-body.img'): f.unlink()
target.unlink()
report = {'passed': True, 'flashed': False, 'phone_operations': False, 'staged': False,
          'source_scope': 'Default-off ordinary + late/noirq PM callback-prefix diagnostic (a6l_prefix_late_noirq)',
          'installed_boot_sha256': INSTALLED_BOOT_SHA, 'boot_sha256': m.sha(boot), 'boot_bytes': len(boot),
          'Image_sha256': m.sha(image), 'Image_bytes': len(image), 'installed_Image_sha256': PRIOR_IMAGE_SHA,
          'dtb_sha256': m.sha(dtb), 'ramdisk_sha256': m.sha(ramdisk), 'cmdline': args[args.index('--cmdline') + 1],
          'method_reproduces_installed_boot_exactly': True, 'unpacked_arguments_unchanged': True,
          'dtb_unchanged': True, 'ramdisk_unchanged': True, 'cmdline_unchanged': True,
          'header_byte_offsets_changed': diff_offsets, 'header_changes_only': ['kernel_size (8..11)', 'legacy SHA1 id (576..607)'],
          'before_layout': before, 'after_layout': after, 'roundtrip_exact': True,
          'unpack_args': args,
          'tools': {x.name: m.sha(x.read_bytes()) for x in [m.PACK / 'mkbootimg.py', m.PACK / 'unpack_bootimg.py', helper]}}
(A / 'boot-report.json').write_text(json.dumps(report, indent=2) + '\n')
print(json.dumps({k: v for k, v in report.items() if k not in ('before_layout', 'after_layout', 'unpack_args')}, indent=2))
