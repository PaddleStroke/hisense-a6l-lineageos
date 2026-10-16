# FT8719 charger-mode integration — 16 October 2026

The owner confirmed that unplugging USB restores front-touch responsiveness and
requested review/integration of Claude's commit38c0342. This is a candidate for
physical validation, not yet a proven touch fix. Initially prepared without
touching the phone, it was installed with the owner's authorization at
12:38–12:40 UTC on 16 October. The vendor readback passed, protected regions
were unchanged, and Android finished booting. Initial physical touch checks
passed; the two-press wake issue remains open.

## Reviewed driver and correction

The patch is limited to the front `focaltech,ft8719` A6L path. A power-supply
notifier schedules work; I2C is serialized with the existing touch/panel lock
and suppressed while the LCD is off. Reset/wake reapplication waits 200 ms;
unplug is debounced for 1 second; retries are bounded at 6; teardown unregisters
the notifier and cancels work. The rear controller is unchanged.

One review issue was fixed: after six successful writes with mismatching
read-back, the original patch set `chg_applied` to the desired value anyway.
The reviewed patch stops retrying without claiming verification. The stats
remain unverified and errors stay visible until a subsequent verified apply.
The module-parameter description also now says disable, since opting out after
successful enable can write0 at the next supply notification.

FocalTech reference drivers use 0x8b for charger mode, but the stock Hisense
driver does not. Successful read-back will establish that the register accepts
the value. Initial physical tap/wake tests passed, but an A/B comparison and
longer use are still needed to establish effectiveness against an intermittent bug.

## Build and audit

- Real-source host tests under ASan/UBSan: **80/80 pass**, including the new
  mismatched-read-back, retry-bound, recovery and runtime-disable checks.
- Rebuilding the unmodified deployed source reproduces the installed module
  byte for byte: 3614169a. The reviewed module builds with no W=1 warnings.
- All **97 import CRCs** match the installed Image 884deae2 / boot ed338859;
  vermagic/dependencies match. No new kernel, forced loads or module signing
  changes. Do not substitute the older r5-ABI module.
- Reviewed touch module SHA256:
  `a5cf91917d1eb318e16970270f2480d73871f0f40bcf956b0e2d893819c194db`.
- Candidate vendor SHA256:
  `4ddfbd571655a9446b410f282a96a2aaac4b0a4b5eabc0cf8413026d18812ca8`.
- Full EROFS comparison: **1,516 records**, with only
  `lib/modules/edt-ft5x06.ko` changed. Every other file, xattr, owner, mode and
  mtime matches original vendor 00e7eb2c. Apps/SELinux/charger/other modules and
  La Poste compatibility are unchanged.

This is a selective vendor rebuild from the exact installed image. A full
Android vendor build from the stale r5 prebuilts would mix kernel ABIs, so it
was deliberately not used. Canonical build trees/out directories were protected
by private build overlays. Public source and the host tests are maintained in
the repository; detailed receipts/scripts remain in the ignored local folder
`firmware/extracted/touch-integration-20261016/`.

## Installed candidate and physical test

Both kits are on the laptop under `~/A6L-usb-20260915/`, with checksums, stage
verification and offline dry runs passed:

- `rom-r7c-touch-charger-20261016`: predecessor is latest vendor 00e7eb2c;
  candidate vendor 4ddfbd57. Booted338859/system 4a2753bb/DTBO 69251122 retained.
- `rom-r7c-touch-charger-revert-20261016`: restores vendor 00e7eb2c from the
  candidate, with the same boot/system/DTBO.

Use the standard guarded recovery coordinator with `--backup-policy hash-only`.
No wipe, user-data backup or large partition snapshot was made. The candidate
was installed; the revert kit remains unused. The coordinator returned exit0,
services restored, readback verified, and protected-region invariants unchanged.
Its worker log confirms only vendor was written; boot/DTBO/system were skipped.
Receipt: local ignored `firmware/extracted/touch-integration-20261016/install-receipt.json`.

Android boot ID is `2ad6ecdd-e80d-4e71-98a5-4f3a0e557774`, boot completed, user
release-keys/orange/debuggable0/Enforcing retained. USB power is present and the
existing stay-awake value15 is retained. Release shell is denied access
to the module file, module parameters and `a6l_stats`; filtered logcat has no
driver messages. Thus the installed vendor is verified by partition readback,
but live readback was initially unavailable. The subsequent targeted wake
diagnostic worker verified `chg=1 chg_applied=1 chg_writes=2 chg_errors=0` after
LCD wake: the register accepts the mode and reapplication succeeds. See
[wake capture](wake-two-press-20261016.md). No policy was weakened.
The owner reports reliable USB-connected taps/swipes in the first post-flash
test. They then left the phone asleep for approximately 20 minutes: waking
required **two Power presses**, but touch worked correctly afterward. USB
returned and the boot ID stayed unchanged, excluding a reboot in that interval.
This is an initial touch pass, not proof against all intermittent recurrence.
Two-press wake remains open and must not be marked fixed by this touch patch.
Selected power/display/dualux logs are retained as `wake-selected.log` alongside
`owner-20min-wake-result.json` in the local integration folder. Logs show
Android processing wake and display-on completion, but do not establish why
the first physical press did not visibly wake the phone.
Observe disconnected behavior too. Do not record PIN/touch coordinates; input
counts and scalar status suffice. A mismatch or no improvement leaves the fix
unproven and supports reverting or moving to the frequency test below.

## Second lead: PM660 switching frequency

This lead is stronger than a generic charging-noise guess: stock disassembly
shows `smblib_usb_plugin_locked` selecting a PM660-specific frequency and our
deployed `qcom_smbx.c` has no corresponding frequency programming. The exact
stock A6L kernel was checked, rather than copying the PMI8998 register map.

| Stock PM660 state | Frequency | Encoding written to0x1950 |
|---|---:|---:|
| USB connected, initial 5 V |650 kHz|0x0e|
| USB disconnected |1050 kHz|0x08|
|6–8 V profile |850 kHz|0x0a|
|9 V profile |1050 kHz|0x08|

The stock parameter structure at 0xffffff80090d9d30 names buck switching
frequency, points to register 0x1950 and permits 600–1600 kHz. Stock probe sets
frequency fields at charger offsets 0x2fc/0x300/0x304/0x308/0x30c. The USB plugin
handler selects 0x2fc when present, 0x30c when absent. The encoder doubles kHz
and searches a 16-entry table at 0xffffff80090da800, giving the values above.
Stock also contains a 1200 kHz 12 V entry; PM660 charging remains limited to 9 V.
This entry is evidence, not a proposal to enable 12 V charging.

The register is special: Qualcomm's downstream code treats the frequency
register as protected even though its offset is below 0xa0. A future write must
use the appropriate serialized secure-unlock sequence. Stock writes0xa5 to
0x19d0 before0x1950, under its write mutex; this was verified in its actual
`smblib_write` disassembly. An ordinary regmap write is insufficient. See [Qualcomm SMB2 source](https://android.googlesource.com/kernel/msm/+/c6fa99b59dd60ef2123883f6571d8e897fe76620/drivers/power/smb-lib.c)
and [PM660 parameter definitions](https://android.googlesource.com/kernel/msm/+/14ce3d92c0199da374775c4288e5a2d3bdae676e/drivers/power/qpnp-smb2.c).

**What is still missing:** the live 0x1950 value on our ROM. Not programming it
does not prove it is wrong: the bootloader may already leave the desired value.
If it is already 0x0e on 5 V USB, the simple wrong-frequency explanation loses
support. If it differs, a separate controlled stock-frequency comparison is
justified. That comparison must cover 5 V/QC/unplug/OTG transitions and verify
read-back, charging voltage/current and temperature. Do not assume the existing
driver's QC paths already manage frequency or that 650 kHz fits every state.

No charger code or frequency register was changed in this candidate. Compact
stock evidence and selected disassembly are retained in
`/home/a6l/touch-integration-20261016/stock-frequency-evidence.json` and adjacent
`.asm` files; their stock ELF provenance is in Claude's evidence/00-inputs file.

## Google Play

The owner reports that Play Store now works. The cause is unknown; the proposed
full userdata wipe was not performed by this agent. Preserve that working
registration/account state while testing touch. Do not attribute recovery to
this driver or resume blind Google data resets.
