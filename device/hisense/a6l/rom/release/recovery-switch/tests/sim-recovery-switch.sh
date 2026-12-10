#!/bin/sh
# SPDX-License-Identifier: Apache-2.0
# Simulation of a6l-recovery-switch.sh off the phone (10 Dec 2026). The recovery partition is a plain file,
# the tools are toybox's (the same code as /vendor/bin/toybox_vendor), the shell is the one running this file (dash on
# the build machine; the phone runs mksh).
#   usage: sim-recovery-switch.sh <toybox> [<diag.img> <diag.slot.sha256> [<lineage recovery.img>]]
# Without images it makes small-content stand-ins; with the real ones it also proves that the staged diagnostic image
# reproduces the partition hash the flashing tools check.
# Prints A6L_RECSW_SIM PASS or the failed checks.
set -u
TB=$1; HERE=$(cd "$(dirname "$0")/.." && pwd); S=$HERE/a6l-recovery-switch.sh
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir $T/bin; for t in dd sha256sum cut wc cat; do ln -s "$TB" $T/bin/$t; done   # sync: the host toybox has none
PATH=$T/bin:$PATH; export PATH
SIZE=67108864
mkimg() { { printf 'ANDROID!'; head -c $(($2 - 8)) /dev/urandom; } > "$1"; }   # mkimg <file> <bytes>
slot() { sha256sum < $T/slot | cut -c1-64; }
padded() { { cat "$1"; head -c $((SIZE - $(wc -c < "$1"))) /dev/zero; } | sha256sum | cut -c1-64; }
if [ $# -ge 3 ]; then cp "$2" $T/diag.img; cp "$3" $T/diag.want
else mkimg $T/diag.img 2097152; padded $T/diag.img > $T/diag.want; fi
if [ $# -ge 4 ]; then cp "$4" $T/lin.img; else mkimg $T/lin.img 3145728; fi
D=$(padded $T/diag.img); L=$(padded $T/lin.img)
bad=0; n=0
ok() { n=$((n + 1)); echo "ok   $1"; }
no() { bad=$((bad + 1)); echo "FAIL $1"; [ -f $T/log ] && sed 's/^/       | /' $T/log; }
run() {   # run <mode>: one start of the script, log in $T/log
    : > $T/log
    A6L_RECSW_DEV=$T/slot A6L_RECSW_DIAG=$T/diag.img A6L_RECSW_DIAG_WANT=$T/diag.want \
    A6L_RECSW_LIN=$T/lin.img A6L_RECSW_DROP=/dev/null A6L_RECSW_LOG=$T/log sh "$S" "$1"; rc=$?
}
last() { tail -1 $T/log; }
expect() { case "$(last)" in *"$2"*) ok "$1";; *) no "$1 (wanted: $2)";; esac; }

# the partition starts as the diagnostic recovery
{ cat $T/diag.img; head -c $((SIZE - $(wc -c < $T/diag.img))) /dev/zero; } > $T/slot
[ "$(cut -c1-64 $T/diag.want)" = "$D" ] && ok "diagnostic image + zeroes = its manifest hash" || no "diagnostic image + zeroes = its manifest hash"

run check; b=$(slot)
expect "check names the diagnostic recovery" "RESULT mode=check ok slot=diag sha256=$D"
[ "$b" = "$D" ] && ok "check writes nothing" || no "check writes nothing"

run diag
expect "diag on diag: nothing written" "RESULT mode=diag ok slot=diag sha256=$D already there, nothing written"

touch -d '2001-01-01' $T/slot; run diag-force
expect "diag-force rewrites and reads back" "RESULT mode=diag-force ok slot=diag sha256=$D written and read back (was diag, tries 1)"
[ "$(slot)" = "$D" ] && [ $T/slot -nt $T/diag.want ] && ok "diag-force really wrote, same content" || no "diag-force really wrote, same content"

run lineage
expect "lineage written and read back" "RESULT mode=lineage ok slot=lineage sha256=$L written and read back (was diag, tries 1)"
[ "$(slot)" = "$L" ] && ok "partition = lineage image + zeroes" || no "partition = lineage image + zeroes"
[ "$(wc -c < $T/slot)" -eq $SIZE ] && ok "partition size unchanged" || no "partition size unchanged"

run check
expect "check names the lineage recovery" "RESULT mode=check ok slot=lineage sha256=$L"

run diag
expect "back to diag, read back" "RESULT mode=diag ok slot=diag sha256=$D written and read back (was lineage, tries 1)"
[ "$(slot)" = "$D" ] && ok "partition = the known diagnostic hash again" || no "partition = the known diagnostic hash again"

# a partition with unknown content (a torn write) is reported as unknown and can still be repaired
printf 'XXXX' | dd of=$T/slot bs=1 seek=4096 conv=notrunc 2> /dev/null
run check; expect "unknown content is named unknown" "RESULT mode=check ok slot=unknown"
run diag;  expect "unknown content repaired by diag" "written and read back (was unknown, tries 1)"

# refusals: nothing may be written
keep=$(slot)
run bogus; expect "unknown mode refused" "RESULT mode=bogus FAIL unknown mode"
run none;  expect "no mode refused" "RESULT mode=none FAIL unknown mode"
cp $T/diag.want $T/diag.want.ok; echo 0000000000000000000000000000000000000000000000000000000000000000 > $T/diag.want
run diag-force; expect "diag refused when the manifest does not match" "FAIL the diagnostic image does not give the hash of its manifest: nothing written"
cp $T/diag.want.ok $T/diag.want
# (images copied out of an unpacked vendor image arrive read-only: make the copies writable first)
chmod u+w $T/lin.img $T/diag.img $T/diag.want 2> /dev/null
cp $T/lin.img $T/lin.ok; head -c 3145000 $T/lin.ok > $T/lin.img
run lineage; expect "image that is not whole blocks refused" "FAIL image lineage missing or malformed"
{ printf 'NOTABOOT'; head -c 3145720 /dev/zero; } > $T/lin.img
run lineage; expect "image without a boot header refused" "FAIL image lineage missing or malformed"
rm $T/lin.img
run lineage; expect "missing image refused" "FAIL image lineage missing or malformed"
cp $T/lin.ok $T/lin.img
[ "$(slot)" = "$keep" ] && ok "the refusals wrote nothing" || no "the refusals wrote nothing"
cp $T/slot $T/slot.ok; head -c $((SIZE - 4096)) $T/slot.ok > $T/slot
run lineage; expect "partition smaller than 64 MiB refused" "FAIL the recovery partition is not readable as exactly"
{ cat $T/slot.ok; head -c 4096 /dev/zero; } > $T/slot
run lineage; expect "partition larger than 64 MiB refused" "FAIL the recovery partition is not readable as exactly"
cp $T/slot.ok $T/slot

# a write that does not stick (read-only partition): three tries, then a loud failure
chmod a-w $T/slot
if [ "$(id -u)" != 0 ]; then
    run lineage; expect "a write that does not stick fails loudly" "FAIL the partition does not hold a known recovery after 3 tries"
    [ "$(grep -c '^try ' $T/log)" = 3 ] && ok "three tries were made" || no "three tries were made"
    [ "$(slot)" = "$keep" ] && ok "partition untouched by the failed write" || no "partition untouched by the failed write"
fi
chmod u+w $T/slot

[ $bad = 0 ] && echo "A6L_RECSW_SIM PASS ($n checks, diag $(echo $D | cut -c1-16), lineage $(echo $L | cut -c1-16))" || { echo "A6L_RECSW_SIM FAIL ($bad of $((n + bad)))"; exit 1; }
