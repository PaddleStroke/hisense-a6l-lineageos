# La Poste SDK JNI metadata observation — 14 October 2026

Historical capture, superseded by the [Keystore outcome observer](idn-keystore-outcomes-20261014.md).
Status at capture: v2 **completed successfully** on boot
`0ff4434d-891c-4127-97af-e014bfa5945b`. SDK startup still fails; the trace now
identifies Keystore/certificate lookups. A separate temporary-key probe confirms
non-production software attestation and unlocked/unverified boot metadata.
The precise SDK rejection predicate is still unproven. Original stayawake15
restored; both observers disarmed, no capture/flash process running.
Authoritative receipts/helpers: `firmware/extracted/idn-jni-trace-20261014`.

The prior comparison did not exercise its boot-property substitution and the
original launcher process still died. See `idn-app-bootview-20261014.md`.
Next observation records the Java classes, method names and field names that
the native SDK requests. It records no Java String values, method arguments,
returned check results, account data, credentials or network messages.

## Exact behavior

The exact phone ART library SHA7b36713d matches the retained original binary.
Its .text/.rodata/.data.rel.ro match the unstripped build;15 JNI entry sites are
resolved and instruction-pinned: FindClass/GetMethodID/GetStaticMethodID/
GetFieldID/GetStaticFieldID across normal, fast and CheckJNI implementations.
Only UID10174/exact main process and its threads, exact captured mm, caller LR
inside the bundled SDK .text169ca0..876b28 are recorded. Other ART callers/apps
are filtered. Only bounded128-byte class/member/type descriptors are accepted;
invalid/unreadable metadata is cleared and marked, never read as arbitrary data.
512 records max, overflow reported. No write/root interface or app permission.

Linux uprobes **temporarily install trap instructions at ART entry sites** in
the selected process. This is not ptrace and does not change SDK instructions,
API return values, registers, original APK/signature or SDK diagnostic output.
Nevertheless the instrumentation may be detectable; failure under it cannot
prove that every observed check caused the original rejection. Class/method
lookup names also do not establish the values or final verdict of those calls.
Lookups cached before the observer arms may be missed; it attaches after the
exact SDK mapping is found. An empty trace cannot exclude Java-side checks.

Existing one-hit hardware observer still captures the genuine query3 output.
All uprobes auto-unregister with it after the query/20-second active timeout,
or unload/error; waiting timeout1800s. Every ART instruction is checked before
any probe is registered. The source header's older no-code-patching statement
applies to SDK/APK code; the added JNI header explicitly documents ART traps.

Exact installed kernel QEMU passes: other UID/process excluded; genuine original
query/code/buffers/return/TracerPid preserved; other query and invalid-size result
ignored safely; all15 metadata sites exercised; outside-SDK caller excluded;
unreadable/invalid metadata cleared;512-record cap/25 overflow explicit; all15
uprobes and hardware event automatically removed; clean module removal.
No Android SELinux policy runs in QEMU; actual policy remains byte-identical.

## Images and installation

Only the observer module is rebuilt. Kernel884deae2/config/exports unchanged.
Module29e3db72, vendor28fd92dc (191152128B). Full1517-file vendor audit versus
currentb6a changes ONLY lib/modules/a6l_idn_result.ko; existing135 drivers,
policy650de137 and quiet-console user wake fix are retained.

SYSTEM restores the exact original signedd7ed7fdf, runtimeAPEX9618bd36,
ARM64libc675b1cba. Thus the previous app-only boot-property input experiment is
removed completely. Globalorange/API37/user/release/KeyMint stay original.
BOOTed338859 and DTBO69251122 retained; apps/data/PIN untouched.

Kits: rom-r7c-idn-jni-trace-20261014 and idn-jni-trace-revert-20261014.
Test changes SYSTEM+VENDOR; revert needs VENDOR only and removes diagnostics
(baseline VMA vendor0ed8, without the quiet-console fix). Both hash-only,
keep-data, changed-partition installs; no large dev-image backups. Original
system images hardlinked from existing kits to avoid redundant disk copies.
Require exact stage/transfer/dryrun/install-readback/runtime verification before
fresh PIN and one bounded launch. Neither startup nor pairing success claimed.

## Actual first capture and mapped-inode correction

First install `capture-rom-update-update-20261014T190614Z` passed exact SYSTEM+
VENDOR readbacks/invariants, worker0/servicesrestored. Runtime boot9285330e,
original libc675b/APEX9618, user/orange/enforcing verified, original stayawake15
restored. Actual Android unlock was observed, so no additional PIN prompt.
Capture `idn-jni-trace-20261014T191433Z` completed on the same boot: PID4984
exits in the same SDK guard, but observer state5/error-ENOENT,0 registrations,
0 metadata and no genuine query result. This is **an observer failure**, not a
negative JNI/check-cause experiment. Raw evidence copied locally; no outputs,
data, account state or APK were changed by this run.

The observer's kernel worker cannot resolve the app's private APEX path/root.
V2 obtains a reference to the ART inode already mapped by the target app,
checking name, exact15015024-byte size and all15 pinned entry instructions.
It no longer opens `/apex` from the kernel worker. Exact phone ART SHA remains
verified from Android before launch. Same scope, buffers, auto-removal and
genuine-result behavior apply.

V2 artifacts `firmware/extracted/idn-jni-trace-20261014-v2`; module545f785a,
vendor973e0fa4 (191152128B). Full1517-file audit changes only the observer versus
installed28fd; system/kernel/boot/drivers/policy/quiet-console unchanged.
Exact-kernel QEMU repeats the scope/bounds/cleanup checks while the fixture ART
pathname is **deliberately unlinked after mmap**; all15 probes,512 records,
25 overflow, invalid metadata clearing and auto-unregister PASS. This regression
would fail with the original pathname-dependent observer. No additional system
flash is needed. V2 kit/revert names end `20261014-v2`; both vendor-only.

V2 install `capture-rom-update-update-20261014T192130Z` passed vendor973e exact
readback and invariants, worker0/servicesrestored, boot/system/DTBO skipped.
Original runtime/API37/user/release/orange/enforcing/APK identity and observer
state1/no hits/no error verified; JNI waiting0 registrations/records as expected.
Watcher starts one bounded capture on actual RUNNING_UNLOCKED/keyguard false.
Do not launch again, reflash or reboot while it waits/runs. A failure to attach
must be distinguished from a negative integrity experiment before interpretation.

## Successful v2 capture, 21:25 Paris

`laptop-evidence/idn-jni-trace-20261014T192550Z`: actual Android unlock observed,
human confirmation subsequently received. Main PID3908. All15 uprobes registered;
10 metadata records,0 overflow, all string reads valid, automatic cleanup PASS.
Genuine query3/return0 captured once: indices49/33/73 -> lower49/upper94/status11,
so11<49<94 fails. These changing encoded values are NOT reason code11 or a trust
score. Original PID dies by10s, native182ca0/182c5c/17f0ac/17f99c, same phone boot.
PID5657 at90s is a new datatransport JobInfoSchedulerService, not launcher success.

Actual SDK caller offsets / lookup metadata:

| Offset | Lookup |
|---|---|
|68146c|FindClass java/security/KeyStore|
|687d78|getInstance(String) -> KeyStore|
|681658|load(KeyStore.LoadStoreParameter) -> void|
|681e94,6822e0|FindClass java/security/cert/Certificate|
|6906b8|getCertificateChain(String) -> Certificate[]|
|68a400|containsAlias(String) -> boolean|
|687474|getEncoded() -> byte[]|
|6894ac|getPublicKey() -> PublicKey|
|685ac8|verify(PublicKey) -> void|

**Lookups are not method invocations/results.** No provider string, alias,
returned chain, exception or certificate-check outcome was captured. This does
not prove attestation rather than another KeyStore/certificate operation, nor
prove boot-state/root-pinning cause. Cached/pre-arm checks remain a coverage gap;
temporary ART traps may be detectable. The public provider names do not appear
as plaintext in the native APK. No explicit missing-method/hidden-API error from
the two original main PIDs appears in their saved logs.

Existing PID3908 tombstone exported through ordinary UID2000/DUMP, no relaunch,
root or app writes:458329bytes SHA7f9342e5; helper removed. Whitelist search for
public provider/exception strings in bounded memory found none; this is not a
provider exclusion. See retained-trace-3908 receipts; never print arbitrary memory.

## Actual port limitation: nonsecure reference KeyMint

Product `device/hisense/a6l/lineage_gsi_a6l.mk:32` selects
`android.hardware.security.keymint-service.nonsecure`. Its actual Rust entry is
`hardware/interfaces/security/keymint/aidl/default/main.rs`, using
libkmr_ta_nonsecure from `ta/lib.rs` (not the generic C++service.cpp). The TA runs
in-process, with no isolated secure environment, but advertises TrustedEnvironment
at ta/lib.rs:61. `ta/attest.rs:18` supplies hard-coded software-attestation
credentials; its389–391 comment explicitly says those chains are not rooted at
Google's attestation keys and suitable for testing/nonsecure environments.
Do not confuse its reported enum1 with genuine trusted hardware provenance.

Independent live test `laptop-evidence/attestation-probe` uses one **temporary
UID2000 shell key**, not any IDN key. Provider setup only in the short-lived shell
JVM; no provider/service/config changes elsewhere. Public EC P256 challenge,
no auth requirement, ordinary API calls. Outputs only chain length, signature/
validity booleans, dates, software-subject boolean and selected security enums:

- Chain3, all signatures and current validity checks pass. Software intermediate/
  root certificates valid2026-01-09..2125-12-16; leaf1970..2048.
- Intermediate/root subjects classify as Software Attestation (no names, serials,
  certificates, public/private keys, challenge, app IDs or device IDs exported).
- Attestation security level1, KeyMint level1 **as advertised by nonsecure TA**.
- RootOfTrust deviceLocked=false, verifiedBootState=2 (Unverified).
- Temporary key AND helper removed, exit0, same boot; no IDN data/keys modified.

This proves what the ROM returns for a newly generated diagnostic key. It does
**not** expose the SDK's actual stored key or prove which condition it rejects.
It makes certificate trust/attestation a concrete lead. Software property masking
does not change an existing signed attestation certificate. Schema/reference:
[AOSP key attestation](https://source.android.com/docs/security/features/keystore/attestation).

## Next targeted work

Observe actual SDK KeyStore/certificate call outcomes, preserving genuine results:
getInstance/provider classification (whitelist AndroidKeyStore/AndroidCAStore
only), load/containsAlias/getCertificateChain null/count, certificate verify and
exception status. Associate JNI method IDs through lookup-return probes; record
only booleans/counts/public provider enums, not aliases, keys, returned certificate
bytes or arbitrary Java Strings. Batch those observations in one bounded capture.
If needed later, parse only explicitly selected public attestation security fields
from the actual certificate, excluding IDs/challenge/key material. Do not label
the independent shell key as the SDK's actual input.

Keep global orange/KeyMint root-of-trust seed and existing keys unchanged; the
prior global green change broke PIN decryption. Do not relock, clear IDN/Google
data or replace attestation keys based on this lead. Establish the failed native
predicate before choosing app-scoped compatibility work or the larger genuine
hardware KeyMint/QSEE port. Startup bypass previously passed; post-SMS pairing
rechecks query3, and server acceptance is still untested. Jelly redirect patch
remains prepared but not built/installed. First-wake quiet-console user fix is
installed; physical timing after a fresh boot remains unconfirmed.
