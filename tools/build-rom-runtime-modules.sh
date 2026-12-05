#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Build the source-maintained charger, touchscreen, and proximity modules.
# Usage: build-rom-runtime-modules.sh v67|r5|installed <output directory>
# installed (review 20 Nov 2026): against the kernel that is ON THE PHONE, boot ed338859 / Image 884deae2
# (CONFIG_ANON_VMA_NAME rebuild, objects /home/a6l/idn-vma-20261014/out, source pm-debug-kernel-20261004). Its export
# CRCs differ from out-a6l-rom-r5 (8326 changed), so r5 builds are refused by insmod there. This mode also rebuilds the
# other modules whose tracked sources carry review fixes: tmd3702 (suspend), ipa2_lite (skb leak, resume state),
# snd-soc-msm8916-analog (MBHC mic bias force), imx576_a6l (derived controls), a6l_cpufreq_osm (SEQ 32, row 0),
# qrtr (system wakeup for incoming call and SMS indications), snd-soc-msm8916-digital (MCLK on demand) and
# snd-soc-sm8250 (back-end wakeup source, bit clock released at shutdown): ADSP clock requests, 25 Nov 2026.
# (irq-qcom-mpm was built here as a module on 26 Nov 2026. As a module it cannot work, see
# kernel/a6l-mpm-system-sleep.dtso: since 27 Nov the MPM driver is built into the kernel.)
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
D=$R/device/hisense/a6l/kernel
K=${A6L_KERNEL_ROOT:-/home/a6l/kernel}
LLVM_DIR=${A6L_KERNEL_LLVM_DIR:-/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin}
VMA=${A6L_INSTALLED_KERNEL_ROOT:-/home/a6l/idn-vma-20261014}
names="qcom_smbx edt-ft5x06 stk3338_a6l a6l_sleepmeter"   # a6l_sleepmeter: sleep-current diagnostic (24 Nov 2026)
case "${1:-}" in
    v67)
        objects=$K/out-a6l-phone-v67
        cmp -s "$objects/.config" "$R/firmware/extracted/phone-kernel-v67-candidate-20260919/config" ||
            { echo "V67 objects differ from the retained boot kernel configuration" >&2; exit 1; }
        ;;
    r5)
        objects=$K/out-a6l-rom-r5
        cmp -s "$objects/Module.symvers" "$R/firmware/extracted/kernel-r5-20260930/Module.symvers" ||
            { echo "r5 objects differ from the retained boot kernel export ABI" >&2; exit 1; }
        ;;
    installed)
        objects=$VMA/out
        # vmlinux.symvers a7029848 / Module.symvers b572ea92 / Image 884deae2 = boot ed338859 (installed-modules-ed338859.sha256)
        printf '%s  %s\n' a7029848d9b08082cc4f2f59546c1b30c4ef8cedec0fe15d1ab800f23002dba3 "$objects/vmlinux.symvers" \
            b572ea92b743bf08838abdbbadcf1cb909d98a634e24f7642cf3b6077f6a7c04 "$objects/Module.symvers" |
            sha256sum -c --quiet - || { echo "installed-kernel objects differ from boot ed338859 (Image 884deae2)" >&2; exit 1; }
        names="$names tmd3702 ipa2_lite snd-soc-msm8916-analog imx576_a6l a6l_cpufreq_osm qrtr gt9769 snd-soc-msm8916-digital snd-soc-sm8250"
        ;;
    *) echo "usage: $0 v67|r5|installed <output directory>" >&2; exit 2 ;;
esac
out=${2:?output directory required}
base=$K/a6l-baseline-7.2
test -s "$objects/Module.symvers"
test -x "$LLVM_DIR/clang"
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
cp "$base/drivers/power/supply/qcom_smbx.c" "$work/"
cp "$base/drivers/input/touchscreen/edt-ft5x06.c" "$work/"
cp "$D/stk3338/stk3338_a6l.c" "$work/"
cp "$D/sleepmeter/a6l_sleepmeter.c" "$work/"
for name in qcom_smbx-a6l-fcc-jeita qcom_smbx-a6l-hvdcp qcom_smbx-a6l-boot-apsd qcom_smbx-a6l-usb-port qcom_smbx-a6l-plug-state qcom_smbx-a6l-charge-restart qcom_smbx-a6l-qc3-hold qcom_smbx-a6l-qc-awake; do
    tr -d '\r' < "$D/power/smbx/$name.patch" |
        patch -s --no-backup-if-mismatch "$work/qcom_smbx.c"
done
for name in a6l-edt-ft5x06-ft8719-tddi a6l-edt-ft5x06-ft8719-charger-mode a6l-edt-ft5x06-resume-async; do
    tr -d '\r' < "$D/$name.patch" |
        patch -s --no-backup-if-mismatch "$work/edt-ft5x06.c"
done
printf 'obj-m := qcom_smbx.o edt-ft5x06.o stk3338_a6l.o a6l_sleepmeter.o\n' > "$work/Kbuild"
make -C "$objects" -j"${A6L_KERNEL_JOBS:-3}" M="$work" ARCH=arm64 LLVM="$LLVM_DIR/" W=1 modules
if [ "$1" = installed ]; then
    # one M= directory per extra module, each with its own Kbuild (same flags as the installed VMA custom groups)
    mkdir -p "$work/tmd" "$work/ipa" "$work/mbhc" "$work/cam" "$work/osm" "$work/qrtr" "$work/dig" "$work/card/qdsp6"
    cp "$D/tmd3702/tmd3702.c" "$work/tmd/"
    printf 'obj-m := tmd3702.o\n' > "$work/tmd/Kbuild"
    cp "$D"/ipa/ipa2-lite/src/{Kbuild,ipa-hw.h,ipa-qmi.c,ipa.c,ipa.h} "$work/ipa/"
    cp "$base/sound/soc/codecs/msm8916-wcd-analog.c" "$work/mbhc/"
    tr -d '\r' < "$D/audfix/a6l-wcd-analog-mbhc-mic2-v75.patch" |
        patch -s --no-backup-if-mismatch "$work/mbhc/msm8916-wcd-analog.c"
    printf 'obj-m := snd-soc-msm8916-analog.o\nsnd-soc-msm8916-analog-y := msm8916-wcd-analog.o\n' > "$work/mbhc/Kbuild"
    cp "$D/camera/imx576_a6l.c" "$work/cam/"
    cp "$D/camera/gt9769.c" "$work/cam/"   # focus actuator: powered down across system suspend (24 Nov 2026)
    printf 'ccflags-y += -DCONFIG_V4L2_CCI_MODULE=1 -DCONFIG_V4L2_CCI_I2C_MODULE=1\nobj-m := imx576_a6l.o gt9769.o\n' > "$work/cam/Kbuild"
    # OSM source = firmware/extracted/cpufreq-20261007 (generated by its tools/patch-osm.py; gitignored payload dir)
    cp "$R"/firmware/extracted/cpufreq-20261007/kmod/osm/{a6l-cpufreq-osm.c,cpr.h} "$work/osm/"
    printf 'obj-m += a6l_cpufreq_osm.o\na6l_cpufreq_osm-y := a6l-cpufreq-osm.o\nccflags-y += -I$(src)\n' > "$work/osm/Kbuild"
    # qrtr.ko with the incoming call / SMS wakeup (24 Nov 2026); its exports are unchanged (qrtr-smd, qrtr-tun, ns users)
    cp "$base"/net/qrtr/{af_qrtr.c,ns.c,qrtr.h} "$work/qrtr/"
    tr -d '\r' < "$D/qrtr/a6l-qrtr-wake-voice-sms.patch" |
        patch -s --no-backup-if-mismatch "$work/qrtr/af_qrtr.c"
    printf 'obj-m := qrtr.o\nqrtr-y := af_qrtr.o ns.o\n' > "$work/qrtr/Kbuild"
    # ADSP clock requests (25 Nov 2026): the codec MCLK only while needed; the MI2S bit clock released at shutdown
    cp "$base/sound/soc/codecs/msm8916-wcd-digital.c" "$work/dig/"
    tr -d '\r' < "$D/audfix/a6l-wcd-digital-mclk-on-demand.patch" |
        patch -s --no-backup-if-mismatch "$work/dig/msm8916-wcd-digital.c"
    printf 'obj-m := snd-soc-msm8916-digital.o\nsnd-soc-msm8916-digital-y := msm8916-wcd-digital.o\n' > "$work/dig/Kbuild"
    cp "$base"/sound/soc/qcom/{sm8250.c,common.h,sdw.h,usb_offload_utils.h} "$work/card/"
    cp "$base/sound/soc/qcom/qdsp6/q6afe.h" "$work/card/qdsp6/"
    tr -d '\r' < "$D/audfix/a6l-sm8250-be-wakelock-bclk-release.patch" |
        patch -s --no-backup-if-mismatch "$work/card/sm8250.c"
    printf 'obj-m := snd-soc-sm8250.o\nsnd-soc-sm8250-y := sm8250.o\n' > "$work/card/Kbuild"
    # fuel gauge (1 Dec 2026): the percentage follows the gauge's battery SoC, not the monotonic SoC alone
    mkdir -p "$work/fg"
    cp "$base/drivers/power/supply/pmi8998_fg.c" "$work/fg/"
    tr -d '\r' < "$D/power/fg/pmi8998_fg-a6l-battery-soc.patch" |
        patch -s --no-backup-if-mismatch "$work/fg/pmi8998_fg.c"
    printf 'obj-m := pmi8998_fg.o\n' > "$work/fg/Kbuild"
    names="$names pmi8998_fg"
    for m in tmd ipa mbhc cam osm qrtr dig card fg; do
        extra=
        case $m in
            cam) extra="KBUILD_EXTRA_SYMBOLS=$VMA/custom/camfix2/Module.symvers" ;;   # v4l2-cci.ko (installed camfix2 group)
            osm) extra="KBUILD_EXTRA_SYMBOLS=$VMA/custom/cpr3/Module.symvers" ;;      # a6l_cpr3.ko (installed cpr3 group)
        esac
        make -C "$objects" -j"${A6L_KERNEL_JOBS:-3}" M="$work/$m" ARCH=arm64 LLVM="$LLVM_DIR/" W=1 $extra modules
        cp "$work/$m"/*.ko "$work/"
    done
    # venus (28 Nov 2026): a system suspend drops the sessions still open instead of being refused. Base = the sources
    # the installed venus modules were built from (VMA custom group: baseline + the venus-impl-20261006 series), checked
    # against kernel/venus/base-SHA256SUMS. The three modules share struct venus_core / venus_inst: built together.
    mkdir -p "$work/venus"
    tr -d '\r' < "$D/venus/base-SHA256SUMS" > "$work/venus.sums"
    (cd "$VMA/custom/venus" && sha256sum -c --quiet "$work/venus.sums") ||
        { echo "venus base sources differ from kernel/venus/base-SHA256SUMS" >&2; exit 1; }
    (cd "$VMA/custom/venus" && cp $(awk '{print $2}' "$work/venus.sums") "$work/venus/")
    tr -d '\r' < "$D/venus/a6l-venus-system-sleep-drops-sessions.patch" |
        patch -s -p1 --no-backup-if-mismatch -d "$work/venus"
    make -C "$objects" -j"${A6L_KERNEL_JOBS:-3}" M="$work/venus" ARCH=arm64 LLVM="$LLVM_DIR/" W=1 modules
    cp "$work/venus"/*.ko "$work/"
    names="$names venus-core venus-dec venus-enc"
fi
mkdir -p "$out"
for name in $names; do
    "$LLVM_DIR/llvm-strip" --strip-debug -o "$out/$name.ko" "$work/$name.ko"
done
(cd "$out" && sha256sum $(for name in $names; do printf '%s.ko ' "$name"; done) > SHA256SUMS)
