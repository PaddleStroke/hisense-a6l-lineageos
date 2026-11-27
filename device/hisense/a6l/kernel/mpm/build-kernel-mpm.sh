#!/usr/bin/env bash
# A6L (27 Nov 2026): the installed kernel (Image 884deae2) relinked with CONFIG_QCOM_MPM=y: the MPM wake-up controller
# built in, with a6l-mpm-wake-log.patch and a6l-mpm-system-pd-consumer.patch (same directory), and the RPM clock driver,
# the clock core, the RPM interconnect driver and the RPM power-domain driver rebuilt with the four patches of
# ../rpmcc (sleep-set hand-off, sleep-set report, bus requests in the active set only). The result is the Image
# that tools/Prepare-RomV2Boot.py takes with A6L_INSTALLED_KERNEL_VARIANT=mpm (its hash is pinned there; the link is
# not byte-reproducible, so a rebuild needs that pin updated and test/qemu-mpm-test.py run again).
#
# WSL, root. The installed objects and the shared kernel source are NOT modified: both are covered by an overlayfs
# inside a private mount namespace, at their own paths, so kbuild sees the same directories and rebuilds only what the
# config change touches. Everything written lands in $W/out-upper and $W/src-upper; the audit below lists it.
# Existing objects are reused on purpose: they carry the late/noirq + USB source overlays of the 14 Oct build, which
# are not in the source tree at rest. Nothing is flashed.
set -euo pipefail
VMA=/home/a6l/idn-vma-20261014; OUT=$VMA/out
SRC=/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source
BASE=/home/a6l/kernel/a6l-baseline-7.2
W=/home/a6l/sleep-wake-20261124/kernel-mpm
R=/mnt/c/Users/Pierre/Desktop/A6L; RD=$R/firmware/extracted/sleep-wake-20261124
LLVM_DIR=/home/a6l/android/a6l-lineage24/prebuilts/clang/host/linux-x86/clang-r584948/bin
[ "$(id -u)" = 0 ] || { echo "run as root"; exit 1; }
if [ "${1:-}" != inside ]; then
  [ "$(sha256sum < $OUT/arch/arm64/boot/Image | cut -c1-8)" = 884deae2 ] || { echo "installed Image is not 884deae2"; exit 1; }
  if mountpoint -q $OUT || mountpoint -q $SRC; then echo "an overlay is already mounted"; exit 1; fi
  rm -rf $W; mkdir -p $W/out-upper $W/out-work $W/src-upper $W/src-work $W/result
  exec 9< /home/a6l/pm-retention-work/kernel-source-exclusive.lock; flock -n 9 || { echo "kernel source is locked by another build"; exit 1; }
  exec unshare -m --propagation private bash "$0" inside
fi
# the installed objects of the three core files patched below, kept aside for the "same source" check
SLEEPSET_OBJS="drivers/clk/clk.o drivers/interconnect/qcom/icc-rpm.o drivers/pmdomain/qcom/rpmpd.o"
mkdir -p $W/result/orig; for o in $SLEEPSET_OBJS; do cp $OUT/$o $W/result/orig/$(basename $o); done
mount -t overlay overlay -o lowerdir=$OUT,upperdir=$W/out-upper,workdir=$W/out-work $OUT
mount -t overlay overlay -o lowerdir=$SRC,upperdir=$W/src-upper,workdir=$W/src-work $SRC
cmp $BASE/drivers/irqchip/irq-qcom-mpm.c $SRC/drivers/irqchip/irq-qcom-mpm.c
tr -d '\r' < $R/device/hisense/a6l/kernel/mpm/a6l-mpm-wake-log.patch | patch -s --no-backup-if-mismatch $SRC/drivers/irqchip/irq-qcom-mpm.c
tr -d '\r' < $R/device/hisense/a6l/kernel/mpm/a6l-mpm-system-pd-consumer.patch | patch -s --no-backup-if-mismatch $SRC/drivers/irqchip/irq-qcom-mpm.c
grep -c -E 'A6L_MPM|a6l_mpm_pd_notifier' $SRC/drivers/irqchip/irq-qcom-mpm.c | sed 's/^/A6L lines in the driver source: /'
# RPM clock driver: sleep-set hand-off votes of unused clocks dropped, sleep-set log line at suspend (27 Nov 2026).
# clk-smd-rpm.c is not one of the files the 14 Oct source overlays touched, so its object can be rebuilt from the tree.
tr -d '\r' < $R/device/hisense/a6l/kernel/rpmcc/a6l-rpmcc-sleep-handoff.patch | patch -s --no-backup-if-mismatch $SRC/drivers/clk/qcom/clk-smd-rpm.c
grep -c -E 'A6L_RPMCC|A6L_SLEEPSET' $SRC/drivers/clk/qcom/clk-smd-rpm.c | sed 's/^/A6L_RPMCC and A6L_SLEEPSET lines in the clock driver source: /'
export LOCALVERSION=+ KBUILD_BUILD_USER=a6l KBUILD_BUILD_HOST=a6l-build KBUILD_BUILD_TIMESTAMP='2026-09-30 00:00:00 UTC' KBUILD_BUILD_VERSION=3
export PATH=$LLVM_DIR:$PATH   # the 14 Oct build called "clang" through PATH with LLVM=1; any other spelling recompiles the tree
mk() { make -C $SRC O=$OUT ARCH=arm64 LLVM=1 "$@"; }
# Sleep-set report and bus sleep-set fix (27 Nov 2026, v19): ../rpmcc/a6l-clk-holders.patch (clk.c),
# a6l-icc-rpm-sleep-set.patch (icc-rpm.c) and a6l-rpmpd-report.patch (rpmpd.c). These are core files: before they are
# patched, each is recompiled UNCHANGED and its object must come out byte-identical to the installed one. That proves
# the installed object was built from the source at rest (and not from one of the 14 Oct source overlays), so that
# rebuilding it loses nothing.
for o in $SLEEPSET_OBJS; do touch $SRC/${o%.o}.c; done
mk $SLEEPSET_OBJS > $W/result/same-source.log 2>&1 || { tail -20 $W/result/same-source.log; echo "unchanged rebuild failed"; exit 1; }
for o in $SLEEPSET_OBJS; do
  cmp $OUT/$o $W/result/orig/$(basename $o) || { echo "$o: the installed object does not come from the source at rest"; exit 1; }
  [ -f $W/out-upper/$o ] || { echo "$o was not rebuilt by the same-source check"; exit 1; }
done
echo "same-source check: clk.o, icc-rpm.o and rpmpd.o rebuilt unchanged are byte-identical to the installed objects"
for q in a6l-clk-holders.patch:drivers/clk/clk.c a6l-icc-rpm-sleep-set.patch:drivers/interconnect/qcom/icc-rpm.c a6l-rpmpd-report.patch:drivers/pmdomain/qcom/rpmpd.c; do
  tr -d '\r' < $R/device/hisense/a6l/kernel/rpmcc/${q%%:*} | patch -s --no-backup-if-mismatch $SRC/${q##*:}
done
grep -c 'a6l_' $SRC/drivers/clk/clk.c $SRC/drivers/interconnect/qcom/icc-rpm.c $SRC/drivers/pmdomain/qcom/rpmpd.c | sed "s|$SRC/||"
cp $OUT/.config $W/result/config.before; cp $OUT/include/config/kernel.release $W/result/kernel.release.before
cp $OUT/vmlinux.symvers $W/result/vmlinux.symvers.before; cp $OUT/include/generated/utsversion.h $W/result/utsversion.before
$SRC/scripts/config --file $OUT/.config -e QCOM_MPM
mk olddefconfig > $W/result/olddefconfig.log 2>&1 || { tail -20 $W/result/olddefconfig.log; exit 1; }
echo "--- config delta"; diff $W/result/config.before $OUT/.config || true
[ "$(diff $W/result/config.before $OUT/.config | grep -c '^[<>]')" = 2 ] || { echo "config delta is not just QCOM_MPM"; exit 1; }
grep -q '^CONFIG_QCOM_MPM=y$' $OUT/.config
mk include/config/kernel.release > /dev/null 2>&1
cmp $OUT/include/config/kernel.release $W/result/kernel.release.before || { echo "kernel release changed"; exit 1; }
# build, with a guard: a relink should compile a handful of objects, not the tree
( mk -j"${A6L_KERNEL_JOBS:-4}" Image > $W/result/build.log 2>&1; echo $? > $W/result/build.rc ) &
while [ ! -f $W/result/build.rc ]; do
  sleep 10; n=$(find $W/out-upper -name '*.o' | wc -l)
  if [ "$n" -gt 150 ]; then echo "GUARD: $n objects rebuilt, stopping"; pkill -P $$ -f "make -C $SRC" || true; pkill -f "O=$OUT" || true; sleep 3
    find $W/out-upper -name '*.o' | head -30; exit 1; fi
done
[ "$(cat $W/result/build.rc)" = 0 ] || { tail -40 $W/result/build.log; echo "kernel build failed"; exit 1; }
if grep -n -i -E 'warning|error' $W/result/build.log | grep -v -E 'Werror|-Wno-error' | head -20 | grep .; then echo "warnings in build.log"; exit 1; fi
echo "--- objects rebuilt"; ( cd $W/out-upper && find . -name '*.o' | sort ) | tee $W/result/objects-rebuilt.txt | head -60
echo "--- other files written: $(cd $W/out-upper && find . -type f ! -name '*.o' ! -name '*.cmd' | wc -l)"
( cd $W/out-upper && find . -type f ! -name '*.o' ! -name '.*.cmd' | sort ) > $W/result/files-written.txt; head -70 $W/result/files-written.txt
echo "--- source files written"; ( cd $W/src-upper && find . -type f | sort )
# identity checks
cmp $OUT/include/config/kernel.release $W/result/kernel.release.before
cmp $OUT/include/generated/utsversion.h $W/result/utsversion.before && echo "uts version unchanged"
if cmp -s $OUT/vmlinux.symvers $W/result/vmlinux.symvers.before; then echo "vmlinux.symvers: identical (every export CRC unchanged)"
else echo "vmlinux.symvers differs:"; diff <(sort $W/result/vmlinux.symvers.before) <(sort $OUT/vmlinux.symvers) | head -20; exit 1; fi
I=$OUT/arch/arm64/boot/Image
strings $I > $W/result/image-strings.txt
grep -m1 "7.2.3-a6l-probe+ SMP preempt mod_unload" $W/result/image-strings.txt || { echo "vermagic string not found"; exit 1; }
grep -c "A6L_MPM" $W/result/image-strings.txt | sed 's/^/A6L_MPM strings in the Image: /'
grep -E " (qcom_mpm_driver|qcom_mpm_init|mpm_pd_power_off|qcom_mpm_handler)$" $OUT/System.map | head -6
grep -c . $OUT/System.map | sed 's/^/System.map symbols: /'
cp $I $W/result/Image; cp $OUT/.config $W/result/config; cp $OUT/System.map $W/result/System.map; cp $OUT/vmlinux.symvers $W/result/vmlinux.symvers
rm -f $W/result/image-strings.txt; chown -R a6l:a6l $W/result
sha256sum $W/result/Image $W/result/config | tee $W/result/SHA256SUMS
ls -la $W/result/Image; du -sh $W/out-upper | cut -f1 | sed 's/^/out-upper: /'
cp $W/result/SHA256SUMS $RD/kernel-mpm-SHA256SUMS; cp $W/result/objects-rebuilt.txt $RD/kernel-mpm-objects-rebuilt.txt; cp $W/result/files-written.txt $RD/kernel-mpm-files-written.txt
echo KERNEL_MPM_OK
