# Hisense A6L: LineageOS 24 (Android 17) port

An unofficial LineageOS 24 / Android 17 port for the **Hisense A6L (HLTE730T)**: Snapdragon 660, front 1080x2340 LCD and
a rear 720x1440 e-ink panel. It is built on a mainline-based Linux 7.2 kernel, Mesa freedreno for the GPU, libcamera
for the cameras and an A6L-specific e-ink stack (mirror, LCD/e-ink switching, lock-screen clock).

This repository holds the device tree, kernel patches and device-tree overlays, the flashing
tools and the dated engineering notes. An experimental **user build** is available in [Releases](https://github.com/PaddleStroke/hisense-a6l-lineageos/releases). See [Installation](#4-installation) before you plan anything.

## 1. Status

The maintained checklist is [docs/port-status.md](docs/port-status.md). Hardware baseline: 16 Oct 2026; [GitHub issue review and pending fixes](docs/github-issues-20261027.md): 27 Oct 2026; source review: 20 Nov 2026 (fixes in source only, **no new build and nothing tested on the phone yet**; list in port-status).

**Works** (checked on the phone):
- boot and restart; SELinux **enforcing**;
- LCD, touch, GPU;
- rear e-ink: mirror, LCD/e-ink switching, e-ink key wake, lock-screen clock;
- CPU frequency scaling on both clusters;
- hardware video decode/encode;
- all 3 cameras (photo, video, autofocus, flash/torch). Image quality is a little below stock;
- speaker, earpiece, wired headset, microphone;
- Wi-Fi, Bluetooth, GNSS, sensors;
- charging and battery status, thermal mitigation (see the cold/heat note below);
- Google Play access (owner confirmed restored on 16 October; cause unknown).

**Partial:**
- Mobile data, calls and SMS work. **VoLTE does not**: the tested carrier (Orange France) refuses Hisense devices on
  its network side. This is not a ROM bug, and only one carrier was tried.
- Idle power: a fix for the overnight drain was verified live. An unplugged overnight measurement is still missing.
- The release ("user") build works, with known bugs. See [4.4](#44-user-release-build-vs-userdebug-build).

**Not working / open:**
- Front touch can miss contacts while USB is connected; unplugging fixes it in the owner’s test. A charger-aware candidate is [installed; USB touch and post-sleep touch tests passed; the two-press report was explained by debug Stay Awake](docs/touch-charger-integration-20261016.md).
- **Touch/keyboard haptics:** the public October 13 build can drop effect-based vibrations. A [tested HAL fix](docs/github-issues-20261027.md#3-touch-and-keyboard-haptics) is prepared; it is not yet in a published ROM.
- **Stability.** Occasional hard resets and freezes under heavy load were seen on several days. The cause is unknown.
- **No /data encryption.** /data is plain ext4 (no FBE). Anyone holding the phone can read it.
- **Apps that require an unmodified, certified device** may refuse to run: banking, identity, some DRM apps. The
  bootloader is unlocked (`verifiedbootstate=orange`), there is an option to hide the unlocked bootloader to some apps. You can toggle it in App info.
- adb drops at every suspend (USB is not kept alive while asleep).
- **Updates from Settings > System > Updates do not work yet.** The published build cannot see any update feed. An
  OTA-capable build path is prepared but has never been built or tested; see [4.6](#46-over-the-air-updates-not-working-yet).
- No fingerprint reader support, no Widevine DRM, no Vulkan. The Wi-Fi MAC address is random at every boot.

**Charging in the cold or heat (source change of 20 Nov 2026, not in a published build, not tested on the phone).**
The charger driver now programs the PMIC's own JEITA soft-limit current reduction, as stock does: in the fuel gauge's
cool zone (about 0–10 °C) and warm zone (about 45–55 °C) the charge current is limited to 0.85 A (stock value), and
the PMIC keeps that limit while the phone sleeps on the charger. Between those zones charging is unchanged. The float
voltage compensation in those zones is not programmed (no reference for its encoding). Before this change any
reduction depended on the userspace charger guard (`a6l-chg-guard`), which acts only while the CPU is awake. The
module parameter `jeita_soft=0` restores the old behaviour. The module was compile-checked against the installed
kernel only.

La Poste’s original Identité Numérique app passed activation and account use with the [per-app compatibility option](docs/per-app-bootloader-compat-20261015.md). This does not provide Google certification or guarantee other apps will accept the device.

## 2. Warnings

- **Experimental software. It can brick your phone.** All flashing is done with low-level tools (Qualcomm EDL/Firehose
  and raw partition writes from a diagnostic recovery). A mistake can leave the phone unbootable. EDL may be the only way
  back, and only if you made your own backup first.
- **Your warranty is void**, and the bootloader unlock may not be reversible. The unlock changes persistent security
  state. Normal relocking is not possible with non-Hisense-signed images, and no relock procedure was ever tested.
- **Unlocking and installing erase all user data.** Back up everything first.
- **Back up the whole phone over EDL before anything else** (all partitions except userdata), and keep a copy off your
  PC. Restoring that backup was never tested end to end. Your modem calibration (`modemst1/2`, `fsg`) and `persist` are
  unique to your phone: never use another phone's copies.
- **The flashing tools are pinned to the developer's phone and laptop** (see [4.1](#41-read-this-first)). They refuse to
  run on any other phone. This is on purpose.
- Only one unit was tested: an HLTE730T with 128 GB eMMC on stock firmware L1632.6.01.04 (Android 9). Other variants
  (B1/B6, other storage sizes, other stock versions) are untested.
- Do not use it as your only phone for anything critical: emergency calls, 2FA, banking.

## 3. Requirements

**Phone**
- Hisense A6L, model HLTE730T.
- Stock Android 9. The install tools check for the fingerprint of firmware L1632.6.01.04.
- Battery at 60 % or more for the EDL install. The tools refuse below 40–60 %, depending on the step.

**Computer**
- A Linux PC with a direct USB connection.
  - Bootloader (fastboot) traffic was unreliable through Windows/WSL USB forwarding. It worked on a native Linux laptop
    once `fwupd` was stopped and the runtime USB quirk `18d1:d00d:k` (no link power management) was applied.
  - The first EDL backup was made on Windows with a patched `edl` (see below). Later EDL work ran on Linux.
- A reliable USB data cable.
- The laptop tools assume a GNOME desktop (`gnome-session-inhibit` keeps the laptop awake during a flash), a non-root
  user, `/usr/bin/python3` and `/usr/bin/adb`. Each run needs about 12 GB of free disk space.
- A Linux build machine, only if you build from source (see [5](#5-building-from-source)).

**Software**
- Python 3.
- Android platform-tools: `adb` and Google `fastboot` 37.0.1 were used.
- [bkerler/edl](https://github.com/bkerler/edl) at commit `2f8e89a848afaaef68997fcbcb5b178d958d497b`, plus
  `tools/edl-a6l-windows.patch` (Sahara/serial fixes) and `pyusb`/`libusb`.
- The SDM660 Firehose programmer `prog_emmc_ufs_firehose_Sdm660_ddr_30060000.elf` (the one used has SHA-256
  `6003242582a610712c6b32c8f09475fb78a166e4bb3b018e9f01a7b9bb083642`). It is **not redistributed here**. A6L community
  sources describe where it comes from (see [Credits](#8-credits-and-licence)). A generic SDM660 loader is not a
  substitute.
- For the bootloader unlock: a `fastboot` built from AOSP `system/core` with the A6L vendor command added
  (`tools/Prepare-FastbootVendorCommand.py`).

## 4. Installation

### 4.1 Read this first

- **Images:** the latest user build (boot, dtbo, system, vendor) is on the [Releases](https://github.com/PaddleStroke/hisense-a6l-lineageos/releases) page, with
  checksums and an install route by `fastboot flash`. A [community Windows 11 installation](#45-community-windows-11-installation-report) succeeded; the developer has not independently reproduced it. The flash kits,
  the stock firmware backup and the build outputs are not published (see `.gitignore`).
- **The tools are not plug-and-play for another phone.** On purpose, they hard-code and check:
  - the developer's phone serial and its Sahara/EDL identity;
  - its GPT, byte for byte (the GPT holds a disk GUID unique to each phone);
  - the hashes of its stock partitions;
  - the laptop account name and the physical USB port.
  To use them on your phone you must first make your own verified backup, then change these pins and review the
  result. That adaptation is **not documented** yet.
- The procedures below are what was done on the developer's phone, taken from the dated notes in `docs/`. They are a
  map, not a tested guide for new users.

**Partitions the ROM uses.** The A6L has one eMMC, an A-only layout and no dynamic partitions.
- The ROM writes `boot`, `dtbo`, `system` (EROFS) and `vendor` (EROFS).
- A wipe zeroes the first MiB of `metadata` and of `userdata`. The first boot then formats both as ext4.
  This resets the filesystem. Old data can remain recoverable from raw storage.
- `recovery` holds the diagnostic recovery, which is the maintenance path. The ROM never writes it. (The prepared OTA
  path in [4.6](#46-over-the-air-updates-not-working-yet) would replace it with the Lineage recovery.)
- `vbmeta` stays stock (verification disabled; the unlocked bootloader accepts this).
- Never written: `persist`, modem EFS (`modemst1/2`, `fsg`, `fsc`), `misc`, `devinfo`, the GPT and the bootloader
  chain.

### 4.2 First install from stock (the path actually taken)

This is the order of the steps on the developer's phone. Every step was attended and gated by hash checks.

1. **Read-only capture.** With USB debugging on:
   `pwsh ./tools/Collect-A6L.ps1 -Serial '<adb serial>'`.
   This collects diagnostic evidence. It is not a backup. See [docs/bringup.md](docs/bringup.md).
2. **Full EDL backup.**
   - Enter EDL with `adb reboot edl` from stock Android. The phone then shows up as USB `05c6:9008`.
   - Load the programmer with the patched `edl`, read the GPT and back up every partition except `userdata`.
   - Verify the result with `tools/Verify-RawBackup.py` and `tools/Verify-FirmwareBackup.py`.
     `tools/Resume-FirmwareBackup.py` resumes an interrupted read.
   - See [docs/bringup.md](docs/bringup.md), sections "EDL attempt" and "Successful firmware backup".
   - A hardware way into EDL (key combination or test point) is **not documented**. Without stock Android or the
     diagnostic recovery, there may be no way in.
3. **Bootloader unlock.** See [docs/unlock-checkpoint-20260915.md](docs/unlock-checkpoint-20260915.md),
   [docs/bootloader-inspection-20260914.md](docs/bootloader-inspection-20260914.md), and the
   [community procedure](https://github.com/tombaczynski/Hisense-A6L/blob/main/rooting.md).
   - The standard `fastboot flashing unlock` is rejected by this bootloader ("Unlock is not allowed!").
   - What worked:
     1. reboot to the bootloader;
     2. send the vendor command `Hisense unlock` with the patched client;
     3. read back both unlock flags;
     4. run `fastboot erase avb_custom_key` with the official client, which persists the change;
     5. reboot.
   - The first boot after the unlock showed "Decryption unsuccessful" and needed a factory reset.
   - The bootloader has no `fastboot boot` (no RAM boot), so every test image has to be written to a partition.
4. **Diagnostic recovery.**
   - A custom recovery (V74, later revisions labelled V75) was written to `recovery` over EDL, with full readback.
     Tools: `tools/Launch-ControlsV74CInstall.py` / `Run-LaptopDiagnosticInstall-user-v74c.py` and the V75 variants.
   - It boots an A6L mainline kernel and gives a root adb shell outside Android. Its adb serial is `HLTE730T-PROBE`.
   - These tools also require stock Android, so this step comes before the ROM install.
   - See [docs/recovery-v74-candidate-20260923.md](docs/recovery-v74-candidate-20260923.md) and
     [docs/usbrec-20260926.md](docs/usbrec-20260926.md).
5. **ROM install over EDL**, from stock Android, unlocked, with the battery at 60 % or more.
   - Laptop, in the kit directory:
     ```
     python3 Verify-RomV1Stage.py          # offline, must print "passed": true
     python3 Launch-RomV1Install.py && tail -f rom-v1-install-launch.log
     ```
   - The coordinator (`Run-LaptopRomInstall-v1.py`) checks the phone state, then runs `adb reboot edl`. The worker
     (`Write-LaptopRomV1.py`, using `RomFlashEngineV1.py` and `RomFlashLayoutV1.py`):
     - backs up every region it will touch;
     - refuses unless system/vendor/dtbo match the stock hashes;
     - writes boot, dtbo, vendor and system, and zeroes the first MiB of `metadata` and `userdata`;
     - reads every written range back, then powers the phone off.
   - Firehose commands are allowlisted (no erase, no patch).
   - **Keep `capture-rom-v1-install/`**: it holds the backup that `Launch-RomV1Restore.py` needs to go back to stock.
   - See [docs/flash-20260924.md](docs/flash-20260924.md).
6. **First boot.** Press Power.
   - The bootloader shows its orange-state warning.
   - The first boot formats `/metadata` and `/data` and takes 3–5 minutes.

### 4.3 Updating between rounds (keep-data kit)

Development builds came in "rounds", each shipped as a kit. A kit holds the images plus pinned copies of the tools.
An update writes **only the partitions that changed** among boot/dtbo/vendor/system, so **data is kept**. The update
runs over adb from the diagnostic recovery, not over EDL: EDL entry from LineageOS is unproven, because the A6L kernel
has no `reboot edl`.

1. **Stage the kit (build machine, offline).** The kit must be staged against the build that is **installed** on the
   phone.
   - `tools/Prepare-RomUpdateStage.py <new kit> <installed kit>` adds the update tools and the compatibility data.
   - It also runs dry runs and prints `A6L_UPDATE_STAGE_PASS` or `A6L_UPDATE_STAGE_FAIL`.
   - It refuses any change of signing key, of /data format, or a security-patch downgrade.
   - `tools/stage-rom-v2-kit-laptop.sh` copies the kit to the laptop and checks every hash there.
   - The per-round wrapper the developer used (`stage-round4-kit.py`) lives in the ignored `firmware/` tree and is not
     published.
2. **Check the kit (laptop, offline):**
   ```
   sha256sum -c --quiet KIT-SHA256SUMS && python3 Verify-RomV1Stage.py
   python3 Run-LaptopRomUpdate-v1.py --mode update --transport adb-recovery --dry-run
   ```
3. **Enter the diagnostic recovery.** Either:
   - `adb reboot recovery` from LineageOS (or pass `--enter-recovery` in the next step), or
   - unplug USB, hold Power until the phone is off, then Power+Volume Down, and choose Recovery in the bootloader menu.
   `adb devices` must show `HLTE730T-PROBE  recovery`.
4. **Flash:**
   ```
   python3 Launch-RomUpdateV1.py --mode update --transport adb-recovery --backup-policy hash-only [--enter-recovery]
   ```
   It checks:
   - the recovery identity;
   - the eMMC geometry against the GPT;
   - vbmeta, devinfo and the boot control block;
   - that the installed images are the kit's predecessor.
   Then it writes each changed image in chunks with an on-phone hash check, reads everything back, and re-hashes the
   protected regions (data, EFS, persist, recovery, GPT), which must be unchanged. A run takes from a few minutes (one
   image) to about 15 minutes (all four). Read
   `capture-rom-update-update-<UTC>/edl/report.json`:
   - `readback_verified` and `invariants_unchanged` must be true;
   - `worker_exit` must be 0.
5. **Boot Android from the recovery:**
   `adb -s HLTE730T-PROBE shell 'echo b > /proc/sysrq-trigger'`, or press Power if the phone is off.

If a run stops: keep USB connected, do not retry blindly, and read `report.json` first.

### 4.4 User (release) build vs userdebug build

| | userdebug ("round 29b") | user (release keys) |
|---|---|---|
| Purpose | development ROM, recommended for testing | daily use; testing apps that reject debug builds |
| Signing | test keys | the developer's private release keys |
| Root / `adb root` | yes | no |
| Kernel log kept after a crash | yes (copy in /data) | no |
| SELinux | enforcing | enforcing |
| Known issues | stability under load (open) | USB debugging comes up **enabled** on the published build. The init default is fixed in source and requires a new user build. Setup with USB plugged in can loop ("Copy apps & data" crash), so unplug during setup. Two hard resets were seen, cause unknown. |

Build recipe for the user build: `build-user.sh check | build | sign | images | audit | prekit`. It lives in the
ignored `firmware/` tree. The signing scripts are in `tools/release/` (`gen-release-keys.sh`, `sign-a6l-release.sh`).
Private keys are never part of this repository. If you build your own user build, you sign it with your own keys.

**Switching between test keys and release keys needs a data wipe**, in both directions. The platform signing
certificate changes, and Android cannot boot the old /data. The keep-data kit refuses this switch. The **wipe-data
mode** of the same tools handles it:

```
# phone booted in LineageOS (the kit's predecessor build), exactly one adb device, battery >= 50 %
python3 Run-LaptopRomUpdate-v1.py --mode update --wipe-data --confirm-wipe <phone serial> --transport adb-recovery \
        --backup-policy hash-only --enter-recovery --dry-run
python3 Launch-RomUpdateV1.py --mode update --wipe-data --confirm-wipe <phone serial> --transport adb-recovery \
        --backup-policy hash-only --enter-recovery
```

- The kit must have been staged for a wipe (`Prepare-RomUpdateStage.py ... --wipe-data`).
- The mode accepts only the key-switch compatibility problems.
- It writes the images and reads them back. **Only then** does it zero the first MiB of `metadata` and `userdata`.
  It checks that neither is mounted, and that everything else is unchanged.
- The coordinator's expected serial is a constant set to the developer's phone.
- **Back up first:** photos and files (`adb pull /sdcard/...`), app data, 2FA apps. Also note any
  `persist.vendor.a6l.*` setting you changed by hand: it lives only in /data and will be lost.
- After the flash, the first boot formats /data and takes about 3 minutes. If it lands in the diagnostic recovery
  instead, reboot with the sysrq command above.
- Updates between two builds signed with the **same** keys keep data with the normal kit.

### 4.5 Community Windows 11 installation report

[Issue #1](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/1) reports a successful installation of
`v0.1-user-20261013` on another HLTE730T with an already-unlocked bootloader, using Windows 11 and the
community **A9 fastboot** linked from [these A6L notes](https://github.com/tombaczynski/Hisense-A6L/blob/main/rooting.md).
The reporter used a USB 2.0 hub, `fastboot -S 256M flash system system.img`, and wiped metadata/userdata for the
initial installation. The command list and driver workaround are in the issue. These are one tester's results,
not an independently reproduced general Windows installer.

The report also flashed the phone's `vbmeta` using `--disable-verity --disable-verification`.
**The release does not include a `vbmeta.img`.** The report does not identify its source or hash, so do not use
an arbitrary vbmeta image or assume that extra write is required. The developer's guarded EDL/recovery route
retains and verifies the phone's existing stock vbmeta. Never erase userdata when merely updating an existing
compatible installation; the first-install wipe in the report destroys apps and data.

For the public build's radio and haptic reports, see the
[issue review and non-root diagnostics](docs/github-issues-20261027.md).

### 4.6 Over-the-air updates (not working yet)

Goal: fix a bug, build, and the phone installs the new build over Wi-Fi from **Settings > System > Updates**.
State on 20 Nov 2026: **prepared in source only. No OTA-capable build exists, nothing of it ran on a phone.**

Why the published build cannot update: it was built without `A6L_RELEASE=1`. Its update URL is a placeholder, its
vendor properties say the phone is A/B (it is not), and the `recovery` partition holds the diagnostic recovery, which
cannot install update packages.

How the prepared path works (`A6L_RELEASE=1`, `device/hisense/a6l/rom/release/`):
1. The build is a non-A/B user build with release keys and a full **Lineage recovery** (`recovery.img`). The phone is
   A-only, with no dynamic partitions.
2. The Updater reads `updater/a6l.json` on `main` of this repository, through `raw.githubusercontent.com`. It shows an
   entry only if its `type` matches `ro.lineage.releasetype` (UNOFFICIAL), its timestamp is newer than the installed
   build, and its SDK level is not lower. The feed holds `[]` today.
3. The Updater downloads the zip to /data. It then writes the install request and block map to **/cache** (mounted
   since 20 Nov 2026) and reboots to the recovery.
4. The Lineage recovery checks the signature against the release certificate. It writes system, vendor and boot,
   then reboots. The dtbo partition is not part of the package.

Scripts (WSL):
- `tools/release/build-release.sh`: phases `check prep build sign ota images`, run with `A6L_TAG=<tag>`. `check` writes
  nothing. Sign, OTA and images are checked against the release certificate and the installed boot/dtbo hashes.
- `tools/release/publish-ota.sh <ota-dir> <release-tag> --check | --push`: uploads the zip as a GitHub release asset,
  checks the download, then adds it to the feed. Only `--push` makes the update visible to phones.

What is still unproven, in short (full list: [docs/port-status.md](docs/port-status.md), 20 Nov 2026):
- No `A6L_RELEASE=1` build has ever run.
- The Lineage recovery has never booted on the A6L. Its kernel is the installed one (boot `ed338859`) with three
  modules: eMMC, splash framebuffer and touch. The display depends on the bootloader's splash framebuffer. Volume and
  power keys are built into the kernel. adb in this recovery is untested. Without a screen, the recovery still installs
  a requested update unattended, using AOSP's stub UI.
- **Installing the Lineage recovery replaces the diagnostic recovery.** The keep-data kits (4.3), rollbacks (6) and the
  root shell outside Android depend on the diagnostic recovery. Back up the `recovery` partition first, so the
  diagnostic recovery can be written back.
- The first OTA-capable build has to be installed by hand (fastboot), since the published build cannot see the feed.
  It keeps data when it is signed with the same release keys.

## 5. Building from source

Outline. **The public repository is not enough to reproduce a build.**

1. **Host.** Ubuntu 24.04. The developer used WSL2 with 48 GB RAM and 16 GB swap for WSL.
   - Plan for roughly 270 GB for the source tree and the userdebug `out/`, plus about 185 GB for a separate user
     `OUT_DIR`.
   - A full build takes several hours: about 4 h for the last user build, 6–8 h estimated from scratch.
   - Keep the source on the Linux filesystem, not on `/mnt/c`.
2. **Source.** `tools/prepare-linux-build.sh` installs the build dependencies, runs
   `repo init -u https://github.com/LineageOS/android.git -b lineage-24.0` and syncs, then copies
   `device/hisense/a6l` into the tree.
   - The exact revisions used were saved as `a6l-source-revisions.xml` in `lineage-manifest/`, which is **not
     published** (gitignored).
   - Soong needs a memory limit on this host: `tools/Configure-SoongMemory.py` and `A6L_SOONG_GOMEMLIMIT`.
3. **Kernel.** Linux 7.2.3, based on [sdm660-mainline](https://github.com/sdm660-mainline/linux).
   - A6L patches, configs and device-tree overlays are in `device/hisense/a6l/kernel/`.
   - The kernel trees and build scripts lived on the build machine. They are only partly in this repo.
4. **Product and pipeline.** The lunch target is `lineage_gsi_a6l` (`lunch lineage_gsi_a6l <aosp_target_release> userdebug`; the release used was `cp2a`).
   - `tools/rom-v2-pipeline.sh <tag> prep build boot qemu flash` does the rest:
     - prep: syncs the subtrees, stages the prebuilts, builds the DT;
     - build: `m systemimage vendorimage`;
     - boot: packages `boot.img`/`dtbo.img` and checks them with an emulation of the captured bootloader;
     - qemu: test boot in QEMU;
     - flash: install test on a virtual eMMC;
     - then it creates the kit.
   - Use the same tag across `prep`, `build` and `boot`. Packaging requires a completed system and vendor build
     for that tag. The staging phase rebuilds the charger, front touchscreen, and proximity modules against
     the selected kernel's build objects.
   - Useful environment flags: `A6L_KERNEL=r5`, `A6L_SEPOLICY_ROM=1`, and `A6L_SELINUX_PREP=1` (required for enforcing
     and user builds).
5. **Private inputs.** `tools/stage-rom-v2-prebuilts.sh` pulls firmware blobs and modules from local paths and from
   the developer's private stock backup (`firmware/`, gitignored). Proprietary firmware is not redistributed. You need
   to extract it from **your own** phone's backup. That extraction is **not documented** as a standalone procedure.
6. Later rounds were built incrementally and audited image by image, with per-round scripts that are not published.
7. **Release (OTA-capable) build, not run yet:** `A6L_TAG=<tag> bash tools/release/build-release.sh check`, then
   `... all` (= `check prep build sign ota images`). It uses the environment of the 13 Oct user build plus
   `A6L_RELEASE=1 A6L_KERNEL=installed` (the kernel and the 134 vendor modules on the phone, recorded in
   `device/hisense/a6l/kernel/rom-v2/installed-modules-ed338859.sha256`). The release keys must be in
   `/home/a6l/.android-certs`. `check` refuses when the WSL disk image could fill C: (override `A6L_ACCEPT_VHDX_RISK=1`).
   The 13 Oct user build took about 4 h, and a build from scratch is estimated at 6–8 h. An incremental build in the
   existing `out-user` may be shorter, but no timing has been recorded. With `A6L_KERNEL=installed`, `tools/Prepare-RomV2Boot.py` reproduces the installed boot
   image `ed338859` byte for byte (see port-status, 20 Nov 2026).
   Host self-test: `bash tools/tests/test-build-release.sh`. CI (`.github/workflows/ci.yml`) runs the self-contained
   host test suites on every push and pull request.

Start with [docs/build-checkpoint.md](docs/build-checkpoint.md), [docs/merge-20260925.md](docs/merge-20260925.md),
[docs/rom-r6-build-20260929.md](docs/rom-r6-build-20260929.md) and
[docs/release-prep-20260927.md](docs/release-prep-20260927.md).

## 6. Recovery and rollback

- **Get to a root shell outside Android.** Boot the diagnostic recovery (see [4.3](#43-updating-between-rounds-keep-data-kit),
  step 3). It reads `/data` (not encrypted) for logs and tombstones, and it is the transport for every update.
- **Phone stuck on a backlit black screen** after a restart with USB plugged in: unplug USB first, then force it off
  by holding Power, and reboot.
- **Undo a keep-data update.** If the update was run with `--backup-policy snapshot`,
  `Launch-RomUpdateV1.py --mode rollback --transport adb-recovery --update-capture <capture>/edl` writes the saved
  partitions back.
  - To resume an interrupted snapshot rollback, reuse the same `--update-capture` and add
    `--resume-rollback <interrupted-rollback-capture>/edl`. The updater checks the original snapshot,
    the interrupted write record and the protected-region hashes before proceeding.
  - Hash-only updates (the default) save no partition copies. Make a fresh staging copy of the old image kit
    (with `images/` and the original ROM v1 tools) and run
    `Prepare-RomUpdateStage.py <fresh-old-kit> <currently-installed-kit>`. Run the regular keep-data update
    from the resulting reverse kit if its compatibility check passes. The original forward kit still expects
    its own predecessor and cannot serve as this reverse kit.
  - If a hash-only update is interrupted and the phone is still in diagnostic recovery, run the same kit
    with `--mode update --transport adb-recovery --resume-update <interrupted-update-capture>/edl`.
    The receipt must be from a version of the worker that records both kits' image hashes. For an interrupted
    wipe, also use `--wipe-data --confirm-wipe <serial> --from-recovery`.
    The receipt authorizes rewriting its recorded incomplete partitions. It is for the interrupted operation
    before any separate flash or restore has changed those partitions.
  - A rollback across a wipe is itself a wipe (see [4.4](#44-user-release-build-vs-userdebug-build)).
- **Back to stock Android.** Use `Launch-RomV1Restore.py` over EDL with the `capture-rom-v1-install/` backup from the
  first install.
  - It writes the saved partitions back byte for byte and zeroes the head of `userdata`. Stock recovery then has to
    wipe data.
  - Getting into EDL from LineageOS is unproven. Documented ways in: `adb reboot edl` from stock Android, or a hardware
    method (not documented).
  - The full restore has only been tested on a virtual eMMC, not on the phone.
  - Putting the stock recovery back is a separate EDL tool (`Run-LaptopDiagnosticRestore-user-*.py`).
- **Last resort.** Your own full EDL backup (step 2 of [4.2](#42-first-install-from-stock-the-path-actually-taken)).
  It does not cover RPMB, fuses or the separate e-ink SPI flash.

## 7. Repository layout

| Path | What |
|---|---|
| `device/hisense/a6l/` | Device tree: product makefiles, `rom/` (init scripts, fstab, sepolicy, the `user` variant, release/OTA prep), `kernel/` (patches, configs, DT overlays), `eink/`, `camera/`, `audio/`, `radio/`, `hals/`, `power/`, `wifi/`, `usb/`, `gnss/`, `sens/`, `video/`, `watchdog/` |
| `tools/` | Flashing tools (`RomFlash*`/`RomUpdate*` engines and layouts, `Launch-*`, `Run-Laptop*`, `Write-Laptop*`, `Prepare-RomUpdateStage.py`, `Verify-RomV1Stage.py`), build pipeline (`rom-v2-pipeline.sh`, `prepare-linux-build.sh`, `stage-*`), offline tests (`Test-*`, `tests/`), signing and SELinux helpers (`release/`). Many `*-vNN` files are historical bring-up steps. |
| `docs/` | Dated engineering notes. Start with `port-status.md`, then `handoff-20261005-claude.md` for the most recent history. Older "current" statements describe their date. |
| `research/` | Analysis notes and test evidence from the bring-up. |
| `firmware/`, `captures/`, `lineage-manifest/`, `references/`, `logs/` | Local only (gitignored): stock firmware, captures, kits, build inputs. Never publish these: they contain device identifiers, calibration data and proprietary files. |

## 8. Credits and licence

- [LineageOS](https://lineageos.org/) and AOSP.
- [sdm660-mainline](https://github.com/sdm660-mainline/linux) (kernel base), Mesa (freedreno), libcamera.
- [bkerler/edl](https://github.com/bkerler/edl) (Qualcomm EDL client).
- [tombaczynski/Hisense-A6L](https://github.com/tombaczynski/Hisense-A6L): rooting, unlock and downgrade reports.
- [WanderingArrow/Hisense_A6L_Eink_Display](https://github.com/WanderingArrow/Hisense_A6L_Eink_Display): early e-ink
  experiments.
- The A6L threads on Baidu Tieba and the Hisense forum (see [docs/bringup.md](docs/bringup.md)).

**Licence:** there is no top-level LICENSE file yet. Some files carry their own SPDX header (for example
Apache-2.0). Kernel patches follow the licence of the code they modify. Until a licence is chosen, see the individual
files. The git repository contains no proprietary Hisense or Qualcomm firmware. The **vendor image** on the Releases
page includes the stock firmware and libraries the hardware needs, unmodified. They remain their owners' property, and
rights holders can ask for removal in the issues.

Questions, reports from other A6L owners and help with the open items are welcome in the
[issues](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues).
