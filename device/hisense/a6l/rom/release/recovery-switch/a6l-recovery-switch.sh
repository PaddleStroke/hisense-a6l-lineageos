#!/vendor/bin/sh
# SPDX-License-Identifier: Apache-2.0
# A6L recovery switch (10 Dec 2026; docs/port-status.md). Writes one of two recovery images into the recovery
# partition from the running Android, and reads the partition back to prove it:
#   lineage  the Lineage recovery of this build (/vendor/etc/recovery.img, put there by the release tools). It is what
#            installs an update from Settings.
#   diag     the diagnostic recovery V75-usb (8ecb8e9e...), the recovery the kit flashing tool and every rescue so far
#            run in. It cannot install an update from Settings.
# Why from Android: on this phone the bootloader's fastboot is unreliable and has no RAM boot, and the emergency
# download mode has only ever been entered from the original Hisense system. So once the Lineage recovery sits in the
# partition, a running Android is the only proven way to put the diagnostic recovery back.
#
# Started by init only (init.a6l-recovery-switch.rc), with the mode taken from the property debug.a6l.recovery:
#   check          report what is in the partition; writes nothing
#   diag, lineage  write that image unless the partition already holds it
#   diag-force, lineage-force   write it even if the partition already holds it (proves the write path)
# Result: logcat tag a6l_recsw, last line "RESULT mode=<mode> ok ..." or "RESULT mode=<mode> FAIL ...".
#
# A partition written by this script is the image followed by zeroes up to the partition's 64 MiB, so its sha256 is
# known in advance: for diag it is the hash the flashing tools already check (8ecb8e9e...b304).
# The script runs in the platform domain vendor_install_recovery, as that domain is, and uses no ioctl. It does not
# look at the bootloader message: the platform policy forbids misc to every domain but a named few (neverallow in
# private/domain.te; a read-only rule for this domain stopped the build on 10 Dec 2026). The A6L_RECSW_* variables
# exist for the simulation (tests/sim-recovery-switch.sh); init starts the script without them.
MODE=${1:-none}
DEV=${A6L_RECSW_DEV:-/dev/block/by-name/recovery}
DIAG=${A6L_RECSW_DIAG:-/vendor/etc/a6l-recovery/diag.img}
DIAG_WANT=${A6L_RECSW_DIAG_WANT:-/vendor/etc/a6l-recovery/diag.slot.sha256}
LIN=${A6L_RECSW_LIN:-/vendor/etc/recovery.img}
DROP=${A6L_RECSW_DROP:-/proc/sys/vm/drop_caches}
SIZE=67108864; BS=4096; NBLK=16384; TRIES=3

say() { if [ -n "${A6L_RECSW_LOG:-}" ]; then echo "$*" >> "$A6L_RECSW_LOG"; else log -t a6l_recsw "$*"; fi; }
fail() { say "RESULT mode=$MODE FAIL $*"; exit 1; }
sha() { sha256sum | cut -c1-64; }
fsize() { n=$(wc -c < "$1" 2>/dev/null); echo $((n + 0)); }
slot_sha() { dd if="$DEV" bs=1048576 count=64 2>/dev/null | sha; }
# exactly SIZE bytes: the last block can be read and nothing follows it
slot_size_ok() { n=$(dd if="$DEV" bs=$BS skip=$((NBLK - 1)) count=2 2>/dev/null | wc -c); [ $((n + 0)) -eq $BS ]; }
# a boot-format image, a whole number of blocks, no larger than the partition
img_ok() {
    [ -f "$1" ] || return 1
    n=$(fsize "$1")
    [ $n -ge 1048576 ] && [ $n -le $SIZE ] && [ $((n % BS)) -eq 0 ] || return 1
    [ "$(dd if="$1" bs=8 count=1 2>/dev/null)" = 'ANDROID!' ]
}
# sha256 of the partition as it will be once this image is in it
padded_sha() {
    n=$(fsize "$1")
    { cat "$1"; dd if=/dev/zero bs=$BS count=$(( (SIZE - n) / BS )) 2>/dev/null; } | sha
}
name_of() {
    case "$1" in
        "$DIAG_SHA") echo diag;;
        "$LIN_SHA") echo lineage;;
        *) echo unknown;;
    esac
}

case "$MODE" in
    check|diag|lineage|diag-force|lineage-force) ;;
    *) say "RESULT mode=$MODE FAIL unknown mode (check, diag, lineage, diag-force, lineage-force)"; exit 2;;
esac
say "start mode=$MODE"
slot_size_ok || fail "the recovery partition is not readable as exactly $SIZE bytes: nothing written"

DIAG_SHA=diag-image-missing; LIN_SHA=lineage-image-missing
img_ok "$DIAG" && DIAG_SHA=$(padded_sha "$DIAG")
img_ok "$LIN" && LIN_SHA=$(padded_sha "$LIN")
want=$(cut -c1-64 "$DIAG_WANT" 2>/dev/null)
diag_state=MISMATCH
[ ${#want} -eq 64 ] && [ "$DIAG_SHA" = "$want" ] && diag_state=ok
cur=$(slot_sha)
[ ${#cur} -eq 64 ] || fail "could not hash the recovery partition: nothing written"
say "partition holds $(name_of "$cur") sha256=$cur"
say "image diag would give sha256=$DIAG_SHA (manifest $diag_state)"
say "image lineage would give sha256=$LIN_SHA"

if [ "$MODE" = check ]; then
    say "RESULT mode=check ok slot=$(name_of "$cur") sha256=$cur"
    exit 0
fi

case "$MODE" in
    diag*)    img=$DIAG; exp=$DIAG_SHA; name=diag
              [ $diag_state = ok ] || fail "the diagnostic image does not give the hash of its manifest: nothing written";;
    lineage*) img=$LIN; exp=$LIN_SHA; name=lineage;;
esac
[ ${#exp} -eq 64 ] || fail "image $name missing or malformed ($img): nothing written"
case "$MODE" in
    *-force) ;;
    *) if [ "$cur" = "$exp" ]; then
           say "RESULT mode=$MODE ok slot=$name sha256=$cur already there, nothing written"
           exit 0
       fi;;
esac

blocks=$(( $(fsize "$img") / BS ))
say "writing $name ($blocks blocks, then $((NBLK - blocks)) of zeroes) over $(name_of "$cur")"
try=1
while :; do
    dd if="$img" of="$DEV" bs=1048576 conv=notrunc,fsync 2>/dev/null; r1=$?
    dd if=/dev/zero of="$DEV" bs=$BS seek=$blocks count=$((NBLK - blocks)) conv=notrunc,fsync 2>/dev/null; r2=$?
    sync
    echo 3 > "$DROP" 2>/dev/null    # the read-back must come from the eMMC, not from the page cache
    new=$(slot_sha)
    [ "$new" = "$exp" ] && break
    say "try $try: dd $r1/$r2, read back sha256=$new, wanted $exp"
    [ $try -ge $TRIES ] && fail "the partition does not hold a known recovery after $TRIES tries (sha256=$new): do NOT restart into the recovery, run the switch again"
    try=$((try + 1))
done
say "RESULT mode=$MODE ok slot=$name sha256=$new written and read back (was $(name_of "$cur"), tries $try)"
exit 0
