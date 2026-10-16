# La Poste app-only boot-state input comparison — 14 October 2026

Historical comparison, now superseded by the [JNI metadata diagnostic](idn-jni-metadata-20261014.md).
Status at capture: installed and verified; capture completed. **The original app
startup still fails, and the boot-property substitution was never exercised.**
Install `capture-rom-update-update-20261014T183500Z`; authoritative receipts/helpers/status:
`firmware/extracted/idn-bootview-20261014`.

## Actual result, 20:45 Paris

Capture `laptop-evidence/idn-bootview-20261014T184511Z`, boot
`d831594e-32e3-4ff4-85ef-7dab75a3720d`. Fresh PIN unlock normal. The read-only
observer captured genuine query3/return0, indices16/2/59 -> lower2/upper61/status1.
The threshold fails (1<2<61); PID4985 terminates in the known explicit SDK guard
182ca0/182c5c/17f0ac/17f99c. Observer captured once and automatically disarmed.
No SDK result was modified; no phone reboot or data reset occurred.

There are **zero A6L_IDN_BOOTVIEW markers**. SDK callers do read ro.arch (empty,
offset876928) and ro.build.version.sdk (37, offset6c0324), proving some tracer
coverage; none of the observed APIs supplied green. Thus this is an unexercised
software-input comparison, NOT evidence excluding bootloader-related checks.
Direct property-area/Java cache/keystore/attestation inputs remain possible.

The raw receipt's `app_alive_at_end=true` means only any PID exists: PID6799
starts at20:45:52 for datatransport JobInfoSchedulerService. It is NOT the
original launcher process, and Home remains foreground. See derived
`interpretation.json`; raw evidence is preserved unchanged. Future runner metrics
separate any-process existence from original-process survival.

Same-UID helper PID5629 has linker64 SELinux search denials for tests, three
ro.debuggable-access denials and Chromium crashpad ELF-reader output. This is
consistent with a crash-handler helper; exact command and causal relationship
to the SDK failure are unproven. Do not change property policy based on it.

At the end of this capture system00e7/vendorb6a remained installed; globalorange/API37/user/enforcing
and original stayawake15 preserved. Observer is now disarmed. Quiet-console
first-wake change is included but has no physical timing validation yet.
Next useful observation: bounded SDK-to-Java JNI class/method/field lookups,
recording metadata only, rather than more unobserved property masks.

The previous global green experiment never tested La Poste: it changed software
KeyMint's root-of-trust inputs and prevented PIN-key decryption. This comparison
preserves the real global state and measures a limited app-visible input instead.

## Exact scope

- Only UID10174, exact `fr.laposte.idn` / colon processes or known exact same-UID
  exec helper names can receive a substituted value.
- Only the existing `ro.boot.verifiedbootstate=orange` changes to `green`, in
  ARM64 property Get, Read and ReadCallback API output. Return lengths follow
  the substitute; callback cookie/name/count and genuine opaque serial remain.
  Unchanged callbacks retain the original value pointer.
- No property-area writes, APK change, global boot-state change, KeyMint change,
  API-level comparison, fingerprint change or Google-data reset. Other UIDs
  bypass the comparison; the original runtime remains in the normal build cache.
- Missing lock-state properties are not fabricated. Direct property-area reads,
  proc files, other libraries, cached data and cryptographic attestation are not
  disguised. Do **not** describe this as completely hiding an unlocked bootloader.
- `A6L_IDN_BOOTVIEW` records actual substitution, property/API/caller only. General
  property-name tracing has separate bounded/deduplicated budgets; unrelated
  values and authentication credentials are not diagnostic inputs.
- Replaces the earlier output-forcing module with a **read-only** SDK query3
  observer. It waits1800s for startup, captures128 diagnostic bytes plus3 indices
  at the known post-query instruction, changes no output/code/register, then
  unregisters. QEMU on the exact current kernel confirms this behavior.

Interpretation requires the genuine SDK result plus actual changed-input markers.
No marker means this software input was not exercised through the observed APIs;
that is inconclusive about other bootloader checks. A marker in framework/JNI
code alone does not prove direct SDK ownership; attribute callers where possible.
Encoded diagnostic values are threshold comparisons, not reason codes or scores.
Startup success is separate from pairing completion and server acceptance.

## Build and installation

Only the cached ARM64 runtime libc target was compiled (11 steps), rather than
rebuilding Android. Actual-source scope/callback/failure/errno/concurrency and
recursion fixtures pass, including ASan/UBSan. Dynamic ABI1487records/NEEDED stay
identical. The APEX uses the original release certificate and payload key;
only `lib64/bionic/libc.so` changes among21 payload files. Full system audit8077
records changes only the runtime APEX, preserving every other file and metadata.
Canonical source and normal libc cache restored to the original hash675b1cba.

Vendor preserves all existing matching VMA-kernel drivers and policy650de137.
It changes only the observer module and common init's quiet-console-at-boot-
completion setting, the prepared user-ROM first-wake regression fix. This
operational wake fix is also present in the comparison; do not attribute any
unexpected improvement solely to a property substitution without read evidence.
Jelly's redirect source fix is **not** included in this candidate.

| Item | SHA256 |
|---|---|
| Test system | `00e7d7da26cd12868630439e57b0fcba146d6ae5c6add403c1a51d691c9defa9` |
| Test vendor | `b6a979e3b45fcd180491f733fade0c09a49d179ca4a763d7711fa73cb43caff2` |
| Runtime APEX | `09e58a367b223cb663fdd187117e50aa9fe0908ee69efa2e04e0ced652565bd3` |
| ARM64 libc | `74895a5d023dffe9b23df6cf20dc9f17090f9b392da9614ab59dc701eb05e7f9` |
| Read-only observer | `e573e048f6c90b1bedc50dd6bb21bae12264089e3083155d9d6a08b5d22bb5cd` |

BOOTed338859, DTBO69251122, kernel884deae2 and data remain unchanged. Laptop kit
`rom-r7c-idn-bootview-20261014`; both test and revert pass SHA/stage/hash-only
dryrun checks. Installer uses keep-data, changed partitions, hash-only policy,
no image snapshots. Require exact install readback and invariants PASS before
boot. Then runtime verifier, restore the original stayawake setting, fresh PIN
or actual Android unlock observation, and one bounded launch/capture.

Rollback kit `rom-r7c-idn-bootview-revert-20261014` restores original systemd7ed7fdf
and VMA vendor0ed8fc4d, removing both diagnostics and all forced-result behavior;
keeps the VMA compatibility kernel and current keys/data. Its vendor does not
contain the new quiet-console fix. No bootloader relock or credential reset.

## Public SDK information

Thales publishes [Mobile Protector API documentation](https://thalesgroup.github.io/idcloud-docs/mobile-protector-sdk/6.7.0/core/android/)
and a [documentation repository](https://github.com/ThalesGroup/idcloud-docs).
These are not the protection engine's implementation source. The exact SDK
version/configuration in the APK is authoritative. Java decompilation, native
disassembly, runtime observations and controlled input comparisons are how the
actual bundled behavior is investigated. Do not use documentation about another
Thales product as proof of this APK's rejection predicate.
