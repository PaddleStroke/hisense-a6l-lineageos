#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Build the source-maintained charger, touchscreen, and proximity modules.
# Usage: build-rom-runtime-modules.sh v67|r5 <output directory>
set -euo pipefail
R=$(cd "$(dirname "$0")/.." && pwd)
D=$R/device/hisense/a6l/kernel
K=${A6L_KERNEL_ROOT:-/home/a6l/kernel}
LLVM_DIR=${A6L_KERNEL_LLVM_DIR:-/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin}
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
    *) echo "usage: $0 v67|r5 <output directory>" >&2; exit 2 ;;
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
for name in qcom_smbx-a6l-fcc-jeita qcom_smbx-a6l-hvdcp; do
    tr -d '\r' < "$D/power/smbx/$name.patch" |
        patch -s --no-backup-if-mismatch "$work/qcom_smbx.c"
done
for name in a6l-edt-ft5x06-ft8719-tddi a6l-edt-ft5x06-ft8719-charger-mode; do
    tr -d '\r' < "$D/$name.patch" |
        patch -s --no-backup-if-mismatch "$work/edt-ft5x06.c"
done
printf 'obj-m := qcom_smbx.o edt-ft5x06.o stk3338_a6l.o\n' > "$work/Kbuild"
make -C "$objects" -j"${A6L_KERNEL_JOBS:-3}" M="$work" ARCH=arm64 LLVM="$LLVM_DIR/" W=1 modules
mkdir -p "$out"
for name in qcom_smbx edt-ft5x06 stk3338_a6l; do
    "$LLVM_DIR/llvm-strip" --strip-debug -o "$out/$name.ko" "$work/$name.ko"
done
(cd "$out" && sha256sum qcom_smbx.ko edt-ft5x06.ko stk3338_a6l.ko > SHA256SUMS)
