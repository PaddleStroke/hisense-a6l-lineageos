# La Poste bounded Keystore outcomes — 14 October 2026

**15 October update:** capture completed and analyzed. All targeted Keystore/certificate calls returned, all28 observed exception checks false, chain length3; aggregate integrity still fails and original PID dies. See [capture findings](idn-keystore-capture-20261015.md). The older overnight-wait status below is historical; observer now disarmed.

Status: stopped for the night at user request (14 October 20:18 UTC).
The fresh-unlock watcher was terminated; no app launch or outcome capture occurred.
KEYCODE_SLEEP succeeded and Android reported Dozing; the later USB check was
unavailable, so final physical sleep state was not independently verified.
Receipt: artifacts v2/laptop-evidence/bedtime-stop.json. Current verified boot
`097e459b-d1c0-4cec-bffa-738f3b97cffd`, vendorb27f27c2 remains installed.
Resume when the user returns: check observer readiness; if timed out, ordinary
same-image reboot and fresh PIN are sufficient, no reflash. No result yet.
Install/readback/invariants PASS, worker0/servicesrestored,
capture `capture-rom-update-update-20261014T200642Z`. Authoritative artifacts:
`firmware/extracted/idn-keystore-results-20261014-v2`.

Prior evidence: [JNI/attestation findings](idn-jni-metadata-20261014.md).
SDK requests KeyStore/Certificate methods; the exact provider, call outcomes and
failure predicate remain unproven. Independent shell-key attestation exposes
software/test roots and unlocked/unverified boot, but is not the SDK's stored key.

## What this observes

- Exact UID10174/main process mm and threads; exact original APK ELF mapping,
  pinned post-query instruction and SDK .text caller range. ART file referenced
  from the app's mapping, not a kernel-worker /apex pathname.
- All69 pinned ART lookup/selected-call entry sites (normal/fast/CheckJNI). Arm
  before SDK load; a bounded nonblocking caller-VMA check can identify the SDK
  as soon as it appears, closing the previous late-attach gap.
- Return probes resolve only seven exact method/signature IDs internally:
  getInstance, load, getCertificateChain, containsAlias, getEncoded, getPublicKey,
  verify. IDs and object references are never exported.
- Matching calls export only nonnull/boolean status, void-return completion,
  matching-chain array count0..16, ExceptionCheck/Occurred booleans and Clear
  events. jboolean upper ABI bits are ignored correctly. Out-of-bound counts or
  invalid booleans are marked, not presented as genuine values.
- String-construction probes classify exact public literals AndroidKeyStore or
  AndroidCAStore (UTF8/UTF16) as enums1/2. Unknown strings are neither exported
  nor read beyond a short whitelist comparison. No aliases, certificate bytes,
  public/private keys, returned Java Strings, account data or IDs recorded.
- Separate fixed512-record call/lookup buffers; explicit overflow and incomplete
  return flags. Genuine query3 output retained, no verdict override or input mask.

**Interpretation:** a lookup resolution only proves an ID was obtained. A void
JNI call returning does not mean it succeeded: correlate pending-exception events.
A provider literal being constructed does not alone prove it was the argument
ultimately supplied to getInstance. getEncoded is only a nonnull observation,
not a certificate/attestation parser. Do not call the independent shell-key
certificate the SDK's actual key or attribute rejection to a certificate field
without a controlled result. Instrumentation itself may be detectable.

Linux entry/return probes temporarily patch ART entry instructions and route
selected native returns through a tracing trampoline. Callbacks never write
API result registers, SDK code, app outputs, properties or key material. Kernel
UPROBE_HANDLER_IGNORE avoids return trampolines for filtered/unknown calls and
metadata-only entries; only selected lookups/calls need return observation.
All probes stop after one genuine query/owner exit/20s active timeout, waiting
up to1800s for the app. No root/write/command interface or new app permissions.

## Validation and images

Exact-kernel QEMU PASS with real return trampolines: all69 entry instructions
restore on cleanup; original return values (including jboolean upper bits),
query vectors/code and TracerPid preserved. ART deliberately unmapped by path,
armed before SDK mmap, valid SDK caller lazily resolved. Other UID/name, outside
SDK caller, unknown method ID, other array and same-UID fork mm excluded. Both
provider encodings classified, unknown private sentinel absent, aliases/keys not
exported;7 methods resolved,118 call events with zero call overflow, lookup cap
512/32 overflow explicit. Invalid query bounds/other query ignored; unload clean.
No Android SELinux policy is loaded in QEMU; deployed policy stays unchanged.

Moduleb7f955f7; vendorb27f27c2 (191168512B). Full1517-file vendor audit changes
ONLY the existing observer module versus actual installed973e. Original135
drivers/policy650de/quiet-console init preserved. Kernel884de/config/exports,
BOOTed338, SYSTEMd7ed/libc675b/APEX9618, DTBO, globalorange, API37, PIN and apps
unchanged. No Android rebuild, data wipe or image snapshots; hash-only updater.

Kits `rom-r7c-idn-keystore-results-20261014-v2` and
`rom-r7c-idn-keystore-results-revert-20261014-v2`. Both VENDOR-only; revert uses
baseline VMA vendor0ed8 (no diagnostics or quiet-console fix). Original images
hardlinked from existing kits. Earlier broader-return module5b60/vendorfb1d
passed tests but was **never flashed**; replaced before installation to reduce
unrelated framework return-tracking overhead. Do not use that superseded kit.

After exact install/readback/runtime PASS, restore original stayawake15 and arm
the existing one-shot launcher watcher. Fresh actual RUNNING_UNLOCKED/keyguard
false (or human confirmation) required. Capture90s, copy metadata/outcomes and
genuine SDK result, distinguish original PID from scheduled-service replacement.
No current result or app fix claimed yet.
