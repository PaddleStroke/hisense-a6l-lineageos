# La Poste certificate compatibility on A6L — 15 October 2026

**Verified installed:** normal La Poste startup, clean app restart and startup
following an ordinary phone reboot all passed without a diagnostic module or
15-minute session. Pierre confirmed the activated app works, and after reboot
confirmed the app opened automatically after his PIN entry. The actual boot
state remains orange. System148c351d and vendor00e7eb2c are installed.

**Completed build validation:** framework/ART build PASS (10m48s),106 matching fs-verity
metadata targets PASS. Selective system148c351d (1735802880B) and vendor00e7eb2c
(190935040B) built/audited;8077+1516 file inventories preserve all nonallowed
bytes/owner/mode/xattrs/mtime. Original offline boot test PASS: Android completed
at695.54s and45s wall hold, no panic/zygote restart/allocator exit. An intermediate
read missed a late marker; the original check then passed normally. Proposed
adapted/warm test scripts were never run and are not required. Both keep-data,
hash-only kits staged/transferred/verified. Installation and runtime results are
recorded in the deployment update above; normal-app/reboot tests remain pending.

SystemSHA148c351d2f300fa3dd008f725c17a6f9a4a2cfabc30040c74534b3edd3887b77;
vendorSHA00e7eb2c61ee536b59cb06943348b0f4464f04c3939c983ebfc8f23e3faa13b2;
framework.jarSHA7015c8ee24883a237c74b10774c964e89140bb78b3e67093aa36b0e985a1aa83.
Boot/kernel/DTBO unchanged. Rollback kit restores the prior system and retains
the diagnostic-free quiet-console vendor (system-only rollback).

## What the evidence established

La Poste3.3.0's Thales SDK read a leaf Android attestation certificate containing
deviceLocked=false and verifiedBootState=Unverified2, then rejected startup.
The unchanged case failed; changing either scalar alone or both made the native
startup query accept. A bounded repeated-call test then returned nine accepted
queries across main/worker threads. Pierre confirmed SMS setup/login succeeded
and subsequently completed his INPI filing. These are local observed outcomes,
not a guarantee of every future app version or attestation verifier.

## Permanent implementation

In plain language: this is a device-security certificate, not Pierre's personal
identity document or signing key. The two flags refer to the bootloader, not the
screen PIN. La Poste asks Android for that certificate; the adapter recognizes
the app and returns a modified memory copy of its encoded form. The rest of
Android continues to see the original. Because the code is part of the framework
installed in the ROM, it runs again after each app restart or phone reboot,
without adb, an attached computer or the old15-minute diagnostic session.

Android's KeyStore certificate API wraps only the leaf certificate returned to
La Poste on the A6L. Eligibility requires device=a6l, package=fr.laposte.idn and
its original Play app signing certificate SHA256
33f9b88a9f7b9329300f7e72e1a5970e8f7529d3b194eee3109f1b695c72e01e.
This is the app signer, not the APK source-stamp certificate. No hardcoded app
UID, native SDK address, adb helper, logging session or timer is required.

When that app asks getEncoded(), strict bounded DER parsing locates exactly the
Android attestation extension and its unique RootOfTrust. Only the observed
KeyMint500/attestation500, advertised level1/1, unlocked/Unverified2 case changes.
A new memory copy changes two scalar bytes to locked/Verified0. Stored keys,
certificate, PIN seed, original signed APK and actual bootloader properties stay
unchanged. Other certificate operations delegate to the original object. Other
packages/signers/devices, CA-chain entries and unsupported/malformed certificates
remain unchanged. The wrapper is recreated automatically after app restart or
phone reboot as part of the ROM framework, without the diagnostic limits.

This is deliberate local compatibility substitution, not genuine bootloader
locking, Play certification or hardware-backed attestation. The changed encoded
copy is not newly signed: reparsing and verifying it against the original public
key correctly fails. A server validating the signed certificate independently
can reject it. No SDK verdict is forced and no signature-verification function
is disabled. This does not automatically support other apps; their checks and
certificate paths must be assessed separately. App/SDK updates can change the
checks; signer changes outside the recognized signing history remain excluded.

## Why scope this to La Poste?

Package name alone is insufficient: the adapter also verifies the original app
signing certificate and the A6L device name. This limits the behavior to the
specific app and certificate format we tested. Every other caller retains the
original device-security certificate.

A blanket substitution would expose altered certificate bytes to applications
that may cryptographically verify them, creating new failures. Changing the real
boot state globally is a separate and broader change: our earlier experiment
caused PIN-unlock failures and was reverted. The current adapter leaves that
state and the key material alone. Supporting another app would require checking
its actual failure and verification path; this is not a universal integrity fix.

## Source and build

Kernel prerequisite: retain the real CONFIG_ANON_VMA_NAME=y compatibility fix,
Image884deae2/booted338859 and its matching135 vendor modules. The certificate
adapter does not replace that independent fix. Do not select the older
r5p-fencefix kernel by accident when making a future complete ROM; that old
kernel was used only as existing virtual hardware for the framework boot test.

Regression tests are saved under
device/hisense/a6l/rom/android/tests/idn-certificate-compat; the documented runner
compiles the actual applied framework classes with public/synthetic fixtures.
No phone or identity material is included. Tracked-source test run passed20203
assertions, including a supported-version duplicate-RootOfTrust fixture.

Saved source patch (not yet committed):
device/hisense/a6l/rom/android/patches/frameworks/base/0007-a6l-idn-certificate-compat.patch.
Existing rom-v2-pipeline.sh prep applies the framework patch directory on future
builds. New Java classes are under android.security.keystore; only the leaf
branches of AndroidKeyStoreSpi are wrapped.

Artifacts/receipts: firmware/extracted/idn-persistent-20261015.
Offline Java tests PASS20203 assertions: package/device/signer scope, zygote
initialization, transient provider failure,20k malformed inputs, truncation,
duplicates/public roots, exact two-byte copy, unchanged original object, original
encoding exceptions, signature delegation and explicit invalid-copy limitation.
An ephemeral RAM-only test key generated a synthetic signed leaf; no private key
was written or phone identity material used.

Cached framework.jar SHA1879afbc matches the installed signed system baseline.
Incremental targets are framework-minus-apex and dex_bootjars under existing
out-user/user configuration; no pipeline prep or full Android rebuild. Matching
ART boot images must accompany the framework. Package only audited changes onto
the original signed baseline, retaining APK/APEX release signatures and identity.
Remove the old diagnostic module/init load from vendor; restore a diagnostic-free
baseline with the common quiet-console fix retained. Preserve boot/kernel/DTBO,
apps/data/keys; use hash-only keep-data installation, no duplicate image backups.

## Verification completed

- Normal launch: main process22496 survived30s; PostActivationActivity foreground.
- Clean relaunch: main process24140 survived30s; same post-activation activity.
- Ordinary reboot requested by the agent at12:32:13UTC on15October.
- First boot ID: `c95422f5-35f3-4c7a-9f3e-48e2d0ba8c95`.
- Second boot ID: `1ca90d0d-a942-4bdd-afd2-b210f2d5ab4b`.
- Runtime pins, original app identity, orange state and absence of diagnostic
  hooks passed again. Original stay-awake15 restored.
- Post-reboot main process3626 survived30s without native SDK crash;
  PostActivationActivity present. Settings was foreground at the final read.
  Pierre confirmed the app opened automatically after unlock.

The first restart attempt hit a test precondition failure when a scheduled
background service started a process. An explicit user-0 force-stop confirmed
stopped state, then the clean restart passed. The old unlock waiter91680 expired
without launching anything. Neither is counted as a passed app test.

Final receipt: laptop kit `logs/permanence-result.json`; local artifact folder
`firmware/extracted/idn-persistent-20261015`. App activation/data/keys preserved.
No new SMS activation or INPI transaction was performed during these restart tests.

## Follow-up requested

Pierre requested a per-app **Hide unlocked bootloader** switch in App info. The
verified installed version described above is still La Poste-specific. New UI
and policy work is tracked separately in
`firmware/extracted/bootloader-compat-settings-20261015`; do not describe the
switch as installed until its build and device checks pass.
