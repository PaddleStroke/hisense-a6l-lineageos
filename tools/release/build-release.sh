#!/usr/bin/env bash
# SPDX-License-Identifier: Apache-2.0
# A6L OTA-capable release build (review 20 Nov 2026). Derived from the proven recipe of the 13 Oct user build
# (firmware/extracted/user-build-20261012/build-user.sh: same environment, guards and signing) with A6L_RELEASE=1 (Lineage
# recovery, non-A/B OTA, Updater feed) and A6L_KERNEL=installed (the module set of boot ed338859) in its sleep variant
# (4 Dec 2026): kernel Image 662f91f1 + the three sleep overlays = boot 903db5a0, on the spare since 27 Nov.
# State on 11 Dec 2026: run for rel1 to rel4 (8 to 10 Dec): built, signed, and system + vendor flashed on the test phone
# with the kit tools. A first install is done with the kit tools, not with fastboot. NOT proven yet: installing the
# update package (from Settings or from the recovery); the Lineage recovery started once (rel3, 10 Dec, without /cache
# and USB; the rel4 fixes are not tried). Runs in WSL as a6l.
#
#   usage:  A6L_TAG=<tag> build-release.sh <phase>...     phases run in the order given; A6L_TAG is the same for all
#     check   preconditions only, writes NOTHING: keys present, installed kernel inputs, disk + C:/vhdx headroom, no build
#     prep    tools/rom-v2-pipeline.sh <tag> prep (sync, stage installed modules, DT, release prebuilts, SELinux prep)
#     build   tools/rom-v2-pipeline.sh <tag> build (user, OUT_DIR=out-user: m systemimage vendorimage target-files-package
#             otatools), then checks the unsigned target-files for a non-A/B release. Incremental when OUT_DIR already
#             holds a build (only what changed is rebuilt); about 6 h into an empty OUT_DIR. Stops if C: runs low.
#     sign    sign_target_files_apks with the release keys (as build-user.sh); no extra recovery key;
#             check_target_files_signatures; release-keys/user; each otacerts.zip = the release certificate, one entry
#     ota     tools/release/make-ota-from-signed.sh with the boot image 903db5a0 (proven on the spare, 27 Nov - 4 Dec)
#     images  boot.img, dtbo.img, system.erofs, vendor.erofs, recovery.img + SHA256SUMS (what the kit tools flash)
#     all     = check prep build sign ota images
#   e.g.  wsl -u a6l -e env A6L_TAG=rel1 bash /mnt/c/Users/Pierre/Desktop/A6L/tools/release/build-release.sh check
# Overrides (deliberate): A6L_MIN_FREE_GIB, A6L_C_FLOOR_GIB (default 20), A6L_ACCEPT_VHDX_RISK=1, A6L_JOBS (default 8), A6L_WORK, A6L_OUT_DIR, A6L_TREE, A6L_RECOVERY_SWITCH=0 (same for every phase).
# It never prints, copies or hashes private key material (it only tests that the key files exist).
set -euo pipefail

R=$(cd "$(dirname "$0")/../.." && pwd)
L=${A6L_TREE:-/home/a6l/android/a6l-lineage24}
OUTREL=${A6L_OUT_DIR:-out-user}                  # relative to $L; NEVER "out" (userdebug intermediates)
O=$L/$OUTREL; P=$O/target/product/a6l; HOSTOUT=$O/host/linux-x86
K=${A6L_KEYDIR:-/home/a6l/.android-certs}
TAG=${A6L_TAG:-}
SWITCH=${A6L_RECOVERY_SWITCH:-1}                 # recovery switch in the image (rom/release/release.mk); 0 leaves it out
case $SWITCH in 0|1) ;; *) echo "A6L_RECOVERY_SWITCH must be 0 or 1" >&2; exit 2;; esac
W=${A6L_WORK:-/home/a6l/release-build}/$TAG     # big artifacts (WSL side)
RD=$R/firmware/extracted/release-$TAG            # small receipts/logs (repo side, gitignored)
VMA=${A6L_INSTALLED_KERNEL_ROOT:-/home/a6l/idn-vma-20261014}
# sleep (4 Dec 2026): the release is the build that sleeps: boot 903db5a0 = Image 662f91f1 (the installed objects
# relinked with the MPM wake-up controller built in; same export CRCs, same modules) + DTB 87a7ef9a (the three sleep
# overlays of tools/build-rom-v2-dt.sh); ramdisk and command line are those of boot ed338859, byte for byte. Made by
# tools/Prepare-RomV2Boot.py with A6L_INSTALLED_KERNEL_VARIANT=mpm. The link of that Image is not byte-reproducible
# (kernel/mpm/build-kernel-mpm.sh), so the Image itself is an input, pinned by hash. Before: boot ed338859 ($VMA/boot.img).
SLEEPW=${A6L_SLEEP_KERNEL_ROOT:-/home/a6l/sleep-wake-20261124}
MPM_IMAGE=$SLEEPW/kernel-mpm/result/Image; MPM_IMAGE_SHA=662f91f11c84e40a90e669b362946be3cab51b1d190650671c2711c63c9162ba
# camera rounds (15 Dec 2026, rel8 and rel9): the hardware-ISP kernel module m9 (camss 0005-0009, built against the installed
# kernel's objects; tools/stage-rom-v2-prebuilts.sh stages it in place of the installed qcom-camss.ko) and the stock
# tuning tables (the device maker's data, not in the repository: camera/libcamera/hwisp/README.md). One set with the
# library in camera/libcamera/prebuilt; a release without the whole set is refused.
CAMSS_M9=$R/firmware/extracted/camera-iq-20261215/module/qcom-camss.ko
CAMSS_M9_SHA=9f870eccbcf2e87081c5960806c2d94343918f7e28e853f0f614a1d0b37d91fb
STOCK_TUNING=${A6L_STOCK_TUNING_SRC:-$R/firmware/extracted/camera-iq-20261211/tables}
CAM_SET="lib64/libcamera.so lib64/hw/camera.libcamera.so lib64/libcamera/ipa/ipa_soft_simple.so lib64/libcamera/ipa/ipa_soft_simple.so.sign"
BOOT_INST=$SLEEPW/boot-mpm4/boot.img; BOOT_INST_SHA=903db5a00a005d851f303c569efea168494ebf17c35995d0a1cc6839d6f44983
DTBO_INST_SHA=6925112258af276ad2d16757df054bbc6e98148b5273f0a214e7d8ddd5044e7e
SDHCI_SHA=f50042c38b486d57a6c54e19bb5a5aec87d277e60a24adc7e394d8f1776958c8
MESA=$R/firmware/extracted/mesa-backport-r6g-20261002
VHDX_DEFAULT='/mnt/c/Users/Pierre/AppData/Local/wsl/{e72bde1f-8a6e-4af6-bc9e-6f14af93c1df}/ext4.vhdx'   # Ubuntu-24.04 BasePath
VHDX=${A6L_VHDX:-$VHDX_DEFAULT}; VHDX_MAX_GIB=${A6L_VHDX_MAX_GIB:-1024}; GIB=$((1024 * 1024 * 1024))

die() { echo "A6L_RELEASE_BUILD REFUSED: $*" >&2; exit 1; }
log() { echo "[$(date -u +%FT%TZ)] $*"; }
usage() { sed -n '2,22p' "$0"; exit 2; }

# ---- shared guards (as build-user.sh) -----------------------------------------------------------------------------
# build: 185 GiB is a build into an EMPTY OUT_DIR (measured 12 Oct). When OUT_DIR already holds a complete build the
# build is incremental: at most the product folder is re-created (13 GiB on 8 Dec) plus the modules whose sources
# changed, so 30 GiB. A complete build = a ninja log of that size (a full build is about 225k actions).
out_is_complete() { [ -f "$O/.ninja_log" ] && [ "$(wc -l < "$O/.ninja_log")" -ge 100000 ] && [ -d "$O/soong/.intermediates" ]; }
need_gib() { case $1 in build) if [ -n "${A6L_MIN_FREE_GIB:-}" ]; then echo "$A6L_MIN_FREE_GIB"; elif out_is_complete; then echo 30; else echo 185; fi;;
  sign) echo 40;; ota) echo 15;; images) echo 10;; prep) echo 10;; *) echo 0;; esac; }
# While a long phase runs: stop it if C: runs low, whatever the estimate above said. The vhdx grows on C:, and a full C:
# under a running WSL is how its filesystem gets corrupted. The job must be a session leader (setsid): the whole group
# is stopped. A stopped build loses nothing: the next run resumes where ninja was.
c_floor_watch() {   # c_floor_watch <pid>
  local pid=$1 floor=${A6L_C_FLOOR_GIB:-20} cfree
  [ -d /mnt/c ] || return 0
  while kill -0 "$pid" 2>/dev/null; do
    cfree=$(( $(df -B1 --output=avail /mnt/c | tail -1) / GIB ))
    if [ "$cfree" -lt "$floor" ]; then
      echo "C: has ${cfree} GiB free, below the ${floor} GiB floor (A6L_C_FLOOR_GIB)" > "$W/c-floor-stop"
      kill -TERM -- "-$pid" 2>/dev/null; sleep 20; kill -KILL -- "-$pid" 2>/dev/null; return 0; fi
    sleep 20; done
}
check_disk() {
  local need avail cfree vsz head grow
  need=$(need_gib "$1"); avail=$(( $(df -B1 --output=avail "$L" | tail -1) / GIB ))
  [ "$avail" -ge "$need" ] || die "phase $1 needs $need GiB free on the WSL filesystem, only $avail GiB"
  if [ -e "$VHDX" ]; then
    cfree=$(( $(df -B1 --output=avail /mnt/c | tail -1) / GIB )); vsz=$(( $(stat -c %s "$VHDX") / GIB ))
    head=$(( VHDX_MAX_GIB - vsz )); [ $head -lt 0 ] && head=0; grow=$need; [ $head -lt $grow ] && grow=$head
    log "disk: WSL avail ${avail} GiB (need $need), C: free ${cfree} GiB, ext4.vhdx ${vsz}/${VHDX_MAX_GIB} GiB -> worst-case growth ${grow} GiB"
    if [ $((cfree - grow)) -lt 8 ]; then
      [ "${A6L_ACCEPT_VHDX_RISK:-0}" = 1 ] && log "WARNING: C: may fill up (A6L_ACCEPT_VHDX_RISK=1 given)" ||
        die "C: has ${cfree} GiB free but the vhdx may grow by ${grow} GiB (user-build-20261012/README.md 6.3), or A6L_ACCEPT_VHDX_RISK=1"
    fi
  else
    log "disk: WSL avail ${avail} GiB (need $need); vhdx not found at $VHDX, C: headroom NOT checked"
    [ "${A6L_ACCEPT_VHDX_RISK:-0}" = 1 ] || die "cannot check the vhdx/C: headroom (A6L_VHDX), or A6L_ACCEPT_VHDX_RISK=1"
  fi
}
no_build_running() { local n; for n in ninja soong_ui soong_build; do ! pgrep -x $n > /dev/null || die "$n is running"; done
  ! pgrep -f 'rom-v2-pipeline.sh' > /dev/null || die "a rom-v2 pipeline is running"; }
as_user() { [ "$(id -un)" = "$1" ] || die "phase $2 must run as $1 (wsl -u $1); now $(id -un)"; }
sha_is() { [ -f "$1" ] && [ "$(sha256sum < "$1" | cut -c1-64)" = "$2" ]; }
# G8 (11 Dec 2026, review-20261211 general finding 8): the debug markers are looked for in the boot image that SHIPS.
# Before, phase sign looked at BOOT/RAMDISK of the target-files: the build-made boot image, which is never shipped (the
# update package and the images carry the pinned boot $BOOT_INST), and through `unzip -l | grep -q`, which under
# pipefail can miss a match. A debug ramdisk (force_debuggable, adb_debug.prop, userdebug_plat_sepolicy.cil) makes a
# user build debuggable: root adb, and the debug policy that --allow_gsi_debug_sepolicy leaves in the system image
# becomes live. The check refuses unless it could read the whole ramdisk (gzip or plain cpio) and found none of them.
check_shipped_boot() {   # check_shipped_boot <boot.img> <label>
  local msg
  msg=$(python3 -I - "$1" 2>&1 <<'PY'
import gzip, struct, sys
BAD = ('force_debuggable', 'adb_debug.prop', 'userdebug_plat_sepolicy.cil')
b = open(sys.argv[1], 'rb').read()
if b[:8] != b'ANDROID!':
    sys.exit('not an Android boot image')
ksz, _, rsz, _, _, _, _, page, ver = struct.unpack_from('<9I', b, 8)
if ver > 2 or page not in (2048, 4096, 8192, 16384) or not rsz:
    sys.exit('boot header not understood (version %d, page %d, ramdisk %d bytes)' % (ver, page, rsz))
off = page * (1 + -(-ksz // page)); rd = b[off:off + rsz]
if len(rd) != rsz:
    sys.exit('ramdisk cut short')
if rd[:2] == b'\x1f\x8b':
    try:
        rd = gzip.decompress(rd)
    except Exception as e:   # noqa: BLE001
        sys.exit('ramdisk does not decompress (%s)' % e)
elif rd[:6] not in (b'070701', b'070702'):
    sys.exit('ramdisk compression not understood (first bytes %s): cannot check it' % rd[:4].hex())
names, pos, ended = [], 0, False
while pos < len(rd):
    if rd[pos:pos + 6] not in (b'070701', b'070702'):
        if not ended or rd[pos:].strip(b'\0'):
            sys.exit('ramdisk is not a whole cpio archive (offset %d)' % pos)
        break
    try:
        f = [int(rd[pos + 6 + 8 * i:pos + 14 + 8 * i], 16) for i in range(13)]
    except ValueError:
        sys.exit('bad cpio header at offset %d' % pos)
    name = rd[pos + 110:pos + 110 + f[11]].rstrip(b'\0').decode('utf-8', 'replace')
    pos = (pos + 110 + f[11] + 3) & ~3
    pos = (pos + f[6] + 3) & ~3
    ended = name == 'TRAILER!!!'
    if ended:
        while pos < len(rd) and rd[pos] == 0:   # padding before a further archive
            pos += 1
    else:
        names.append(name)
if not ended or 'init' not in [n.lstrip('./') for n in names]:
    sys.exit('ramdisk not read to its end or without /init (%d entries)' % len(names))
hit = sorted(n for n in names if n.rsplit('/', 1)[-1] in BAD)
if hit:
    sys.exit('debug marker in the ramdisk: ' + ' '.join(hit))
print('ramdisk read to its end, %d entries, no debug marker' % len(names))
PY
  ) || die "$2: ${msg:-ramdisk check failed}"
  log "$2: $msg"
}
tf_no_debug_ramdisk() {   # tf_no_debug_ramdisk <file names of a target-files> <label>: the recovery ramdisk does ship
  local hit
  hit=$(grep -E '^(BOOT|RECOVERY)/RAMDISK/(.*/)?(force_debuggable|adb_debug\.prop|userdebug_plat_sepolicy\.cil)$' <<< "$1" || true)
  [ -z "$hit" ] || die "$2 target-files: debug marker in a ramdisk: $(tr '\n' ' ' <<< "$hit")"
}
signed_tf() { echo "$W/signed-target_files.zip"; }
# The proven build environment (build-user.sh) + release: A6L_RELEASE=1, the installed kernel, enforcing cmdline.
# A6L_MSM_PAYLOAD is NOT set: it is an r5-kernel module (the stage refuses it); the installed msm.ko already carries the
# GPU CP-reset fix (installed-modules-ed338859.sha256). A6L_KERNEL_IMAGE is r5-only.
release_env() {
  export A6L_RELEASE=1 A6L_KERNEL=installed A6L_SEPOLICY_ROM=1 A6L_SELINUX_PREP=1 A6L_SELINUX=enforcing
  export A6L_INSTALLED_KERNEL_VARIANT=mpm A6L_MPM_KERNEL_IMAGE=$MPM_IMAGE
  export A6L_MESA_PAYLOAD=$MESA A6L_SOONG_GOMEMLIMIT=36GiB A6L_HIGHMEM=2 A6L_NINJA=ninja A6L_J=${A6L_JOBS:-8}
  export OUT_DIR=$OUTREL BUILD_USERNAME=a6l BUILD_HOSTNAME=a6l A6L_VARIANT=user
  # recovery switch (10 Dec 2026, rom/release/release.mk): in the image unless A6L_RECOVERY_SWITCH=0. Needed on the spare
  # as long as the Lineage recovery is unproven; whether the main phone gets it is the owner's decision.
  export A6L_RECOVERY_SWITCH=$SWITCH
  # /data encryption (11 Dec 2026, owner's decision): releases use vendor-etc/fstab.qcom.fbe. The boot image stays the
  # pinned one (its ramdisk fstab is only read for system and vendor). A phone with an unencrypted /data needs
  # --wipe-data for the step onto such a release; the update tool refuses the keep-data path ("encryption differs").
  export A6L_FSTAB=fbe
  unset A6L_DEBUG_ADBKEY A6L_KERNEL_IMAGE A6L_MSM_PAYLOAD A6L_MSM_SHA256 A6L_AUDIO_SET A6L_BUILD_TARGETS
}

# ---- phase: check (no writes) ---------------------------------------------------------------------------------------
phase_check() {
  no_build_running
  [ "$O" != "$L/out" ] || die "OUT_DIR must not be out/ (userdebug intermediates)"
  [ -d "$L/build/make" ] || die "no Lineage tree at $L"
  [ -d "$K" ] && [ "$(stat -c %a "$K")" = 700 ] || die "$K missing or not chmod 700"
  local c; for c in releasekey platform shared media networkstack sdk_sandbox bluetooth nfc; do
    [ -s "$K/$c.pk8" ] && [ -s "$K/$c.x509.pem" ] || die "missing key $K/$c.{pk8,x509.pem}"; done
  # installed kernel inputs: the objects every module is built against (Image 884deae2 of boot ed338859), the Image that
  # is shipped (662f91f1, the same objects relinked for sleep), export ABI, first-stage module, module set, the boot image
  sha_is "$VMA/out/arch/arm64/boot/Image" 884deae2bf834296c994ab8f7c65f0be7b1d1e371fd3e2a117cffd4fe09c06fc || die "installed Image 884deae2 missing ($VMA/out)"
  sha_is "$MPM_IMAGE" $MPM_IMAGE_SHA || die "sleep kernel Image 662f91f1 missing ($MPM_IMAGE; device/hisense/a6l/kernel/mpm/build-kernel-mpm.sh)"
  sha_is "$VMA/out/Module.symvers" b572ea92b743bf08838abdbbadcf1cb909d98a634e24f7642cf3b6077f6a7c04 || die "installed Module.symvers b572ea92 missing"
  sha_is "$VMA/modules/sdhci-msm.ko" $SDHCI_SHA || die "installed first-stage sdhci-msm.ko f50042c3 missing"
  sha_is "$BOOT_INST" $BOOT_INST_SHA || die "boot image 903db5a0 missing ($BOOT_INST)"
  check_shipped_boot "$BOOT_INST" "boot image that ships"
  [ -f "$R/device/hisense/a6l/kernel/rom-v2/installed-modules-ed338859.sha256" ] || die "installed module manifest missing"
  sha_is "$CAMSS_M9" $CAMSS_M9_SHA || die "camera kernel module m9 9f870ecc missing ($CAMSS_M9)"
  grep -q "^$CAMSS_M9_SHA  qcom-camss.ko" "$R/device/hisense/a6l/kernel/rom-v2/installed-modules-ed338859.sha256" ||
    die "the module manifest does not name the m9 qcom-camss.ko"
  ( cd "$R/device/hisense/a6l/camera/libcamera/prebuilt" && grep -E '  \./(lib64|libexec)/' SHA256SUMS | tr -d '\r' | sha256sum -c --quiet - ) ||
    die "camera/libcamera/prebuilt differs from its SHA256SUMS"
  local st; for st in imx576_a6l s5k3t1 hi846; do [ -s "$STOCK_TUNING/${st}_stock.yaml" ] ||
    die "stock tuning table ${st}_stock.yaml missing ($STOCK_TUNING; camera/libcamera/hwisp/tools/extract_stock_tuning.py)"; done
  ( cd "$MESA" && sha256sum -c --quiet SHA256SUMS ) || die "Mesa payload $MESA differs from its SHA256SUMS"
  grep -q '^    lineage.updater.uri=https://raw.githubusercontent.com/' "$R/device/hisense/a6l/rom/release/release.mk" ||
    die "rom/release/release.mk has no raw.githubusercontent.com updater URI"
  [ -f "$R/device/hisense/a6l/rom/release/recovery/recovery.fstab" ] && grep -q '^/dev/block/by-name/cache ' "$R/device/hisense/a6l/rom/vendor-etc/fstab.qcom" ||
    die "recovery.fstab or the ROM /cache mount missing"
  diff <(grep -v '^ *#' "$R/device/hisense/a6l/rom/vendor-etc/fstab.qcom" | tr -d '\r') \
       <(grep -v '^ *#' "$R/device/hisense/a6l/rom/vendor-etc/fstab.qcom.fbe" | tr -d '\r' | sed 's/,fileencryption=aes-256-xts:aes-256-cts:v2$//') > /dev/null ||
    die "fstab.qcom.fbe must be fstab.qcom plus the fileencryption flag on /data, nothing else"
  grep -q '^/dev/block/by-name/userdata .*,fileencryption=aes-256-xts:aes-256-cts:v2$' "$R/device/hisense/a6l/rom/vendor-etc/fstab.qcom.fbe" &&
    grep -q '^/dev/block/by-name/userdata .*,fileencryption=aes-256-xts:aes-256-cts:v2$' "$R/device/hisense/a6l/rom/release/recovery/recovery.fstab" ||
    die "the release fstab or the recovery fstab lacks the fileencryption flag on /data"
  [ -s "$R/updater/a6l.json" ] || die "updater/a6l.json missing"
  if [ $SWITCH = 1 ]; then
    sha_is "$R/firmware/extracted/recovery-v75usb-candidate-20260925/recovery-diagnostic-unsigned.img" $DIAG_SLOT_SHA ||
      die "recovery switch: the diagnostic recovery V75-usb 8ecb8e9e is missing (or A6L_RECOVERY_SWITCH=0)"
    local s=$R/device/hisense/a6l/rom/release/recovery-switch
    [ -f $s/a6l-recovery-switch.sh ] && [ -f $s/init.a6l-recovery-switch.rc ] && [ -f $s/sepolicy/vendor/file_contexts ] ||
      die "recovery switch: files missing in $s"
    ! grep -q $'\r' $s/a6l-recovery-switch.sh $s/init.a6l-recovery-switch.rc || die "recovery switch: CR line endings in the script or rc"
  fi
  log "recovery switch: $([ $SWITCH = 1 ] && echo "in the image" || echo "left out (A6L_RECOVERY_SWITCH=0)")"
  local t; for t in python3 unzip fdtget cpp flock; do command -v $t > /dev/null || die "missing host tool $t"; done
  [ -e /home/a6l/venv-abl/bin/python ] || log "note: /home/a6l/venv-abl missing (only the pipeline boot phase uses it)"
  [[ "$TAG" =~ ^[a-zA-Z0-9][a-zA-Z0-9._-]{0,63}$ ]] || die "A6L_TAG must be set (letters, digits, . _ -), the same for every phase"
  [ ! -e "$W/signed-target_files.zip" ] || log "note: $W already holds a signed target-files (a new build phase replaces it)"
  check_disk "${NEXT_PHASE:-build}"
  log "A6L_RELEASE_BUILD CHECK PASS (tag $TAG, tree $L, OUT_DIR $OUTREL, work $W)"
}

# ---- phase: prep ------------------------------------------------------------------------------------------------------
phase_prep() {
  as_user a6l prep; no_build_running; check_disk prep; mkdir -p "$W" "$RD"
  ( release_env; bash "$R/tools/rom-v2-pipeline.sh" "$TAG" prep ) > "$W/prep.log" 2>&1 || {
    tail -30 "$W/prep.log"; cp "$W/prep.log" "$RD/prep-failed.log"; die "pipeline prep failed ($W/prep.log)"; }
  grep -q PREP_DONE "$W/prep.log" || die "pipeline prep did not finish"
  grep -q 'INSTALLED-SET PASS' "$W/prep.log" "/home/a6l/rom-v2/stage-$TAG.log" 2>/dev/null || die "installed module set not confirmed by the stage"
  local D=$L/device/hisense/a6l RP=$L/device/hisense/a6l/rom/release/prebuilt
  # = the build-user.sh tree checks + the release prebuilts this build needs
  [ -f $D/rom/selinux/.prep-applied ] || die "rom/selinux/.prep-applied missing after prep"
  [ -f $D/rom/user/user.mk ] && [ -f $D/rom/user/init.a6l.gpu-pm.rc ] || die "rom/user/ missing in the tree"
  grep -q '^ifeq ($(TARGET_BUILD_VARIANT),user)$' $D/rom/debug/adbkey.mk || die "rom/debug/adbkey.mk has no variant gate in the tree"
  [ -f $D/rom/sepolicy/vendor/a6l_reboot_guard.te ] || die "a6l_reboot_guard.te missing in the tree"
  local f; for f in BoardConfig-release.mk release.mk recovery/recovery.fstab recovery/init.recovery.qcom.rc recovery/a6l-recovery-aux.sh; do
    cmp -s <(tr -d '\r' < "$R/device/hisense/a6l/rom/release/$f") <(tr -d '\r' < $D/rom/release/$f) ||
      die "tree rom/release/$f differs from the repository"; done
  sha_is $RP/Image.gz-dtb 7dbeed3ad012f5e7014a0a507504080666c91afb3619a013d0f1869411daf4cb ||
    die "release Image.gz-dtb is not the sleep kernel + DTB (= the kernel blob of boot 903db5a0; before 4 Dec: acc24a2e of boot ed338859)"
  sha_is $RP/recovery-modules/sdhci-msm.ko $SDHCI_SHA || die "recovery sdhci-msm.ko is not the installed one"
  grep -q STAGE_RELEASE_PASS "/home/a6l/rom-v2/stage-release-$TAG.log" || die "release prebuilts not staged"
  # camera round: the stock tuning tables go into the build tree outside device/ (libcamera-vendor.mk, A6L_STOCK_TUNING_DIR);
  # the tree's camera library must be the repository's (the sync copies camera/ with its prebuilt folder)
  mkdir -p "$L/vendor/hisense/a6l-stock-tuning" || die "cannot create vendor/hisense/a6l-stock-tuning in the tree"
  local st; for st in imx576_a6l s5k3t1 hi846; do
    tr -d '\r' < "$STOCK_TUNING/${st}_stock.yaml" > "$L/vendor/hisense/a6l-stock-tuning/${st}_stock.yaml" || die "stage ${st}_stock.yaml"; done
  for st in $CAM_SET; do cmp -s "$R/device/hisense/a6l/camera/libcamera/prebuilt/$st" "$D/camera/libcamera/prebuilt/$st" ||
    die "tree camera/libcamera/prebuilt/$st differs from the repository"; done
  diff -rq --exclude=prebuilt --exclude='*.orig' --exclude='*.rej' --exclude=__pycache__ "$R/device/hisense/a6l" "$D" > "$RD/device-tree-diff.txt" 2>&1 || true
  log "tree: $(grep -c . "$RD/device-tree-diff.txt") workspace/tree difference line(s) in $RD/device-tree-diff.txt"
  log "A6L_RELEASE_BUILD PREP PASS"
}

# ---- phase: build -----------------------------------------------------------------------------------------------------
phase_build() {
  as_user a6l build; no_build_running; check_disk build; mkdir -p "$W" "$RD"
  local t0; t0=$(date +%s)
  log "build: OUT_DIR=$OUTREL user, pipeline build (log $W/build.log)"
  rm -f "$W/c-floor-stop"
  ( release_env; exec setsid bash "$R/tools/rom-v2-pipeline.sh" "$TAG" build ) > "$W/build.log" 2>&1 &
  local job=$! wd rc=0; c_floor_watch $job & wd=$!
  wait $job || rc=$?; kill $wd 2>/dev/null || true
  [ ! -e "$W/c-floor-stop" ] || die "build stopped, nothing lost: $(cat "$W/c-floor-stop")"
  [ $rc = 0 ] || { tail -40 "$W/build.log"; cp "$W/build.log" "$RD/build-failed.log"; die "build failed ($W/build.log)"; }
  grep -q BUILD_DONE "$W/build.log" || die "pipeline build did not finish"
  local tf; tf=$(ls -t "$P"/obj/PACKAGING/target_files_intermediates/lineage_gsi_a6l-target_files*.zip 2>/dev/null | head -1 || true)
  [ -n "$tf" ] && [ -s "$tf" ] || die "no target-files zip under $P/obj/PACKAGING/target_files_intermediates"
  [ "$tf" -nt "$W/prep.log" ] || die "target-files $tf is older than this tag's prep"
  echo "$tf" > "$W/unsigned-target-files.path"
  check_release_tf "$tf" unsigned
  printf '{"phase":"build","passed":true,"minutes":%d,"target_files":"%s","out_dir":"%s"}\n' $(( ($(date +%s) - t0) / 60 )) "$tf" "$O" > "$RD/build-receipt.json"
  log "A6L_RELEASE_BUILD BUILD PASS ($(( ($(date +%s) - t0) / 60 )) min) $tf"
}
check_release_tf() {   # check_release_tf <target-files> <label>: what a non-A/B release OTA needs (static, no keys)
  # (outputs go through variables: `unzip | grep -q` under pipefail can fail on SIGPIPE although it matched)
  local tf=$1 misc sprop vprop names
  misc=$(unzip -p "$tf" META/misc_info.txt); sprop=$(unzip -p "$tf" SYSTEM/build.prop); vprop=$(unzip -p "$tf" VENDOR/build.prop)
  names=$(unzip -Z1 "$tf")
  grep -qx 'ro.build.type=user' <<< "$sprop" || die "$2 target-files is not a user build"
  ! grep -qx 'ab_update=true' <<< "$misc" || die "$2 target-files is A/B (ab_update=true)"
  ! grep -qx 'use_dynamic_partitions=true' <<< "$misc" || die "$2 target-files uses dynamic partitions (no super on the A6L)"
  grep -qx 'full_recovery_image=true' <<< "$misc" || die "$2 target-files has no full_recovery_image=true"
  ! grep -qx 'ro.build.ab_update=true' <<< "$vprop" || die "$2 vendor build.prop says ro.build.ab_update=true (the Updater would use update_engine)"
  grep -qx 'RECOVERY/RAMDISK/lib/modules/sdhci-msm.ko' <<< "$names" || die "$2 recovery ramdisk has no sdhci-msm.ko (no eMMC in recovery)"
  [ "$(unzip -p "$tf" RECOVERY/RAMDISK/lib/modules/sdhci-msm.ko | sha256sum | cut -c1-64)" = $SDHCI_SHA ] || die "$2 recovery sdhci-msm.ko is not the installed-kernel build"
  grep -qx 'VENDOR/etc/recovery.img' <<< "$names" || die "$2 target-files has no VENDOR/etc/recovery.img (full recovery for install-recovery.sh)"
  tf_no_debug_ramdisk "$names" "$2"
  # camera round (15 Dec 2026): one set or no release (camera/libcamera/hwisp/README.md, "One set, built together")
  [ "$(unzip -p "$tf" VENDOR/lib/modules/qcom-camss.ko | sha256sum | cut -c1-64)" = $CAMSS_M9_SHA ] || die "$2 qcom-camss.ko is not the m9 module"
  local cf; for cf in $CAM_SET; do
    [ "$(unzip -p "$tf" VENDOR/$cf | sha256sum | cut -c1-64)" = "$(sha256sum < "$R/device/hisense/a6l/camera/libcamera/prebuilt/$cf" | cut -c1-64)" ] ||
      die "$2 vendor/$cf is not the repository's prebuilt"; done
  for cf in imx576_a6l s5k3t1 hi846; do grep -qx "VENDOR/share/libcamera/ipa/simple/${cf}_stock.yaml" <<< "$names" ||
    die "$2 target-files has no ${cf}_stock.yaml (camera without lens shading, stock noise profiles, white balance hold)"; done
  log "$2 target-files: camera set = kernel module m9, the repository's library, HAL and signed IPA module, three stock tables"
  log "$2 target-files: user, non-A/B, no dynamic partitions, full recovery image, recovery eMMC module present"
  if [ $SWITCH = 1 ]; then check_recovery_switch_tf "$tf" "$2"; else
    ! grep -q 'recovery-switch\|a6l-recovery/' <<< "$names" || die "$2 target-files carries the recovery switch although A6L_RECOVERY_SWITCH=0"
    log "$2 target-files: no recovery switch (A6L_RECOVERY_SWITCH=0)"; fi
}

# recovery switch (10 Dec 2026): everything the switch needs is in the target-files, the diagnostic image gives exactly the
# partition hash the flashing tools know, and the Lineage recovery it would write is the release's recovery.img. Logs the
# two partition hashes the switch can produce (image + zeroes up to 64 MiB).
DIAG_SLOT_SHA=8ecb8e9e4c5289cfe63c23eb32b749178935a6588673cea3a1b1ebee3c94b304
check_recovery_switch_tf() {   # check_recovery_switch_tf <target-files> <label>
  local msg
  msg=$(python3 -I - "$1" $DIAG_SLOT_SHA <<'PY'
import hashlib, sys, zipfile
z = zipfile.ZipFile(sys.argv[1]); SIZE = 67108864; names = set(z.namelist())
need = ['VENDOR/bin/a6l-recovery-switch.sh', 'VENDOR/etc/init/init.a6l-recovery-switch.rc', 'VENDOR/etc/a6l-recovery/diag.img',
        'VENDOR/etc/a6l-recovery/diag.slot.sha256', 'VENDOR/etc/recovery.img', 'IMAGES/recovery.img',
        'VENDOR/etc/selinux/vendor_file_contexts']
miss = [n for n in need if n not in names]
if miss:
    sys.exit('missing ' + ' '.join(miss))
slot = lambda b: hashlib.sha256(b + bytes(SIZE - len(b))).hexdigest()
d = z.read('VENDOR/etc/a6l-recovery/diag.img'); want = z.read('VENDOR/etc/a6l-recovery/diag.slot.sha256').decode().strip()
if want != sys.argv[2] or slot(d) != want:
    sys.exit('the diagnostic image does not give the partition hash ' + sys.argv[2][:16])
r = z.read('VENDOR/etc/recovery.img')
if r != z.read('IMAGES/recovery.img'):
    sys.exit('VENDOR/etc/recovery.img is not IMAGES/recovery.img')
for n, b in (('diag.img', d), ('recovery.img', r)):
    if len(b) % 4096 or len(b) > SIZE or b[:8] != b'ANDROID!':
        sys.exit(n + ' is not a boot image of whole 4 KiB blocks that fits the partition')
fc = z.read('VENDOR/etc/selinux/vendor_file_contexts').decode().splitlines()
if not any(l.split()[:1] == ['/vendor/bin/a6l-recovery-switch\\.sh'] and 'u:object_r:vendor_install_recovery_exec:s0' in l for l in fc):
    sys.exit('vendor_file_contexts does not label the switch vendor_install_recovery_exec')
for n in need[:2]:
    if b'\r' in z.read(n):
        sys.exit('CR line endings in ' + n)
print('recovery switch present; partition hash with diag %s, with lineage %s' % (want, slot(r)))
PY
  ) || die "$2 target-files: recovery switch: ${msg:-check failed}"
  log "$2 target-files: $msg"
}

# ---- phase: sign (= build-user.sh sign + otacerts check: release certificate, one entry) -------------------------------
phase_sign() {
  as_user a6l sign; no_build_running; check_disk sign; mkdir -p "$RD"
  local tf; tf=$(cat "$W/unsigned-target-files.path")
  [ -x "$HOSTOUT/bin/sign_target_files_apks" ] || die "otatools not built ($HOSTOUT/bin/sign_target_files_apks)"
  local ARGS=() apk n name base missing=0
  for apk in AdServicesApk FederatedCompute HalfSheetUX HealthConnectBackupRestore HealthConnectController OsuLogin \
             SafetyCenterResources ServiceConnectivityResources ServiceUwbResources ServiceWifiResources \
             TelecomServiceResources TelecomUi WebAppService WifiDialog com.android.appsearch.apk; do
    n=$apk; case $n in *.apk) ;; *) n=$n.apk;; esac; ARGS+=(--extra_apks "$n=$K/releasekey"); done
  while read -r name; do
    base=${name%.apex}; base=${base%.capex}
    if [ -s "$K/$base.pk8" ] && [ -s "$K/$base.x509.pem" ] && [ -s "$K/$base.pem" ]; then
      ARGS+=(--extra_apks "$name=$K/$base" --extra_apex_payload_key "$name=$K/$base.pem")
    else echo "MISSING release key for APEX $name"; missing=1; fi
  done < <(unzip -p "$tf" META/apexkeys.txt | grep -v 'private_key="PRESIGNED"' | sed -n 's/^name="\([^"]*\)".*/\1/p')
  [ $missing = 0 ] || die "APEX keys missing: Pierre decides (gen-release-keys.sh A6L_KEYS_ADD_MISSING=1 --apex-from <tf>)"
  # 14 Dec 2026: the LineageOS extra recovery key is no longer mapped onto the release key here (that put the same file
  # name twice into the recovery's otacerts.zip and the recovery refused to load its keys). lineage_gsi_a6l.mk empties
  # PRODUCT_EXTRA_RECOVERY_KEYS for a release; a target-files built before that change is refused here.
  ! unzip -p "$tf" META/misc_info.txt | grep -E '^extra_recovery_keys=.*[^ ]' ||
    die "target-files still names an extra recovery key (rebuild with the current lineage_gsi_a6l.mk)"
  # G8: was `unzip -l | grep -q` on BOOT/RAMDISK only. The boot image that ships is checked in the ota and images phases
  # (check_shipped_boot); here the build-made ramdisks, of which the recovery's ships.
  tf_no_debug_ramdisk "$(unzip -Z1 "$tf")" unsigned
  ARGS+=(--allow_gsi_debug_sepolicy)
  rm -rf "$W/tmp"; mkdir -p "$W/tmp"; rm -f "$(signed_tf)"
  log "sign: ${#ARGS[@]} key arguments (log $W/sign.log)"
  ( cd "$L"; export TMPDIR=$W/tmp PATH=$HOSTOUT/bin:$PATH
    sign_target_files_apks -p "$HOSTOUT" -o -d "$K" "${ARGS[@]}" "$tf" "$(signed_tf)" ) > "$W/sign.log" 2>&1 || {
      tail -30 "$W/sign.log"; die "sign_target_files_apks failed ($W/sign.log)"; }
  rm -rf "$W/tmp"
  local S; S=$(signed_tf)
  ( cd "$L"; export PATH=$HOSTOUT/bin:$PATH; check_target_files_signatures "$S" ) > "$W/check-sigs.txt" 2>&1 ||
    die "check_target_files_signatures failed ($W/check-sigs.txt)"
  local bad; bad=$(awk '/^[^ ].*:$/ { t = ($0 ~ /testkey|security\/(platform|shared|media|networkstack|sdk_sandbox|bluetooth|nfc)/) } t && /^  /' \
    "$W/check-sigs.txt" | grep -vc 'com.android.apex.cts.shim.apex' || true)
  unzip -p "$S" SYSTEM/build.prop > "$W/system-build.prop"
  grep -qx 'ro.build.tags=release-keys' "$W/system-build.prop" || die "ro.build.tags is not release-keys after signing"
  grep -qx 'ro.build.type=user' "$W/system-build.prop" || die "ro.build.type is not user"
  [ "$bad" = 0 ] || die "installed APK/APEX still test-signed: $bad (see $W/check-sigs.txt)"
  # PUBLIC certificates only: platform seinfo signer and every otacerts.zip entry must be the release certificates
  unzip -p "$S" SYSTEM/etc/selinux/plat_mac_permissions.xml > "$W/plat_mac_permissions.xml"
  python3 -I - "$S" "$W/plat_mac_permissions.xml" "$K/platform.x509.pem" "$K/releasekey.x509.pem" \
      "$L/build/make/target/product/security/platform.x509.pem" <<'PY' || die "release certificate check failed (see above)"
import base64, io, sys, zipfile
import xml.etree.ElementTree as ET
der = lambda t: base64.b64decode(''.join(l for l in t.splitlines() if l and not l.startswith('-----')))
tf, mac, plat, rel, tst = sys.argv[1:6]
plat, rel, tst = (der(open(p).read()) for p in (plat, rel, tst))
sig = [bytes.fromhex(s.get('signature')) for s in ET.parse(mac).getroot().iter('signer')
       if any(i.get('value') == 'platform' for i in s.iter('seinfo'))]
ok = bool(sig) and sig[0] == plat and plat != tst
print('platform signer:', 'release' if ok else 'NOT release')
with zipfile.ZipFile(tf) as z:
    names = [n for n in z.namelist() if n.endswith('/otacerts.zip')]
    if not any(n.startswith('RECOVERY/') for n in names):
        print('no RECOVERY/.../otacerts.zip'); ok = False
    for n in names:
        with zipfile.ZipFile(io.BytesIO(z.read(n))) as oz:
            members = [i.filename for i in oz.infolist()]
            certs = {der(oz.read(m).decode()) for m in members}
        # the recovery's zip reader (libziparchive) refuses an archive that holds one name twice; Java's does not
        single = len(members) == 1 and len(set(members)) == len(members)
        good = certs == {rel} and single
        print(f'{n}: {len(members)} entr{"y" if len(members) == 1 else "ies"}, {len(certs)} certificate(s), '
              f'{"release only, one entry" if good else "NOT one release entry"}'); ok &= good
sys.exit(0 if ok else 1)
PY
  check_release_tf "$S" signed
  grep -E '^ro\.(build\.(fingerprint|type|tags|user|host|version\.incremental|date\.utc)|system\.build\.fingerprint)=' "$W/system-build.prop" > "$RD/signed-build-props.txt" || true
  printf '{"phase":"sign","passed":true,"not_release_signed":%s,"platform_cert":"release","otacerts":"release"}\n' "$bad" > "$RD/sign-receipt.json"
  log "A6L_RELEASE_BUILD SIGN PASS $S"
}

# ---- phase: ota ---------------------------------------------------------------------------------------------------------
phase_ota() {
  as_user a6l ota; check_disk ota
  sha_is "$BOOT_INST" $BOOT_INST_SHA || die "boot image 903db5a0 missing ($BOOT_INST)"
  cp "$BOOT_INST" "$W/boot.img"
  check_shipped_boot "$W/boot.img" "boot image of the update package"
  rm -rf "$W/ota"
  A6L_TREE=$L A6L_OUT_DIR=$OUTREL A6L_KEYDIR=$K A6L_RELEASE_TAG=$TAG \
    bash "$R/tools/release/make-ota-from-signed.sh" "$(signed_tf)" "$W/boot.img" "$W/ota" || die "make-ota-from-signed.sh failed"
  cp "$W/ota/"*.sha256sum "$W/ota/a6l.json" "$RD/"
  log "A6L_RELEASE_BUILD OTA PASS $W/ota (publish: tools/release/publish-ota.sh $W/ota <release-tag> --check)"
}

# ---- phase: images (what a first install flashes; done with the kit tools, not with fastboot) ----------------------------
phase_images() {
  as_user a6l images; check_disk images
  local S n I=$W/images; S=$(signed_tf); [ -s "$S" ] || die "no signed target-files ($S)"
  rm -rf "$I"; mkdir -p "$I"
  for n in system vendor; do
    unzip -p "$S" IMAGES/$n.img > "$I/$n.img"
    [ "$(head -c 4 "$I/$n.img" | od -An -tx1 | tr -d ' ')" != 3aff26ed ] || die "$n.img is sparse (board says TARGET_USERIMAGES_SPARSE_EROFS_DISABLED)"
    python3 -I - "$I/$n.img" "$I/$n.erofs" <<'PY'
import struct, sys
src, dst = sys.argv[1:3]
with open(src, 'rb') as f:
    f.seek(1024); sb = f.read(128)
    assert sb[:4] == bytes.fromhex('e2e1f5e0'), 'not erofs'
    size = struct.unpack_from('<I', sb, 36)[0] << sb[12]
    f.seek(0)
    with open(dst, 'wb') as o:
        left = size
        while left:
            b = f.read(min(left, 1 << 22)); assert b, 'short image'
            o.write(b); left -= len(b)
PY
    rm -f "$I/$n.img"
  done
  cp "$BOOT_INST" "$I/boot.img"; sha_is "$I/boot.img" $BOOT_INST_SHA || die "boot copy differs"
  check_shipped_boot "$I/boot.img" "boot image of the images"
  unzip -p "$S" IMAGES/recovery.img > "$I/recovery.img"
  [ "$(stat -c %s "$I/recovery.img")" -le 67108864 ] || die "recovery.img larger than the 64 MiB recovery partition"
  # dtbo: the build's prebuilt table (V74 recovery-dtbo.img) padded to the 8 MiB partition = the installed dtbo 69251122
  unzip -p "$S" IMAGES/dtbo.img > "$I/dtbo.img"; truncate -s 8388608 "$I/dtbo.img"
  sha_is "$I/dtbo.img" $DTBO_INST_SHA || die "dtbo.img (padded) is not the installed dtbo 69251122"
  ( cd "$I" && sha256sum boot.img dtbo.img recovery.img system.erofs vendor.erofs > SHA256SUMS )
  cp "$I/SHA256SUMS" "$RD/images-SHA256SUMS"
  # what the whole 64 MiB recovery partition hashes to with each recovery in it (image + zeroes): the recovery switch
  # reports these, and the flashing tools know the partition by this hash
  { echo "$DIAG_SLOT_SHA  diag"
    echo "$( { cat "$I/recovery.img"; head -c $((67108864 - $(stat -c %s "$I/recovery.img"))) /dev/zero; } | sha256sum | cut -c1-64)  lineage"
  } > "$I/RECOVERY-PARTITION-SHA256"
  cp "$I/RECOVERY-PARTITION-SHA256" "$RD/recovery-partition-SHA256"
  log "A6L_RELEASE_BUILD IMAGES PASS $I"; cat "$I/SHA256SUMS"
}

[ $# -ge 1 ] || usage
phases=("$@"); [ "$1" = all ] && phases=(check prep build sign ota images)
for ph in "${phases[@]}"; do case $ph in check|prep|build|sign|ota|images) ;; *) die "unknown phase $ph";; esac; done
[[ "$TAG" =~ ^[a-zA-Z0-9][a-zA-Z0-9._-]{0,63}$ ]] || die "A6L_TAG must be set (letters, digits, . _ -), the same for every phase"
for i in "${!phases[@]}"; do
  ph=${phases[$i]}; NEXT_PHASE=${phases[$((i + 1))]:-}
  [ "$ph" = check ] && NEXT_PHASE=${NEXT_PHASE:-build}
  case $ph in
    check) phase_check ;; prep) phase_prep ;; build) phase_build ;; sign) phase_sign ;; ota) phase_ota ;; images) phase_images ;;
  esac
done
