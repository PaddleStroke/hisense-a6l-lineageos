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
# hfi3b replaces the hfi3 patch: per-capability fill + diagnostics (apply_hfi3b.py); the patch file is generated
rm -rf $W/a $W/b; cp -r $W/venus $W/a
python3 $T/apply_hfi3b.py $W/venus && python3 $T/apply_hfi3c.py $W/venus && python3 $T/apply_hfi3d.py $W/venus && python3 $T/apply_hfi3e.py $W/venus && python3 $T/apply_hfi3f.py $W/venus && python3 $T/apply_prod.py $W/venus && python3 $T/apply_cold.py $W/venus && python3 $T/apply_prod3.py $W/venus && python3 $T/apply_dec.py $W/venus && python3 $T/apply_prod5.py $W/venus && python3 $T/apply_prod5b.py $W/venus && python3 $T/apply_prod5c.py $W/venus && python3 $T/apply_prod5d.py $W/venus && python3 $T/apply_prod5e.py $W/venus
cp -r $W/venus $W/b; ( cd $W && diff -ru a b > $T/0015-venus-a6l-sdm660-hfi3-prod5e-dataoffset-hevc-trace.patch || true ); rm -rf $W/a $W/b
sed 's/\$(CONFIG_VIDEO_QCOM_VENUS)/m/' $W/venus/Makefile > $W/venus/Kbuild; rm $W/venus/Makefile
unshare -m --propagation private bash -c "
set -e
mount -t overlay overlay -o lowerdir=/home/a6l/kernel,upperdir=$W/ovl/upper,workdir=$W/ovl/work $W/ovl/merged
mount --bind $W/ovl/merged /home/a6l/kernel
export PATH=$CL:\$PATH KBUILD_BUILD_USER=a6l KBUILD_BUILD_HOST=a6l-build PYTHONDONTWRITEBYTECODE=1
LOCALVERSION=+ make -C $K O=$O ARCH=arm64 LLVM=1 M=$W/venus modules -j8
" > $W/build.log 2>&1 || { tail -30 $W/build.log; exit 1; }
mkdir -p $T/out-prod5e
for m in venus-core venus-enc venus-dec; do $CL/llvm-strip --strip-debug -o $W/$m.ko $W/venus/$m.ko; cp $W/$m.ko $T/out-prod5e/$m.ko; done
echo "overlay upper (writes the build attempted under /home/a6l/kernel):"; find $W/ovl/upper -type f | head
grep -i -E "warning|error" $W/build.log | head || true
( cd $T/out-prod5e && sha256sum *.ko )
