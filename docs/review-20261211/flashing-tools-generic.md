# Making the flashing tools generic (review of 11 Dec 2026)

Scope: the kit tools under `tools/` (layout, engines, adb transport, workers, wrappers, launchers, staging), their
tests, the per-round scripts in `firmware/extracted/sleep-wake-20261124/`, the release scripts and the recovery
switch. Read-only review on branch `main` (head `405cdc7`). No phone, adb or laptop was contacted. Nothing in the
repository was changed except this file.

Identifiers are replaced by placeholders: `<spare-serial>` (the serial the bootloader and adb report),
`<spare-sahara-serial>` (the chip serial seen in emergency download mode), `<laptop-user>`, `<laptop-host>`,
`<owner>` (in absolute paths).

Words used here:

- **EDL**: Qualcomm emergency download mode (USB `05c6:9008`). It needs a "Firehose programmer", a signed helper
  program sent to the phone first.
- **Diagnostic recovery**: the project's own recovery image with a root adb shell (adb serial `HLTE730T-PROBE`).
- **Kit**: a folder with images, the tools and their hash lists, copied to the flashing computer.
- **BCB**: the bootloader message, the first 4 KiB of the `misc` partition.
- **Profile**: proposed here; a small file per phone that records its identity at first contact.

## 0. Summary

1. The inventory has 43 entries. 11 tie the tools to the spare or to the state it was in, 14 tie them to the one
   laptop, 9 are model constants, 6 belong to an image or a kit, 3 are thresholds.
2. The three that matter most:
   - **The byte-for-byte partition-table comparison** (`RomFlashEngineV1.py:151-157`). Every write path starts with
     it. It refuses any phone whose table bytes differ from the spare's copy. Whether another A6L differs is not
     known (section 1.6).
   - **The `vbmeta` hash pin** (`RomFlashLayoutV1.py:35`). It is the spare's `vbmeta`, which has the "verification
     disabled" flag set and is not a factory `vbmeta`. A stranger's phone has another hash and is refused. Whether
     the ROM boots on a phone with an untouched factory `vbmeta` has never been tested.
   - **The serial numbers** (`Run-LaptopRomUpdate-v1.py:35`, `Run-LaptopRomInstall-v1.py:13`,
     `Write-LaptopRomV1.py:30`). They are constants, and the captures written under them carry no identity, so a
     restore cannot tell whose backup it is writing. The restore writes the modem calibration partitions.
3. One finding that makes the design simpler: the serial the bootloader reports **is the eMMC's own serial number**
   (checked on the spare: the Firehose storage report in `firmware/raw-backup-20260914/resume.log:33`, converted to
   hexadecimal, equals `<spare-serial>`). The same number can therefore be read in Android, in fastboot, in EDL and,
   through sysfs, in the diagnostic recovery. One identifier covers every transport.
4. Recommended public path: updates by the signed update package through the Lineage recovery; first install by
   fastboot plus that same recovery; the kit tools, made generic, for backup, rescue and for people who have the
   programmer. This depends on two tests on the spare that have not been done (section 4).
5. Not possible to make generic: the Firehose programmer (proprietary), entry into EDL from the ROM (no known way),
   another phone's calibration data, relocking, stock firmware.

Tests run today on `main` in WSL as user `a6l`: `tools/tests/test-rom-flash-guards.py` passes (5 results),
`tools/tests/test-rom-update-keepdata.py` passes (22 results), `tools/tests/test-stage-kit-laptop.sh` passes.

## 1. Inventory

"Same on every A6L?" answers for model HLTE730T with the 128 GB eMMC. "Known" means read in the repository or checked
today; "guess" is marked.

### 1.1 Tied to one phone, or to the state the spare was in (11)

| # | What | Where | Same on every A6L? | Replace by |
|---|---|---|---|---|
| A1 | Bootloader and adb serial `<spare-serial>` | `tools/Run-LaptopRomUpdate-v1.py:35`; `Run-LaptopRomInstall-v1.py:13`; `Run-LaptopUnlockPhase.py:21`; `Run-LaptopDiagnosticInstall-user-v75u.py:14`; `Resume-FirmwareBackup.py:37-41`; `WindowsRecoveryReadOnly.py:212,223,231`; `a6l-host-control.py:81`; `99-a6l-access.rules:2,4`; per-round scripts `mk-flash-rel4.sh:30-34,45`, `recsw.sh:7` | No, unique. It is the eMMC serial number (checked on the spare; that the bootloader derives it the same way on every unit is a guess, from the Qualcomm bootloader sources as I remember them) | Serial read from the phone, compared with the phone's profile |
| A2 | EDL chip serial `<spare-sahara-serial>` | `Write-LaptopRomV1.py:30` (used `:222-229`); `Write-LaptopRomUpdateV1.py:245-252`; `WindowsRecoveryReadOnly.py:23`; `Write-LaptopDiagnosticRecovery-user-v75u.py:147` | No, unique per chip (Qualcomm serial fuse) | Learned at the first EDL contact, stored in the profile |
| A3 | Partition table bytes: kit files `expected-primary.bin` (1 MiB) and `expected-tail.bin` (22,528 bytes), copied from the spare | Compared in `RomFlashEngineV1.py:151-157` ("GPT differs from the verified spare backup"); used by `RomUpdateEngineV1.py:93`, `Write-LaptopRomUpdateV1.py:370-372`, `Verify-RomV1Stage.py:43` | Not known. Names, starts and sizes: probably yes. The disk and partition GUIDs: not known (section 1.6) | Model table (names, starts, sizes) plus "unchanged since this phone's profile" |
| A4 | `VBMETA_STOCK = e48632a0…` | `RomFlashLayoutV1.py:35`; checked at `RomFlashEngineV1.py:177`, `RomUpdateEngineV1.py:95`; also `Write-LaptopDiagnosticRecovery-user-v75u.py:235`, `WindowsRecoveryReadOnly.py:30` | No. It is the spare's `vbmeta` with flags = 2 (verification disabled); the spare's stock boot image carried Magisk data (`docs/boot-compatibility.md`, `docs/recovery-probe-20260914.md`: "not an authenticated factory release"). Other firmware versions and untouched phones differ | Structural check (valid header, verification-disabled flag set) plus the hash stored in the profile (section 3.3) |
| A5 | `DEVINFO_UNLOCKED = 7d6a4855…` | `RomFlashLayoutV1.py:36`; checked at `RomFlashEngineV1.py:180`, `RomUpdateEngineV1.py:98` | Not known. On the spare the plain `devinfo` did not change at unlock (`docs/unlock-checkpoint-20260915.md`), so this hash does not prove an unlock; it is a "nothing changed" check | Hash stored in the profile; unlock state read from the bootloader (`ro.boot.flash.locked`, `oem device-info`) |
| A6 | Stock `system`, `vendor`, `dtbo` hashes, taken from the spare's backup into every kit's `rom-v1-pins.json` | `Prepare-RomV2Stage.py:59-61`; checked at `RomFlashEngineV1.py:204-213` (override `--allow-nonstock`) | No: one per stock firmware version, and only when `system` was never mounted read-write | A table of known stock versions; unknown content allowed after a full backup and an explicit acknowledgement |
| A7 | Stock fingerprint `…/L1632.6.01.04:user/release-keys` | `Run-LaptopRomInstall-v1.py:14-15`; `Run-LaptopDiagnosticInstall-user-v75u.py:15`; `WindowsRecoveryReadOnly.py:32` | No. Community reports name 6.02.10, 6.06.01 and 6.08.03 (`docs/bringup.md`, `references/Hisense-A6L/`) | Model check (`ro.product.model` / `ro.product.device`) plus the version recorded in the profile |
| A8 | Stock recovery hash `9688e3df…` | `RomFlashLayoutV1.py:37-41` (`RECOVERY_KNOWN`); `Run-LaptopUnlockPhase.py:24`; `Write-LaptopDiagnosticRecovery-user-v75u.py:28` | No: one per stock firmware version (guess: the recovery image is identical on all units of one version) | Informative label only; the phone's own recovery is saved in its backup |
| A9 | Capture and backup folders with fixed names and no phone identity | `Run-LaptopRomInstall-v1.py:12`; `Run-LaptopRomRestore-v1.py:14-15`; `Write-LaptopRomV1.py:175-177,277-278`; `Launch-RomV1Install.py:5`; manifest written at `RomFlashEngineV1.py:214`; restore checks only file hashes and layout (`RomFlashEngineV1.py:247-256`) | Not applicable. This is finding B3.4 of `general.md` | Captures live under the phone's profile and carry its identity; restore compares |
| A10 | Wipe confirmation must equal the constant | `Run-LaptopRomUpdate-v1.py:80-81` | No | Typed serial must equal the serial read from the phone and the profile |
| A11 | Phone checks written in per-round shell scripts outside the tools: one passes when the serial is empty; another greps for a second phone's serial prefix | `firmware/extracted/sleep-wake-20261124/mk-flash-rel4.sh:45` (`[ -z "$sn" ] || …`), `:52`; the tool's own recovery check is "when present" and only runs for wipe and resume (`Run-LaptopRomUpdate-v1.py:232-241`) | No. This is finding B3.5 | One identity function in the tool, required in every mode, refusing an empty value |

Note on A11: for an ordinary keep-data update the wrapper does not check which phone is in the recovery at all. The
recovery's adb serial is the same on every phone (C1), so the only per-phone evidence in that mode is the table
comparison A3, which may not be per-phone.

### 1.2 Model constants: keep, but verify on the phone (9)

| # | What | Where | Same on every A6L? | Replace by |
|---|---|---|---|---|
| B1 | Sector 512 bytes, disk 125,074,145,280 bytes | `RomFlashLayoutV1.py:12-13`; `RomUpdateAdbV1.py:99` | Sector: yes (eMMC). Disk size: the same eMMC part number gives the same size; another eMMC supplier or a 64 GB variant would differ (not known whether such units exist) | Keep as the first model table; any other size is refused with a "send us your table" report |
| B2 | 15 partitions with start and size | `RomFlashLayoutV1.py:15-22`; checked against the live table at `:106-133` | Probably yes for this disk size: the stock image defines them. Checked today: all 15 match the spare's table. `userdata` ends where the 10-sector `grow` partition starts, so it depends on the disk size | Full model table of all 59 partitions in a data file |
| B3 | Table regions: sectors 0-2047, and 44 sectors at 244,285,396 | `RomFlashLayoutV1.py:23-24` | The tail position follows from the disk size | Derived from the disk size read from the phone |
| B4 | EDL hardware id `0008c0e100430000` and key hash `06a0604b…` | `Write-LaptopRomV1.py:29-30` | Yes by their meaning (chip model plus manufacturer id; hash of the manufacturer's signing key). Seen on one phone only | Keep as model constants; they are the EDL-side model check |
| B5 | Programmer hash `60032425…` | `Write-LaptopRomV1.py:28`; `Write-LaptopRomUpdateV1.py:226`; `Resume-FirmwareBackup.py:19`; `Write-LaptopDiagnosticRecovery-user-v75u.py:29` | It identifies the file, not the phone | Keep; the user supplies the file, the tool checks the hash |
| B6 | The eMMC is the one disk that carries every named partition; partition nodes end in `pN` | `RomUpdateAdbV1.py:79-106` (`rsplit('p', 1)` at `:92`) | Yes for one recovery image | Keep |
| B7 | USB ids: `05c6:9008` (EDL), `109b` (Android), `18d1:d00d` (fastboot), `1d6b:0104` (diagnostic recovery) | wrappers, `99-a6l-access.rules:2-6` | Yes | Keep |
| B8 | Wipe and backup sizes (first MiB of `metadata` and `userdata`, 64 MiB head, 1 MiB tail) | `RomFlashLayoutV1.py:25-29`; `RomUpdateLayoutV1.py:53-59` | Yes | Keep |
| B9 | Expected bootloader state: `ro.boot.flash.locked=0`, verified boot state orange | `Run-LaptopRomInstall-v1.py:14-15` | Yes for an unlocked phone | Keep |

### 1.3 Constants of an image or of a kit (6)

| # | What | Where | Note | Replace by |
|---|---|---|---|---|
| C1 | Recovery adb serial `HLTE730T-PROBE` | `Run-LaptopRomUpdate-v1.py:36`; `Write-LaptopRomUpdateV1.py:40`; `99-a6l-access.rules:5-6` | The same on every phone that carries this recovery. It identifies the image, never the phone | Keep, and always require exactly one adb device (today only for wipe and resume, `Run-LaptopRomUpdate-v1.py:177-184`) |
| C2 | Image marker `hisense,a6l-image = v74` | `RomUpdateAdbV1.py:52,75` | Per image | Keep; list the accepted markers in the kit |
| C3 | Recovery internals: `/system/bin/toybox`, `/sdhci-msm.ko`, 6 s wait, nodes `/dev/block/a6lupd`, push to `/tmp`, 256 MiB chunks | `RomUpdateAdbV1.py:40-43,78` | Per image | Keep |
| C4 | Diagnostic recovery hashes (`v74`, `v71`) | `RomFlashLayoutV1.py:37-41` | Per image | Move to kit data |
| C5 | Predecessor image hashes, fingerprint and build date of the installed release | kit `update/` pins and compat file (`Prepare-RomUpdateStage.py`); `Run-LaptopRomUpdate-v1.py:186-192` | Per release. A keep-data kit update works only from exactly the release the kit names | Keep for the kit route; the update package route has no such limit |
| C6 | EDL tool at one commit, file hashes in `tools/a6l-recovery-kit/manifest.json`, including a Linux `libcapstone.so` | `Write-LaptopRomV1.py:198-204`; `Verify-RomV1Stage.py:38` | Per kit; Linux only | Keep the pin; one manifest per operating system |

### 1.4 Thresholds (3)

| # | What | Where | Replace by |
|---|---|---|---|
| D1 | Battery: 60 % (first install), 50 % (update, wipe in recovery), 30 % (per-round scripts) | `Run-LaptopRomInstall-v1.py:76-79`; `Run-LaptopRomUpdate-v1.py:195-198,242-248`; `mk-flash-rel4.sh:30-34` | One table in the tool; keep the values |
| D2 | Time bounds: 5400 s worker, 5500 s / 10,900 s wrapper, 150 s wait for the recovery | `Write-LaptopRomV1.py:32`; `Run-LaptopRomUpdate-v1.py:219-228,250-253` | Keep; they were measured on USB 2 speed on one laptop, so print the measured speed and scale the bound |
| D3 | Free space: 12 GB, plus 120 GB for a full `userdata` copy | `Run-LaptopRomInstall-v1.py:63-66`; `Run-LaptopRomUpdate-v1.py:168-172` | Keep; use a portable call |

### 1.5 Tied to the laptop or to the owner's workflow (14)

| # | What | Where | Replace by |
|---|---|---|---|
| E1 | User must be `<laptop-user>` and host `<laptop-host>` | `Run-LaptopRomUpdate-v1.py:125-128`; `Run-LaptopRomInstall-v1.py:31-33`; `Run-LaptopRomRestore-v1.py:31-33`; `Write-LaptopRomV1.py:173`; `Write-LaptopRomUpdateV1.py:323-329`; `Run-LaptopUnlockPhase.py:56`; `Write-LaptopDiagnosticRecovery-user-v75u.py:76`; `Run-LaptopDiagnosticInstall-user-v75u.py:31-32`; `a6l-host-control.py:64`; `a6l-host-control.sudoers:1` | Capability checks (section 3.4) |
| E2 | User id 1000, `DISPLAY=:0`, session bus path | `Launch-RomUpdateV1.py:15`; `Launch-RomV1Install.py:7`; `Launch-RomV1Restore.py:7`; `a6l-host-control.py:64` | Inherit the caller's session |
| E3 | Sleep is blocked with `gnome-session-inhibit`, and the wrapper checks its list | `Launch-*.py`; `Run-LaptopRomUpdate-v1.py:162`; `Run-LaptopRomInstall-v1.py:60`; `Run-LaptopRomRestore-v1.py:62` | One "keep awake" function per operating system, verified |
| E4 | USB port `3-2` | `Run-LaptopRomUpdate-v1.py:203,215`; `Run-LaptopRomInstall-v1.py:74,91`; `Run-LaptopRomRestore-v1.py:75`; `Write-LaptopRomV1.py:213`; `Write-LaptopRomUpdateV1.py:236`; `a6l-host-control.py:80`; `99-a6l-access.rules` | Exactly one device with the expected USB id, identity checked on it |
| E5 | Absolute programs: `/usr/bin/adb`, `/usr/bin/python3`, `/usr/bin/timeout`, `/usr/bin/sudo` | `Run-LaptopRomUpdate-v1.py:37,52,250-253`; `RomUpdateAdbV1.py:52`; the other wrappers | Found on the path, version checked and recorded; the bound kept inside Python |
| E6 | `/usr/local/sbin/a6l-host-control` through `sudo`, which stops `fwupd` and `ModemManager` | `a6l-host-control.py:12`; calls at `Run-LaptopRomUpdate-v1.py:205-209` and the other wrappers; `a6l-host-control.sudoers` | Detect the two services and say what to do; on Linux a rule that tells ModemManager to ignore the phone's USB ids |
| E7 | udev rules keyed to port, serial and user | `99-a6l-access.rules:2-6` | A generic rule keyed to the USB ids only |
| E8 | Lock files in the home folder | `Write-LaptopRomV1.py:195`; `Write-LaptopRomUpdateV1.py:354`; `Run-Laptop*.py` (`.a6l-rom-coordinator.lock`) | A lock inside the phone's profile folder |
| E9 | Kit folder layout: `~/A6L-usb-20260915/<kit>` with a sibling `a6l-recovery-kit`; capture folder names enforced | `Write-LaptopRomV1.py:33,178`; `Write-LaptopRomUpdateV1.py:221,330-332,370`; `Verify-RomV1Stage.py:38` | A self-describing kit; captures under the profile |
| E10 | Modules that exist only on Linux and macOS: `fcntl`, `pwd`, `signal.SIGALRM`, `select` on a pipe, `os.statvfs`, `os.geteuid`, `/sys/bus/usb/devices` | `Write-LaptopRomV1.py:10,190-196`; `Write-LaptopRomUpdateV1.py:323,349-355`; `RomUpdateAdbV1.py:172`; `Run-LaptopRomUpdate-v1.py:125,159-169` | Portable equivalents (section 3.5) |
| E11 | Staging paths on the owner's PC and WSL: `/mnt/c/Users/<owner>/Desktop/A6L`, `/home/a6l/android/…`, `/home/a6l/rom-v2/boot`, `/home/a6l/release-build/rel4/images` | `Prepare-RomV2Stage.py:10-14`; `stage-rom-v2-kit-laptop.sh:21-36`; `stage-kits-rel4.py:15-17`; `transfer-kits-rel4.py:11-12` | Arguments; these are build-side tools and can stay the owner's |
| E12 | ssh alias `a6l-laptop` and the tracked file `tools/a6l-laptop-ssh.conf` (address, user, key path) | `stage-rom-v2-kit-laptop.sh:21-22`; `transfer-kits-rel4.py:11` | Not part of a public tool; move out of the public tree |
| E13 | Windows-only paths in the backup tool: `tools/platform-tools/adb.exe`, `firmware/raw-backup-20260914` | `Resume-FirmwareBackup.py:17-20` | Arguments; output under the profile |
| E14 | The script that is really started for a flash is written per round and lives only on the laptop or in the ignored `firmware/` tree (`mk-flash-rel4.sh`, `start-flash-rel4.sh`, `flash-rel2.sh`); it includes a 4 KiB write to `misc` (`mk-flash-rel4.sh:40-42`) | not under version control | One entry point in the repository; the `misc` repair becomes a tested tool operation (section 3.7) |

### 1.6 What I checked about the partition table

I parsed `tools/a6l-recovery-kit/expected-primary.bin` (the spare's copy): valid header and checksums, 60 entry
slots, 59 partitions, 128-byte entries, last usable sector 244,285,406. All 15 partitions of
`RomFlashLayoutV1.PARTITIONS` match. The type GUIDs are the usual Qualcomm ones. The disk GUID and the per-partition
GUIDs look random.

- `README.md` section 4.1 says the table "holds a disk GUID unique to each phone". I found no measurement behind
  that sentence: only one phone's table has been read.
- Guess: on Qualcomm phones the table is normally written at the factory from one image built once per model, which
  would make the GUIDs the same on every unit of one storage size. The disk GUID here is not the fixed default value
  I remember from Qualcomm's table tool, which neither confirms nor refutes it.
- One read-only look at the second phone's table settles it. The design in section 3 works either way.

## 2. The journeys

### (a) Unlock

- **Exists.** `tools/Prepare-FastbootVendorCommand.py` patches the open-source fastboot client (one fixed commit) so
  that it can send the vendor command `Hisense unlock`, guarded by an environment variable.
  `tools/Run-LaptopUnlockPhase.py` runs it, then `fastboot erase avb_custom_key`, and checks `oem device-info`
  (`:35-45`). It is pinned to the spare, the laptop and two binary hashes. `docs/unlock-checkpoint-20260915.md`
  records the one run. The unlock erases user data.
- **Community route.** `references/Hisense-A6L/rooting.md`: enable OEM unlocking in the developer options, then the
  same two commands with a third-party "A9 fastboot" program for Windows, downloaded from a file-sharing folder.
- **Missing.** A generic unlock tool and a page that says what a user sees (a confirmation screen in Chinese, then a
  data reset). A client the project can hand out: the patch applies to Apache-licensed code, so a patched build
  could be published for Linux, Windows and macOS (not built today). A second option, a guess: a short script that
  sends the two fastboot commands itself over USB, without any patched client. It needs a test on a locked phone.
- **Cannot be made generic.** The transport. `docs/fastboot-transport-20260914.md`: this bootloader gave alternating
  good and bad replies through WSL; it worked on native Linux with Google's client, `fwupd` stopped and a USB
  power-management quirk for `18d1:d00d`. One third party used the community client on Windows 11 through a USB 2
  hub (`README.md` section 4.5). Relocking is unproven and should be documented as "do not".
- The standard `fastboot flashing unlock` is blocked on this bootloader (unlock doc).

### (b) First install from stock

- **Exists, route 1: EDL kit.** `Launch-RomV1Install.py` → `Run-LaptopRomInstall-v1.py` → `Write-LaptopRomV1.py` →
  `RomFlashEngineV1.run_install`. From stock Android with USB debugging: `adb reboot edl`, identity and table
  checks, backup of 14 regions plus the head and tail of `userdata` (`RomFlashLayoutV1.py:45-51`), then `boot`,
  `dtbo`, `vendor`, `system` and two zeroed megabytes. Done once, on the spare. Needs Linux, the programmer and
  every pin of section 1.
- **Exists, route 2: fastboot.** The Releases page offers `boot`, `dtbo`, `system`, `vendor` images. A third party
  installed them on another HLTE730T with the community client (`README.md` section 4.5). That user also flashed a
  `vbmeta` with both "disable" options from a file the release does not ship. No backup is part of this route, and
  fastboot cannot read partitions.
- **Backup before anything else.** Per-phone data that no one else can give back:
  - `modemst1`, `modemst2`, `fsg`, `fsc`: radio calibration and the IMEI.
  - `persist`: sensor calibration, Wi-Fi and Bluetooth addresses, keys.
  - `devinfo`, `misc`, `vbmeta`, `keystore`, `ssd`, `sec`, `frp`, `ddr`.
  - Firmware of the installed version, needed to go back: `boot`, `recovery`, `dtbo`, `system`, `vendor`, `modem`,
    `dsp`, `bluetooth`, `xbl`, `abl`, `tz`, `rpm`, `hyp`, `pmic`, `keymaster`, `cmnlib`, `devcfg`, `splash`, `logo`.
  - Simplest rule: everything before `userdata` (sectors 0 to 20,322,303, about 9.7 GiB) plus the table's tail.
    `Resume-FirmwareBackup.py`, `Verify-RawBackup.py` and `Verify-FirmwareBackup.py` did this for the spare over
    EDL from Windows; EDL reads from Windows passed (`docs/windows-usb-return-20260916.md`).
  - The e-ink panel's waveform and voltage setting sit in the panel's own flash chip, not on the eMMC
    (`device/hisense/a6l/kernel/a6l-eink-flash-read.dtso:2`), so flashing does not touch them.
- **Missing.**
  - A generic backup command. With the programmer: EDL, read-only, from stock Android, before the unlock (the
    spare's backup was taken while it was still locked).
  - A backup route without the programmer. The only one is: unlock, write a recovery by fastboot, read everything
    through the diagnostic recovery's adb shell. The stock recovery is then overwritten before it could be saved.
  - An install mode over the diagnostic recovery. The engine is transport-independent and the adb transport already
    accepts exactly the first install's writes (`RomUpdateAdbV1.py:206-221`), but `run_install` is only wired to EDL.
  - A rule for phones whose `vbmeta` is not the spare's (A4) and whose stock version is not 6.01.04 (A6, A7).
- **Cannot be made generic.** The programmer (section 6). EDL entry, which needs stock Android with USB debugging.

### (c) Later updates

- **Exists, kit over USB.** `Launch-RomUpdateV1.py` with `--transport adb-recovery`: Android → diagnostic recovery →
  hash checks → writes `boot`, `dtbo`, `vendor`, `system` only → protected regions hashed before and after. Used
  for every round on the spare (16 min 24 s in `docs/rom-r6e-install-20261001.md`). It can resume an interrupted
  hash-only update and an interrupted rollback (`RomUpdateEngineV1.py:157-176`, `:335-353`). It needs the
  diagnostic recovery in the one recovery slot, a kit built for exactly the installed release (C5), Linux, and the
  pins.
- **Exists, update package.** `tools/release/make-ota-from-signed.sh` builds a signed full package
  (`pre-device=a6l`), the Lineage recovery image and the feed file for the Updater app. The recovery switch
  (`device/hisense/a6l/rom/release/recovery-switch/a6l-recovery-switch.sh`) lets Android put either recovery in the
  slot and reads it back; it has no per-phone constant.
- **State of the proof.** On rel3 the Lineage recovery started, but could not mount `/cache` and had no USB in
  "Apply from ADB". rel4 adds two policy rules for that; rel4 is on the spare, the recovery test has not been
  repeated. The feed is empty. So no update package has ever been installed on a phone.
- **Missing.**
  - That proof (section 4).
  - `dtbo` in the package: its script writes `boot`, `system`, `vendor` only.
  - The BCB trap: after the Lineage recovery has been used, `adb reboot recovery` leaves `boot-recovery` in `misc`;
    the diagnostic recovery does not clear it and the kit tool refuses it (`RomFlashEngineV1.py:194`). Today a shell
    line outside the tool repairs it (E14).
  - Updater app with `/data` encrypted (from rel5): the non-A/B path through `uncrypt` is untested here. Sideload
    does not depend on `/data`.

### (d) Going back to stock

- **Exists.** `Launch-RomV1Restore.py`: over EDL, writes the first install's backup back, including `modemst1`,
  `modemst2`, `fsg`, `fsc`, `persist`, `misc`, `metadata` when they differ (`RomFlashLayoutV1.py:54,80-89`). Tested
  on the fake eMMC only (`README.md:399`). It has no resume, takes its backup from a fixed folder (A9), and needs an
  EDL entry that the ROM does not offer.
- **Community route.** Hisense's SD-card package (`HLTE730T_TF` folder) installed by the **stock** recovery
  (`references/Hisense-A6L/downgrade.md`). It needs the stock recovery in the slot.
- **Missing.** A restore over the diagnostic recovery from the user's own backup, with identity. Putting the stock
  recovery back as the last step: a new kind of write for the kit tools (the `recovery` partition is on the
  never-write list today; the recovery switch does write it, from Android).
- **Cannot be made generic.** Stock images cannot be shipped; each user restores their own backup. Relocking.

### (e) Rescue of a phone that does not boot

What exists, in order of reach:

1. **Fastboot menu → Recovery** (hold Volume Up while attaching USB, `docs/recovery-access-20260915.md`).
   - With the diagnostic recovery in the slot: kit rollback or update over adb. Proven many times on the spare.
   - With the Lineage recovery in the slot: sideload of a full package. Unproven (journey c).
2. **Fastboot flash** of a recovery or of the four images. Proven by one third party with the community client; the
   project itself has only done RAM downloads of 1 MiB and 64 MiB, no flash.
3. **EDL** with the user's own backup. Entry is the problem: `adb reboot edl` works from stock Android only; the
   port's kernel has no such reboot; the bootloader's command table has no EDL command
   (`docs/bootloader-inspection-20260914.md:60-67`); a key combination or test point is not documented
   (`README.md:141`, `docs/flash-20260924.md:164-168`).

Missing: a written rescue ladder; a tested fastboot flash with a client the project may hand out; a way into EDL
from the ROM or the recovery (kernel work, feasibility not examined). Cannot be made generic: step 3 without the
programmer.

## 3. Design

### 3.1 Identity when the phone is not known in advance

One identity record, read from the phone in whatever mode it is in:

| Field | Android | Fastboot | EDL | Diagnostic recovery |
|---|---|---|---|---|
| eMMC serial (= bootloader serial) | `ro.serialno`, adb serial | `getvar serialno` | Firehose storage report (`WindowsRecoveryReadOnly.py:105` already asks for it) | `/sys/class/block/mmcblk1/device/serial` after `sdhci-msm.ko` is loaded (standard kernel attribute; not yet read on this recovery, a read-only step to confirm) |
| Full eMMC id (maker, product name, date) | – | – | storage report | `…/device/cid` |
| Chip serial | – | – | before the programmer loads | – |
| Model evidence | `ro.product.model`, `ro.product.device` | `getvar product` | hardware id and key hash (B4) | image marker (C2) plus the partition table |

Rules:

1. **Profile at first contact.** A read-only command `enroll` reads the record, the partition table (both copies),
   the disk size and the hashes of `vbmeta`, `devinfo` and `recovery`, and writes
   `phones/<serial>/profile.json`. Nothing is written to the phone. The user types the serial shown in
   Settings → About (or on the fastboot screen) to confirm; the tool compares it with what it read.
2. **Everything a phone produces lives under its profile**: backups, captures, reports, the lock file. Every
   manifest and report carries the identity record.
3. **Every later run** compares the connected phone with the profile before the first write: serial equal, table
   hashes equal, disk size equal, and in EDL the chip serial equal once learned. A difference stops the run.
4. **Restore, rollback and resume** additionally require that the capture's identity equals the connected phone's.
   A backup of phone A is never written to phone B. This is the important new protection: the restore writes the
   calibration partitions.
5. **An empty, missing or placeholder serial is a refusal**, in one shared function. So is more than one adb,
   fastboot or EDL device, in every mode.
6. In the recovery the phone is identified by the eMMC serial from sysfs, not by the kernel command line, which is
   optional today (`Run-LaptopRomUpdate-v1.py:232-241`).
7. Old captures without identity (the spare's) are accepted only with an explicit option naming the serial, and
   only when the connected phone has that serial.

A 32-bit serial alone could repeat between two phones. The table hashes, the full eMMC id and the chip serial are
checked with it, and the dangerous case (a restore) also needs the capture's identity.

**Safety property that changes.** Today any phone but the spare is refused, by constants. After the change any
HLTE730T that passes the model checks can be enrolled; trust starts at first contact. This is safe because:
enrolling writes nothing; the model checks (section 3.2) are what decide where bytes land; and from the second
contact on, the checks for that phone are exactly as strict as they are for the spare today. For the spare itself a
profile is generated from the existing pins, so nothing changes for it.

### 3.2 Layout check

Replace "the table bytes equal the spare's" by three checks, all of which must pass:

1. **Self-consistency.** Primary and backup table both have valid checksums and describe the same entries; the
   backup sits at the end of the disk the phone reports. (Today only the bytes are compared.)
2. **Model table.** A data file `layouts/hlte730t-125074145280.json` lists all 59 partitions with name, start, size
   and type GUID (no unique GUIDs). The live table must match it for **every** partition, not only the 15 the tools
   use (`RomFlashLayoutV1.py:106-133` checks 15). A different disk size, a missing or moved partition, or an extra
   one is a refusal; the tool then offers a read-only report the owner of that variant can send in.
3. **Unchanged since the profile.** The hashes of both table copies equal the profile's.

The existing plan check stays: every write must lie inside one allowed partition (`RomFlashLayoutV1.py:94-103`,
`RomUpdateLayoutV1.py:101`), and the adb transport's own geometry check stays (`RomUpdateAdbV1.py:79-106`).

Check 2 is stricter than today's for the model, check 3 gives the per-phone part. The only thing dropped is
equality with the spare's GUID bytes, which never decided where a write lands.

### 3.3 `vbmeta`, `devinfo`, stock version

- **`vbmeta`.** Accept when: the header parses, the "verification disabled" flag is set, and the hash equals the
  profile's. Keep a table of known hashes (the spare's is the first entry) for a clearer message. A `vbmeta` with
  the flag clear is refused: that case is untested on a phone, and the bootloader emulation in the repository only
  covers flags = 2 (`tools/Test-RomV1Abl.py:72`). The tools still never write `vbmeta`; a user whose phone has a
  factory `vbmeta` sets the flag with fastboot as in the community guide, as part of the unlock journey.
  - Changed property: a `vbmeta` other than the spare's can pass. Why that should be safe: with the flag set the
    bootloader does not use the rest of the content (guess from how the verified-boot library works; to confirm
    offline by running the existing emulation on the two community `vbmeta` files, which have the flag set by a
    different tool, before this rule is enabled).
- **`devinfo`.** Compare with the profile. Read the unlock state from the bootloader instead.
- **Stock version.** A table of known versions. For an unknown version: backup allowed, install only after a full
  backup verified on disk and an explicit acknowledgement (the existing `--allow-nonstock`, renamed).

### 3.4 What the wrapper checks instead of user and host name

The name check stood for "this is the prepared computer". Check the preparation itself:

1. Not root or administrator.
2. Not WSL for any write (fastboot through WSL was unreliable; adb through it is unmeasured).
3. `adb` (and `fastboot` when used) found, version at least a stated minimum, path and version in the report.
4. Kit intact: tool hashes, image hashes, the kit's checksum list (as today).
5. Exactly one device with the expected USB id for the phase, and its identity equals the profile. No fixed port.
6. Sleep blocked and verified (section 3.5).
7. Free space (D3), battery (D1).
8. Known interfering services: on Linux, `ModemManager` and `fwupd` running → stop with the exact commands, or
   install the generic rule that makes them ignore the phone. No `sudo` from inside the tool.
9. One run at a time: a lock in the profile folder.
10. Connection speed and hub recorded; time bound scaled from it.

The owner can keep the strict pin on the laptop with an optional local policy file (user, host, port); it is then
configuration, not code.

### 3.5 Windows, macOS and Linux

- **adb route** (update, rollback, backup through the recovery, future install and restore): needs only Python 3
  and `adb`. Portable after these replacements: `select` on the pipe → a reader thread with a deadline; `fcntl` lock
  → an exclusive lock file; `SIGALRM` and `/usr/bin/timeout` → a watchdog in Python; `os.statvfs` →
  `shutil.disk_usage`; `pwd` and the session variables → removed; sleep blocking → `systemd-inhibit` or
  `gnome-session-inhibit` on Linux, `caffeinate` on macOS, the Windows power request call.
- **EDL route**: Linux is proven. Windows: reads passed, but the one write attempt stopped after the first megabyte
  of `recovery` (`docs/laptop-ssh-reliability-20260916.md:5-9`); keep writes disabled there. macOS: untested. For
  the public, EDL is "Linux only, a live USB stick is enough".
- **fastboot**: Linux with Google's client and the quirk; Windows only shown with the community client.
- Tests: the fake-eMMC suite runs on all three systems in CI (the fake `adb` becomes a Python script started with
  the running interpreter, so it works on Windows).

### 3.6 Resuming an interrupted write

- **Today.** The update engine writes a report before each write ("attempted") and after each readback
  ("verified"); `--resume-update` and `--resume-rollback` use it. The first-install engine has none, and its
  launcher refuses to start when the capture folder exists (`Launch-RomV1Install.py:5`). The documented way out of
  an interrupted install is the restore, which cannot resume either.
- **Design.** One journal used by install, update, rollback and restore:
  1. Resume requires the same phone (identity), the same kit (hashes), the same plan, and protected regions equal
     to the journal's "before" hashes.
  2. The backup taken before the first write is never taken again; it is re-hashed. (A second backup would save the
     half-written state.)
  3. Partitions marked verified are hashed on the phone and skipped when equal; the one marked attempted is written
     again from its start; the rest follows.
  4. Every write is a whole image to a fixed place with a readback, so repeating it is harmless.
  5. No automatic retry: a resume is a new, attended command.
- Over EDL a resume also needs a new EDL entry, which only exists from stock Android. A first install interrupted
  after `boot` was written leaves no stock Android, so its resume must be able to continue over the diagnostic
  recovery if that is in the slot, or by fastboot. This is one more reason for the adb install mode.

### 3.7 The bootloader-message repair

Move the shell line of `mk-flash-rel4.sh:40-42` into the tool as `repair-bcb`:

- Precondition: the first 4 KiB of `misc` hash to a known state (the plain `boot-recovery` command).
- Action: save the whole `misc`, write the 4 KiB constant the engine already accepts (`BOOTLOADER_BCB` or the empty
  one), read it back, check that the rest of `misc` and all protected regions are unchanged.
- Any other content: refusal, no write.
- Changed property: `misc` is on the never-write list (`RomUpdateLayoutV1.py:22`). It becomes "bytes 0-4095 of
  `misc` may be replaced by one of two constants when they hold a known command". Safe because that is what the
  bootloader and a recovery do themselves, the worst outcome of a wrong value is a start into the recovery or the
  fastboot menu, and the write is already being done today without tests.
- Better still, fix the cause: let the diagnostic recovery clear the command itself at start, as a normal recovery
  does. Then the repair is only needed for older images.

### 3.8 Properties kept unchanged

Name allow list and never-write list; plan fixed once per run; per-chunk hash on the phone and readback; protected
regions hashed before and after; predecessor check and compatibility rules for keep-data updates; second read of
small regions; no retries; capture folders never reused; payload hash re-checked per chunk; wipe only behind an
explicit option plus the typed serial; tool-file hash pins in the kit; battery and time bounds; EDL model check by
hardware id and key hash.

## 4. The simplest public path

**Is "signed update package + Lineage recovery" realistic for updates?** Yes, and it is the right public path, on two
conditions that are tests on the spare, not code:

1. The rel4 Lineage recovery mounts `/cache` and offers USB in "Apply from ADB", and one full package installs by
   `adb sideload` and boots with data kept.
2. A fastboot flash of the recovery image works with a client the project can name (Google's, on Linux).

Why it fits:

- It has no per-phone constant. The recovery writes by partition name, checks the package's device name
  (`bootable/recovery/install/install.cpp:236-237` in the build tree) and its signature.
- It runs on any computer with `adb`, or with none (package on an SD card, or the Updater app).
- It is what users of other LineageOS phones already know.
- The recovery's adb is on for an unlocked phone even on a user build (`recovery_main.cpp:539`, provided the
  bootloader's "orange" state reaches the recovery; rel3's missing USB had another, still open, cause).

Limits to state in the guide:

- On a failed signature check the Lineage recovery asks whether to continue (`install.cpp:667`), so the signature
  protects against accidents, not against a user who presses yes.
- The package does not write `dtbo` or the recovery. Add `dtbo` to the package (the recovery's file table already
  names it), or a `dtbo` change needs fastboot.
- With the Lineage recovery in the slot the kit tools cannot run. Rescue is then "sideload the full package", or
  fastboot.

**First install, as it would then look** (nothing proprietary needed):

1. Read the warnings; copy personal data off the phone (the unlock erases it).
2. Optional but strongly advised, for those who can get the programmer: `backup` over EDL from stock Android
   (read-only, everything before `userdata`). Without it there is no way back to stock except the community SD-card
   package and a stock recovery image from elsewhere.
3. Unlock (journey a).
4. If the phone's `vbmeta` has verification enabled: set the flag with fastboot on the phone's own `vbmeta` (needs
   the test in section 3.3; the third-party installer did this step).
5. `fastboot flash recovery` with the Lineage recovery; start it from the fastboot menu.
6. Without the EDL backup: the tool's `backup` through a recovery with a root shell would be the fallback. The
   Lineage recovery of a user build has no shell, so this means flashing the diagnostic recovery first, backing up,
   then flashing the Lineage recovery. Two flashes instead of one; the stock recovery is not saved.
7. In the Lineage recovery: format data, then "Apply from ADB" and `adb sideload lineage-…-signed.zip` (with `dtbo`
   inside), restart.

The kit tools then serve three smaller audiences: the backup command for everyone who can use it, first install and
restore over EDL for people with the programmer, and rescue or development with the diagnostic recovery.

If condition 1 fails, the fallback public path is the kit over the diagnostic recovery, which needs all of section 3
and is Linux-first. That is a much larger piece of work for a stranger to follow.

## 5. Work plan

Order: first the steps that only tighten, then the profile with the spare unchanged, then the steps that let other
phones in, then comfort. Every step keeps all existing tests passing. Sizes are estimates (tool lines + test lines).

How the tests are extended. They already build a small fake eMMC with a valid table and a fake `adb`
(`tools/tests/test-rom-update-keepdata.py`: `gpt()`, `fake_recovery()`, `FAKE_ADB`;
`RomFlashEngineV1.FileDevice` with `fail_program_at`). Add once, in step 1:

- `make_phone(serial=, guid_seed=, disk_sectors=, layout=)`: a second and third fake phone with other serials, other
  GUIDs, another size, a moved partition.
- A serial file in the fake sysfs tree and `FAKE_SERIAL=''` for the empty case; a fake device list with two entries.
- A write counter on `FileDevice`, so "refused" can always be asserted as "zero writes".
- A cut-point loop: for every write index, interrupt there, resume, and compare the final disk with an
  uninterrupted run.

| Step | Change | Tests to add | Size |
|---|---|---|---|
| 1 | Shared identity function: empty or missing serial refused; exactly one device in every mode; in the recovery read the eMMC serial from sysfs and require it (still compared with today's constant). Remove the phone checks from generated scripts. Closes B3.5. Only tightens | empty serial; no sysfs serial; two devices; wrong serial in recovery during a keep-data update: all refused with zero writes. Fixture helpers above | 150 + 250 |
| 2 | Identity record in every manifest and report; restore, rollback and resume refuse a capture of another phone; old captures need the explicit option. Closes B3.4. Only tightens | backup of phone A restored to phone B refused; rollback of A's snapshot on B refused; old capture with and without the option | 200 + 200 |
| 3 | Model table as a data file with all 59 partitions; self-consistency of both table copies; applied **in addition** to the byte comparison. Only tightens | moved partition outside the 15; extra partition; bad backup table; other disk size; table file equals `PARTITIONS` for the 15 | 250 + 250 |
| 4 | `enroll` (read-only) and the profile folder; captures and lock move under it; a migration writes the spare's profile from today's pins | enroll twice gives the same profile; enroll never writes (counter); changed table after enroll refused; edited profile detected | 300 + 250 |
| 5 | Constants A1, A2, A3, A5, A10 read from the profile instead of the code. From here another enrolled phone can pass identity and layout; it still stops at `vbmeta` | whole existing suite run for two different fake phones; phone B with phone A's profile refused; typed serial wrong → no wipe | 250 + 200 |
| 6 | `repair-bcb` in the tool (section 3.7); drop the shell line | each known state repaired and read back; unknown state refused; rest of `misc` unchanged; interrupted repair resumes | 120 + 150 |
| 7 | One journal for install and restore; resume for both (section 3.6) | cut-point loop for install and for restore; resume with another kit, another phone or changed protected regions refused; backup never retaken | 250 + 300 |
| 8 | Host checks replace user, host, port and absolute paths (section 3.4); optional local policy file keeps the owner's strict setup | each check failing alone; policy file honoured; no call to `sudo` | 300 + 150 |
| 9 | Portable adb route and worker (section 3.5); CI on Linux, Windows, macOS | the fake-eMMC suite on three systems; read-deadline test with the thread reader | 200 + 100 |
| 10 | `vbmeta` rule and stock-version table (section 3.3), after the offline emulation of the community `vbmeta` files | flag clear refused; flag set with unknown hash needs the profile; emulation results as fixtures | 150 + 200 |
| 11 | `backup` command (everything before `userdata`, both transports, read-only, verified) and `install` and `restore` over the diagnostic recovery | backup equals the fake disk; install over fake adb equals install over the file device; restore round trip; identity checks from step 2 apply | 300 + 300 |
| 12 | One entry point (`doctor`, `enroll`, `backup`, `install`, `update`, `rollback`, `restore`, `resume`, `repair-bcb`, `verify-kit`); self-describing kit; owner-only files (E12, sudoers, udev with names) moved out of the public tool folder | dry run of every subcommand on the fake phone; old kit layout still verified | 400 + 150 |
| 13 | Update package: add `dtbo`; publish the feed; public guides (install, update, rescue ladder, back to stock) | `test-publish-ota.sh` extended: package lists `dtbo`; feed entry matches the file | 80 + 60 |

Total, as a rough estimate: about 2,950 tool lines and 2,550 test lines. Steps 1 to 3 are independent of each other
and of the open questions, and each is a safety gain on its own.

Tests on a phone that gate steps (owner's decision each time):

- Before choosing the public path: the two tests of section 4 on the spare.
- Before step 5 is used on a second phone: read that phone's table and `vbmeta` read-only and compare (settles
  section 1.6 and A4).
- Before step 11 is used: one `install` and one `restore` over the diagnostic recovery on the spare.
- The second phone's own first install is the natural rehearsal of the stranger's journey.

Two existing test defects noted in `general.md` should be fixed in step 1: `tools/Test-RomUpdateFlash.py:141` never
sets an exit status, and `tools/tests/test-rom-update-keepdata.py:531` asserts the absence of a file name nothing
uses.

## 6. Legal and distribution limits noticed

Facts found, with the uncertainty. This is not legal advice.

1. **Firehose programmer.** `firmware/programmer/inspection.json` shows where the file came from: a community
   archive (`HisenseA6Lsoft_backup`, inner archive of USB drivers and "QPST/QFIL programmer data"), linked from a
   third-party repository. It carries no licence text. It is signed with the manufacturer's key (the phone checks
   that). The repository ignores `*.elf` and `tools/a6l-recovery-kit/`, and `README.md` says it is not
   redistributed. I found nothing that would allow the project to publish it. A public tool can ask the user for
   the file and check its hash (B5).
2. **EDL tool.** The copy in the kit is under the GNU GPL version 3 (`tools/a6l-recovery-kit/edl/LICENSE`). It can
   be passed on under that licence with its source and the project's patch (`tools/edl-a6l-windows.patch`, tracked).
   The kit also holds a Linux `libcapstone.so` and Python libraries with their own licences; I did not read each.
3. **Fastboot clients.** The patched client is built from Apache-licensed code. The community "A9 fastboot" is a
   binary of unknown origin and licence: link to the community page, do not ship it.
4. **Vendor image.** `README.md:426-428`: the published vendor image contains unmodified stock firmware and
   libraries, which remain their owners' property, and removal can be requested. This is common practice for
   community ROMs and is not a licence.
5. **Google apps.** `device/hisense/a6l/rom/rom.mk:207-215` includes MindTheGapps unless `A6L_NO_GAPPS=1`, and
   calls the build without them the "redistributable" one. The release scripts in `tools/release/` do not set that
   variable (no occurrence). Guess: the published images contain Google's apps. I did not open an image.
6. **Stock firmware.** Hisense's SD-card packages are behind a forum login or on third-party file hosts
   (`docs/bringup.md`). The project's stock backup is private. Stock images, including a stock recovery, cannot be
   shipped; each user keeps their own.
7. **Per-phone data.** Backups hold the IMEI and calibration. They must never be shared or accepted from someone
   else; the identity rule of section 3.1 enforces the second half.
8. **Identifiers in the public repository.** `<spare-serial>` appears in 235 tracked files, `<laptop-user>` in 306,
   `<laptop-host>` in 258, and `tools/a6l-laptop-ssh.conf` (tracked) holds the laptop's address, user and key path.
   Making the tools generic removes them from code going forward; the history keeps them unless it is rewritten.
9. **No top-level licence file** for the project's own code (`README.md` section 8). Others cannot tell under what
   terms they may reuse or pass on the tools.

## 7. Not determined

- Whether the table GUIDs, `devinfo` and the stock recovery are the same on every unit (one phone read so far).
- Whether the ROM boots with a factory `vbmeta` (flag clear) on an unlocked phone.
- Whether the rel4 Lineage recovery can sideload, and whether an update package installs at all.
- Whether the diagnostic recovery's kernel command line carries the bootloader's serial, and whether the sysfs
  serial is readable there (expected; not tried, by the rule of this review).
- Whether a patched or scripted fastboot client unlocks on Windows and macOS.
- Whether any way into EDL exists without stock Android.
- Whether HLTE730T units with another eMMC size or supplier exist.
- Whether the published images contain Google apps (not opened).
