# Certificate input comparison status — 15 October 2026

## Completed live comparison — authoritative result

**The boot-state certificate fields affect the native SDK startup rejection.**
The original fields failed; changing either field alone or both made the genuine
SDK query accept startup. The user confirmed a usable welcome screen afterward.
This is a completed local startup comparison, **not completed SMS activation or
a permanent fix**, and not genuine hardware attestation.

| Temporary serialized leaf fields | SDK startup query | Original main process after20s |
|---|---|---|
| Original: unlocked, Unverified2 | Rejects | Dead |
| Locked flag only: true, Unverified2 | Accepts | Alive |
| Boot state only: unlocked, Verified0 | Accepts | Alive |
| Both: locked, Verified0 | Accepts | Alive |

All four cases ran once in the same Android boot
`991c85ca-07e5-4d5b-a992-fde7940a3c0c`, with the original signed APK and actual
boot state orange. Baseline capture20261015T091738Z; lock-only091801Z;
boot-only091824Z; both091847Z. One/two changed bytes were observed as expected,
no comparison error, zero record overflow, three Java signature-verification
returns and zero pending-exception observations in every case. No native SDK
query-output override was used. The stored certificate, keys, PIN, app data,
system runtime, global properties and real bootloader state were preserved.

Vendor `bdf102c1686d823a0cf217d7da9f4af8ab912e78a0bd84968f89cc6d4bba6f04`
installed successfully in capture-rom-update-update-20261015T091417Z:
vendor-only write, exact readback, invariant check, worker exit0, services
restored; boot/system/DTBO skipped, hash-only backups, no wipe. Runtime identity,
user/release/API37/orange/Enforcing/original APK/APEX/libc/ART verified. Original
stay-awake15 restored. No root manager installed.

Final check09:20:03UTC: original final main PID6250 still alive, same boot,
observer state3/hits1/captured1/error0, selector removed. User then confirmed
usable welcome screen. All four finite modes are consumed and instrumentation
has disarmed. Later setup queries are **not covered** by this diagnostic.
The user was asked to leave welcome and not retry SMS yet.

Evidence: `firmware/extracted/idn-cert-compare-20261015/matrix-summary.json`,
`laptop-evidence/matrix-result.json`, four capture directories with typed API
outcomes/interpretation, install/runtime/final-state receipts. Full raw logs
are private diagnostic material; avoid printing OAuth/account payloads.

Interpretation: strong causal evidence for this certificate-input layer, not
proof of the SDK's precise Boolean implementation. Each case ran once in fixed
order, so replication should precede a permanent compatibility claim. Either
field alone was sufficient in this test; do not claim both are required or that
all other integrity mechanisms/server verification are resolved.

Next: prepare a bounded comparison covering repeated SDK queries during actual
activation, retain genuine verdict/error observations and original APK/data,
then test SMS activation with the user. Current build only handles a single
startup query per selected mode. Do not advise activation as if already fixed,
globally spoof boot properties, relock or change KeyMint/PIN seed.

## Historical preparation notes (superseded by results above)

**Current update:** both kits are staged, transferred and verified, including hash-only dry runs. The interrupted upload and recovery request completed: spare serial HLTE730T-PROBE is in recovery; baseline-before-install.json and all matrix tools are present. No previous flash was started. User asked to continue; result-start-install.py is now running (host session13927). Check its result and logs/flash-current.json before any retry. Candidate vendor is bdf102c1686d823a0cf217d7da9f4af8ab912e78a0bd84968f89cc6d4bba6f04,191188992B. Public-root negative QEMU and1517-file/metadata audit PASS; only observer module changes. Actual SDK field comparison has not run. Earlier workflow status below is historical. Dated community research: [reports](idn-community-reports-20261015.md).

No working app fix has been demonstrated. Current phone remains the read-only
metadata diagnostic vendorff1adb9b, bootafcac7f0. Actual SDK leaf certificate
reports unlocked/unverified, as documented in idn-certificate-metadata-20261015.md.
Completed capture and all files are retained. No capture/watch/build/flash process
is currently running; the phone's previous observer is disarmed.

New artifacts: `firmware/extracted/idn-cert-compare-20261015`.
Moduleb6dea8d47aa5af2344862a027ebcbc4ef0bcdb6792fbb42d0e965c07588872f1
compiled against unchanged kernel884deae2. No new vendor image built or installed.
The workflow and matrix-runner sources have been written, not run against a phone.

The proposed test compares an unchanged serialized leaf with the lock flag alone,
boot-state enum alone, and both. It changes temporary input bytes consumed by the
SDK, not its query result, the stored certificate/key, global boot properties,
PIN/keystore seed or APK. This is deliberate input substitution, not genuine
hardware attestation or a newly signed certificate. Its causal effect on the
real SDK and activation remains completely untested.

Ordinary UID2000 helper process names choose each of four finite modes, once each;
no writable sysfs or generic root shell/address/data interface. Rearm only after
unregister_sync and prior owner PID death. Mode buffers clear under lock. Host
must save each capture before selecting the next mode; collector records the
actual mode/field changes, original SDK verdict, exceptions and 20s survival.
Matrix intends one flash/boot/unlock, not four separate flashes.

Validation completed: parser ASan+UBSan, malformed/truncated/duplicate inputs;
exact field-byte differences for0/1/2/3, partial-write rollback and explicit
rollback failure. Exact-kernel QEMU four generations, original pointers/returns,
query vectors/code/TracerPid, all75 restored instructions,126typedcalls/7IDs,
no call overflow; unknown UID/name/fork excluded, non-shell selector denied,
still-living prior owner blocks rearm, fifth consumed mode denied, clean unload.
These are synthetic dataflow tests; they do not show La Poste accepts any mode.

Pending if this experiment proceeds: public-root negative QEMU, audit/buildvendor,
finalize workflow (pins and selector compile), stage/verify/transfer, readback and
runtime checks, then fresh PIN and bounded actual-app matrix. Review the newly
written host workflow before execution; no provenance receipt yet for it.

User reported a Codex “This content can't be shown” cybersecurity/Daybreak banner.
No tool auto-review rejection was received in this session; internal product
filter decision is unavailable. The banner does not establish that a working
solution was found or suppressed. Current observed phone facts and saved local
artifacts above are the authoritative experiment state.
