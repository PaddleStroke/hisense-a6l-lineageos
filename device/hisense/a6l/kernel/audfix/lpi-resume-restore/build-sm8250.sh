#!/usr/bin/env bash
# audio-silent-20261008 fix part 2 (round 15): snd-soc-sm8250.ko with the A6L back-end wakeup source. WSL only, no phone.
# Same method as build.sh: OOT W=1 against out-a6l-rom-r5 with the in-tree path layout (sound/soc/qcom/ under M=), a base
# build of the unmodified r5 sm8250.c that must equal the staged kernel-r5 module in every allocated section, vermagic,
# import CRCs vs kernel-r5 Module.symvers, patch + dry-run, SHA256SUMS refresh.
set -euo pipefail
F=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/audio-silent-20261008/fix
SRC=/home/a6l/kernel/a6l-rom-r5-src; OUT=/home/a6l/kernel/out-a6l-rom-r5
K5=/mnt/c/Users/Pierre/Desktop/A6L/firmware/extracted/kernel-r5-20260930
W=/home/a6l/kernel/sm8250-bews-20261008
L=/home/a6l/android/a6l-lineage24; export PATH=$L/prebuilts/clang/host/linux-x86/clang-r584948/bin:$PATH
export LOCALVERSION=+
VERMAGIC="7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64"; m=snd-soc-sm8250
rm -rf $W; mkdir -p $W
for v in base patched; do
  d=$W/$v; q=$d/sound/soc/qcom; mkdir -p $q/qdsp6
  cp $SRC/sound/soc/qcom/{common.h,sdw.h,usb_offload_utils.h} $q/; cp $SRC/sound/soc/qcom/qdsp6/q6afe.h $q/qdsp6/
  if [ $v = base ]; then cp $SRC/sound/soc/qcom/sm8250.c $q/; else cp $F/src/patched/sm8250/sm8250.c $q/; fi
  printf 'snd-soc-sm8250-y := sound/soc/qcom/sm8250.o\nobj-m := snd-soc-sm8250.o\n' > $d/Kbuild
  make -C $SRC O=$OUT ARCH=arm64 LLVM=1 W=1 M=$d -j8 modules > $d/build.log 2>&1 || { tail -30 $d/build.log; echo "A6L_SM8250_BUILD_FAIL $v"; exit 3; }
  n=$(grep -c 'warning:' $d/build.log || true); echo "$v: W=1 warnings: $n"; [ "$n" = 0 ] || { grep 'warning:' $d/build.log; exit 3; }
  llvm-strip --strip-debug -o $d/$m.stripped.ko $d/$m.ko
  [ "$(modinfo -F vermagic $d/$m.stripped.ko)" = "$VERMAGIC" ] || { echo "VERMAGIC $v"; exit 4; }
done
for s in $(llvm-readelf -S -W $K5/modules/$m.ko | sed -n 's/^ *\[ *[0-9]*\] \([^ ]*\) .* A[A-Z]* .*/\1/p' | grep -v -E '^(\.modinfo|\.note\.gnu\.build-id)$'); do
  a=$(llvm-objcopy --dump-section=$s=$W/sec.a $W/base/$m.stripped.ko $W/tmp.o && sha256sum < $W/sec.a | cut -c1-16)
  b=$(llvm-objcopy --dump-section=$s=$W/sec.b $K5/modules/$m.ko $W/tmp.o && sha256sum < $W/sec.b | cut -c1-16)
  [ "$a" = "$b" ] && echo "parity $s OK ($a)" || { echo "PARITY FAIL $s base=$a prebuilt=$b"; exit 5; }
done
python3 - $W/patched/$m.stripped.ko $K5/Module.symvers <<'PY'
import sys, struct
ko = open(sys.argv[1], 'rb').read(); sym = {l.split('\t')[1]: int(l.split('\t')[0], 16) for l in open(sys.argv[2])}
o, = struct.unpack_from('<Q', ko, 0x28); es, n, si = struct.unpack_from('<HHH', ko, 0x3a)
S = [struct.unpack_from('<IIQQQQIIQQ', ko, o + i * es) for i in range(n)]; so = S[si][4]
nm = lambda s: ko[so + s[0]:ko.index(b'\0', so + s[0])].decode()
v = [s for s in S if nm(s) == '__versions'][0]; bad = c = 0
for i in range(0, v[5], 64):
    crc, = struct.unpack_from('<Q', ko, v[4] + i); x = ko[v[4] + i + 8:v[4] + i + 64].split(b'\0')[0].decode(); c += 1
    if sym.get(x) != crc: print('CRC MISMATCH', x, hex(crc), sym.get(x)); bad += 1
print(f'{c} imports, {bad} mismatches'); sys.exit(1 if bad else 0)
PY
echo "depends=$(modinfo -F depends $W/patched/$m.stripped.ko) parm=$(modinfo -F parm $W/patched/$m.stripped.ko | cut -c1-60)"
mkdir -p $F/modules; cp $W/patched/$m.stripped.ko $F/modules/$m.ko; cp $W/patched/build.log $F/build-sm8250-patched.log
P=$W/patch; mkdir -p $P/a/sound/soc/qcom $P/b/sound/soc/qcom
cp $SRC/sound/soc/qcom/sm8250.c $P/a/sound/soc/qcom/; cp $F/src/patched/sm8250/sm8250.c $P/b/sound/soc/qcom/
(cd $P && diff -u a/sound/soc/qcom/sm8250.c b/sound/soc/qcom/sm8250.c | sed -E 's/^(\+\+\+|---) ([^\t]*)\t.*/\1 \2/' > $F/a6l-sm8250-be-wakeup-source.patch || true)
(cd $SRC && patch -p1 --dry-run -s < $F/a6l-sm8250-be-wakeup-source.patch) && echo "patch dry-run on a6l-rom-r5-src OK"
(cd $F && sha256sum modules/pinctrl-lpass-lpi.ko modules/pinctrl-sdm660-lpass-lpi.ko modules/snd-soc-sm8250.ko \
   a6l-lpi-resume-restore.patch a6l-sm8250-be-wakeup-source.patch \
   src/patched/qcom/pinctrl-lpass-lpi.c src/patched/qcom/pinctrl-lpass-lpi.h src/patched/qcom/pinctrl-sdm660-lpass-lpi.c \
   src/patched/sm8250/sm8250.c lpi-restore-test.sh lpi-restore-test2.sh lpi-restore-test3.sh qcom_stats.ko build.sh build-sm8250.sh \
   2>/dev/null > SHA256SUMS || true; cat SHA256SUMS)
echo A6L_SM8250_BUILD_PASS
