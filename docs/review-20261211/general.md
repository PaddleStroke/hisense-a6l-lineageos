# General review before the move to the main phone (11 Dec 2026)

Scope: update path, partition handling, security of the release build, the project's own daemons, daily-use gaps,
and checks that cannot fail. Not covered here (other reviewers): the 20 mA sleep drain, the camera ISP driver,
e-ink speed and clarity.

Method: read-only. Sources read in the repository (branch `review-20261120`, head `3a712fb`), plus the built
`rel4` outputs in WSL (`/home/a6l/release-build/rel4`: build properties, both boot command lines, the boot
ramdisk, the update package's script, the file list of the signed target-files) and the kernel configuration
(`/home/a6l/idn-vma-20261014/out/.config`). Nothing was built, no phone or laptop was contacted, no private key
was read. Two sub-reviews were delegated (flashing-kit tools; test status of daily-use features); their key
citations were re-opened and checked before being used here, and the ones I did not re-open are marked "(not
re-checked)".

Abbreviations: PS = `docs/port-status.md`; MEM = the memory file `project-a6l-paused-20261013.md`;
`D/` = `device/hisense/a6l/`.

## Verdict

Three items should be settled before the main phone is flashed (B1 to B3). None of them is a code defect that a
quick patch closes: they are an unproven update path, a storage decision that can only be taken for free at the
first flash, and flashing tools that are keyed to the spare. The release build itself is in better shape than I
expected on the security side (see "Checked and found sound" at the end).

## Findings that should block the move

### B1. There is no proven way to update or rescue a daily phone yet, and each recovery choice has a trap

Severity: phone unusable away from the laptop, or no rescue at all. Likelihood: high over months of use.

- The update from Settings has never installed a package end to end. `README.md:40`: "Updates from Settings >
  System > Updates do not work yet". The rel3 Lineage recovery could not mount `/cache` and had no USB
  (PS:1998-2009); the rel4 fix (`D/rom/release/recovery/sepolicy/vendor/a6l_recovery.te:20-23`) is built and staged
  but not flashed (PS:2085-2104). The owner's own rule (MEMORY.md) is that the update must work before the main
  phone is flashed. This is still open.
- With the **Lineage recovery** in the slot there is no proven rescue if Android stops booting.
  `D/rom/release/recovery-switch/a6l-recovery-switch.sh:9-11`: "once the Lineage recovery sits in the partition, a
  running Android is the only proven way to put the diagnostic recovery back". The kit tool refuses any other
  recovery (`tools/RomUpdateAdbV1.py:77`: `raise AdbStop('not the %s diagnostic recovery ...`).
- With the **diagnostic recovery** in the slot (the state after every kit flash, so the state of the main phone
  on day one), any restart into recovery asked from Android leaves the phone starting the diagnostic recovery at
  every boot until a computer repairs `misc`. PS:2027-2030: "`adb reboot recovery` will then make init write
  `boot-recovery`, which the diagnostic recovery does not clear". The same message is written by Settings >
  Erase all data, by the Updater's Install button, and by the advanced restart menu. The only repair is inline
  shell in a laptop wrapper keyed to one exact 4 KiB hash
  (`firmware/extracted/sleep-wake-20261124/mk-flash-rel4.sh`, the `bcb` block; any other content ends in
  `STAGE BCB_NOT_FINE`). No repository tool writes `misc`.
- The update package cannot deliver everything a release may need. The rel4 package's updater-script writes
  `system`, `vendor` and `boot` only (read from
  `/home/a6l/release-build/rel4/ota/lineage-24.0-20261210-UNOFFICIAL-gsi_a6l-signed.zip`); `dtbo` is not in it, and
  `tools/release/build-release.sh:357-358` only checks that today's dtbo equals the installed one. The recovery is
  not updated either: `D/rom/release/BoardConfig-release.mk:53-54` says the recovery "is flashed by
  vendor_flash_recovery only when persist.vendor.recovery_update=true", but the signed target-files contain no
  such service and no `applypatch` binary (file list of `signed-target_files.zip`: `VENDOR/bin/install-recovery.sh`
  is there, nothing starts it, and it calls `applypatch`). So the Updater's "Update recovery" switch and the
  setup wizard's page (ticked by default, `packages/apps/SetupWizard/.../UpdateRecoveryActivity.java:62`:
  `getBoolean(ENABLE_RECOVERY_UPDATE, true)`) do nothing. That is harmless today, but a future release that
  needs a new dtbo or a new recovery would install by update and then meet an old dtbo or recovery.

What would close it, on the spare: rel4 flashed; an update installed from Settings; "Apply from ADB" proven over
USB with a release-signed package; a factory reset from the recovery; and a decision on what happens to `dtbo`
and the recovery in an update (add them to the package or assert their hashes in the updater-script).

### B2. Storage is not encrypted, and the first flash is the only free moment to change that

Severity: everything on the phone readable by whoever holds it. Likelihood: certain if the phone is lost.

- `/data` is plain ext4 on release builds. `D/rom/vendor-etc/fstab.qcom:22-24` ("plain ext4, NOT encrypted"), and
  `tools/release/build-release.sh:107` unsets `A6L_FSTAB`, so the FBE table is never selected. The fstab inside the
  shipped boot image (unpacked from `rel4/boot.img`) has no `fileencryption=` either. `README.md:36` says it
  plainly: "Anyone holding the phone can read it."
- On day one the main phone will also carry the diagnostic recovery, which is a root shell on USB with no
  authorisation (`README.md:371-372`: "Get to a root shell outside Android. Boot the diagnostic recovery ... It
  reads `/data` (not encrypted)"). The lock screen then protects nothing: hold the recovery keys, plug a cable.
- KeyMint and Gatekeeper are software (`D/rom/release/release.mk:9-11`), so even with FBE the protection is the
  strength of the PIN or passphrase, no more.
- The old blocker is gone: the installed kernel has `CONFIG_FS_ENCRYPTION=y`
  (`/home/a6l/idn-vma-20261014/out/.config`), where `docs/release-prep-20260927.md:189` still says it is off. The FBE
  table exists (`D/rom/vendor-etc/fstab.qcom.fbe:33`) but has never booted (`docs/completeness-audit-20260929.md:42`:
  "FBE trial after the r5 boot", not done).
- Timing is the point: `D/rom/vendor-etc/fstab.qcom.fbe:9`: "NEVER switch an existing unencrypted /data to this fstab
  without a wipe". The first flash of the main phone wipes anyway (`tools/RomFlashLayoutV1.py:75`,
  `userdata-zero`). After the owner has moved in, turning encryption on costs a second wipe.

This is the owner's decision, not a defect to fix silently. If the answer is "encrypt", an FBE boot has to be
tried on the spare first (with the matching line in `D/rom/release/recovery/recovery.fstab`, as its own header
asks). If the answer is "not now", the Lineage recovery should replace the diagnostic one on the main phone as
soon as B1 is closed.

### B3. The flashing tools cannot do the main phone's first flash as written, and the kit runs untested code

Severity: wrong data on the phone or a stopped flash with Android not booting. Likelihood: medium at a first
flash that needs hand edits.

- Kits carry the tools of branch `main`, not of this branch
  (`firmware/extracted/sleep-wake-20261124/stage-kits-rel4.py:37-39`: `git('archive', main, 'tools')`). The fixes and
  the failure-path tests of this branch are therefore not what flashes.
- An interrupted write cannot be continued by the kit's tool. `main:tools/RomUpdateEngineV1.py:181` and `:184`
  refuse any partition state other than "previous" or "new"; a half-written partition is neither, and the
  `hash-only` policy keeps no snapshot. The fix (`--resume-update`, `tools/RomUpdateEngineV1.py:157-176`) exists on
  this branch only.
- The tools are keyed to the spare: a serial is hard-coded at `tools/Run-LaptopRomUpdate-v1.py:35` (and, not
  re-checked, in `Run-LaptopRomInstall-v1.py:13`, `Write-LaptopRomV1.py:30`, `Resume-FirmwareBackup.py:37`,
  `recsw.sh:7`); the partition table is compared byte for byte with the spare's
  (`tools/RomFlashEngineV1.py:156-157`: "GPT differs from the verified spare backup"); the keep-data tool refuses a
  stock phone, so the first flash is the September wipe installer. All of these refuse safely, but re-keying means
  editing hash-pinned code just before the riskiest flash.
- Once re-keyed, nothing ties a backup capture to a phone. `tools/RomFlashEngineV1.py:214` writes a manifest with no
  identity, the restore compares only hashes (`:261-262`) and takes its capture from a fixed folder
  (`tools/Run-LaptopRomRestore-v1.py:15`). A restore run in a kit folder that still holds the spare's capture
  would write the spare's modem data (IMEI, calibration) to the main phone and read back clean. Two phones of the
  same model very probably have the same partition table, so the GPT check would not stop it (suspected, not
  shown).
- In the diagnostic recovery every phone has the same adb serial, and the laptop wrapper's phone check passes
  when the serial is empty (`mk-flash-rel4.sh`, generator line `[ -z "$sn" ] || [ "$sn" = ... ] || { echo "STAGE
  WRONG_PHONE"; exit 3; }`). With two phones on the desk this is a keep-data flash of the wrong phone.
- The first flash saves only the head and tail of `userdata`. Nothing makes or requires a full copy of the stock
  phone's data; the owner's own backup of the main phone is outside the tools.

What would close it: merge the tool fixes to `main` (or stage kits from the tested branch), re-key in a commit
with its own tests, add the phone's identity to the capture manifest and check it at restore, make the wrapper
fail closed, keep the two phones' kit folders apart, and rehearse the stock-to-ROM install once more on the
spare with the re-keyed tools.

## Next findings, in order

### 1. The release builds have almost no functional test on record, and voice now depends on 3G alone

- On rel1 to rel3 the record covers boot, unlock, enforcing, Wi-Fi client, USB modes, Quick Charge at a full
  battery, the tether link and the recovery switch. Calls, SMS, mobile data, all audio routes, Bluetooth, GNSS,
  sensors, camera, thermal mitigation and Play were last tested on earlier builds; the spare has no SIM
  (PS:132, PS:687). rel1 was the first build with the 20 Nov radio, audio, sensor, GNSS and Wi-Fi changes, and
  PS:2449 reads "Attended tests still owed (spare phone first; none done)", items at PS:2459-2462.
- VoLTE is off (`persist.vendor.a6l.ril.volte=0` in the rel4 vendor build.prop; PS:2525: the carrier refuses the
  device). Orange switched 2G off across mainland France on 1 to 15 December 2026 and plans 3G from the end of
  2028 (Arcep, https://www.arcep.fr/mes-demarches-et-services/consommateurs/fiches-pratiques/extinction-reseaux-mobiles-2g-3g.html).
  From this month every call, including an emergency call, falls back to 3G only. The last call on record is one
  incoming call on 24 Nov (PS:2358), before that date and on an earlier build. No emergency number was ever
  dialled (`docs/telephony-flows-20260929.md:3`).
- The spare's earpiece is dead (`docs/completeness-audit-20260929.md:62`), so the earpiece route of a call will be
  heard for the first time on the main phone.

Suggested gate: a SIM in the spare on rel4 for a day (outgoing and incoming call, SMS, data after a suspend,
a 112 test call where the local rules allow it), before the main phone.

### 2. A kernel panic or a hard hang freezes the phone until someone holds the power key

- The shipped boot image runs with `panic=0` (`tools/Prepare-RomV2Boot.py:93-95`; confirmed in `rel4/boot.img`).
  The project's own comment: "the cmdline has panic=0, so today an oops ... HALT the phone forever"
  (`D/rom/init/init.a6l-rebootguard.rc:8-10`); `panic=5` is written only at shutdown (same file, line 20).
- The hardware watchdog is opt-in and not set in the release: `D/watchdog/init.a6l-watchdog.rc:5` ("OPT-IN until
  the attended watchdog test (W1-W3) passed") and `:16`; no `persist.vendor.a6l.watchdog` in the rel4 vendor
  build.prop; PS:1461-1462 confirms it is not enabled.
- Stability is still open: resets under load in October with no current limiting (PS:2532), one unexplained
  restart on 8 Dec with `userdata` needing a repair at the next boot (PS:1447-1452), and no kernel log kept
  across a restart on a user build (PS:1458-1460).
- A daily phone that hangs at night misses the alarm and the calls. The cheap part of the fix needs no new boot
  image: `write /proc/sys/kernel/panic 5` in an early `on` block of a vendor rc (vendor_init may already write it,
  `D/rom/sepolicy/vendor/a6l_reboot_guard.te:36`). Arming the watchdog needs its attended test first.

### 3. Behaviour at a low or empty battery has never been observed

- The lowest battery level in any test on record is 33 % (MEM:149). No run to shutdown, no start from empty.
- Off-mode charging was never tested (`docs/master-todo-20260925.md:1536`, H49 "N";
  `docs/completeness-audit-20260929.md:105`). The shipped command line hard-codes `androidboot.mode=normal`
  (`tools/Prepare-RomV2Boot.py:95`), so whether the charger mode of `D/rom/init/init.qcom.rc:198` can trigger at
  all is unknown; if not, a flat phone on a 500 mA port has to boot Android fully to charge.
- Resets under load without current limiting (PS:2532) are most likely at a low battery.
- The gauge was patched by the project after it showed a pinned 99 % (MEM:67) and a false 100 % (PS:1055-1073);
  its accuracy below 30 % is unmeasured.

### 4. If the fuel gauge cannot be read, the charge guard stops all charging while Android runs

`D/power/rom/a6l-chg-guard.sh:302-304`: when the battery temperature or voltage is not a number, the guard logs
"suspending input as a precaution" and writes the input suspend. The same guard runs in off-mode charging
(`D/rom/init/init.qcom.rc:201-202`). A gauge driver that fails to bind after an update therefore gives a phone
that runs down on the charger. The PMIC's own hot and cold cut-offs do not need the gauge driver, so a small
fixed input limit after a few minutes without data would be safer than a full stop. Related: the driver-side
JEITA limit that covers the time asleep is "not tested on the phone" (`README.md:44`), and the guard itself
acts only while the CPU is awake (`README.md:49`).

### 5. The release signing keys have no backup on record

`docs/release-prep-20260927.md:45`: "back up `/home/a6l/.android-certs` offline ... If the keys are lost,
installed phones get no more OTAs." I found no note that this was done (port-status, memory, docs searched). The
keys live inside the WSL disk image, whose corruption risk the build script itself describes
(`tools/release/build-release.sh:61-62`). Losing them means the main phone cannot take another keep-data update
(the kit checks the platform certificate, `docs/update-keepdata-20260929.md:45`) without a wipe.

## Further findings

### 6. The radio starts once; a failed start means no mobile network until a restart

`D/rom/init/init.qcom.rc:226-235` starts `a6l_radio` once at boot-complete (oneshot).
`D/rom/bin/a6l-radio.sh:51-55` ends every failed prerequisite with `state "failed:$1"` and `exit 1`, and line 139
refuses a second start by design. Nothing retries and nothing tells the user. A slow boot that misses the 10 s
IPA wait (line 123) gives a phone with no service and no hint why.

### 7. Debug settings that ship in the release

- Command line: `console=ttyMSM0,115200n8 earlycon=a6lfb keep_bootcon loglevel=6 printk.devkmsg=on
  log_buf_len=4M a6l_probe=1` and the three `*_ignore_unused` (`tools/Prepare-RomV2Boot.py:93-95`), listed as not
  production-ready in `docs/master-todo-20260925.md:1582` (S3, "N").
- `D/rom/modules/misc.txt:19`: `a6l_sleepmeter.ko klog=1`, which publishes the kernel log's tail to adb shell
  without root; the module's own text says "diagnostic images only" (`D/kernel/sleepmeter/a6l_sleepmeter.c:162`).
  Apps cannot read it (generic sysfs is closed to them); an authorised adb host can.
- The recovery switch is in the image unless asked otherwise (`tools/release/build-release.sh:31`), and
  `D/rom/release/release.mk:35-38` states the cost: "whoever may use adb on the phone can install the diagnostic
  recovery, which gives a root shell". Keep it until B1 is closed; decide after.
- Kernel: `CONFIG_CFI_PERMISSIVE=y`, `CONFIG_DEBUG_FS=y`, `CONFIG_DEVMEM=y`,
  `CONFIG_MAGIC_SYSRQ_DEFAULT_ENABLE=0x1` with `CONFIG_MAGIC_SYSRQ_SERIAL=y`. Low risk each; worth a pass when the
  production configuration is done.

### 8. Checks that test the wrong thing or cannot fail

- `tools/release/build-release.sh:270` looks for `force_debuggable` in the build-made boot ramdisk of the
  target-files, but the boot image that ships is another one (`:353`, `cp "$BOOT_INST"`). I unpacked the shipped
  ramdisk: it is clean (no `force_debuggable`, no `adb_debug.prop`). The check would not notice if that changed.
- `tools/Test-RomUpdateFlash.py:141` only prints PASS or FAIL and never sets an exit status.
- (not re-checked) `tools/tests/test-rom-update-keepdata.py:531` asserts the absence of a file name the code no
  longer uses; `sim-bcb-fix.sh` repeats the commands it tests.
- The failure-path tests cover this branch, while kits run `main` (B3).
- Stale statements that now mislead: `tools/release/build-release.sh:7` ("NOT RUN YET"),
  `D/rom/release/BoardConfig-release.mk:3` ("UNTESTED (no build was run)") and `:53-54` (the recovery update that
  does not exist, "First install: fastboot" on a phone whose fastboot is called unreliable in
  `a6l-recovery-switch.sh:9`), `tools/release/make-ota-from-signed.sh:4`.

### 9. The Wi-Fi address changes at every boot

`D/rom/bin/a6l-radio.sh:158` sets the factory address with `ip`, a system program a vendor domain may not run
under enforcing (`D/rom/sepolicy/vendor/a6l_radio.te:20-21`), so the result is `ready:mac-failed` and a random
address (PS:2524, `README.md:42`). On a daily phone this breaks router address reservations and filters, and
some networks ask for sign-in again after every restart.

### 10. The reboot guard resets without a sync after 40 s, and turns a power-off into a restart

On user builds the guard cannot see init enter the reboot call, so it uses a wall-clock budget
(`D/rom/bin/a6l-reboot-guard.sh:18`, `uhang=40`) and then writes `b` to sysrq (`:29`), an immediate restart with
no sync. It runs for power-off too, so a slow power-off at an empty battery becomes a restart. Low likelihood
(init kills the guard when its own clean-up budget runs out), stated for completeness.

### 11. Smaller points

- `tools/release/build-release.sh:271` signs with `--allow_gsi_debug_sepolicy`, and
  `SYSTEM/system_ext/etc/selinux/userdebug_plat_sepolicy.cil` is in the image. It is inert without a debug
  ramdisk, which ties its safety to the unchecked boot image of finding 8.
- `tools/release/make-ota-from-signed.sh:120` packages with `--skip_compatibility_check`; the reason is written
  down and sound, but it removes the one automatic check that system and vendor fit together.
- wpa_supplicant starts as root and drops itself (`D/rom/sepolicy/vendor/hal_extras.te:55-58`, with the cleaner
  form noted there).
- Security patch level 2026-09-01 (`rel4/system-build.prop`); with B1 open there is no way to raise it on a phone
  in use except a kit flash.
- The charge guard forks about ten small programs every second for as long as the phone is awake
  (`D/power/rom/a6l-chg-guard.sh:343-352`, `src_key` at `:270`). Small, but permanent.

## Daily-use features: test status on record

Status: R = tested on a release build (rel1 to rel3); E = tested only on earlier builds; N = no test on record;
X = missing or known broken. Compiled by a delegated search; lines marked * were re-opened by me.

| Feature | Status | Last evidence |
|---|---|---|
| Calls in and out | E | 24 Nov, one incoming call (PS:2358 *); no SIM in the spare since (PS:132 *, PS:687 *) |
| Call audio: speaker, wired headset | E | 13 Oct (PS:2523) |
| Call audio: earpiece | N | spare's earpiece is faulty (completeness-audit:62 *) |
| Call audio: Bluetooth | X | stays on the phone (docs/android-bt-audio-20260929.md:118) |
| VoLTE | X | carrier refuses the device (PS:2525 *) |
| SMS | E | 24 Nov (PS:2358 *) |
| MMS | N | "MMS never tried" (completeness-audit:44 *) |
| Mobile data | E | 13 Oct (PS:2525 *); after-suspend test owed (PS:2461 *) |
| Wi-Fi client | R | 9 and 10 Dec (PS:1727, PS:1848) |
| Wi-Fi hotspot, 5 GHz | N | completeness-audit:56 |
| Bluetooth (general) | E | 13 Oct; pairing persistence, music, low energy: N |
| GNSS fix | E, weak | status table only (PS:2526 *), no fix data |
| NFC | X | not fitted (master-todo:1526) |
| Accelerometer, light, proximity | E | 28-29 Nov (PS:220); proximity during a call, gyro, compass: N |
| Fingerprint | X | dropped (README.md:42 *) |
| Cameras | E | 29 Nov (PS:229) |
| Speaker, microphone | E | 29 Nov (PS:229) |
| 3.5 mm jack, headset mic | E | 13 Oct; 20 Nov mic-bias change untested (PS:2460 *) |
| Emergency call | N | host simulation only (telephony-flows:3 *) |
| Wake by RTC alarm | E | 27 Nov and later nights (PS:54) |
| Alarm-clock app while asleep | N | |
| Time across a restart | N | RTC is read-only; offset keeper (D/gnss/timekeep/a6l-timekeep.rc) has no phone test on record |
| Thermal mitigation | E | 12-13 Oct (PS:2528 *) |
| Charge limits in cold and heat | N | README.md:44 * |
| Storage encryption | X | B2 |
| Hardware-backed keys | X | software only (release.mk:9-11 *) |
| Backups (Seedvault, adb) | N | |
| Google apps, Play | E | 16 Oct (PS:2531 *) |
| Banking apps, Play integrity | N | expected to fail strong integrity (docs/merge-20260925.md:64) |
| Vibration | X, partial | fix in source, no physical test (docs/github-issues-20261027.md:123) |
| Notification LED, SD card, dual SIM | N | master-todo:1560, :1558; docs/merge-20260925.md:241 |
| USB adb, MTP, PTP | R | 9 Dec (PS:1784) |
| Charging, Quick Charge at full battery | R | 9 Dec (PS:1833-1834) |
| Quick Charge from a low battery | E | 7 Dec (MEM:149 *) |
| USB tethering | R, link only | 10 Dec (PS:1846) |
| PIN unlock across a restart | R | 9 Dec (PS:1680, PS:1705) |
| Update from Settings | X | never installed end to end (B1) |
| Factory reset from the recovery | N | |
| Off-mode charging, start from empty | N | finding 3 |

## Checked and found sound

- No permissive domain and no wide rule in the device policy: no write on generic block devices, generic sysfs or
  proc; `rmtfs` writes only the four labelled modem partitions (`D/rom/sepolicy/vendor/a6l_radio.te:42`); every
  daemon has its own domain; debug rules are inside `userdebug_or_eng`.
- rel4 is a user build with release keys: `ro.debuggable=0`, `ro.adb.secure=1`, `ro.build.tags=release-keys`; no
  `androidboot.selinux` on the command line; USB debugging off by default
  (`D/rom/android/patches/system/core/0001-a6l-keep-usb-adb-off-by-default-on-user.patch`); no pre-trusted adb key
  (`/adb_keys` is the usual dangling link; `D/rom/debug/adbkey.mk:7-10` refuses a key in a user build).
- The signing step checks the platform signer and that every `otacerts.zip` holds the release certificate only
  (`tools/release/build-release.sh:287-310`); the update package asserts the device and is signed with the release
  key.
- The recovery switch script: by-name path, exact-size check, image hash pinned for the diagnostic image, read
  back after dropping the cache, three tries, one service so writes cannot overlap; its simulation
  (`D/rom/release/recovery-switch/tests/sim-recovery-switch.sh`) exercises refusals and a failed write.
- Kit tools (delegated, not re-checked): write allowlist in three layers, partitions found by name and geometry
  with no fixed numbers, every image chunk hashed and the whole range read back, data wipe only behind an explicit
  flag and a serial confirmation, the recovery never part of a kit.
- fstab: `formattable` only formats a partition whose start is zeroed (platform behaviour); `persist` and the
  firmware partitions are read-only; no online discard.

## Not looked at

- The other three reviewers' areas.
- The C++ services in depth: USB gadget HAL, radio HAL, thermal HAL, voice daemon, sensors, GNSS; their policy
  files outside `D/rom` were only searched for broad rules.
- `D/rom/bin/a6l-modules.sh` (323 lines) beyond its init wiring, `init.a6l.cpuidle.rc`, the kernel patches and
  device tree.
- The `frameworks/base` patches, in particular `0007-a6l-idn-certificate-compat.patch` (392 lines, the per-app
  bootloader hiding), which deserves its own security read.
- `tools/release/publish-ota.sh`, `gen-release-keys.sh`, `a6l_selinux_prep.py`, `tools/rom-v2-pipeline.sh` beyond
  the lines cited.
- The stock-to-ROM install path end to end (`Launch-RomV1Install.py`, EDL transport) beyond the delegated read.
- Whether tracked test fixtures and tools in the public repository contain real identifiers (a device serial is
  hard-coded in tracked tools; IMEI-like numbers appear in `D/radio/tests/*.cc`, not examined).
- Nothing was run on a phone, so every statement about behaviour is from code, build outputs and the notes.
