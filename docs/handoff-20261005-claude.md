# A6L current handoff — 16 October 2026

This supersedes the overlapping daily updates. The complete earlier record is
[archived](archive/handoff-20261005-20261016-history.md); do not treat its old
“current” images, pending tests or temporary observers as installed now.

## Local artifact cleanup — 28 October

Obsolete images and output-only builds were removed at the owner's request to
free C-drive space. Exact manifests/receipts are in ignored
`logs/disk-cleanup-20261028/`. Windows cleanup removed failed stock-transfer
archives, obsolete round23/27/28/29 images and old repeated recovery snapshots.
The verified raw stock backup, original ROM-install stock capture and latest
recovery capture remain. Personal media, sources and signing keys were kept.

WSL: old kit image payloads, five early framework/QEMU payload pairs, redundant
release staging/target-files archives and eight obsolete kernel O= output trees
were removed. Historical kit scripts/logs remain, but those old kits no longer
contain installable images. Current Android build intermediates, kernel sources,
the V67/r5/release build outputs and the current kernel's idn-vma output remain.
Small configs, symbols, Images and logs from removed O= trees are retained in
`/home/a6l/cleanup-retained-metadata-20261028/`.

The retained complete current installer is
`/home/a6l/rom-v2/kit-r7c-wake-power-diag-revert-20261016/rom-v2`
(booted338859/vendor4ddfbd57/system4a2753bb); full stage verification passed after
cleanup. The public October13 installer `kit-r7c-user-20261013` also remains and
its image hashes were verified. No phone action or flash was performed.

WSL unused blocks were trimmed. Virtual-disk compaction is prepared but pending
owner coordination because another RetroStoneVC WSL session was running; it also
requires Windows Administrator elevation. Do not stop that session without the
owner's confirmation. No cleanup job is left running.

## Source changes after the last phone update — 27 October

[GitHub issue review](github-issues-20261027.md): haptics startup-cache patch and
missing-radio-default safeguard are pushed to main (74b64d2). Only the vibrator library
was rebuilt; no new vendor image, flash or binary release was made. The installed phone
hashes below remain the last verified state. Rootless remote-unit diagnostics
and physical haptics acceptance are described in that review. The reporter has
been asked to retest; the issues remain open.

## Current phone and installed build

**Diagnostic cleanup completed and verified on 16 October at20:36UTC.**
Normal booted338859/vendor4ddfbd57 are restored; the temporary PMIC counters
and diagnostic dualux worker are removed. Charger-mode touch a5cf9191 is retained.
Guarded updater readback passed, protected-region hashes unchanged, no wipe and
no partition snapshots. System/DTBO were unchanged and skipped. Android completed
boot as API37/user/release-keys/orange/debuggable0/Enforcing; Stay Awake remains0.
No collector, app tester, updater or reboot is pending.

The owner confirmed that the captured two-press sequence was a debug-configuration
effect: Stay Awake=15 left Android awake behind zero-brightness DIM. First Power
slept, second woke; both interrupts worked. Automatic sleep was restored.
The extra three-float brightness candidate was cancelled and **never installed**;
its production source changes were withdrawn. Do not flash the DIM candidate.
See [wake investigation](wake-two-press-20261016.md) for receipts and history.

Spare A6L only: Android serial `1e529013`, recovery `HLTE730T-PROBE`, laptop USB
port 3-2. The main phone `3c99e8` must not be touched. Latest verified boot:
`4162e831-d05a-4234-b147-2c2b052f810c`, Android boot completed after diagnostic removal;
USB-connected touch and touch after owner-reported 20-minute sleep passed.
Earlier two-press behavior was explained by debug Stay Awake; the captured trace showed healthy Power events.

The latest working signed **user/release-keys**, API37, SELinux **Enforcing** ROM
was restored on 16 October after a controlled original-ROM comparison. Actual
boot state remains orange. The phone is not rooted; userdata is plain ext4,
without FBE. No background tester, flash, account operation or reboot is pending.

| Installed item | SHA-256 |
|---|---|
| boot | ed33885970bafa8122a57361056aa797a28ea38ca1447c69e4e893eae55ce524 |
| dtbo | 6925112258af276ad2d16757df054bbc6e98148b5273f0a214e7d8ddd5044e7e |
| system | 4a2753bbdca2fc647d6b910c2668f1f51181f5ce566ca3d81cd54723a9a63226 |
| vendor | 4ddfbd571655a9446b410f282a96a2aaac4b0a4b5eabc0cf8413026d18812ca8 |
| framework.jar | 8f51ae63798b82e5cb1fd6454e75f3c728e377e2673f6addba4bc0d5506b66b5 |
| Active Settings update | d5c047058aab5a9cbcc4838a7a8b3d84b450565908e03e2db39b992e67173e15 |

The corrected Settings APK is a platform-signed system-app update in `/data/app`;
the base system APK is older (88016c4e). A factory reset would remove that update.
Source patch0005 includes the correction for rebuilding it into a later image.

## What works, and what remains open

- La Poste's original signed app worked through activation/SMS, account access
  and the owner's INPI filing. Its permanent per-app workaround survived app and
  phone restarts on 15 October. The latest images and exact Settings update were
  restored/verified on 16 October; App info opens. La Poste itself was not
  relaunched after this final restoration. Its data/activation were not cleared.
- **Google Play now works**, owner-confirmed 16 October; cause unknown. The proposed
  full userdata wipe was not performed by this agent. Preserve the working
  account/registration state rather than restarting the earlier reset loop.
- Owner confirms USB unplug restores touch. Reviewed charger-mode candidate is
  **installed and booted** on 16 October; USB touch and post-sleep touch passed.
  The two-press report was subsequently explained by debug configuration. All80 host checks and 97 ABI imports pass; vendor4ddfbd57 changes only edt-ft5x06.ko. Live stats
  are denied to release shell; the later diagnostic worker verified charger-mode
  readback and wake reapplication (chg1/applied1/writes2/errors0). See
  [integration/frequency findings](touch-charger-integration-20261016.md).
- Quiet-console handling was moved into common init so user builds retain the
  measured wake-delay fix. USB-connected touch and post-sleep touch passed the
  owner tests; broader intermittent-touch acceptance remains limited to those tests.
- Cameras, hardware video, audio/mic/calls, e-ink, CPU scaling and other port
  features had the 13 October enforcing acceptance pass. Image quality, idle
  power and historical hard resets still have open items in
  [port status](port-status.md). No broad new hardware acceptance was done here.

## Google investigation history: access now restored, cause unknown

Both the historical and current Google registration IDs were confirmed listed
by the owner. Current ID digest is
`1d7b285f44d0781f51359e1daddddd0f8f34c76dd46ae4a2eeeb75bbdc06944a`.
A fresh recovery read after the owner's latest manual Google reset confirmed
that current ID was unchanged. Raw IDs/accounts/tokens are not stored here.

Agent-authorized Store-only and GMS/GSF/Store resets, normal check-ins, reboot
and overnight waiting did not fix access. The owner later performed another
Google data/cache reset. Do not repeat resets or registration requests blindly.
The public Gservices provider is restricted on this Android17 Google stack;
null/permission-denied does not mean its authoritative ID is missing. The
read-only recovery utility selects only the single ID row; never copy the DB.

Original signed pre-LaPoste boot9f96cd55/systemd7ed7fdf/vendor339693b6 was flashed
with **no wipe**, Google/La Poste versions/data held fixed, matching kernel and
modules, and the newer Settings update temporarily reverted with keep-data.
It booted/unlocked normally but Store still showed
`com.android.vending/com.google.android.gms.gmscompliance.ui.UncertifiedDeviceActivity`,
before and after a normal check-in request. The phone clock was correct.

Recovery also read only two fields: `uncertified_status=1` and expiry
`1798579324000` (29 December 2026). This retained verdict is a confounder: the
baseline failure does not exclude a persistent effect of an earlier test. The
expiry does not prove every refresh is blocked until December; a separate
compliance backend is used. No verdict/cache was modified. Active GMS26.39.33
and Store53.5.48 are independent updates from 13 October. Account/backend and
Google-version behavior remain possible next boundaries; no further test chosen.

See [full audit](laposte-change-audit-20261016.md) and
[Google/wake log](wake-touch-google-registration-20261015.md).

## Permanent changes and prepared work

- Android kernel config now records `CONFIG_ANON_VMA_NAME=y`, the only config
  delta in the deployed compatibility kernel. It supplies PR_SET_VMA naming.
  **Rebuild kernel and all matching modules together**: enabling it changes
  export CRCs. The installed build rebuilt 135 matched modules. Never flash
  the old boot alone against the newer vendor modules.
- Framework patch0007 supplies strict encoded-copy certificate compatibility,
  selected per app/user/signer. Real orange state, stored keys, PIN material,
  original app signatures and Google defaults are preserved. It does not
  produce valid signed attestation or Google certification.
- Settings patch0005 includes both legacy and active SPA App info pages. The
  “Hide unlocked bootloader” choice defaults on only for original-signer La
  Poste; other apps default off. See [feature](per-app-bootloader-compat-20261015.md)
  and [permanent implementation](idn-persistent-workaround-20261015.md).
- Common init sets console printk1 after boot completion; debug init delegates
  to it. This does not discard records retained in kmsg.
- Uninstalled wake-counter work is parked under
  `device/hisense/a6l/eink/switcher/experiments/wake-touch-counters/` as a patch
  plus isolated host tests. Production daemon remains the installed baseline.
- Unbuilt/uninstalled Jelly redirect work is parked under
  `device/hisense/a6l/rom/android/experiments/jelly-custom-scheme/`. It is outside
  the automatic patch scan. Promote it only after browser build/runtime tests.
- Old libc/JNI/property observers, kernel result module, global green experiment
  and diagnostic SELinux expansion are absent. Current policy52cd1529/CIL82675125
  matches the original user baseline. Do not restore old experiment images.

## Build, flash and recovery continuity

Workspace: `C:/Users/Pierre/Desktop/A6L`. WSL: Ubuntu-24.04, Android tree
`/home/a6l/android/a6l-lineage24`. Phone access is via
`ssh -F tools/a6l-laptop-ssh.conf a6l-laptop`, then explicit `adb -s ...`.
Existing keys stay in their private local directories; never add them to Git.

Laptop kits under `~/A6L-usb-20260915/`:

- `rom-r7c-prelaposte-return-20261016`: current matched latest images, predecessor
  is the clean comparison baseline. Saved Settings APK is separately in
  `wake-google-20261015/prelaposte-comparison/Settings-current.apk`.
- `rom-r7c-prelaposte-compare-20261016`: original signed user baseline,
  predecessor is latest; no wipe. Temporarily revert newer Settings with
  keep-data before booting this baseline (it lacks the framework classes).
- `rom-r7c-user-20261013`: historical **wipe installer**, do not use for a
  keep-data comparison. Its images were reused in the new comparison kit.

Always check the actual predecessor and use the guarded coordinator, with
`--backup-policy hash-only` for development. Preserve stock backups; do not
create repeated large partition snapshots. Latest restore readback/protected
invariants passed; no Google or La Poste data reset was part of either flash.

Recovery can take over a minute to enumerate. If automatic entry fails, unplug
USB, power off, boot Power+VolumeDown, then reconnect. Forced shutdown while USB
is plugged can enter the charging-mode trap and erase crash records. Recovery
back to Android: `adb -s HLTE730T-PROBE shell 'echo b > /proc/sysrq-trigger'`.
Laptop adb needs standard `install -r`; it does not support --no-incremental.
Shell cannot read `/proc/sys/kernel/printk` under this release policy; do not
loosen policy just to inspect it. At that earlier stage Stay Awake15 was preserved;
it was later identified as the two-press trigger and reset to0.

Local detailed receipts/scripts are in
`firmware/extracted/wake-google-20261015/` (ignored, not shipped), with copies on
the laptop. Historical camera color/CCM/AE/LUT and sleep-debug findings remain in
the archived handoff, `firmware/extracted/camera-iq-20261008/`, and the existing
camera/kernel patch series. Do not resurrect superseded early fixes by tag alone.

## Source cleanup checkpoints

Local commits `eb316bf` (per-app compatibility/config/tests) and `67bd19e`
(common quiet-console wake handling) preserve the permanent work. Experiments
are explicit opt-in patches; the Android build-tree display daemon was also
checked/aligned with production so a direct incremental build cannot silently
retain the uninstalled counter worker. Patch blank context lines were normalized
and checksums regenerated; applied source matches are unchanged. No phone action
or new ROM build was part of this cleanup. No push was requested.

## Touch candidate installed after Claude commit38c0342

The owner returned and authorized flashing. Kit `rom-r7c-touch-charger-20261016`
was installed vendor-only with hash-only backup policy; readback and invariants
passed. Revert kit `rom-r7c-touch-charger-revert-20261016` remains available.
Android booted; owner reports reliable USB-connected taps/swipes. Lock/wake
test: owner left it asleep approximately 20 minutes, needed two Power presses
to wake, then touch worked correctly. USB returned, same boot ID confirmed.
The later captured two-press report was explained by debug Stay Awake; see the
current status above. No Google/app data was changed.
Module a5cf9191 / vendor4ddfbd57 pairs with current booted338859 and retains all
other installed bits. No full Android rebuild/stale r5 modules were used. The
reviewed patch no longer reports a mismatching register read as applied.

Second lead: stock PM660 selects 650 kHz on 5 V USB and 1050 kHz on removal, via protected
register 0x1950 (encodings 0x0e/0x08). Our current charger driver does not program
it. Live value is still unknown, so a bootloader-initialized correct value is
possible. No frequency change was made; measure first, then test separately if
needed. Details/secure-write caveat are in the integration report.
