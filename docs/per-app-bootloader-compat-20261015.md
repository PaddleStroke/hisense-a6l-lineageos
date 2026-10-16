# Per-app bootloader compatibility switch — 15 October 2026

Status: **installed and physically tested.** Settings → Apps → select an app →
**Hide unlocked bootloader** is available on the active App info page. The real
switch passed default-off → on → off testing with a disposable normal app.
La Poste's switch is visibly on by default and the original activated app
reopened successfully afterward. The owner confirmed that its usual screen
looks normal.

## Using the switch

La Poste with its original signing identity is enabled by default. Other apps
start disabled. Changing the switch stops the selected app; reopen it to use
the new choice. Choices are stored per Android user and survive ordinary
reboots. Each opt-in is tied to the app's signing certificate. Core system
processes and instant apps do not show the switch, and app-control restrictions
are respected. No rebuild or computer is needed to enable another app.

This extends the local certificate workaround already proven through La Poste
activation and INPI. It does not hide every possible bootloader signal, provide
Play certification, or guarantee acceptance by another app. The real boot state
remains orange. App data, stored keys/certificates and PIN material are retained;
the original La Poste APK remains signed by its publisher.

The modified encoded certificate is not newly signed. An independent certificate
signature verifier can reject it. No signature-verification function or SDK
verdict is overridden. Server-side or other integrity checks can still fail.

## Implementation and reproducibility

Framework patch `0007-a6l-idn-certificate-compat.patch` contains
`A6lBootloaderCompatPolicy` and the strict certificate adapter. The policy reads
`Settings.Secure.a6l_bootloader_compat_<package>` in the caller's user context.
Absent means the signer-pinned La Poste default or off for other apps. `0`
explicitly disables. Enabling stores `1:<SHA-256 of installed app signer>`;
PackageManager validates that signer/history when the app requests a certificate.
Normal Secure-settings write permissions protect these choices. Read failures,
unknown values, unsupported certificate formats and malformed DER preserve the
original certificate.

The adapter changes only the observed unlocked/unverified RootOfTrust fields in
an in-memory leaf encoding copy. It leaves stored material and global boot
properties alone. The policy is rechecked on encoding, including certificates
fetched before opt-out. Existing La Poste-only patch0007 was consolidated for
pipeline idempotence; the exact old deployed version is archived with the
`idn-persistent-20261015` artifacts.

Settings patch `0005-a6l-app-info-bootloader-compat.patch` contains both the
legacy XML/controller integration and the active SPA Compose integration, plus
English/French strings. Both pages share the same eligibility, restriction,
save/rollback and package/user-specific force-stop logic. The Compose page
refreshes its checked/restricted states when resumed.

## Validation

- Actual framework/parser/policy: **20,227 host assertions passed**.
- Shared App info controller: **20 assertions passed**, including user scope,
  restrictions, failed writes, failed force-stop rollback and opt-in/out.
- Actual phone App info switch: default off reported `locked=false, boot=2`;
  on reported `locked=true, boot=0`; off again restored `false,2`.
- These measurements came from a normal, non-debuggable, no-network test app's
  own temporary AndroidKeyStore key. The key was removed after every measurement.
  The probe was uninstalled and only its custom preference was deleted afterward.
- La Poste's App info switch was observed checked without changing its choice.
  Its original main process25864 survived the clean final launch for30seconds;
  PostActivationActivity was foreground, with no native SDK crash or reboot.
- The earlier permanent framework was already verified across two distinct
  Android boots. The current UI correction was tested in the same boot; it has
  not had an additional post-update reboot test.
- Source patches pass reverse-application checks; Settings retains the original
  release platform signer. The corrected Settings-only build passed in6m37s.

The first UI test exposed a missed integration: Android was displaying SPA App
info while the initial patch covered the older page. That failed result is
retained, not counted as success. The correction added the active page and
passed the full real-device test above. Test APK installs also encountered a
Play Protect upload prompt; upload was declined for that app without changing
global security settings. Its exact APK hash was checked before testing.

## Installed artifacts and handoff

The base system installation/readback and runtime checks passed on boot
`3ed9b6dc-6338-46c0-ab13-391ad623dfad`: API37/user/release/orange/Enforcing,
original app identities, original libc/APEX/ART, and no old diagnostic hooks.
Only system was flashed; boot/kernel, vendor and DTBO were retained. The updater
used hash-only backup policy, preserved user data and created no partition dump.

The active-page correction was then installed through PackageManager as an
**original-platform-signed privileged Settings system-app update**. It keeps
WRITE_SECURE_SETTINGS and FORCE_STOP_PACKAGES. No partition changed and no
reboot was needed. Its APK is under `/data/app` and persists across normal
reboots; the ROM source patch includes it for future image builds. The base
system still contains the earlier Settings APK, so do not confuse its hash
with the active updated APK.

- Base system: `4a2753bbdca2fc647d6b910c2668f1f51181f5ce566ca3d81cd54723a9a63226`
- Framework: `8f51ae63798b82e5cb1fd6454e75f3c728e377e2673f6addba4bc0d5506b66b5`
- Base-system Settings: `88016c4ea853a7189348d06d4228f9e81a9ebaaeac6686b433ed3383cd8f9d01`
- **Active corrected Settings:** `d5c047058aab5a9cbcc4838a7a8b3d84b450565908e03e2db39b992e67173e15`
- Public platform signer: `4fcf4243f5565204ce75cd55f95362b23ad8e6d1501b18bf0f9215f7813cfc9e`

Authoritative status:
`firmware/extracted/bootloader-compat-settings-20261015/status.json`.
Correction build/sign/source receipts and complete phone evidence:
`firmware/extracted/bootloader-compat-settings-spa-20261015/`.
The evidence archive is47kB and excludes duplicate APKs/partition images.
The failed rsync copy is superseded by the manifest/hash-verified
`phone-evidence/` directory in that correction folder.

Laptop kit:
`~/A6L-usb-20260915/rom-r7c-bootloader-compat-settings-20261015`.
Its `logs/spa-correction/install-receipt.json`, `logs/phone-switch-test.json`
and `logs/boot1-launch2-latest.json` record the final device checks.
Do not rerun the completed installers/tests without first inspecting their
receipts and current package state. The system-only rollback kit restores the
previous La Poste-only system; it does not automatically remove a later Settings
PackageManager update. Neither rollback nor factory reset is currently needed.

Offline scope: the base-system cold VM attempt missed its12minute boot deadline;
no kernel panic/zygote restart was observed, and two rendering crashes matched
the prior passing VM. Their presence does not prove the timeout's cause. A warm
retry with exact verified partition bytes booted at377.52seconds and passed its
wall-time hold. This validates warm framework startup, not cold provisioning or
real GPU behavior. Both receipts are retained. Physical boot and UI/app checks
passed separately as described above.

## 16 October restoration

After a no-wipe original-ROM Google comparison, the latest boot/system/vendor
were restored and verified. The exact corrected platform-signed Settings APK
was reinstalled, the owner unlocked, and App info opened successfully. La Poste
package identity/data were retained; its account screen was not retested during
that final restoration. Google Play remains blocked; this feature is not a
certification fix. Current hashes/installers are in the current handoff.
