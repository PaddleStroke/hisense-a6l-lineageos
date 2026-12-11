#!/usr/bin/env bash
# Rebuild venus-core/enc/dec for the r5 ROM kernel (out-a6l-rom-r5, same recipe as tools/build-fastcharge-rom.sh:
# LOCALVERSION=+ make -C a6l-rom-r5-src O=out-a6l-rom-r5 ARCH=arm64 LLVM=1 M=<copy>) with the A6L HFI3 caps patch.
# /home/a6l/kernel is mounted read-only-underneath an overlay in a private mount namespace, so nothing there changes.
set -euo pipefail
T=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/venus-impl-20261006/kmod
W=/home/a6l/venus-impl-work-20261006/kmod
K=/home/a6l/kernel/a6l-rom-r5-src; O=/home/a6l/kernel/out-a6l-rom-r5
CL=/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin
rm -rf $W/venus; mkdir -p $W/ovl/upper $W/ovl/work $W/ovl/merged
cp -r $K/drivers/media/platform/qcom/venus $W/venus
( cd $W/venus && tr -d '\r' < $T/0001-venus-hfi3-fill-missing-capabilities.patch | patch -p1 --no-backup-if-mismatch )
sed 's/\$(CONFIG_VIDEO_QCOM_VENUS)/m/' $W/venus/Makefile > $W/venus/Kbuild; rm $W/venus/Makefile
unshare -m --propagation private bash -c "
set -e
mount -t overlay overlay -o lowerdir=/home/a6l/kernel,upperdir=$W/ovl/upper,workdir=$W/ovl/work $W/ovl/merged
mount --bind $W/ovl/merged /home/a6l/kernel
export PATH=$CL:\$PATH KBUILD_BUILD_USER=a6l KBUILD_BUILD_HOST=a6l-build PYTHONDONTWRITEBYTECODE=1
LOCALVERSION=+ make -C $K O=$O ARCH=arm64 LLVM=1 M=$W/venus modules -j8
" > $W/build.log 2>&1 || { tail -30 $W/build.log; exit 1; }
mkdir -p $T/out
for m in venus-core venus-enc venus-dec; do $CL/llvm-strip --strip-debug -o $W/$m.ko $W/venus/$m.ko; cp $W/$m.ko $T/out/$m.ko; done
echo "overlay upper (writes the build attempted under /home/a6l/kernel):"; find $W/ovl/upper -type f | head
grep -i -E "warning|error" $W/build.log | head
( cd $T/out && sha256sum *.ko )
