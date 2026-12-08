# SPDX-License-Identifier: Apache-2.0
# A6L RELEASE product additions (release-prep, 27 Sep 2026; docs/release-prep-20260927.md). Inherited from
# lineage_gsi_a6l.mk ONLY when the build environment has A6L_RELEASE=1 (tools/rom-v2-pipeline.sh A6L_RELEASE=1 ...).
# Default builds (r1-r3 and any r4 made the old way) are unchanged.
# Radio defaults live in rom/rom.mk (enabled for installed ROMs), not in this optional product addition.
# 0001-release-defaults.patch records the older bring-up defaults; do not reapply it to the current product.

# --- LockSettings needs a Gatekeeper HAL: r3 has NONE (gatekeeperd: "Could not find Gatekeeper device") -> no PIN/pattern,
# no credential-bound CE keys once FBE is on. Software Gatekeeper (same trust level as KeyMint nonsecure: no TEE).
PRODUCT_PACKAGES += \
    com.android.hardware.gatekeeper.nonsecure

# --- LineageOS Updater: self-hosted JSON (Lineage 24 v2 format, list of builds) on the public repo's raw URL.
# raw.githubusercontent.com is used because the Updater's JSON fetch does NOT follow redirects (OkHttp followRedirects(false))
# while github.com/.../releases/latest/download/... is a 302. The OTA zip itself can be a GitHub Release asset (the
# download client follows redirects). The file name is written out (a6l.json, not {device}.json): a non-ro property value
# is limited to 91 bytes and the {device} form is 95 (build error, 8 Dec 2026); this one is 90.
PRODUCT_SYSTEM_EXT_PROPERTIES += \
    lineage.updater.uri=https://raw.githubusercontent.com/PaddleStroke/hisense-a6l-lineageos/main/updater/a6l.json

# --- installable Lineage recovery (non-A/B OTA path: Updater -> RecoverySystem.installPackage -> uncrypt -> BCB -> recovery)
PRODUCT_COPY_FILES += \
    device/hisense/a6l/rom/release/recovery/init.recovery.qcom.rc:$(TARGET_COPY_OUT_RECOVERY)/root/init.recovery.qcom.rc

# --- update packages: no check of the kernel against Android's list of qualified kernel branches. With a kernel in the
# build (BoardConfig-release.mk, for the recovery image) the build records its version and config in the target-files, and
# ota_from_target_files then refuses: "No kernel entry found for kernel version 7.2" (8 Dec 2026). The A6L runs a
# mainline-based kernel, which has no entry in that list by construction, and the update package does not carry a kernel
# built here anyway (make-ota-from-signed.sh injects the A6L boot image). The HAL part of the VINTF check stays on.
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false
