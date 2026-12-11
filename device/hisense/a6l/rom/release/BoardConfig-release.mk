# SPDX-License-Identifier: Apache-2.0
# A6L RELEASE board flags (release-prep, 27 Sep 2026). Included from BoardConfig.mk only with A6L_RELEASE=1.
# Built as rel1 to rel4 (8 to 10 Dec 2026) with `A6L_TAG=<tag> bash tools/release/build-release.sh all` (pipeline prep +
# build with A6L_RELEASE=1 A6L_KERNEL=installed, `m ... target-files-package otatools`, sign, ota, images); system and
# vendor of each were flashed on the test phone with the kit tools. Not proven yet (11 Dec 2026): installing the update
# package, from Settings or from the recovery.
#
# Boot chain facts (docs/flash-20260924.md 1): A-only, fixed GPT, no super; ABL = Qualcomm LinuxLoader, boot header v1,
# Image.gz + appended DTB, vbmeta flags=2 + unlocked -> AVB result 5 accepted, nothing is verified. Normal boot reads the
# dtbo PARTITION; the recovery path uses the recovery_dtbo embedded in recovery.img (as the V74 diagnostic recovery).

# --- kernel for the build-made boot/recovery images: Image.gz-dtb staged by tools/release/stage-release-prebuilts.sh for
# the pipeline's A6L_KERNEL (4 Dec 2026: tools/release/build-release.sh uses A6L_KERNEL=installed in its sleep variant =
# Image 662f91f1 + DTB 87a7ef9a, the kernel of boot 903db5a0 on the spare; before: Image 884deae2 + DTB db567625 of boot
# ed338859. Same export CRCs: the recovery modules are ABI-checked against that kernel). Only the
# RECOVERY image uses it. The build-made boot.img (generic ramdisk without sdhci-msm) is never shipped: the OTA and the
# images carry the A6L boot (tools/Prepare-RomV2Boot.py / boot 903db5a0), injected by tools/release/make-ota-from-signed.sh.
TARGET_NO_KERNEL := false
# The GSI product we inherit (lineage_gsi_arm64.mk) sets TARGET_NO_KERNEL_OVERRIDE := true, which switches off
# vendor/lineage/build/tasks/kernel.mk, the only place with the rule that copies TARGET_PREBUILT_KERNEL to
# $(PRODUCT_OUT)/kernel. Without it: "kernel, needed by recovery.img, missing and no known rule" (8 Dec 2026).
TARGET_NO_KERNEL_OVERRIDE := false
TARGET_PREBUILT_KERNEL := device/hisense/a6l/rom/release/prebuilt/Image.gz-dtb
TARGET_FORCE_PREBUILT_KERNEL := true
BOARD_BOOT_HEADER_VERSION := 1
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 4096
BOARD_MKBOOTIMG_ARGS += --header_version 1 --kernel_offset 0x00008000 --ramdisk_offset 0x01000000 \
    --second_offset 0x00f00000 --tags_offset 0x00000100
# = rom-v2 boot cmdline WITHOUT androidboot.selinux=permissive (user builds are enforcing whatever the cmdline says)
BOARD_KERNEL_CMDLINE := console=ttyMSM0,115200n8 earlycon=a6lfb keep_bootcon androidboot.hardware=qcom loglevel=6 \
    clk_ignore_unused pd_ignore_unused regulator_ignore_unused panic=0 a6l_probe=1 a6l_manual_usb=1 \
    androidboot.boot_devices=soc@0/c0c4000.mmc firmware_class.path=/vendor/firmware printk.devkmsg=on androidboot.mode=normal
BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 67108864
BOARD_DTBOIMG_PARTITION_SIZE := 8388608
# The real cache partition (256 MiB, firmware/raw-backup-20260914/partition-map.json). The inherited GSI value is 16 MiB and
# an empty one stops ota_from_target_files ("can't determine the cache partition size", assert in blockimgdiff, 8 Dec 2026).
# No cache image is built (gsi_release.mk: PRODUCT_BUILD_CACHE_IMAGE := false), so the build does not write cache_size to
# misc_info either: tools/release/make-ota-from-signed.sh reads this line and adds it to the copy it packages.
BOARD_CACHEIMAGE_PARTITION_SIZE := 268435456

# --- recovery: full Lineage recovery in the recovery partition (replaces the V74 diagnostic recovery when installed!)
TARGET_NO_RECOVERY := false
BOARD_USES_RECOVERY_AS_BOOT := false
BOARD_USES_FULL_RECOVERY_IMAGE := true
BOARD_INCLUDE_RECOVERY_DTBO := true
BOARD_PREBUILT_DTBOIMAGE := device/hisense/a6l/rom/release/prebuilt/dtbo.img
TARGET_RECOVERY_FSTAB := device/hisense/a6l/rom/release/recovery/recovery.fstab
TARGET_RECOVERY_PIXEL_FORMAT := RGBX_8888
TARGET_USERIMAGES_USE_EXT4 := true
# eMMC (sdhci-msm is a module), splash-framebuffer display for minui (a6l_simplefb -> simpledrm), touch (edt-ft5x06).
# Empty if the release prebuilts were not staged: tools/release/build-release.sh refuses a target-files whose recovery
# ramdisk has no sdhci-msm.ko (a recovery without it cannot see the eMMC).
# The ROM does NOT write this recovery by itself, and an update does not either: /vendor/bin/install-recovery.sh and
# /vendor/etc/recovery.img are in the image, but no service starts the script (no vendor_flash_recovery in rel4) and
# the applypatch it calls is not installed, so the Updater's "Update recovery" preference does nothing (review
# 11 Dec 2026). The recovery gets into its partition by the recovery switch (below; every write needs the owner's yes)
# or by the kit tools. A first install is done with the kit tools, not with fastboot.
BOARD_RECOVERY_KERNEL_MODULES := $(wildcard device/hisense/a6l/rom/release/prebuilt/recovery-modules/*.ko)
BOARD_RECOVERY_KERNEL_MODULES_LOAD := $(BOARD_RECOVERY_KERNEL_MODULES)
# Rules for the recovery's own policy only (recovery_only): mount /cache, release the USB pull-up (rel4, 10 Dec 2026).
BOARD_VENDOR_SEPOLICY_DIRS += device/hisense/a6l/rom/release/recovery/sepolicy/vendor

# --- recovery switch (10 Dec 2026, rom/release/release.mk): file label of /vendor/bin/a6l-recovery-switch.sh, which runs
# in the platform domain vendor_install_recovery. No rule is added to that domain.
ifeq ($(A6L_RECOVERY_SWITCH),1)
BOARD_VENDOR_SEPOLICY_DIRS += device/hisense/a6l/rom/release/recovery-switch/sepolicy/vendor
endif

# --- OTA: non-A/B full block OTA, installed by the recovery above
AB_OTA_UPDATER := false
TARGET_OTA_ASSERT_DEVICE := a6l
# No AVB: the stock vbmeta (flags=2) disables verification and the unlocked ABL cannot enforce a custom key; an AVB
# vbmeta built with our key would only be cosmetic (and the GSI config would sign with the AOSP test keys otherwise).
BOARD_AVB_ENABLE := false
