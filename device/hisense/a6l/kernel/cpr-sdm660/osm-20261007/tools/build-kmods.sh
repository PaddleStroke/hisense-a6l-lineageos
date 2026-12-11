#!/usr/bin/env bash
# A6L cpufreq-20261007: build a6l_cpuclk_diag.ko, a6l_cpr3.ko (cpr3 + cpr-common) and a6l_cpufreq_osm.ko out of tree
# against the ROM r5 kernel build (same recipe as venus-impl-20261006/kmod/build-venus-kmod.sh:
# LOCALVERSION=+ make -C a6l-rom-r5-src O=out-a6l-rom-r5 ARCH=arm64 LLVM=1 M=<copy>).
# /home/a6l/kernel is mounted read-only-underneath an overlay in a private mount namespace: nothing there changes
# (the overlay upper dir is listed at the end; it must be empty or contain only build bookkeeping).
set -euo pipefail
X=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/cpufreq-20261007
W=/home/a6l/cpufreq-work-20261007
K=/home/a6l/kernel/a6l-rom-r5-src; O=/home/a6l/kernel/out-a6l-rom-r5
CL=/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin
python3 $X/tools/patch-cpr3.py
python3 $X/tools/patch-osm.py
rm -rf $W/src $W/ovl; mkdir -p $W/src $W/ovl/upper $W/ovl/work $W/ovl/merged
cp -r $X/kmod/diag $X/kmod/cpr3 $X/kmod/osm $W/src/
echo 'obj-m += a6l_cpuclk_diag.o' > $W/src/diag/Kbuild
printf 'obj-m += a6l_cpr3.o\na6l_cpr3-y := cpr3.o cpr-common.o\nccflags-y += -I$(src)\n' > $W/src/cpr3/Kbuild
printf 'obj-m += a6l_cpufreq_osm.o\na6l_cpufreq_osm-y := a6l-cpufreq-osm.o\nccflags-y += -I$(src)\n' > $W/src/osm/Kbuild
# cpr-common.c has its own MODULE_* lines; in the combined module keep only one license/description
sed -i -e '/^MODULE_LICENSE/d' -e '/^MODULE_DESCRIPTION/d' -e '/^MODULE_AUTHOR/d' $W/src/cpr3/cpr-common.c
unshare -m --propagation private bash -c "
set -e
mount -t overlay overlay -o lowerdir=/home/a6l/kernel,upperdir=$W/ovl/upper,workdir=$W/ovl/work $W/ovl/merged
mount --bind $W/ovl/merged /home/a6l/kernel
export PATH=$CL:\$PATH KBUILD_BUILD_USER=a6l KBUILD_BUILD_HOST=a6l-build PYTHONDONTWRITEBYTECODE=1
for m in diag cpr3 osm; do
  EXS=; [ \$m = osm ] && EXS=KBUILD_EXTRA_SYMBOLS=$W/src/cpr3/Module.symvers
  LOCALVERSION=+ make -C $K O=$O ARCH=arm64 LLVM=1 W=1 M=$W/src/\$m \$EXS modules -j8 > $W/build-\$m.log 2>&1 || { tail -40 $W/build-\$m.log; exit 1; }
done
" || { echo A6L_CPUFREQ_KMOD_BUILD_FAIL; exit 1; }
mkdir -p $X/modules
for m in diag/a6l_cpuclk_diag cpr3/a6l_cpr3 osm/a6l_cpufreq_osm; do
  $CL/llvm-strip --strip-debug -o $X/modules/${m#*/}.ko $W/src/$m.ko
done
echo "warnings:"; grep -h -E "warning:|error:" $W/build-*.log | sort -u | head -40 || true
echo "overlay upper (writes the build attempted under /home/a6l/kernel):"; find $W/ovl/upper -type f | head -20
cp $W/src/cpr3/Module.symvers $X/modules/a6l_cpr3.symvers
( cd $X/modules && sha256sum *.ko )
echo A6L_CPUFREQ_KMOD_BUILD_PASS
