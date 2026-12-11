#!/usr/bin/env bash
# audio-silent-20261008 fix: LPI pad-config restore after system suspend. WSL only, no phone.
# Builds pinctrl-lpass-lpi.ko + pinctrl-sdm660-lpass-lpi.ko out-of-tree (W=1) against out-a6l-rom-r5, twice:
#   base    = the unmodified r5 sources (must reproduce the staged prebuilt .text/.rodata byte for byte = toolchain parity)
#   patched = src/patched (shadow + resume restore)
# then strips debug info like the staged set, checks vermagic and every import CRC (kernel-r5 Module.symvers, plus the
# pair's own exports), and writes modules/ + SHA256SUMS.
set -euo pipefail
F=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/audio-silent-20261008/fix
SRC=/home/a6l/kernel/a6l-rom-r5-src; OUT=/home/a6l/kernel/out-a6l-rom-r5
K5=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/kernel-r5-20260930
W=/home/a6l/kernel/lpi-resume-20261008
L=/home/a6l/android/a6l-lineage24; export PATH=$L/prebuilts/clang/host/linux-x86/clang-r584948/bin:$PATH
export LOCALVERSION=+
VERMAGIC="7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64"
rm -rf $W; mkdir -p $W
for v in base patched; do
  # sources under drivers/pinctrl/qcom of the M= dir: __FILE__ (WARN_ON strings in .rodata) then equals the in-tree build
  d=$W/$v; q=$d/drivers/pinctrl/qcom; mkdir -p $q
  cp $SRC/drivers/pinctrl/core.h $SRC/drivers/pinctrl/pinctrl-utils.h $d/drivers/pinctrl/   # "../core.h", "../pinctrl-utils.h"
  if [ $v = base ]; then s=$SRC/drivers/pinctrl/qcom; else s=$F/src/patched/qcom; fi
  cp $s/pinctrl-lpass-lpi.c $s/pinctrl-lpass-lpi.h $s/pinctrl-sdm660-lpass-lpi.c $q/
  printf 'obj-m := drivers/pinctrl/qcom/pinctrl-lpass-lpi.o drivers/pinctrl/qcom/pinctrl-sdm660-lpass-lpi.o\n' > $d/Kbuild
  make -C $SRC O=$OUT ARCH=arm64 LLVM=1 W=1 M=$d -j8 modules > $d/build.log 2>&1 || { tail -30 $d/build.log; echo "A6L_LPI_BUILD_FAIL $v"; exit 3; }
  n=$(grep -c 'warning:' $d/build.log || true); echo "$v: W=1 warnings: $n"; [ "$n" = 0 ] || { grep 'warning:' $d/build.log; exit 3; }
  for m in pinctrl-lpass-lpi pinctrl-sdm660-lpass-lpi; do
    llvm-strip --strip-debug -o $d/$m.stripped.ko $q/$m.ko
    [ "$(modinfo -F vermagic $d/$m.stripped.ko)" = "$VERMAGIC" ] || { echo "VERMAGIC $v $m: $(modinfo -F vermagic $d/$m.stripped.ko)"; exit 4; }
  done
done
# toolchain parity: the base build must equal the staged prebuilt in code and data
for m in pinctrl-lpass-lpi pinctrl-sdm660-lpass-lpi; do
  for s in $(llvm-readelf -S -W $K5/modules/$m.ko | sed -n 's/^ *\[ *[0-9]*\] \([^ ]*\) .* A[A-Z]* .*/\1/p' | grep -v -E '^(\.modinfo|\.note\.gnu\.build-id)$'); do
    a=$(llvm-objcopy --dump-section=$s=$W/sec.a $W/base/$m.stripped.ko $W/tmp.o && sha256sum < $W/sec.a | cut -c1-16)
    b=$(llvm-objcopy --dump-section=$s=$W/sec.b $K5/modules/$m.ko $W/tmp.o && sha256sum < $W/sec.b | cut -c1-16)
    [ "$a" = "$b" ] && echo "parity $m $s OK ($a)" || { echo "PARITY FAIL $m $s base=$a prebuilt=$b"; exit 5; }
  done
done
# import CRCs: kernel-r5 Module.symvers + the exports of the patched pair (lpi_pinctrl_* from pinctrl-lpass-lpi)
python3 - $W/patched/Module.symvers $K5/Module.symvers $W/patched/pinctrl-lpass-lpi.stripped.ko $W/patched/pinctrl-sdm660-lpass-lpi.stripped.ko <<'PY'
import sys, struct
own = {l.split('\t')[1]: int(l.split('\t')[0], 16) for l in open(sys.argv[1])}
sym = {l.split('\t')[1]: int(l.split('\t')[0], 16) for l in open(sys.argv[2])}
bad = 0
for p in sys.argv[3:]:
    ko = open(p, 'rb').read()
    e_shoff, = struct.unpack_from('<Q', ko, 0x28); e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', ko, 0x3a)
    secs = [struct.unpack_from('<IIQQQQIIQQ', ko, e_shoff + i * e_shentsize) for i in range(e_shnum)]
    stroff = secs[e_shstrndx][4]
    def name(s): o = stroff + s[0]; return ko[o:ko.index(b'\0', o)].decode()
    v = [s for s in secs if name(s) == '__versions'][0]
    n = 0
    for i in range(0, v[5], 64):
        crc, = struct.unpack_from('<Q', ko, v[4] + i); nm = ko[v[4] + i + 8: v[4] + i + 64].split(b'\0')[0].decode(); n += 1
        ref = sym.get(nm, own.get(nm))
        if ref is None or ref != crc: print('CRC MISMATCH', p.split('/')[-1], nm, hex(crc), ref); bad += 1
    print(f'{p.split("/")[-1]}: {n} imports, {bad} mismatches')
print('own exports:', ' '.join(sorted(own)))
sys.exit(1 if bad else 0)
PY
# the exports the rest of the staged set imports from pinctrl-lpass-lpi must keep their CRCs
for s in lpi_pinctrl_probe lpi_pinctrl_remove; do
  a=$(awk -v s=$s '$2==s{print $1}' $W/patched/Module.symvers); echo "export $s $a"; done
mkdir -p $F/modules
for m in pinctrl-lpass-lpi pinctrl-sdm660-lpass-lpi; do cp $W/patched/$m.stripped.ko $F/modules/$m.ko; done
cp $W/base/build.log $F/build-base.log; cp $W/patched/build.log $F/build-patched.log
# the patch (applies with -p1 to a6l-rom-r5-src on top of the in-tree a6l ter_mi2s change)
P=$W/patch; rm -rf $P; mkdir -p $P/a/drivers/pinctrl/qcom $P/b/drivers/pinctrl/qcom
cp $SRC/drivers/pinctrl/qcom/pinctrl-lpass-lpi.[ch] $SRC/drivers/pinctrl/qcom/pinctrl-sdm660-lpass-lpi.c $P/a/drivers/pinctrl/qcom/
cp $F/src/patched/qcom/pinctrl-lpass-lpi.[ch] $F/src/patched/qcom/pinctrl-sdm660-lpass-lpi.c $P/b/drivers/pinctrl/qcom/
(cd $P && { diff -u a/drivers/pinctrl/qcom/pinctrl-lpass-lpi.h b/drivers/pinctrl/qcom/pinctrl-lpass-lpi.h || true
           diff -u a/drivers/pinctrl/qcom/pinctrl-lpass-lpi.c b/drivers/pinctrl/qcom/pinctrl-lpass-lpi.c || true
           diff -u a/drivers/pinctrl/qcom/pinctrl-sdm660-lpass-lpi.c b/drivers/pinctrl/qcom/pinctrl-sdm660-lpass-lpi.c || true; } \
  | sed -E 's/^(\+\+\+|---) ([^\t]*)\t.*/\1 \2/' > $F/a6l-lpi-resume-restore.patch)
(cd $SRC && patch -p1 --dry-run -s < $F/a6l-lpi-resume-restore.patch) && echo "patch dry-run on a6l-rom-r5-src OK"
(cd $F && sha256sum modules/pinctrl-lpass-lpi.ko modules/pinctrl-sdm660-lpass-lpi.ko a6l-lpi-resume-restore.patch \
   src/patched/qcom/pinctrl-lpass-lpi.c src/patched/qcom/pinctrl-lpass-lpi.h src/patched/qcom/pinctrl-sdm660-lpass-lpi.c \
   lpi-restore-test.sh lpi-restore-test2.sh qcom_stats.ko build.sh 2>/dev/null > SHA256SUMS || true; cat SHA256SUMS)
echo A6L_LPI_BUILD_PASS
