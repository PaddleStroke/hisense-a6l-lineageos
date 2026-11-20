#!/usr/bin/env bash
# A6L OTA package from an ALREADY SIGNED target-files zip (20 Nov 2026). Steps 2-4 of sign-a6l-release.sh, for the proven
# signing path (firmware/extracted/user-build-20261012/build-user.sh `sign`, release keys, check_target_files_signatures).
# NOT RUN on a real build yet: the first A6L_RELEASE=1 build is its proof.
#
# usage (WSL, as a6l):
#   bash tools/release/make-ota-from-signed.sh <signed-target_files.zip> <boot.img> <out-dir>
#     <signed-target_files.zip> : from an A6L_RELEASE=1 user build (it must contain RECOVERY/ and META/ for a non-A/B OTA)
#     <boot.img>                : the real A6L boot image of this build (tools/Prepare-RomV2Boot.py, enforcing cmdline)
#   env: A6L_TREE (Lineage tree), A6L_OUT_DIR (default out-user), A6L_KEYDIR (default /home/a6l/.android-certs),
#        A6L_RELEASE_TAG (GitHub release tag used in the feed entry; tools/release/publish-ota.sh rewrites the URL anyway)
# Output in <out-dir>: lineage-<version>-signed.zip (+ .sha256sum), recovery.img (first install of the Lineage recovery),
#   a6l.json (feed entry), ota.log. The input zip is not modified: the boot image is injected into a copy.
set -euo pipefail
TF=${1:?signed target-files}; BOOT=${2:?boot.img}; OUTD=${3:?out-dir}
L=${A6L_TREE:-/home/a6l/android/a6l-lineage24}; K=${A6L_KEYDIR:-/home/a6l/.android-certs}
HOSTBIN=$L/${A6L_OUT_DIR:-out-user}/host/linux-x86/bin; export PATH=$HOSTBIN:$PATH
fail() { echo "A6L_OTA_FAIL: $*" >&2; exit 1; }
command -v ota_from_target_files > /dev/null || fail "ota_from_target_files not in $HOSTBIN (m otatools)"
[ -s "$K/releasekey.pk8" ] && [ "$(stat -c %a "$K")" = 700 ] || fail "release keys missing or $K not chmod 700"
[ -s "$TF" ] && [ -s "$BOOT" ] || fail "missing input"
props=$(unzip -p "$TF" SYSTEM/build.prop)
grep -qx 'ro.build.type=user' <<< "$props" || fail "target-files is not a user build"
grep -qx 'ro.build.tags=release-keys' <<< "$props" || fail "target-files is not signed with release keys"
# A phone must be able to see the feed after installing this build, and the recovery must exist to install the next one.
unzip -p "$TF" SYSTEM/system_ext/etc/build.prop SYSTEM_EXT/etc/build.prop 2> /dev/null | grep -q '^lineage.updater.uri=https://raw.githubusercontent.com/' ||
  fail "no release lineage.updater.uri in system_ext: the build was not made with A6L_RELEASE=1"
unzip -l "$TF" | grep -q ' RECOVERY/RAMDISK/' || fail "no RECOVERY/ in the target-files: the build was not made with A6L_RELEASE=1"
unzip -l "$TF" | grep -q ' IMAGES/recovery.img$' || fail "no IMAGES/recovery.img in the signed target-files"
# The OTA is verified by the recovery against the release certificate: the test certificate must be gone from it.
unzip -p "$TF" RECOVERY/RAMDISK/system/etc/security/otacerts.zip > /dev/null 2>&1 ||
  fail "no otacerts.zip in the recovery ramdisk"
grep -q "androidboot.selinux=permissive" <(strings "$BOOT" | head -200) && fail "boot.img cmdline is permissive: use the enforcing boot image"
mkdir -p "$OUTD"; W=$(mktemp -d -p "$OUTD" .ota-work.XXXXXX); trap 'rm -rf "$W"' EXIT

# 1. A6L boot image into a copy of the signed target-files (releasetools prefers BOOTABLE_IMAGES/ over BOOT/)
cp "$TF" "$W/tf.zip"
mkdir -p "$W/add/BOOTABLE_IMAGES" "$W/add/IMAGES"
cp "$BOOT" "$W/add/BOOTABLE_IMAGES/boot.img"; cp "$BOOT" "$W/add/IMAGES/boot.img"
python3 -I - "$W/tf.zip" "$W/add" <<'PY'
import os, shutil, sys, zipfile
src, add = sys.argv[1], sys.argv[2]
repl = {os.path.relpath(os.path.join(dp, f), add).replace(os.sep, '/') for dp, _, fs in os.walk(add) for f in fs}
tmp = src + '.tmp'
with zipfile.ZipFile(src) as zi, zipfile.ZipFile(tmp, 'w', zipfile.ZIP_DEFLATED, allowZip64=True) as zo:
    for it in zi.infolist():
        if it.filename in repl:
            continue
        with zi.open(it) as r, zo.open(it, 'w', force_zip64=True) as w:
            shutil.copyfileobj(r, w, 1 << 20)
    for n in sorted(repl):
        zo.write(os.path.join(add, n), n)
os.replace(tmp, src); print('injected:', sorted(repl))
PY

# 2. full non-A/B block OTA signed with the release key
VER=$(sed -n 's/^ro.lineage.version=//p' <<< "$props")
[ -n "$VER" ] || VER=$(unzip -p "$TF" SYSTEM/product/etc/build.prop PRODUCT/etc/build.prop 2> /dev/null | sed -n 's/^ro.lineage.version=//p' | head -1)
[[ "$VER" =~ ^[0-9]+\.[0-9]+-[0-9]{8}-[A-Za-z]+-(gsi_)?a6l$ ]] || fail "unexpected ro.lineage.version: '$VER'"
OTA=$OUTD/lineage-$VER-signed.zip
( cd "$L" && ota_from_target_files -k "$K/releasekey" --block "$W/tf.zip" "$OTA" ) > "$OUTD/ota.log" 2>&1 || { tail -30 "$OUTD/ota.log"; fail "ota_from_target_files (see $OUTD/ota.log)"; }

# 3. the package must carry what a non-A/B install needs, and exactly our boot image
names=$(unzip -Z1 "$OTA")
for n in boot.img recovery.img META-INF/com/android/metadata META-INF/com/google/android/update-binary; do
  grep -qx "$n" <<< "$names" || fail "OTA has no $n"; done
grep -q '^system\.new\.dat' <<< "$names" && grep -q '^vendor\.new\.dat' <<< "$names" || fail "OTA has no system/vendor block data"
unzip -p "$OTA" boot.img | cmp -s - "$BOOT" || fail "OTA boot.img differs from the A6L boot image"
meta=$(unzip -p "$OTA" META-INF/com/android/metadata)
grep -qx 'pre-device=a6l' <<< "$meta" || fail "OTA metadata is not for device a6l"
grep -q '^post-sdk-level=[1-9]' <<< "$meta" || fail "OTA metadata has no post-sdk-level (the Updater would block it)"
# the Updater offers a build only when its timestamp is newer than the installed ro.build.date.utc
[ "$(sed -n 's/^post-timestamp=//p' <<< "$meta")" = "$(sed -n 's/^ro.build.date.utc=//p' <<< "$props")" ] ||
  fail "OTA post-timestamp differs from ro.build.date.utc of the build"
unzip -p "$TF" IMAGES/recovery.img > "$OUTD/recovery.img"
unzip -p "$OTA" recovery.img | cmp -s - "$OUTD/recovery.img" || fail "OTA recovery.img differs from the target-files recovery image"

# 4. checksum + feed entry
( cd "$OUTD" && sha256sum "$(basename "$OTA")" > "$(basename "$OTA").sha256sum" && sha256sum recovery.img > recovery.img.sha256sum )
python3 "$(dirname "$0")/make-updater-json.py" "$OTA" \
  --url "https://github.com/PaddleStroke/hisense-a6l-lineageos/releases/download/${A6L_RELEASE_TAG:-TAG}/$(basename "$OTA")" > "$OUTD/a6l.json"
echo "A6L_OTA_DONE ota=$OTA size=$(stat -c %s "$OTA") recovery=$OUTD/recovery.img"
