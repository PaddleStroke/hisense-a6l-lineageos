# La Poste actual certificate metadata â€” 15 October 2026

Status: live capture completed and analyzed: `idn-cert-metadata-20261015T064237Z`.
The automatic unlock watcher expired without launching; a direct collector
checked actual Android unlock and observerstate1 before exactly one launch.
Actual SDK leaf (chain index0) is881B with attestation/keymint version500,
security enums1/1, RootOfTrust present: deviceLocked=false, verifiedBootState=2
(Unverified). This is the SDK's own certificate, not a shell test key.
The leaf does not match either public test ROOT, as expected for a leaf; this
says nothing about the trust root of its chain. No aliases/keys/cert bytes exported.
All75sites/57typedcalls/7IDs, zerooverflow/errors. getEncoded/chain/publickeys
nonnull, three signature verifies complete without pending exceptions.
Genuine query3ret0 lower4 upper78 status0 fails; originalPID27551 dies by3s,
PID28277at45/90s is replacement, same bootafcac7f0. Collector ended, observer
automatically disarmed. Actual rejection field still requires causal comparison.
Installedvendorff1adb9b/readback/invariants/runtime PASS; globalorange, original
APK/runtime/PIN/keys intact and stayawake15 restored. Artifacts are under
`firmware/extracted/idn-cert-metadata-20261015/laptop-evidence`.
Preparing one-image lock-only/boot-only/both serialized-input comparison; no
new comparison image installed yet.

The installed diagnostic changes only `lib/modules/a6l_idn_result.ko` in vendor;1517 files
and metadata audited, all other files/init/policy/drivers identical. System,
boot, DTBO, original APK signature and user data unchanged. Hash-only updater,
no new partition snapshots. Vendorff1adb9b (191180800B), moduledcc6efbc.

## Purpose and boundaries

The native SDK receives getEncoded() bytes from an actual certificate in its
observed three-element chain. The observer adds6 exact ART entry/return sites
(GetObjectArrayElement/GetByteArrayElements, normal/fast/CheckJNI),75 total.
Opaque same-thread references connect only this chain's selected certificate to
its returned byte array and native pointer. The existing array-length probe also
records that encoded array's bounded length. No object-array/byte-array refs,
Java aliases, arbitrary Strings, certificate bytes, challenge/unique IDs,
subject/issuer names, serials, public/private key bytes, verified boot key/hash
or account values are exported. Temporary raw certificate buffer is cleared.

Exports only structural DER parse success, chain index/size, whether SHA256
matches either exact public test-root constant from this ROM's nonsecure Rust
KeyMint implementation, and selected Android attestation security fields if the
attestation extension exists. The keys are not read, changed or replaced.
No writes to app data, APK, API return registers, certificate bytes or SDK outputs.
Entry/return uprobes temporarily instrument ART and may be detectable.

`attestation_present=0` means attestation/security level fields are absent, not
zero-valued evidence. `root_present=0` means device_locked/boot_state are absent;
never interpret their initialized zeros as a locked or verified device.
Advertised TEE enum1 still does not prove hardware-backed execution.
`known_nonsecure_root=0` is only nonmembership of these two pinned public roots,
not trust or a Google-root claim. Structural parsing does not verify signatures.
The earlier SDK calls completed Java signature verification without exceptions.

Public root constants are selected by exact names RSA_ATTEST_ROOT_CERT and
EC_ATTEST_ROOT_CERT in `hardware/interfaces/security/keymint/aidl/default/ta/attest.rs`.
Only those public hexadecimal certificate constants are extracted. No private
key constant is printed or exported. Pinned hashes are in known-roots.json.

## Validation

Portable parser ASan+UBSan: synthetic attestation field values, both actual
public roots, every proper prefix of valid inputs, duplicate RootOfTrust,
20,000 random malformed inputs, explicit failure without committing partial
metadata. These fixtures are synthetic/public, not the app's certificate.

Exact-kernel QEMU two runs: synthetic attestation and actual public EC root;
75 entry instructions restored; original API return/native pointers, SDK query
vectors/code/TracerPid preserved. Same-chain dataflow, invalid refs/index,
outside caller, wrong UID/process/fork exclusions, prior lookup/outcome/privacy
checks, overflow marking, automatic removal/unload all pass.126 call events,
no call-buffer overflow,7 resolved method IDs. Kernel image/config/symbols
unchanged; module CRCs match. No Android SELinux in QEMU; live policy unchanged.

## Live sequence

Verified test/revert kits are staged on WSL/laptop as
`rom-r7c-idn-cert-metadata-20261015` and matching `-revert-20261015`.
Only vendor changes; reversion returns baseline VMA vendor0ed8.
Install receipt + runtime verification required before one fresh-unlock capture.
Collector includes cert-status.txt/certificate_metadata and typed JNI outcomes.
Analyze with local analyze-capture.py and preserve genuine query result.
A certificate field alone is not the native rejection predicate: use it to select
one controlled follow-up and demonstrate causality, not merely correlation.

## Replacing the SDK

A dummy library could imitate a boolean check but not simply replace token
provisioning, cryptographic state and protocol behavior. Existing APK analysis
shows real createToken/provisioning call sites; previous forced integrity result
reached onboarding but did not complete activation. Repackaging also invalidates
the original APK signature and requires another signing identity, conflicting
with normal update continuity and possibly app/backend self-checks. Actual
backend enforcement is untested; do not claim the server definitely rejects
modified packages. The current plan preserves the original APK and measures
the exact failing input first.

Official APK signing reference: [Android apksigner](https://developer.android.com/tools/apksigner) documents that post-signing APK changes invalidate its signature.
