#!/usr/bin/env bash
# Release prebuilts for BoardConfig-release.mk (release-prep, 27 Sep 2026). Called by tools/rom-v2-pipeline.sh prep when
# A6L_RELEASE=1, AFTER stage-rom-v2-prebuilts.sh (which recreates device/hisense/a6l/rom in the tree) and the V75 DT build.
# usage: stage-release-prebuilts.sh <dt-dir with rom-v2.dtb>
# Output (tree only): device/hisense/a6l/rom/release/prebuilt/{Image.gz-dtb, dtbo.img, recovery-modules/*.ko}
#
# review 20 Nov 2026: the recovery kernel and its modules now come from ONE kernel build, chosen by A6L_KERNEL (the same
# variable as the pipeline): v67 (default, unchanged files), r5, or installed (Image 884deae2 = boot ed338859, the kernel on
# the phone). Every recovery module is checked by tools/check-module-abi.py against that kernel: vermagic, every import
# CRC (MODVERSIONS), depends= inside the set. A module that fails is REFUSED (the script stops); before, only depends= was
# checked and the edt-ft5x06.ko of another build was copied in.
# What the recovery gets (installed kernel, from its .config and the module set):
#   built in: eMMC host core, DRM_SIMPLEDRM + SYSFB, gpio-keys (volume), pm8941-pwrkey/resin (power, volume down),
#             dwc3 + USB gadget configfs + FunctionFS (adb/sideload transport), ext4/f2fs/erofs/vfat;
#   modules : sdhci-msm (eMMC, REQUIRED), a6l_simplefb (registers the ABL splash framebuffer -> simpledrm card0 for minui),
#             edt-ft5x06 (FT8719 touch; the vendor-staged build of this kernel).
#   NOT in the recovery: msm DRM/DSI panel driver (screen output depends on the splash framebuffer the ABL leaves lit),
#             charger driver qcom_smbx (no charge control in recovery), modem/Wi-Fi/audio.
# None of this has booted on the phone. Without a working screen the AOSP recovery still installs an OTA unattended
# (stub UI when minui cannot open a display); see docs/port-status.md (20 Nov 2026).
set -euo pipefail
DT=$1
R=/mnt/c/Users/Pierre/Desktop/A6L; L=${A6L_TREE:-/home/a6l/android/a6l-lineage24}
P=$L/device/hisense/a6l/rom/release/prebuilt; VND=$L/device/hisense/a6l/rom/prebuilt/vendor/lib/modules
X=$R/firmware/extracted; V67=$X/phone-kernel-v67-candidate-20260919; V74=$X/recovery-v74-candidate-20260923
VMA=${A6L_INSTALLED_KERNEL_ROOT:-/home/a6l/idn-vma-20261014}
case "${A6L_KERNEL:-v67}" in
  v67) IMG=$V67/Image; IMG_SHA=0d7d2eb6692b0439a43306ce6f8e26b07334fe21897b8774f99317921fd5acf7
       SDHCI=$X/rom-v1-20260924/stage/ramdisk-modules/sdhci-msm.ko; SIMPLEFB=$V67/a6l_simplefb.ko; SYMVERS=
       VERMAGIC='7.2.3-a6l-probe+ SMP preempt mod_unload aarch64';;
  r5)  K5=$X/kernel-r5-20260930; IMG=$K5/Image; IMG_SHA=de4970b302c1dbb2efde2718f6abb79ff0811ca726d1b41e92a3669e2c465fd6
       SDHCI=$K5/ramdisk-modules/sdhci-msm.ko; SIMPLEFB=$K5/modules/a6l_simplefb.ko; SYMVERS=$K5/Module.symvers
       VERMAGIC='7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64';;
  installed)
       IMG=$VMA/out/arch/arm64/boot/Image; IMG_SHA=884deae2bf834296c994ab8f7c65f0be7b1d1e371fd3e2a117cffd4fe09c06fc
       # sleep (4 Dec 2026): A6L_INSTALLED_KERNEL_VARIANT=mpm (the pipeline's default for this kernel) = Image 662f91f1,
       # the same objects relinked with the MPM wake-up controller built in (kernel/mpm/build-kernel-mpm.sh). Its export
       # CRCs are identical, so the first-stage module, Module.symvers and the ABI check below are unchanged.
       case "${A6L_INSTALLED_KERNEL_VARIANT:-}" in
         "") ;;
         mpm) IMG=${A6L_MPM_KERNEL_IMAGE:-/home/a6l/sleep-wake-20261124/kernel-mpm/result/Image}; IMG_SHA=662f91f11c84e40a90e669b362946be3cab51b1d190650671c2711c63c9162ba;;
         *) echo "A6L_INSTALLED_KERNEL_VARIANT must be unset or mpm"; exit 2;;
       esac
       SDHCI=$VMA/modules/sdhci-msm.ko; SIMPLEFB=$VND/a6l_simplefb.ko; SYMVERS=$VMA/out/Module.symvers
       VERMAGIC='7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64'
       [ "$(sha256sum < $SDHCI | cut -c1-64)" = f50042c38b486d57a6c54e19bb5a5aec87d277e60a24adc7e394d8f1776958c8 ] ||
         { echo "installed first-stage sdhci-msm.ko hash mismatch ($SDHCI)"; exit 1; }
       [ "$(sha256sum < $SYMVERS | cut -c1-64)" = b572ea92b743bf08838abdbbadcf1cb909d98a634e24f7642cf3b6077f6a7c04 ] ||
         { echo "installed Module.symvers hash mismatch ($SYMVERS)"; exit 1; };;
  *) echo "A6L_KERNEL must be v67, r5 or installed"; exit 2;;
esac
[ "$(sha256sum < $IMG | cut -c1-64)" = $IMG_SHA ] || { echo "kernel Image hash mismatch ($IMG)"; exit 1; }
[ "$(fdtget $DT/rom-v2.dtb /chosen hisense,a6l-image)" = rom-v2 ] || { echo "not a rom-v2 DTB: $DT/rom-v2.dtb"; exit 1; }
# the DTB with the sleep overlays and the mpm kernel go together (as tools/Prepare-RomV2Boot.py)
MPM_DT=$(fdtget $DT/rom-v2.dtb /interrupt-controller-mpm compatible 2>/dev/null || true)
if [ "${A6L_KERNEL:-v67}" = installed ] && [ "${A6L_INSTALLED_KERNEL_VARIANT:-}" = mpm ]; then
  [ "$MPM_DT" = qcom,mpm ] || { echo "the mpm kernel needs the DTB with the sleep overlays ($DT/rom-v2.dtb has none)"; exit 1; }
else
  [ -z "$MPM_DT" ] || { echo "the DTB has the sleep overlays: they need A6L_KERNEL=installed A6L_INSTALLED_KERNEL_VARIANT=mpm"; exit 1; }
fi
rm -rf $P; mkdir -p $P/recovery-modules
python3 - $IMG $DT/rom-v2.dtb $P/Image.gz-dtb <<'PY'
import gzip, sys
k = open(sys.argv[1], 'rb').read(); d = open(sys.argv[2], 'rb').read()
open(sys.argv[3], 'wb').write(gzip.compress(k, mtime=0) + d)   # = Prepare-RomV2Boot.py payload
PY
cp $V74/recovery-dtbo.img $P/dtbo.img            # the ABL board-id selection table (425 B), embedded as recovery_dtbo
# recovery ramdisk modules: eMMC + splash-framebuffer DRM for minui + touch, all from the chosen kernel's build
cp $SDHCI $P/recovery-modules/sdhci-msm.ko
cp $SIMPLEFB $P/recovery-modules/a6l_simplefb.ko
[ -f $VND/edt-ft5x06.ko ] || { echo "no vendor-staged edt-ft5x06.ko in $VND (run stage-rom-v2-prebuilts.sh first)"; exit 1; }
cp $VND/edt-ft5x06.ko $P/recovery-modules/edt-ft5x06.ko
python3 $R/tools/check-module-abi.py --vermagic "$VERMAGIC" ${SYMVERS:+--symvers $SYMVERS} $P/recovery-modules/*.ko ||
  { echo "recovery modules do not match kernel ${A6L_KERNEL:-v67} ($IMG_SHA): refused"; rm -rf $P; exit 1; }
echo "recovery kernel ${A6L_KERNEL:-v67}${A6L_INSTALLED_KERNEL_VARIANT:+ ($A6L_INSTALLED_KERNEL_VARIANT)} Image ${IMG_SHA:0:16} DTB $(sha256sum < $DT/rom-v2.dtb | cut -c1-16)"
( cd $P && sha256sum Image.gz-dtb dtbo.img recovery-modules/*.ko ) | sed 's/^/keep /'
# recovery switch (10 Dec 2026, rom/release/release.mk, A6L_RECOVERY_SWITCH=1): the diagnostic recovery V75-usb, the image
# in the spare's recovery partition since 27 Sep (8ecb8e9e, docs/usbrec-20260926.md). The file is the whole 64 MiB
# partition; only its content goes into vendor (a whole number of 4 KiB blocks), the switch writes the zeroes itself and
# checks the result against diag.slot.sha256 = the hash of the whole partition.
if [ "${A6L_RECOVERY_SWITCH:-0}" = 1 ]; then
  mkdir -p $P/recovery-switch
  python3 - $X/recovery-v75usb-candidate-20260925/recovery-diagnostic-unsigned.img $P/recovery-switch <<'PY'
import hashlib, sys
WANT = '8ecb8e9e4c5289cfe63c23eb32b749178935a6588673cea3a1b1ebee3c94b304'; SIZE = 67108864; BS = 4096
b = open(sys.argv[1], 'rb').read()
if len(b) != SIZE or hashlib.sha256(b).hexdigest() != WANT:
    sys.exit('diagnostic recovery image is not V75-usb 8ecb8e9e (%s)' % sys.argv[1])
if b[:8] != b'ANDROID!':
    sys.exit('diagnostic recovery image has no boot header')
n = -(-len(b.rstrip(b'\0')) // BS) * BS
if any(b[n:]) or hashlib.sha256(b[:n] + bytes(SIZE - n)).hexdigest() != WANT:
    sys.exit('diagnostic recovery image: content + zeroes does not give the partition hash')
open(sys.argv[2] + '/diag.img', 'wb').write(b[:n])
open(sys.argv[2] + '/diag.slot.sha256', 'w', newline='\n').write(WANT + '\n')
print('recovery switch: diagnostic recovery V75-usb staged, %d bytes of content, partition hash %s' % (n, WANT[:16]))
PY
  ( cd $P && sha256sum recovery-switch/diag.img recovery-switch/diag.slot.sha256 ) | sed 's/^/keep /'
else
  echo "recovery switch: not staged (A6L_RECOVERY_SWITCH is not 1)"
fi
echo STAGE_RELEASE_PASS
