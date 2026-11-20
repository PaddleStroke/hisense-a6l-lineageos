#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# Offline self-test of the release recipe (review 20 Nov 2026): syntax, argument handling and refusals of
# tools/release/build-release.sh and make-ota-from-signed.sh, and tools/check-module-abi.py on synthetic modules.
# Needs only bash and python3; writes only to a temporary directory. Prints BUILD_RELEASE_TESTS PASS|FAIL.
set -u
R=$(cd "$(dirname "$0")/../.." && pwd)
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
pass=0; fail=0
ok() { pass=$((pass + 1)); }
bad() { fail=$((fail + 1)); echo "FAIL: $*"; }
expect() {   # expect <name> <wanted exit> <grep pattern or -> <command...>
  local name=$1 want=$2 pat=$3; shift 3
  local out rc; out=$("$@" 2>&1); rc=$?
  if [ "$want" = nonzero ]; then [ $rc -ne 0 ] || { bad "$name: exit 0"; return; }
  else [ $rc -eq "$want" ] || { bad "$name: exit $rc, wanted $want: $(tail -2 <<< "$out")"; return; }; fi
  [ "$pat" = - ] || grep -q -- "$pat" <<< "$out" || { bad "$name: no '$pat' in: $(tail -2 <<< "$out")"; return; }
  ok
}
BR=$R/tools/release/build-release.sh; MO=$R/tools/release/make-ota-from-signed.sh
for f in "$BR" "$MO" "$R/tools/release/stage-release-prebuilts.sh" "$R/tools/rom-v2-pipeline.sh" "$R/tools/release/publish-ota.sh"; do
  expect "bash -n $(basename "$f")" 0 - bash -n "$f"; done
expect "python syntax" 0 - python3 -c 'import ast, sys; [ast.parse(open(f).read(), f) for f in sys.argv[1:]]' \
  "$R/tools/check-module-abi.py" "$R/tools/Prepare-RomV2Boot.py" "$R/tools/release/make-updater-json.py"
# build-release.sh argument handling: nothing is written for any refusal
export A6L_WORK=$T/work A6L_TREE=$T/no-tree
expect "no phase -> usage" 2 'usage:' bash "$BR"
expect "unknown phase" nonzero 'unknown phase frobnicate' env A6L_TAG=t1 bash "$BR" check frobnicate
expect "missing A6L_TAG" nonzero 'A6L_TAG must be set' env -u A6L_TAG bash "$BR" check
expect "bad A6L_TAG" nonzero 'A6L_TAG must be set' env A6L_TAG='../x' bash "$BR" check
expect "check refuses a missing tree" nonzero 'no Lineage tree' env A6L_TAG=t1 bash "$BR" check
expect "check refuses OUT_DIR=out" nonzero 'must not be out/' env A6L_TAG=t1 A6L_OUT_DIR=out bash "$BR" check
[ ! -e "$T/work" ] && [ ! -e "$R/firmware/extracted/release-t1" ] && ok || bad "a refused check wrote files"
# make-ota-from-signed.sh: refuses without its three arguments and without otatools
expect "make-ota no args" nonzero 'signed target-files' bash "$MO"
expect "make-ota no otatools" nonzero 'A6L_OTA_FAIL' env A6L_TREE=$T/no-tree PATH=/usr/bin:/bin bash "$MO" "$T/x.zip" "$T/b.img" "$T/o"
[ ! -e "$T/o" ] && ok || bad "make-ota wrote its out-dir before its checks"
# check-module-abi.py on synthetic ELF64 relocatable modules
python3 - "$T" <<'PY' || bad "could not build synthetic modules"
import struct, sys
def ko(path, vermagic, depends, versions, crcs):
    modinfo = b'vermagic=' + vermagic.encode() + b'\0depends=' + depends.encode() + b'\0name=' + path.rsplit('/', 1)[1][:-3].encode() + b'\0'
    vers = b''.join(struct.pack('<Q', c) + n.encode().ljust(56, b'\0') for n, c in versions)
    kcrc = b''.join(struct.pack('<I', c) for _, c in crcs)
    strtab = b'\0' + b''.join(b'__crc_' + n.encode() + b'\0' for n, _ in crcs)
    syms = [b'\0' * 24]; off = 1
    for i, (n, _) in enumerate(crcs):
        syms.append(struct.pack('<IBBHQQ', off, 0x10, 0, 3, 4 * i, 0))   # st_shndx 3 = __kcrctab; off += len(b'__crc_' + n.encode()) + 1
    symtab = b''.join(syms)
    names = [b'', b'.modinfo', b'__versions', b'__kcrctab', b'.symtab', b'.strtab', b'.shstrtab']
    shstr = b'\0'.join(names) + b'\0'; noff = [shstr.index(n + b'\0') if n else 0 for n in names]
    blobs = [b'', modinfo, vers, kcrc, symtab, strtab, shstr]
    data = bytearray(64); offs = []
    for b in blobs: offs.append(len(data)); data += b
    shoff = len(data)
    for i, b in enumerate(blobs):
        typ = {0: 0, 4: 2, 5: 3, 6: 3}.get(i, 1)
        data += struct.pack('<IIQQQQIIQQ', noff[i], typ, 0, 0, offs[i] if i else 0, len(b), 5 if i == 4 else 0, 1 if i == 4 else 0, 1, 24 if i == 4 else 0)
    data[0:16] = b'\x7fELF\x02\x01\x01' + bytes(9)
    struct.pack_into('<HHIQQQIHHHHHH', data, 16, 1, 183, 1, 0, 0, shoff, 0, 64, 0, 0, 64, len(blobs), 6)
    open(path, 'wb').write(bytes(data))
t = sys.argv[1]; vm = '7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64'
open(t + '/k.symvers', 'w').write('0x11111111\tkfunc\tvmlinux\tEXPORT_SYMBOL\t\n0x22222222\tmfunc\tdrivers/x/a\tEXPORT_SYMBOL\t\n')
ko(t + '/a.ko', vm, '', [('kfunc', 0x11111111)], [('mfunc', 0x33333333)])            # a replaces the in-tree a: exports 0x33333333
ko(t + '/b.ko', vm, 'a', [('kfunc', 0x11111111), ('mfunc', 0x33333333)], [])          # imports a's export from the set
ko(t + '/c.ko', vm, '', [('kfunc', 0x99999999)], [])                                  # wrong kernel CRC
ko(t + '/d.ko', vm.replace(' modversions', ''), '', [], [])                           # other kernel (no MODVERSIONS)
ko(t + '/e.ko', vm, 'missing_mod', [('nosuch', 1)], [])                               # missing dependency, unresolved import
PY
C="python3 -I $R/tools/check-module-abi.py --vermagic '7.2.3-a6l-probe+ SMP preempt mod_unload modversions aarch64' --symvers $T/k.symvers"
expect "abi: consistent set" 0 'MODULE_ABI PASS 2 3' bash -c "$C $T/a.ko $T/b.ko"
expect "abi: set export wins over Module.symvers" nonzero 'CRC b.ko: mfunc' bash -c "$C $T/b.ko"
expect "abi: wrong kernel CRC" nonzero 'CRC c.ko: kfunc import 99999999 kernel 11111111' bash -c "$C $T/c.ko"
expect "abi: vermagic" nonzero 'VERMAGIC d.ko' bash -c "$C $T/d.ko"
expect "abi: depends + unresolved" nonzero 'DEPENDS e.ko: needs missing_mod' bash -c "$C $T/e.ko"
expect "abi: unresolved" nonzero 'UNRESOLVED e.ko: nosuch' bash -c "$C $T/e.ko"
echo "pass=$pass fail=$fail"
[ $fail = 0 ] && echo BUILD_RELEASE_TESTS PASS || { echo BUILD_RELEASE_TESTS FAIL; exit 1; }
