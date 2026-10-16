# La Poste change audit — 16 October 2026

**Latest16October:** the owner reports Google Play works again; cause unknown.
The proposed full-userdata wipe was not performed by this agent. Preserve the
working state. Earlier failed tests/pending states below are historical.

The earlier check of live properties and selected runtime hashes was not a full
change audit. This report expands it to the project worktree, all Android repo
projects, saved experiment code, kernel build and deployment inventories.
**No causal fix has been established. Google Play remains blocked.**

## Scope and boundary

- Main repository HEAD: ede802bcb12d3c8854b8ed0e147d6477d0ea0f9d, 13 October
  17:48 Paris. There are no subsequent commits. At audit start there were seven
  modified tracked files, 29 untracked files and no staged changes. New audit
  documentation itself is excluded from those starting counts.
- Scanned all 1,237 projects in the Android tree's .repo/project.list: no scan
  errors; 17 dirty projects and 104 changed/untracked source paths.
- Reconstructed maintained patches in temporary trees. 86 paths match those
  patches byte for byte, including the complete current framework compatibility
  classes and Settings integration. E-ink/audio base patches outside the ROM
  patch directory were included. The other 18 paths were reviewed separately:
  build/Soong, diagnostic-library build visibility, camera-library availability,
  graphics allocation/composition/Skia, old PowerHAL compatibility and host fastboot.
- Indexed 572 experiment code files in 22 artifact directories. Searched saved
  scripts for persistent settings/property writes, Google data clears, verifier
  changes and wipe operations. This is an operation/inventory audit, not a claim
  of line-by-line review of every copied fixture or third-party decompiled file.
- Reviewed deployed system/vendor change inventories and kernel configuration
  comparison. Live hashes/settings from the preceding audit anchor these records
  to the current phone. No ROM was flashed and no Google data reset in this audit.

Artifacts: firmware/extracted/wake-google-20261015/change-audit-20261016/.
The immutable per-build image hashes are the useful checkpoints; Git alone cannot
reconstruct the uncommitted experimental images or prove every transient action.

## What remains installed

| Change | Installed state | Relevance |
|---|---|---|
| Kernel anonymous-VMA naming compatibility | Retained: CONFIG_ANON_VMA_NAME=y, Image884deae2 | Global kernel API change, not app-scoped. Must not be ruled out merely because Google's compatibility switch is off. |
| Matching kernel drivers | Retained, 135 modules matched to that kernel | Kernel ABI changed; an old-boot-only comparison with current modules would be invalid. |
| Keystore framework adapter and matching ART boot files | Retained, framework8f51ae63/system4a2753bb | Shared framework entry points changed; returned certificate changes are package/signer scoped. No proof yet that common-code changes have no indirect effect on Google. |
| App-info compatibility UI | Retained, active platform-signed Settings update d5c04705 | Writes only the selected package/user preference and stops that app when switched. GMS/GSF/Store preferences are absent/off; only original-signer La Poste defaults on. |
| Quiet console at boot completion | Retained in common vendor init | Changes printk console verbosity, not root/boot/certification state. |
| Wake touch-counter worker | Source and candidate vendor built, NOT installed | Cannot explain the current Play warning. |
| Jelly redirect patch | Prepared, source not applied to current Jelly tree and no new browser installed | Not part of current phone changes. |

The kernel comparison has exactly one configuration delta: enabling
CONFIG_ANON_VMA_NAME. Module signing certificate is unchanged. Build script
source overlays restore the existing power/USB code after compilation and record
restoration; this is not evidence of a new global boot-state spoof.

## Temporary experiments and rollback evidence

- Global green boot-state comparison: reverted. Current selected boot/security
  properties match the original 13 October user baseline, including orange,
  API37, user/release-keys, debuggable0 and secure1.
- Property/JNI libc tracers and API-level comparison: not the installed runtime.
  Both ARM64 libc675b1cba and ARM32 libc2e0b7282 exactly match the clean baseline.
  bionic, ART, libnativehelper and system/security Git worktrees are clean.
- Old IDN kernel observer/result module and init loading hook: absent.
- Diagnostic SELinux permissions: **also removed**. The current precompiled
  policy SHA25652cd15296d0c97f249bec0e5f1b86dfcb6e3629a311578211f294c8230ebdf0c
  and vendor CIL82675125fa747a3eb6de4e9c3d14404443bf83a06524469191683afd2f8d9e31
  match the original user-ROM baseline. Do not mistake the old diagnostic
  policy650de137 in historical receipts for the currently installed policy.
- Final system image audits against original signedd7ed7fdf permit only the
  framework/matching ART changes and later Settings changes. Google APKs,
  runtime APEX, other libraries, release signatures and properties are preserved
  in those image inventories. Active Google updates under /data are separate.

## Main worktree accounting

The tracked source edits are the quiet-console init change and the not-installed
wake-counter worker. The remaining tracked edits are README/handoff/registration
documentation. The three new saved patches are framework0007, Settings0005 and
Jelly0001; their saved SHA256 files match. New Java/Python tests and synthetic
public DER fixtures are host-only, not phone keys or an installed ROM component.

The source review of framework0007 found original certificate objects returned
when the package policy is off. It adds a Settings-provider lookup to the common
certificate path, so package scoping alone is not a controlled regression test.
Settings0005 has no Google-specific opt-in, global boot-property update, account
clear or certificate/key deletion. Jelly only changes handled redirect behavior.

The remaining Android-tree changes cover the existing port: audio/Bluetooth,
video codecs, camera UI, launcher/e-ink, allocator/composer/Skia and build/host
compatibility. Examples independently present in the committed baseline include
September PowerHAL compatibility, diagnostic libcrypto visibility, simpledrm
allocation support and Soong memory controls. BoringSSL implementation code is
unchanged: its sole dirty line adds build visibility for a local diagnostic target.
The full deployment inventories are stronger evidence than source-file mtimes
for which of these changes actually entered the phone during La Poste work.

Saved pre-Google-repair experiment scripts' persistent writes are principally
stay-awake save/restore and the per-app test preference cleanup. This scan found
no saved pre-repair script clearing Google data or disabling Google verification.
The Google-only resets performed on 15 October are separately recorded and were
authorized after the warning already existed. Source scanning cannot prove an
unrecorded interactive command never occurred; receipts and live state are used
alongside it.

## Other changes in the same period

1. Commit3325e85 records a real metadata/userdata wipe for the signed user-ROM
   transition on 13 October13:56–14:02 Paris, before the La Poste experiment
   baseline. The old registered-ID evidence is from9/11/12October. This gives a
   plausible earlier explanation for the ID change; it is not proof of the
   exact time the ID changed. Both old and current IDs are now registered.
2. Current package metadata shows Google Play services changed from bundled
   26.11.36 to active26.39.33, lastUpdateTime13October22:03:13. Play Store changed
   from bundled51.8.09 to active53.5.48, lastUpdateTime13October14:55:01.
   These Google-package updates are not represented by our source commits.
   Timing alone proves neither update caused the warning.
3. The warning was reported before the permanent15October framework/UI feature.
   That final feature cannot by itself explain the earlier onset. Earlier
   runtime/kernel experiments or persistent Google state remain possible.

The morning16October Store check still showed UncertifiedDeviceActivity after
an overnight registration interval, without another data reset. Do not present
waiting a few more minutes as an established fix.

## Result and next diagnostic boundary

No unexplained active global spoof, runtime tracer, diagnostic module or expanded
SELinux policy was found. This does **not** establish that the La Poste work is
innocent: the kernel and shared framework changes remain real variables, and an
earlier test might have affected retained/server-side Google policy.

Stop repeated registrations and data resets. The prepared recovery reader can
retrieve only the two numeric compliance fields without exporting the database.
If an image comparison is needed, use a genuinely pre-LaPoste framework/system
checkpoint with Google versions/account data held stable. The existing rollback
to the La Poste-only148c build is NOT a clean pre-feature baseline. Also account
for the active Settings update under /data, which references the new framework
policy class. Preserve La Poste activation and restore its working build after
any comparison. No comparison was flashed by this audit.

## Controlled original-ROM comparison prepared

At the owner's direction, both comparison and return kits were verified on WSL
and the laptop on 16 October. The comparison uses the original signed 13 October
user images: system d7ed7fdf, boot 9f96cd55 and vendor 339693b6, with matching
kernel modules. The return kit restores system 4a2753bb, boot ed338859 and vendor
00e7eb2c. DTBO is unchanged. Both installers are newly staged keep-data updates:
no wipe manifest, no --wipe-data, hash-only checks, no partition dumps.

The active Settings update d5c04705 was saved and hash-verified separately. Its
framework dependency requires temporarily reverting that update (keeping data)
for the clean baseline. Google package versions and all Google/La Poste data
are held unchanged. La Poste is expected not to launch on the baseline; its
activation data and keys are not reset. A baseline failure would not exclude
retained Google/server policy or independently updated Google apps.

Artifacts: firmware/extracted/wake-google-20261015/prelaposte-*-receipt.json.
Laptop kits: rom-r7c-prelaposte-compare-20261016 and
rom-r7c-prelaposte-return-20261016 under ~/A6L-usb-20260915/.

Recovery read before flashing: the fixed-field read-only reader returned
`uncertified_status=1` and `uncertified_status_expiration_time_ms=1798579324000`.
No database was exported or changed. This retained verdict is a confounder for
an immediate no-data-reset comparison: a baseline failure alone does not prove
the newer ROM code innocent. The updater was launched with hash-only and no
wipe option after successfully reverting only the Settings update with `-k`.
The ID reader prefixes its output with A6L_GOOGLE_ID=. Its complete output
digest exactly matched the expected labeled registered ID; the corrected
receipt confirms ID SHA256 1d7b285f44d0781f51359e1daddddd0f8f34c76dd46ae4a2eeeb75bbdc06944a.
The registered ID has not changed. The compliance expiry is 29 December
2026 21:22:04 UTC. This stored field does not establish that the compliance
service will refuse every refresh until that date: the inspected service also
queries a separate decision backend. No expiry/verdict/cache was modified.

Comparison install completed: worker exit 0, all changed images readback verified,
protected regions unchanged, host services restored. Original signed baseline
boot requested. Owner PIN and subsequent Store test are pending; this is not
confirmation that Google Play or wake/touch is fixed. Runtime verifier is
checking unchanged Google/La Poste versions and original orange user properties.

## Baseline result

The original signed ROM booted successfully; owner unlocked normally. Runtime
framework is 1879afbc, Settings is the built-in package, SELinux Enforcing,
orange user/release-keys/API37 unchanged. Active Google and La Poste paths,
versions, install/update metadata match the before-flash receipt exactly.
Google/La Poste data were not cleared and stay-awake15 was preserved.

At 07:56:47 UTC the Store still opened
`com.android.vending/com.google.android.gms.gmscompliance.ui.UncertifiedDeviceActivity`.
Thus removing all post-baseline ROM code did NOT restore Play access with data
held stable. This does not exclude a persistent effect of an earlier experiment;
it does narrow the next investigation to retained/backend compliance state and
Google updates rather than assuming the currently installed compatibility code
must be active for the warning to occur. Phone UTC matches laptop UTC within two
seconds; automatic time/timezone are enabled. A normal already-authorized Google
check-in was delivered at 07:57:57 UTC; one no-reset Store retry is pending.

The phone currently has the clean baseline, NOT the working La Poste framework.
Do not claim La Poste compatibility is installed until the return kit and saved
Settings update are restored. Activation data and the return kit are retained.

The baseline normal check-in broadcast completed, followed by a Store process
restart without a data reset. Store still showed UncertifiedDeviceActivity.
Delivery alone is not proof of a fresh successful server decision. Comparison
complete; no background tester or further flash running. Original baseline
remains installed for the next Google investigation; La Poste return kit saved.

## Owner-requested return to latest working ROM

After reporting a manual Google data/cache reset, the owner requested the current
registration ID. A fresh recovery read confirmed it is unchanged (digest
1d7b285f). The owner then reported not being signed into Google and requested
restoration of the latest working build; missing sign-in is a hypothesis, not a
verified explanation of the original warning. No account enumeration was done.

The verified return kit was launched at 08:14:40 UTC with hash-only checks and
no wipe. It restores system4a2753bb, booted338859 and vendor00e7eb2c, followed by
the saved exact platform-signed Settings update d5c04705. No Google reset or
account operation is part of the restore. Completion/runtime receipts pending.

Return COMPLETE: updater worker0, readback/invariants PASS, host services restored.
Runtime framework8f51ae63 and user/release-keys/orange/Enforcing verified. Saved
Settings d5c04705 reinstalled successfully and hash-verified; La Poste package
paths/version/install metadata remain unchanged. Owner unlocked; Settings App
info opened successfully and phone returned Home. No new wipe, Google-data
reset, account operation or partition dump. Latest working ROM is now installed;
the original baseline is no longer active. Google sign-in/Store result pending.

Verifier note: shell cannot read /proc/sys/kernel/printk on this enforcing user
build; do not loosen permissions. The exact known vendor image is verified, but
wake timing was not remeasured here. Laptop adb does not support --no-incremental;
standard adb install -r restored the saved platform-signed Settings update.

## Latest owner result and source cleanup

The owner reports continued failure after the latest restoration and attempted
Google sign-in. Missing sign-in is not a confirmed explanation or fix. Latest
ROM remains installed; no new phone/account action was taken during cleanup.

Prepared, uninstalled wake-counter source was converted into an opt-in patch
under eink/switcher/experiments/wake-touch-counters, with an isolated runner.
Production daemon is restored to its installed baseline. Unbuilt Jelly work was
moved from automatic android/patches to android/experiments/jelly-custom-scheme.
The current handoff supersedes the archived overlapping daily updates. The
kernel VMA API option is now in the maintained Android config fragment; future
kernel rebuilds must also rebuild all matching modules. No new image was built
or installed by this source cleanup.
