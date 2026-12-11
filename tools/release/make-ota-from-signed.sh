#!/usr/bin/env bash
# A6L OTA package from an ALREADY SIGNED target-files zip (20 Nov 2026). Steps 2-4 of sign-a6l-release.sh, for the proven
# signing path (firmware/extracted/user-build-20261012/build-user.sh `sign`, release keys, check_target_files_signatures).
# State on 11 Dec 2026: run for rel1 to rel4 (8 to 10 Dec), each time to a signed update package. NOT proven yet:
# installing such a package on the phone (from Settings or from the recovery).
#
# usage (WSL, as a6l):
#   bash tools/release/make-ota-from-signed.sh <signed-target_files.zip> <boot.img> <out-dir>
#     <signed-target_files.zip> : from an A6L_RELEASE=1 user build (it must contain RECOVERY/ and META/ for a non-A/B OTA)
#     <boot.img>                : the real A6L boot image (enforcing cmdline). tools/release/build-release.sh passes the
#                                 boot 903db5a0 (= tools/Prepare-RomV2Boot.py A6L_KERNEL=installed
#                                 A6L_INSTALLED_KERNEL_VARIANT=mpm: the sleep kernel and DTB, 4 Dec 2026; before: ed338859)
# 20 Nov 2026 review fixes: zip reads no longer fail under pipefail; the 64 MiB-padded boot is reduced to its body
# (releasetools CheckSize refuses >= 99 % of the partition); non-A/B, otacerts and recovery-copy checks added.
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
# 20 Nov review: every zip read goes through a variable. `unzip -l big.zip | grep -q` fails under pipefail when grep exits
# early (SIGPIPE), and `unzip -p zip A B` exits 11 when one of the two names is absent (GSI: no SYSTEM_EXT/ tree).
tfprop() { unzip -p "$TF" "$1" 2> /dev/null || true; }
names_tf=$(unzip -Z1 "$TF")
props=$(tfprop SYSTEM/build.prop)
grep -qx 'ro.build.type=user' <<< "$props" || fail "target-files is not a user build"
grep -qx 'ro.build.tags=release-keys' <<< "$props" || fail "target-files is not signed with release keys"
# A phone must be able to see the feed after installing this build, and the recovery must exist to install the next one.
sext=$(tfprop SYSTEM/system_ext/etc/build.prop; tfprop SYSTEM_EXT/etc/build.prop)
grep -q '^lineage.updater.uri=https://raw.githubusercontent.com/' <<< "$sext" ||
  fail "no release lineage.updater.uri in system_ext: the build was not made with A6L_RELEASE=1"
grep -q '^RECOVERY/RAMDISK/' <<< "$names_tf" || fail "no RECOVERY/ in the target-files: the build was not made with A6L_RELEASE=1"
grep -qx 'IMAGES/recovery.img' <<< "$names_tf" || fail "no IMAGES/recovery.img in the signed target-files"
grep -qx 'IMAGES/boot.img' <<< "$names_tf" || fail "no IMAGES/boot.img in the signed target-files"
# non-A/B, no super: the Updater uses the recovery path only if ro.build.ab_update is not true (vendor build.prop)
misc=$(tfprop META/misc_info.txt)
grep -qx 'ab_update=true' <<< "$misc" && fail "target-files is A/B"
grep -qx 'use_dynamic_partitions=true' <<< "$misc" && fail "target-files uses dynamic partitions (the A6L has no super)"
grep -qx 'ro.build.ab_update=true' <<< "$(tfprop VENDOR/build.prop)" && fail "vendor build.prop has ro.build.ab_update=true"
# The ROM rewrites the recovery partition from /vendor/etc/recovery.img when persist.vendor.recovery_update=true: that copy
# must be the same recovery as the published one.
cmp -s <(tfprop VENDOR/etc/recovery.img) <(tfprop IMAGES/recovery.img) || fail "VENDOR/etc/recovery.img differs from IMAGES/recovery.img"
# The OTA is verified by the recovery against otacerts.zip: it must hold the release certificate and nothing else
# (PUBLIC certificate comparison only; build-release.sh maps the Lineage extra recovery key to releasekey).
python3 -I - "$TF" "$K/releasekey.x509.pem" <<'PY' || fail "otacerts.zip is not release-only (see above)"
import base64, io, sys, zipfile
der = lambda t: base64.b64decode(''.join(l for l in t.splitlines() if l and not l.startswith('-----')))
rel = der(open(sys.argv[2]).read())
with zipfile.ZipFile(sys.argv[1]) as z:
    for n in [n for n in z.namelist() if n.endswith('/otacerts.zip')]:
        with zipfile.ZipFile(io.BytesIO(z.read(n))) as oz:
            certs = {der(oz.read(m).decode()) for m in oz.namelist()}
        good = certs == {rel}
        print(f'{n}: {len(certs)} certificate(s), {"release only" if good else "NOT release only"}')
        if not good: sys.exit(1)
    if not any(n.startswith('RECOVERY/') and n.endswith('/otacerts.zip') for n in z.namelist()):
        print('no RECOVERY/.../otacerts.zip'); sys.exit(1)
PY
grep -q "androidboot.selinux=permissive" <(strings "$BOOT" | head -200) && fail "boot.img cmdline is permissive: use the enforcing boot image"
mkdir -p "$OUTD"; W=$(mktemp -d -p "$OUTD" .ota-work.XXXXXX); trap 'rm -rf "$W"' EXIT

# 1. A6L boot image into a copy of the signed target-files. non_ab_ota.py unzips only IMAGES/ (ota_utils.UNZIP_PATTERN),
#    so IMAGES/boot.img is the copy that counts; BOOTABLE_IMAGES/ is kept for other releasetools.
#    The A6L boot images are padded with zeros to the whole 64 MiB partition; releasetools' CheckSize refuses an image
#    at >= 99 % of BOARD_BOOTIMAGE_PARTITION_SIZE, so the OTA carries the mkbootimg body without that padding (verified
#    below: body + zeros == the given boot.img). The recovery writes the body; the rest of the partition is not touched.
cp "$TF" "$W/tf.zip"
mkdir -p "$W/add/BOOTABLE_IMAGES" "$W/add/IMAGES"
python3 -I - "$BOOT" "$W/boot-body.img" <<'PY' || fail "cannot reduce $BOOT to its mkbootimg body"
import struct, sys
b = open(sys.argv[1], 'rb').read()
assert b[:8] == b'ANDROID!', 'not an Android boot image'
page = struct.unpack_from('<I', b, 36)[0]
n = len(b.rstrip(b'\0')); n = (n + page - 1) // page * page
assert b[n:] == bytes(len(b) - n) and n < 67108864 * 0.99, 'boot body too large for the 64 MiB boot partition'
open(sys.argv[2], 'wb').write(b[:n]); print('boot body', n, 'of', len(b), 'bytes')
PY
cp "$W/boot-body.img" "$W/add/BOOTABLE_IMAGES/boot.img"; cp "$W/boot-body.img" "$W/add/IMAGES/boot.img"
#    cache_size (8 Dec 2026): a non-A/B block OTA needs it (non_ab_ota.py: "can't determine the cache partition size",
#    then an assert in blockimgdiff). The build writes it to misc_info only when it also builds a cache image, which the
#    GSI product switches off (gsi_release.mk: PRODUCT_BUILD_CACHE_IMAGE := false). So it is added to the copy here, from
#    the one place the size is recorded: BOARD_CACHEIMAGE_PARTITION_SIZE in rom/release/BoardConfig-release.mk.
if ! grep -q '^cache_size=' <<< "$misc"; then
  CS=$(tr -d '\r' < "$(dirname "$0")/../../device/hisense/a6l/rom/release/BoardConfig-release.mk" | sed -n 's/^BOARD_CACHEIMAGE_PARTITION_SIZE := \([0-9][0-9]*\)$/\1/p' | tail -1)
  [ -n "$CS" ] || fail "no BOARD_CACHEIMAGE_PARTITION_SIZE in rom/release/BoardConfig-release.mk (cache partition size)"
  mkdir -p "$W/add/META"; { printf '%s\n' "$misc"; echo "cache_size=$CS"; } > "$W/add/META/misc_info.txt"
  echo "misc_info: cache_size=$CS added to the copy"
fi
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
[ -n "$VER" ] || VER=$( { tfprop SYSTEM/product/etc/build.prop; tfprop PRODUCT/etc/build.prop; printf '%s\n' "$sext"; } | sed -n 's/^ro.lineage.version=//p' | head -1)
[[ "$VER" =~ ^[0-9]+\.[0-9]+-[0-9]{8}-[A-Za-z]+-(gsi_)?a6l$ ]] || fail "unexpected ro.lineage.version: '$VER'"
OTA=$OUTD/lineage-$VER-signed.zip
# --skip_compatibility_check (8 Dec 2026): releasetools' VINTF check cannot pass on this port yet. The device manifest
# declares no target-level ("Device manifest does not specify Shipping FCM Version"; assemble_vintf no longer derives it
# from the shipping API level), and the kernel is not one of Android's qualified branches. Declaring a target-level is a
# compatibility decision that changes what the phone itself reports, so it is not done here. The flag only skips the
# check while packaging: the images are the same, and the phone has run these HALs with this manifest since September.
( cd "$L" && ota_from_target_files -k "$K/releasekey" --block --skip_compatibility_check "$W/tf.zip" "$OTA" ) > "$OUTD/ota.log" 2>&1 || { tail -30 "$OUTD/ota.log"; fail "ota_from_target_files (see $OUTD/ota.log)"; }

# 3. the package must carry what a non-A/B install needs, and exactly our boot image
names=$(unzip -Z1 "$OTA")
for n in boot.img recovery.img META-INF/com/android/metadata META-INF/com/google/android/update-binary; do
  grep -qx "$n" <<< "$names" || fail "OTA has no $n"; done
grep -q '^system\.new\.dat' <<< "$names" && grep -q '^vendor\.new\.dat' <<< "$names" || fail "OTA has no system/vendor block data"
grep -q 'dynamic_partitions_op_list' <<< "$names" && fail "OTA carries a dynamic partitions op list (the A6L has no super)"
script=$(unzip -p "$OTA" META-INF/com/google/android/updater-script)
for n in boot system vendor; do grep -q "\"/dev/block/by-name/$n\"" <<< "$script" || fail "updater-script does not write /dev/block/by-name/$n"; done
unzip -p "$OTA" boot.img | cmp -s - "$W/boot-body.img" || fail "OTA boot.img differs from the A6L boot image body"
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
