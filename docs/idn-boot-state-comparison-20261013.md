# La Poste IDN: local boot-state comparison — 13 October 2026

**RETIRED: global override caused stored-key decryption failure. Original boot
restored/readback verified; Pierre confirmed PIN unlock works normally again.
La Poste was never launched under this override. Do not replay this candidate.**

User requested a practical reversible test of bootloader detection after the
user/release-keys ROM still failed to start `fr.laposte.idn`.

The current handoff reports native protection crashes on the user ROM even
with adb disabled. Root tools, debug build type and test keys were removed.
This does not identify a particular protection predicate or prove a Google
Play Integrity rejection. The reported remaining local state is `orange`.

## Prepared comparison

Original boot: `9f96cd5502625f3ffb64e815e81d020924970a966b868d8a9c9dc846082b8838`.
Candidate boot: `9641d61d6709e4ad16d26e30c7a34eb1467ecd98512383b24afd55dbbb8fc92d`.
The candidate appends `androidboot.verifiedbootstate=green` to the existing
boot-image command line. All bytes outside the 512-byte command-line header
field are unchanged, including kernel, ramdisk, DTB and legacy image ID.

No bootloader relock, AVB changes, root installation, app modification or
attestation-key changes. System, vendor, DTBO and user data remain unchanged.
This masks one software-visible property for a diagnostic; it does not make
the OS verified or change its hardware-backed security status.

Android init's properties are write-once; command-line `androidboot.*` values
are imported into `ro.boot.*`. The existing A6L normal-mode override already
uses first-value precedence against bootloader-appended arguments. DT and
bootconfig have higher priority, so **confirm the live property actually
changes before interpreting the application comparison**.

Test kit: `~/A6L-usb-20260915/rom-r7c-idn-bootstate-v2-20261013`.
Revert kit: `~/A6L-usb-20260915/rom-r7c-idn-bootstate-revert-20261013`.
Both keep the same release-key system and use the keep-data updater.
Explicit `--backup-policy hash-only`; no `--wipe-data` or image snapshots.
Unchanged images are hardlinked/reused. The abandoned first staging directory
has no valid KIT manifest and must not be used (cross-filesystem hardlink failed
before any phone action; the v2 staging copies only the 64-MiB candidate boot).

Artifacts and reproducible helpers are in
`firmware/extracted/user-build-20261012/`, with candidate audit/stage/transfer
receipts under `idn-boot-state-20261013/`.

## Acceptance and interpretation

1. Verify both kits and recovery identity, then flash only boot. Require exact
   readback, unchanged protected invariants and skipped system/vendor/DTBO.
2. Boot normally; record boot ID, `user/release-keys`, enforcing, non-root shell
   and live `ro.boot.verifiedbootstate`. It must now be `green` for this test.
3. Launch the unchanged Play-installed app; capture logcat/crash evidence. Keep
   startup success separate from eventual account activation/server acceptance.
4. If it still crashes, compare the failing native path. This excludes only
   an isolated property check being sufficient; it does not exclude other
   bootloader, keystore, certification or security-service checks.
5. Restore the original boot if the comparison provides no benefit; preserve
   evidence before reboot. No factory reset or bootloader locking experiment.

Initial physical preparation: the spare was confirmed on the user ROM, boot
ID `39386d4d-8d47-4c40-bbf5-32b2ad926406`, enforcing/non-root, orange, and the
other common boot-lock properties were empty. The connection subsequently
dropped when it slept. The keep-awake/baseline-launch helper did not reach its
preflight; it changed no setting and did not launch the app. At initial writing
the candidate is prepared, **not installed/tested**. Later receipts are authoritative.

## Installation update

The candidate was installed in recovery in capture
`capture-rom-update-update-20261013T170105Z`. Only boot was written; SHA-256
readback matched `9641d61d…`, worker exited 0, services were restored and
protected invariants were unchanged. System/vendor/DTBO were skipped. Hash-only
verification, no data wipe. The installation receipt is retained beside the
candidate image audit. Android startup was then requested via recovery sysrq;
live property and app acceptance remain pending at this entry.

Android subsequently completed startup and the live property was confirmed
`green`. The runtime helper then lost adb before its first preflight completed;
it did not change the stay-awake setting or launch La Poste. User subsequently
reported unlocking followed by relocking. App comparison is on hold pending
physical clarification and lock/USB evidence. This is not an app-test failure
or proof that the boot-state change caused the lock behavior.

## Credential failure and rollback

Capture `lock-behavior-20261013T170923Z` on boot
`e7cee3f2-8630-44a7-9d90-1484029fb596` proves repeated SystemUI crashes at PIN
verification, without a phone reboot. KeyMint reports `DeviceBegin` error -33,
`InvalidKeyBlob`, AES-GCM `VerificationFailed`; SyntheticPasswordCrypto then
reports `Failed to decrypt blob`. First event at 19:04:46 phone time, repeated
on subsequent attempts. No La Poste launch was sent.

The exact local sources explain the global override's side effect:

- `hardware/interfaces/security/keymint/aidl/default/hal/lib.rs:127-185`:
  `get_boot_info()` reads `ro.boot.verifiedbootstate`, green=0/orange=2.
- `system/keymint/ta/src/lib.rs:615-628`: verified boot state is serialized
  into root-of-trust data; `root_of_trust()` returns it for key blobs.
- `system/keymint/common/src/tag.rs:261-270`: root of trust is a hidden key
  parameter.
- `system/keymint/common/src/keyblob.rs:292-311`: hidden parameters enter the
  key-encryption-key derivation; changed state makes existing blobs fail GCM
  authentication. At line 468 this becomes the captured InvalidKeyBlob error.

The original boot was restored using the prepared revert kit, capture
`capture-rom-update-update-20261013T171213Z`. Original SHA `9f96cd55…` matched
readback, worker0/services restored/invariants unchanged, only boot written.
No PIN/key deletion, data wipe, system/vendor/DTBO changes or new root.
`revert-install-receipt.json` is retained locally. Normal startup requested.

The temporary plugged-in stay-awake setting was applied successfully while
collecting lock evidence; its original value is saved in the test kit's
`logs/stay-awake-original.json`. Restore it once recovery is accepted.

The author missed software KeyMint's binding when selecting a header-only
experiment. Byte-identical kernel/userspace does not establish no semantic
effects from a boot property. Any future app-visible comparison must preserve
the existing key-blob root-of-trust inputs; do not patch attestation claims or
reset credentials to get past this failure. This result is **not** evidence
for or against La Poste accepting a masked bootloader state.

## Restored-phone acceptance and next investigation

User confirmed original boot unlocks normally and remains unlocked. Restored
boot `ce80ac03-226e-4c01-85d5-14a94e7ea9ae`, live orange, user ROM unchanged.
One bounded normal-state app launch was captured at
`idn-orange-20261013T172057Z`: PID8079 exists at1s/gone3s, same boot through10s.
Fresh SIGSEGV/read0 at libidp-shared0x182ca0/caller0x182c5c, user/release-keys
in tombstone. Host logger started before launch; app stopped afterward. This
is a baseline, not a green-state app comparison. Evidence retained locally.

App3.3.0/versionCode3030000, targetSDK35, Play installer, UID10174. Public native
APK inspected without modification or private account-data access:
libidp-shared imports `__system_property_get`; libd72b imports get/read/
read_callback/enumeration APIs and dynamic lookup. Other protection-library
names expose no ordinary relevant undefined imports. Audit JSON retained;
public native APK/libraries saved only on laptop revert kit logs/native-inputs.
Imports do not reveal queried names or prove the rejection predicate.

Next investigation: bounded property-name tracing confined to the app's process,
then, if justified, an app-scoped value comparison that preserves global boot
state, KeyMint inputs, credentials and original app signature. A Java-only hook
can miss these native APIs. Direct mapping/dynamic lookup or attestation can
also evade a property shim. A libc/client shim is an engineering option, NOT
implemented or ready for installation: core-runtime scope/ABI/default behavior
and release-key APEX packaging require validation before any such test.
No app-scoped patch/build/flash performed here. IDN remains unresolved.

Temporary plugged-in stay-awake setting restored to its saved original0 and
read back after baseline capture; no forced sleep or further reboot was sent.
