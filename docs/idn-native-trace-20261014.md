# La Poste native property tracing — 14 October 2026

**14 October app-only boot-property comparison INSTALLED, boot/runtime verification running.** Capture20261014T183500Z: updater worker0/servicesrestored, SYSTEM00e7d7da + VENDORb6a979e3 exact readback, invariants unchanged, BOOT/DTBO skipped, hash-only/no snapshots/no wipe. Result-check-install PASS. This candidate presents only existing orange->green property output to IDN UID10174 through ARM64 Get/Read/ReadCallback; global state/KeyMint/GMS and all other props unchanged. Read-only observere573 captures genuine SDK query3; NO forced SDK verdict. Includes quiet-console user wake fix; Jelly fix NOT included. Rollback originalSYSTEMd7ed/VMA VENDOR0ed8 verified. result-boot-and-verify.py running from recovery; restore-setting after PASS, then fresh PIN/actual Android unlock observation and one result-run-launch capture. No candidate app outcome yet. Current authoritative artifacts/status idn-bootview-20261014; focused report docs/idn-app-bootview-20261014.md. Never repeat the global green test.


**LATEST 14 October APP-ONLY BOOT INPUT COMPARISON KITS VERIFIED; recovery requested, NOT flashed yet.** Artifacts firmware/extracted/idn-bootview-20261014. Candidate system00e7d7da/runtime09e58a36/libc74895a5d only ARM64 property API component changed; signed same release APEX certificate/payload key,8077-file system audit onlyAPEX changes. Candidate vendorb6a979e3 keeps same135VMA driver modules/policy650de and adds quiet-console-at-boot_completed plus read-only result observere573e048 (WAIT1800s, no writes to app output, exact-kernel QEMU PASS). Replaces old cb93 one-byte verdict override: NO SDK-result forcing. Input comparison changes ONLY existing ro.boot.verifiedbootstate orange->green in UID10174/main/colon or known sameUIDexec helpers through Get/Read/ReadCallback. All other UIDs, property area, globalorange, KeyMint, API37, missinglockproperties, original APK remain unchanged. Actual-source scope/failure/callback/errno/concurrency/reentrancy fixtures + ASan/UBSan PASS; ABI1487records/NEEDED unchanged; canonical libc source AND buildcache restored675b. This is NOT full hardware/software bootloader hiding: no fabricated prop_info for absent lockprops, no attestation change. Need actual A6L_IDN_BOOTVIEW read markers + original SDKquery3 result; no markers -> unexercised/inconclusive. Same read-only original-result data, no trust-score interpretation.

Test + revert kits on laptop rom-r7c-idn-bootview-20261014 / idn-bootview-revert BOTH SHA/stage/hash-onlydryrun verified. Test writes onlySYSTEM+VENDOR; BOOTed338/DTBO unchanged. Revert restores originalSYSTEMd7ed and VMA VENDOR0ed8 without any resultoverride (BOOTsame). No snapshots, no wipe. Current preinstall phone boot32600b6f with old vendorf03ed88a and originalsystemd7ed. result-enter-recovery.py (pins boot326, original APEX/APK) sent; wait-recovery.py running. Next result-start-install only AFTER recovery connected, then result-check-install PASS. Fresh PIN needed after reboot; user answered currentphone “unlocked” to availability question, NOT fresh unlock of new candidate. Original stayawake15. Record install/runtime/app outcome in status/docs before any final claim.

User asked whether SDK is open source: found official public Mobile Protector API docs and ThalesGroup/idcloud-docs GitHub repository (documentation, not protection-engine source). Explained Java decompilation/native disassembly/runtime observation/controlled comparisons; underlying rejection still unknown. Do not import bootloader-detection statements from the DIFFERENT Thales FIDO/OMI products as proof for this APK/version.


**14 October direction after certification-warning report:** Prefer identifying/fixing the SDK rejection input, not immediately extending output bypasses. Startup and token creation use the same native query3 contract, so this is not evidence of many unrelated failures. There has NEVER been a valid La Poste bootloader-hidden comparison: the global green test broke KeyMint PIN decryption before app launch and was reverted. Next useful experiment is app-only software boot-property presentation with original global/KeyMint/GMS inputs and original APK intact, plus proof the relevant SDK read consumed the changed value and measurement of the genuine query result (no forced pass). If no matching read is observed, that is inconclusive, not bootloader exclusion. Native inline/property mapping/JNI and cryptographic attestation can evade a libc wrapper; do not claim hiding the entire unlocked state from a narrow property test.

Google warning returned after user's prior custom-ROM registration. Read-only check20261014T153326Z confirms same fingerprint/user/release/orange/API37 and same boot32600b6f. Google package data not reset by agent; GMS lastUpdateTime13Oct22:03, Play Store13Oct14:55. GSF-ID content-provider query is permission denied at UID2000, so current ID versus registered ID UNKNOWN. No auto-register/account changes or clearing GSF/GMS/Store. Google officially offers custom-ROM GApps registration (https://www.google.com/android/uncertified/warningauto); that is not a claim the build has certification or a hardware-backed Play Integrity verdict. Android13+ MEETS_DEVICE_INTEGRITY documentation requires a locked, certified manufacturer image (https://developer.android.com/google/play/integrity/verdicts?hl=en). No evidence yet that La Poste's captured SDK trap is Google Play Integrity. Receipts in idn-integrity-pass-20261014/laptop-evidence/google-registration-check-20261014T153326Z. Wake/vendor and Jelly source fixes remain prepared, NOT flashed.


**LATEST 14 October POST-SMS FOLLOWUP: setup NOT completed.** Requested copied-error screenshot retrieved; ERR_UNKNOWN_URL_SCHEME is Jelly's app-only redirect bug, not proof of SMS/server rejection. Android DID deliver the callback at14:48:52 Paris; same main PID3616 then crashes at14:49:44 on Thread-13 during createToken, native182ca0/182c5c/18031c/183858 and managed av.mb.DEPResponse. Static SDK code repeats query3 and device-integrity failure termination; actual pairing result NOT captured because one-shot module was disarmed. Subsequent relaunches also fail original startup gate. Phone stays boot32600b6f, vendorf03ed88a/booted338/systemd7ed; no agent relaunch/reboot/credential replay this followup. Existing startup success is genuine but limited: do not claim setup/account activation passed or tell user the original process is still open.

Jelly redirect source patch prepared/clean apply-check; not compiled/installed. First-wake10s since user ROM: prior quiet-console fix was debug-only and absent from installed user init, strong regression explanation but current delay unmeasured/live printk denied. Moved printk1-at-boot-completed into common init, removed duplicate debug-only copy. Vendor-only quiet candidate2f8e389fa74ce7b6efdfa82ca1b67e691a8d476bf2b53a3c4d8324904b1791bb BUILT, init verifier PASS,1517-file audit onlyinit.qcom.rc changes, allotherfiles/policy/modules unchanged, NOT flashed/physically tested. It retains original limited one-shot module; NOT a pairing fix. Bundle a runtime-worker/later-query comparison before next flash. New concise findings: docs/idn-sms-and-first-wake-20261014.md; exact capture idn-integrity-pass-20261014/laptop-evidence/idn-sms-error-20261014T125526Z; new build receipts idn-sms-followup-20261014. Raw screenshot/logs contain OAuth callback parameters: no tracked copies, quotes, searches or replay of code/state values.


**LATEST 14 October: EXPLICIT ONE-SHOT BYPASS STARTUP SUCCESS, USER CONFIRMED.** Capture `idn-integrity-pass-20261014T124412Z`, boot32600b6f-4ace-4444-aa6b-4220c40f6860, PID3616 alive at1/3/10/20/45/90s, no native SDK crash. Query3 returned0, indices15/42/122, ORIGINAL lower42/upper52/status9 (encoded values, not reason codes). One targeted status byte changed9->53; hits1/captured1/error0/modified1, automatic unregister. OnboardingActivity displayed, visible/drawn/resumed, user confirms “It works! I'm on the setup page.” Screenshot black is EXPECTED SECURE-window capture protection, independently verified; do not treat as black app UI. A secondary isolated process fr.laposte.idn:util.a.z.z.z crashes Java SharedPreferences/UserManager on Application.onCreate; main onboarding still works. Do not hide this secondary failure or claim all checks passed.

This confirms bypassing the SDK device-integrity result removes the immediate startup termination. It does NOT identify the underlying rejected native subcondition or prove bootloader/root/Play Integrity cause. APK/signature/user data/global orange/KeyMint/root access unchanged; app-process memory explicitly modified. NO account activation/server acceptance tested; this is NOT permanent or repeatable across app restarts (observer now disarmed). Keep app open for manual setup continuation; do not force-stop/reboot just to inspect. User asked how: honestly explain the one-byte in-memory failed-result override. Current installed vendorf03ed88a, booted338, systemd7ed, Image884deae2; original stayawake15. Evidence and authoritative status under firmware/extracted/idn-integrity-pass-20261014. Plain observer revert kit remains verified.

Workflow correction: five-minute observer waiting timeout expired twice before chat PIN replies; both refused launches, hits0/modified0. Same-image reboot runner now verifies runtime, restores setting, observes actual RUNNING_UNLOCKED plus keyguard showing=false, launches immediately without waiting for another chat acknowledgement. Fresh user unlock also confirmed this successful boot. result-immediate-launch.py and result-run-launch.py record observed Android unlock separately from human confirmation; no PIN automation or credential read.


**14 October timer refresh:** Previous comparison boot9627871d expired state4/hits0/modified0 before launch. Same installed image rebooted normally (no flash/wipe), new boot9dfb6106-81eb-4967-95a8-0aee54c7f33b runtime verified, observer state1, original stayawake15 restored. Fresh PIN requested; no app launch or byte override yet. Current vendorf03ed88a explicit one-shot comparison remains installed; underlying native rejection unknown.


**Latest: v2 physical capture completed but distinct Mesa reads still filled its
general quota before SDK load. V4 fixes category budgets and known same-UID
exec-helper coverage; built/signed/audited/staged and verified on laptop.
System-only install running (capture20261014T072135Z); no masking implemented.**
See v2 section and `firmware/extracted/idn-native-trace-20261014-v2/`.

Purpose: observe the app's actual native property lookups before its protection
crash, without changing property values, boot state or existing KeyMint inputs.
The 13 October global green override is retired: it changed software KeyMint
key-blob binding and prevented PIN unlock. Original boot was restored and normal
unlock confirmed. Do not reuse that candidate or reset credentials.

## Scope and evidence

The phone is on the user/release-keys build, boot9f96cd55, systemd7ed7fdf,
vendor339693b6, DTBO69251122, SELinux enforcing, orange. App fr.laposte.idn3.3.0
has UID10174. Its native libs import get/read/read_callback/enumeration APIs.

The candidate modifies only the ARM64 runtime libc's property API wrappers.
Backend calls and all returned names, values, pointers, cookies, serials and
return values remain unchanged. Diagnostic code preserves errno. No setters,
KeyMint, boot image, property storage, root tooling or app changes.

Logging requires BOTH UID10174 and `/proc/self/cmdline` matching exactly
`fr.laposte.idn` or its colon-suffixed subprocess. Other UIDs do not open/read
cmdline or log; they retain the original callback/cookie path. A nonblocking
guard drops concurrent/reentrant log events. At most256general and128reserved
security-property events per process. Name/result metadata/caller address only,
no values or account/credential data. Logs tagged `A6L_IDN_PROP`.

The source fixture compiles the actual original/candidate API files with mocked
OS/property boundaries. It compares all returned data and errno, root/system/
shell/other UID behavior, process matching, IO failure, callback identity/data,
recursion, quotas and concurrent callers. Baseline/candidate/sanitized semantics
match; ASan/UBSan and trace assertions pass. These are not physical-device proof.

Cached ARM64 runtime libc matches the installed signed APEX byte for byte before
building. Only one C++ source plus its archive/link/strip and three Android ABI
checks are built (11steps), not the whole ROM. 1487dynamic symbol records/types/
versions/data sizes and dependencies match the original. Canonical source is
restored and the temporary header removed; timestamp refreshed so future normal
builds rebuild the baseline instead of publishing the traced cache accidentally.

Traced libc SHA: b8e37e6cb7ff8b312599c12ddd7018efe229d5660c78410246fe1fc63ff4f2ef.
Signed runtime SHA: 6b4896f47ce01b9af773606ded654bc21c210107f58bfe0e7b716e3b4535dbb2.
AOSP sign_apex repacks with the original build metadata and existing release keys.
Container certificate and payload public key match the original; both signatures
verify. Only lib64/bionic/libc.so changes; 32-bit/HWASan libraries, other payload
files, modes, links and outer manifests remain unchanged.

Artifacts: `firmware/extracted/idn-native-trace-20261014/`; WSL work directory
`/home/a6l/idn-native-trace-20261014`. Original signed ROM/keys are untouched.
Never print/copy/hash private signing-key contents.

## Packaging and physical acceptance

Repackage the existing signed system image through a tiny overlay, replacing
only the signed runtime APEX. Audit every path's contents, mode, ownership,
SELinux/capability xattrs and symlink target. No other changes are accepted.
An initial packaging attempt lost the root directory SELinux label; rejected
before any phone action. Root metadata is explicitly inherited from lowerdir
for the corrected attempt. Do not use an unaudited system image.

Stage trace and original-system revert kits. Keep-data/hash-only updater;
only system may be written, boot/vendor/DTBO skip. No ROM snapshots or wipe.
Before launching the app, verify exact libc/APEX hashes on the live phone,
user/release-keys, non-root shell, enforcing, orange, original app UID/signature
and normal PIN unlock. Save/restore the temporary plugged-in stay-awake setting.

Start host log collection before a single bounded app launch. Preserve events,
crash, same-boot proof and process lifetimes. Read names/callers in chronological
order and compare native fault paths to the original 0x182ca0 crash. Missing
events are not proof that a check is absent: cache inherited from zygote, direct
property mappings, private syscalls or attestation can bypass these wrappers;
diagnostic quotas/IO failure/contention can also drop events. A queried property
does not prove it caused rejection. No masking is implemented in this candidate.

Corrected system-image audit PASSED across8077paths: exactly one runtime APEX
replacement, no added/removed paths, all other contents/modes/owners/SELinux/
capabilities/links unchanged. System SHA3be3cccf53250fd14db1570a81427f94774364bc38238e251cbb6fa7b7b16699.
Trace and original-system revert kits staged and verified on WSL and laptop;
both keep-data dry runs pass, exactly system differs, no wipe manifest. Images
are reused/hardlinked; rsync transferred ~2.9MB literal data to stage the trace
system rather than another full ROM transfer. No partition backups planned.

Laptop kits: `/home/pierrelouis/A6L-usb-20260915/rom-r7c-idn-trace-20261014`
and `rom-r7c-idn-trace-revert-20261014`. Local evidence in
`firmware/extracted/idn-native-trace-20261014/`: build, ABI/semantic fixtures,
signing and full-filesystem audit receipts, staging/transfer receipts and helpers.
Source restored after build; cached out-user ARM64 libc is traced, so do not
publish cached output blindly. Future normal Ninja build will rebuild baseline
because canonical source mtime was refreshed.

Pre-install identity checks passed (original runtime hash, orange, user,
appId10174/version3030000). Recovery HLTE730T-PROBE enumerated on physical3-2.
Authorized hash-only system update started20261014T061435Z; capture is
`rom-r7c-idn-trace-20261014/capture-rom-update-update-20261014T061436Z` on laptop.
Install PASSED: workerexit0, services restored, readback exact3be3cccf, protected
invariants unchanged. Only system written; boot/DTBO/vendor skipped. No wipe and
hash-only policy; no partition snapshots. `logs/install-receipt.json` on laptop.
Android boot/runtime verification PASSED on boot93c41383-6000-4035-bac3-bbf2c922ff34:
live libc/APEX exact candidate hashes, orange, user/release-keys, debuggable0,
secure1, shellUID2000, SELinux enforcing. Original empty boot lock/vbmeta/verity
properties remain empty, fingerprint unchanged. Package appId10174/version3030000,
signing metadata and Play installer unchanged. Pierre subsequently confirmed
normal PIN unlock and stable home screen. No masking candidate exists.

Readiness helper initially timed out because it only allowed stay-awake masks
0..7, while the user's original setting was15. The phone was booted/reachable;
the first helper made no setting changes. Corrected validator accepts unsigned
integer masks and verified the existing boot without another reboot. Original15
recorded before temporarily setting7; restore helper uses that exact receipt.
Do not interpret the first helper timeout as a phone crash.
Original stay-awake15 now restored and read back on the same boot. The original
mask already keeps the USB-powered phone awake. Small install/runtime receipts
copied into the local artifact directory's `laptop-evidence/` subdirectory.

## Bounded physical app result — 14 October, 08:37 Paris

One launch captured in `logs/idn-trace-20261014T063712Z` on laptop and copied
under local `laptop-evidence/`. Complete capture, process18715 present at first
sample and gone by3seconds. SIGSEGV/read0 at libidp-shared0x182ca0, immediate
caller0x182c5c as baseline. Upstream frame2 CHANGED: baseline0x180448 versus
trace0x18031c; frame3 remains0x17f99c. Thus same final fault does not prove the
same rejection predicate; tracing may affect timing or protection behavior.
Raw source-level ABI/return-value equivalence cannot exclude anti-instrumentation
behavior. App force-stopped afterward; owned host collector terminated normally.
Phone stayed on the same boot, keyguard showing=false/inputRestricted=false,
orange and original stay-awake15. No phone restart or credential problem.

258 trace records,95unique property names. General256-record budget exhausted
at08:37:14.525, BEFORE libidp-shared loaded at08:37:15.184. Late general property
reads are therefore unknown. Reserved security budget remains available: only
two `ro.boot.qemu` lookups, both absent, no recorded verifiedbootstate/flash-lock/
vbmeta/debuggable/tags/fingerprint read in the target-name process. This is NOT
proof that the app performs no such checks: inherited/cache/direct mapping and
exec-helper paths remain coverage gaps. Native maps denied to non-root shell;
kept that denial, did not add root or relax policy.

Process18846 logs denied property reads/searches and also a Chromium Crashpad
message. It must not be labeled the rejection mechanism or a native security
helper solely from timing. Its exec-style cmdline is outside this tracer's
package-name/colon process filter; UID-specific helper coverage needs deliberate
handling if expanded. No causal link established for those denials.

Offline disassembly pins the fault instruction to `ldr x9, [x0]` with x0=0.
Upstream native routines contain obfuscated control flow and XOR accumulation
over a memory range. That does not by itself identify what caused the fault or
justify patching out a guard. Original public native library copied for read-only
analysis; original APK and signature unchanged.

Result: IDN startup still fails; unlocked-bootloader rejection and Play Integrity
rejection remain UNPROVEN. The next useful diagnostic must retain late native
reads (deduplicate/reserve budgets) and investigate the changed upstream native
path; avoid another blind global-property mask. `launch-analysis.json` and
`property-events.json` contain reproducible summaries and file hashes. No new
masking or second tracing build has been prepared at this checkpoint.

## Corrected v2 tracer

Prepared after Pierre asked what to do next. One change: suppress repeat GENERAL
records for the same property/API/result/caller fingerprint. Security logging
keeps its separate128budget and original behavior. General budget256 remains;
64-bit FNV fingerprints in a fixed2KiB array, no heap/lock/wait changes. A rare
hash collision may suppress a general diagnostic record; no property results
are altered. Repeated general-read timing is intentionally unavailable. Scope
still requires UID10174 plus exact package-name/colon cmdline; exec-helper gap
is explicitly retained, not silently treated as full coverage.

Replaying the actual258previous records uses105general slots instead of256,
leaving151 for late native reads. Fixture injects a late synthetic read and
requires it to be logged. Actual original/candidate sources have matching
55-call semantics; scope, errno, callback forwarding, recursion, quota,
deduplication, concurrency and ASan/UBSan checks pass. These are mocked backend
tests, not evidence of app acceptance. No further physical launch yet.

Only ARM64 runtime libc built:11Ninja steps,16.4seconds. All1487dynamic ABI
records/dependencies and three Android ABI checks pass. Original canonical
Bionic source restored; cached output is now v2 and must not be published
blindly. Original source timestamp refreshed for baseline rebuild.
libc SHA663e64fb23e763f2ac36a9e4159599aa4cbf286764915f40e9bea82d98d29886.
Signed runtime SHA9f3ea95d9716b403bab50029c44dff935e9988da30c84d351ec9d68b7eb3629b.
Both APEX signatures verified against existing release identity; only libc64
payload changes. System SHA533455b8248530fab84066a35622347423994a1eab1cba54eff7b26ff486110a,
1735798784bytes. Full8077path audit passes: only runtime APEX content differs
from original signed user system; all other contents/modes/owners/labels/caps/
links unchanged. Boot/vendor/DTBO/property values/KeyMint/data unchanged.

Test kit `rom-r7c-idn-trace-v2-20261014` stages against installed v1 system3be3,
and revert kit `rom-r7c-idn-trace-v2-revert-20261014` targets original systemd7ed.
Both keep-data stage/verification checks pass; exactly system difference, no
snapshots/wipe. Laptop full checksums, Stage verification and hash-only offline
dry runs pass for both kits. Live v1 APEX hash/orange/user/appId/version checked;
baseline captured and recovery enumerated3-2. V2 system-only update started
20261014T065242Z, capture `capture-rom-update-update-20261014T065243Z`. Live
boot/DTBO/vendor checks pass and these were skipped. Install PASSED: workerexit0,
services restored, exact system533455b8 readback, protected invariants unchanged,
no wipe. `logs/install-receipt.json` on laptop. Android runtime verification
PASSED on boote5cb1cc8-3484-4cb1-85f9-c21fbae2f33a: exact corrected libc/APEX
hashes, orange/user/release-keys/enforcing/shellUID2000, original fingerprint/
boot flags/app signing metadata unchanged. Original stay-awake15 restored and
read back; small receipts copied under v2 `laptop-evidence/`. Awaiting physical
normal PIN unlock before one bounded launch. No v2 app launch yet.

### V2 physical result and corrected budget design

Pierre confirmed unlocked. Single v2 capture09:06Paris saved under local/laptop
`idn-trace-v2-20261014T070628Z`. App still SIGSEGV/read0 at0x182ca0/caller182c5c;
upstream frames180448/183858. Same phone boot retained. 256general+2security
records; general cap reached09:06:31.406, SDK loaded09:06:31.818. Deduplication
worked, but many DISTINCT Mesa options consumed remaining capacity. Therefore
late reads still unavailable; no bootloader-state read observed is not proof
of absence. `launch-analysis.json` and `property-events.json` in v2 artifacts.

V3 budget draft was built locally (16.99seconds, module00f46396) but NEVER
signed/staged/flashed. It was superseded before any phone action to address
the known exec-helper coverage gap as well. V4 is the next physical candidate:

- Separate32record noise budget: log.tag.*, persist.log.tag.*, debug.hwui.*,
  debug.mesa.*, vendor.mesa.*, mesa.*, dalvik.vm.allow_profile_code. Metadata
  beyond32noise records is intentionally dropped; it cannot consume general.
- General4096, security128. General/noise records deduplicated by name/API/
  result/caller fingerprint. Security behavior unchanged. No values logged.
  Exhausted category exits before cmdline I/O, reducing instrumentation cost.
- UID10174 still REQUIRED before any cmdline I/O/logging. Exact package/colon
  scope extended to exact first words getprop,/system/bin/getprop,sh,/system/bin/sh,
  toybox,/system/bin/toybox,linker64,/system/bin/linker64,
  /apex/com.android.runtime/bin/linker64 under that SAME UID. No args recorded.
  Lookalike names/paths rejected. Other UID/system/KeyMint paths unchanged.
- Fixture replays BOTH captures, injects a late read and10,000distinct synthetic
  Mesa queries, proves noise capped32 while general/boot reads remain available.
  Original/candidate55-call semantics, helper inclusion/lookalike exclusion,
  errno/callback/recursion/quotas/concurrency and ASan/UBSan PASS. Scope and API
  return-value changes remain explicitly forbidden in this candidate.

V4 source/artifacts: `firmware/extracted/idn-native-trace-20261014-v4/` and WSL
`/home/a6l/idn-native-trace-20261014-v4`. Module build PASS11steps/10.36seconds,
canonical source restored and temporary header removed (cache now v4, normal
baseline rebuild remains required). All1487ABI records/dependencies and three
Android ABI checks pass. libc0d9966cc1df0010158a89f8465d3fda2950af953a3d187214550bf8f6c79f320,
signed runtime43ec88cc676c9b034130a5d50ad1fb0d11bbefbce39d9931850e902b5f38f333,
systemb0e2f2a504f4d1ac123c85fef8dd7bc9996728f07182d7c2cccffa800b484921
(1735798784bytes). Existing release certificate/payload keys match, both APEX
signatures verify, only ARM64 libc changes in APEX. Full8077path system audit
PASS: exactly runtime APEX content changes, other contents/modes/owners/labels/
caps/links unchanged. Boot/vendor/DTBO/KeyMint/property values/data untouched.

Test kit `rom-r7c-idn-trace-v4-20261014` predecessor is installed v2system5334;
revert `rom-r7c-idn-trace-v4-revert-20261014` targets original systemd7ed. Both
staged/verified locally and on laptop, full KIT hashes and keep-data/hash-only
offline dry runs PASS. Exact v2 live runtime/user/orange/UID10174/version checked;
baseline saved and recovery enumerated3-2. System-only install launched
20261014T072133Z, capture `capture-rom-update-update-20261014T072135Z` on laptop.
Check actual latest capture path with flash-progress.py before using receipts.
Require check-install.py PASS before boot/runtime checks.
No physical v4 test, no property-value mask, no app success claim yet. Direct
syscalls, private mappings, inherited caches and unlisted exec paths remain
coverage limits even after these changes.

Additional static evidence: `native-property-calls.json` identifies six direct
branches to __system_property_get@plt in libidp-shared: four small wrappers
(67afd0,6a5a60,6c0320,6e9850) and two initialization paths around8765f0/876924
using getauxval and the literal ro.arch. This import alone is not execution or
bootloader-check proof; dynamically resolved calls remain possible. Inspection
is read-only; no app patch or guard bypass.

Further read-only native ELF analysis (`inspect-native-ranges.py` and
`native-static-ranges.json` in v1 artifact directory): the upstream0x18031c
wrapper reads a64byte `.text` range0x182c20..0x182c60 and XORs32bitwords. On-disk
XOR0x04992009 matches its stored constant. Its on-disk dispatch relocation
points to0x18031c when the subtraction index is0. The indirect table used by
the callee resolves on disk to0x192cdc, not directly to the observed fault entry
0x182c60. Runtime initialization/indirection is unknown. This supports examining
the SDK dispatch/control flow, but DOES NOT prove code corruption, bootloader
detection, deliberate rejection or an identical runtime table. No app bytes
modified; original public library SHA6f1bbfeaf75ea0139502af96f2129b216273d4a2df189897b5df173cf9534a31.


## 14 October 09:28 Paris: V4 capture complete; V5 API-level comparison

V4 install/readback and runtime verification PASSED; original PIN unlock confirmed.
Capture `idn-trace-v4-20261014T072853Z` on laptop and local V4 logs: 311 trace
records. Main PID5004 general102/security2/noise32; helper PID5131 general148/
security7/noise20. General/security budgets did not exhaust. SDK load09:28:56.636.
Native SDK getters observed: ro.arch at ELF0x876928 and ro.build.version.sdk at
ELF0x6c0324 (APK file0x7ac324). Global API37. App still SIGSEGV at182ca0/182c5c/
1840bc/183858, absent by3seconds. Same phone boot76dcab90; no phone crash.
No captured bootloader-state/flash-lock/vbmeta query. Helper property reads also
occur in Crashpad initialization and are not proof of rejection. Direct mappings,
syscalls, caches, unlisted helpers and dropped concurrent events remain gaps.
Evidence: V4 launch-analysis.json, property-events.json and logs. Stay-awake15
restored. Bootloader rejection and API incompatibility both remain UNPROVEN.

V5 is a controlled SDK API-level comparison, NOT trace-only. Only the exported
native property getter invoked from the pinned libidp-shared executable range,
under UID10174 and allowed process names, returns35 when real API is37. Own maps
must identify the native split APK and member range; failures return unchanged37.
Public native split SHA6f2d6fe730d1b5588afa183b8d1c208eaca7c2259842cef2853e4a8422b615a7.
Other getters, callbacks, framework callers, system/KeyMint UIDs, global property
area and boot state stay unchanged. Marker A6L_IDN_SDK_TEST must prove application
before interpreting the launch result. App/server/account success not tested.

V5 fixtures (actual API integration, owner/range checks, failures, errno, recursion,
scope, callbacks, ASan/UBSan) PASS. First module compile hit stack-frame2048 limit;
buffers reduced to512/512 and tests rerun PASS. Module then built11steps/15.463s,
SHA d208fa3bdffc285fe3a8218b4e165eda7088c65f9898e081929835811db421c0.
Canonical source restored, temporary header removed; build cache nowV5, rebuild
baseline libc before normal release. ABI1487records unchanged. Runtime signed
with same release identity:694a8602210e672b6be8ae4731e5c5358c9b38e6172bcaa001204e877a820106.
System packing/audit in progress. Only system will be flashed, hash-only, no wipe
or dev-ROM snapshots. V5 artifacts: firmware/extracted/idn-native-trace-20261014-v5.

V5 full system8077path audit PASS: only runtimeAPEX changed. System1ac9b2432d7a55fb2732ad9ca7d1f4ac581dd7aaae218fed4e30923d7755398a,1735798784bytes. Test/revert kitsrom-r7c-idn-trace-v5-20261014 / rom-r7c-idn-trace-v5-revert-20261014 staged/verified locally and laptop, full KIT checksums and hash-only/no-wipe dry runs PASS. Installed predecessorV4b0e2; revert targetoriginald7ed. Spare exact V4runtime/orange/user/API37 and public native APK hash verified before adb recovery request. No global setting changed by recovery helper.

V5 install started20261014T075131Z, capturecapture-rom-update-update-20261014T075132Z. Live status in firmware/extracted/idn-native-trace-20261014-v5/status.json. Package script prepare-workflow.py pins priorV4 and exact SDKAPK, boot helper additionally verifies public globalAPI37. Do not confuse this with a bootloader mask. Interpret only after A6L_IDN_SDK_TEST actual_api=37 test_api=35 marker; expected caller_file_offset=7ac324. No marker means comparison not applied, not a negative API-compatibility result.

V5 installation PASSED: workerexit0/servicesrestored, readback1ac9b243 exactly, invariant hashes unchanged; onlysystemwritten, boot/vendor/DTBO skipped, no wipe. Boot/runtime verification started; require exact libc/APEX/globalAPI37 and original PIN unlock before one app launch.


## 14 October 09:59 Paris: confirmed API comparison still crashes

V5 runtime exact libc/APEX, orange/user/release-keys/enforcing, public globalSDK37
and unchanged nativeAPK verified. Original stay-awake15 restored. Human PIN unlock
confirmed on bootabcc9990. Capture idn-trace-v5-20261014T075915Z (local V5 laptop-evidence).
Marker confirms owner=libidp-shared actual_api=37 test_api=35 caller_file_offset=7ac324.
PID5439 gone by3seconds. SIGSEGV/readNULL at182ca0, frames182c5c/17eddc/17f99c.
313trace records, maingeneral104/security2/noise32, helpergeneral148/security7/noise20;
useful budgets not exhausted. No phone reboot. This single getter override is
NOT SUFFICIENT to start the app. It does not exclude other API17 behavior changes,
Java cached Build fields, direct mappings/syscalls, bootloader/security checks,
or a combination. Changed upstream frame does not prove an identical predicate.

Further static inspection: 17ed68 wrapper hashes the same64bytes182c20..182c60;
on-disk XOR matches constant04992009, table slot0 relocates17eddc. New guard
analysis saved in V5 new-guard-analysis.json; runtime data/code not observed.
IMPORTANT correction to earlier dispatch interpretation: code at182c20 calls
nanosleep, malloc(4), then the table helper and has NO epilogue/return before
182c60. Falling through after a helper returns is consistent with the observed
frame182c5c and NULL at182ca0; the backtrace alone does NOT prove the indirect
target was changed from static192cdc to182c60. The static helper192cdc can return0.
This is not a proven rejection condition or permission/allocator failure.
No SDK/app instructions modified. No mprotect/execmod denial visible in capture;
log absence is not proof all such calls succeeded.

Read local Android override rules and official tagged-pointer documentation as
a possible compatibility avenue. This crash is not a tagged-pointer abort;
that theory remains unsupported. TargetSDK35/minSDK31. NATIVE_HEAP_POINTER_TAGGING
is not Overridable in this tree; release/non-debuggable app override forbidden.
NO compatibility toggle, manifest edit or heap behavior change attempted.
No more property masking without evidence. Since API comparison failed, restoring
original signed user systemd7ed via prepared V5 revert kit, system-only/hash-only,
no wipe, boot/vendor/DTBO unchanged. See revert-* helpers and latest status.

Original libc build cache restored:11Ninja steps/5.837seconds, exact675b1cba26eb64a404e1c5b5d3a9f132e624dc898760ca659f592b52b2dcd1cd. Canonical API source unchanged, private trace header absent; baseline-cache-restored.json PASS. Thus earlier future-baseline-rebuild warnings are resolved. Original-system restore launched20261014T080605Z, capture20261014T080606Z; not yet complete.


Next evidence needed (no further change implemented): identify the SDK's inputs
and init/dispatch condition preceding the trap, including direct file/syscall
probes and Java Build fields cached before app UID assignment. Property logging
cannot cover those. Prefer UID-filtered kernel syscall tracing without ptrace
(which itself changes debugger detection), or vendor-symbolicated SDK logs.
Do not call generic security lookups causal, do not infer Play Integrity verdicts
from a native crash, and do not repeat global orange->green. Bootloader masking
has not been established as a fix. Original SDK sources/symbols are unavailable.
The official tagged-pointer documentation inspected was
https://source.android.com/docs/security/test/tagged-pointers ; it did not
establish a tagged-pointer fault here, and no related toggle was applied.


## Final phone state after V5 comparison

Original user systemd7ed restored/readback verified, workerexit0, invariants
unchanged, onlysystemwritten. Original libc675b/APEX9618 verified live, user/
release-keys/orange/enforcing, globalAPI37, package identity/nativeAPK unchanged.
Boot2bd00d34-0362-4b89-b9fd-696d8a251605. Original stay-awake15 restored/readback.
Original PIN not retested after final restore; no credential/boot changes.
Revert install/runtime receipts saved in V5 laptop-evidence/revert. Phone is back
on the clean release system; V5 override and tracing are no longer installed.
No dev-ROM snapshots/wipe or compat toggles. Build source AND libc cache are
baseline, exact baseline module hash verified. IDN remains unfixed; the next
investigation requires SDK init/dispatch input evidence, not a claimed bootloader
fix. No external message/support request sent.


## Next investigation: kernel syscall observation, vendor-only

User explicitly requested continuing to identify a working fix. A one-shot GPL
module observes do_el0_svc entry/return under UID10174, including direct native
syscalls and exec helpers. Native named process fr.laposte.idn starts the20second
window; waiting expires after300seconds. No ptrace/debugger, no register/return/
credential/property/app modification. Fixed32768records*512bytes, overflow and
kretprobe nmissed reported. Module automatically unregisters. Read/write buffers,
Binder, sockets and keys are NOT sampled; bounded paths, uname release and
readlink output only. Read-only sysfs ring/status; no command/root interface.
Vendor policy adds only a new sysfs type, label and shell read permissions.

Sources and receipts in firmware/extracted/idn-syscall-trace-20261014, WSL work
/home/a6l/idn-syscall-trace-20261014. Module SHA921de19ca1526eb2dd9fcf9bcf8792acf27f67590d1c6257538652d1219c1125.
Exact-phone-kernel QEMU PASS:2016records, all200expected operation sets from
8concurrent UID10174children, UID10173/2000 excluded, real open/read/errno/uname/
link/mprotect results unchanged, private read sample absent, automatic unregister
and module removal pass; zero overflow/nmissed. No Android SELinux policy is
loaded in this minimal QEMU test; policy separately audited. Initial offline
failures: missing QEMU default NIC ROM (disabled NIC), newer header memchr fortify
helper unavailable in phone kernel (bounded loop replaces that scan only).
A deprecated system_wq warning is present in the QEMU log, not an oops/fault.

Signed baseline policy was reproduced BYTE EXACT52cd1529. Appended diagnostic CIL
compiles with neverallow checks and no permissive domains; full generated user
policy check separately PASS1543neverallow assertions. Policy42a8655d; no app
permissions added. Vendor image7a25455db4b1f267d217b6145ab2105b18cc88dcf9543ee57a8a974863f7536b,
191590400bytes. Full1516existing-file inventory PASS: onlymisc module list and
vendor CIL/precompiled policy change; one module added with original module
metadata/label. Allotherfiles/modes/owners/labels/caps/links unchanged. Kernel,
boot/system/DTBO, KeyMint, global properties and app bytes unchanged. No phone
flash yet. Test/revert kits being staged; do not launch IDN before capture ready.
Kprobes primary reference: https://docs.kernel.org/trace/kprobes.html .

Syscall trace vendor-only install launched20261014T084705Z (10:47Paris), captureexpected20261014T084706Z; inspect flash-progress for actual path. Baseline exact original runtime/API37/orange/user and APKUID/hash verified, app force-stopped and STOPPED flag checked before automatic recovery. Bothkits verified with full KIT hashes and hash-only/no-wipe dryruns. No PIN action needed until diagnostic boot verified. Native ARM64 syscall entry only:32-bit compat helpers are a coverage gap if executed; check exec paths before claiming complete helper coverage.

Syscall vendor install PASSED: exact7a25455d readback, workerexit0/servicesrestored, protected invariants unchanged, onlyvendorwritten, boot/system/DTBO skipped. Capture20261014T084706Z. Boot/runtime/trace readiness verification in progress. No data wipe or snapshots.

Syscall diagnostic Android runtime verified on boot6986536e-b24b-4e8a-905b-f37e09e3dc67: original libc675b/APEX9618, API37/orange/user/enforcing, package/nativeAPK identity unchanged. Trace status ready: uid10174,waiting1,registered1,generation0,records0,zero overflow/nmissed. Narrow sysfs shell read works. Original stayawake15 restored. Human PIN unlock requested before one logged launch.


## 14 October 10:52 Paris: native syscall capture and concrete kernel gap

One physical launch captured on6986536e, outputidn-syscall-20261014T085233Z.
Trace header32768records, overflow68243, kretprobe nmissed0; automatically
unregistered. Whole capture is PARTIAL. However the main SDK trap entry's
nanosleep(return0) at seq13466/LR182c44 is retained before the cap boundary;
first/last retained times162155705354..163966233061ns, trap163578026811ns.
Subsequent crash reporter linker64 PID5771 consumed much of remaining capacity.
Main app5627 faults182ca0/182c5c/17eddc/183858, phone stays same boot.
666SDKcaller events retained:622reads,14stat,7close,5open,4fstat,4fcntl,2pread,
2socket/2connect/2getsockopt,1readlink,1nanosleep. SDK uses INLINE syscalls around
67b000..691000, explaining why libc-only probes miss its system interactions.
SDK opens /proc/self/maps successfully twice, /dev/urandom successfully; DB
journal/WAL absence is ENOENT, normal absence not evidence of corruption.
SDK connect returns EINPROGRESS, not proof connection succeeded/rejected; socket
SO_ERROR output was not sampled. No SDK map/protect failure identified in retained
pre-trap events. App APK EACCES calls are faccessat(W_OK) probes, not failed reads.
Do NOT treat them as an app install permission bug. Kernel probe was native64
only. Result/native logs/bin+SHA saved locally under laptop-evidence.

Concrete observed port gap:348main-process prctl(PR_SET_VMA,PR_SET_VMA_ANON_NAME)
fail EINVAL; live /proc/config.gz confirms CONFIG_ANON_VMA_NAME is NOT set.
SDK directly scans maps, so missing names are a plausible compatibility input,
NOT a proven SDK rejection cause. Android16 common ARM64 GKI enables this option:
https://android.googlesource.com/kernel/common/+/refs/heads/android16-6.12/arch/arm64/configs/gki_defconfig
Bionic allocator documentation expects named mappings:
https://android.googlesource.com/platform/bionic/+/show/ff88fb0d3/docs/native_allocator.md
A real config fix adds a vm_area_struct field and may change module ABI. Checking
exact installed-kernel build reproduction/driver compatibility before considering
any image. No syscall return-value fake, no kernel config change flashed yet.
Static SDK scan found no literal39/47bit address-mask sites or plaintext scudo/
libc_malloc/anon strings; VA48 theory remains unsupported. Native DropBox report
retrieved but logcat-text reports have no full memory maps. Do not clear IDN data
or claim bootloader detection proven from these observations.


Exact kernel provenance found: /home/a6l/pm-retention-work/pm-late-noirq-kernel-20261006/out-ln, Image1bb823c8 (30648832bytes), config832da3c0, vmlinux.symvers83d17fed. The older out-a6l-rom-r5-release Image5ef803 is NOT the installed baseline. Build uses exact late/noirq + USB source overlays from the pinned original receipt, original clang-r584948 and reproducible build identity. Isolated cloned output /home/a6l/idn-vma-20261014/out; only config delta ANON_VMA_NAME=y, source overlays restored under original exclusive locks. No phone change for this build. Must audit all current module CRCs/structure layouts and QEMU before considering install.


## VMA compatibility candidate built (14 October, not yet flashed)

Kernel884deae2 enables ONLY CONFIG_ANON_VMA_NAME versus exact baseline1bb823c8; config3ea199c1, clang-r584948, same release and signing certificate. Original kernel/source caches restored and unchanged. 8326 core export CRCs change through the VMA layout: all135 actual vendor/first-stage modules rebuilt, NONE force-loaded or patched to fake CRCs. All imports, module names and dependency sets pass against the ACTUALLY SELECTED binaries. Every original module matched to a retained artifact; the camera m4, hi846 timing, GPU CP-reset, Wi-Fi disassoc, audio speaker, touch, e-ink TPS and other deployed fixes use their retained sources. Source inventories in vma-custom-build-receipt.json; GPU/Wi-Fi temporary overlays restored. Full kernel modules built only in /home/a6l/idn-vma-20261014/out, no Android rebuild.

Offline QEMU: baseline4checks detects missing names; candidate13checks naming/maps/split/rename/fork/unset/invalid-name/data/cleanup PASS. Selected active module closure134 tested (q6routing-upstream is an alternate duplicate module name, not loaded concurrently):132 loads PASS; a6l_simplefb returns ENODEV without framebuffer, a6l_cpufreq_osm returns EAGAIN because Qualcomm OF device is absent (exact source/log branch verified), no panic/oops. Initial classifier treated OSM EAGAIN as failure; record retained in vma-qemu-modules-osm-unbound.*, final classifier allows it ONLY for that module and requires exact unbound log plus134/132/2 totals. No driver error was ignored generically.

Candidate boot ed33885970bafa8122a57361056aa797a28ea38ca1447c69e4e893eae55ce524 (64MiB), vendor0ed8fc4de5c9a84529ae679ab9492469d47865eba3d252f32873f1bbf6b68e81 (190935040B). Original boot roundtrip BYTE EXACT after preserving unused second-stage address (mkbootimg otherwise clears it; second_size remains0). Header/cmdline/DTB unchanged; ramdisk only sdhci-msm.ko replaced, vendor only134 .ko files replaced. All1516 records and metadata audited; original user policy retained, one-shot trace module/policy absent. System/runtime/APK/properties/KeyMint unchanged. This is a plausible compatibility test, NOT a confirmed LaPoste fix. Test/revert kits staged and laptop transfer/verification in progress. Revert restores original signed user boot9f96/vendor339693; no dev partition snapshots, no wipe, changed-partition/hash-only install.

Offline build repairs: amplifier copy initially omitted its earlier attenuation header fields; complete retained overlay copied and build passed. Single-target GPU/Wi-Fi modpost lacked other module exports; full matching module dependency pass fixed link (initial log retained). Audit initially included unused stock Venus export variants; corrected to inspect only selected ELF binaries plus kernel exports, every actual import checked. No assertion changed to accept a real symbol mismatch.

VMA kits BOTH verified on laptop, full SHA + stage + hash-only keep-data dryruns. Spare identity/package baseline captured on boot6986536e; automatic recovery reached. Boot/vendor install started20261014T093714Z (11:37Paris), capture20261014T093716Z. Do not boot before vma-check-install.py verifies worker0/services restored/exact two readbacks and invariants. Still no app-test conclusion.


## VMA comparison NEGATIVE; APK inspection now expanded

Install PASSED capture20261014T093716Z, exact booted338/vendor0ed8 readbacks, worker0/services restored, invariant checks PASS, system/DTBO skipped, no wipe/snapshots. Android boot a7df4fea-2c28-469e-b214-78f232ae4a5d verified user/release/orange/API37/enforcing, original libc675b/APEX9618 and app identity/nativeAPK unchanged. CONFIG_ANON_VMA_NAME=y verified LIVE, standalone ordinary-shell UID2000 prctl + /proc/self/maps check PASS (helper7011c6b9, temporary phone binary removed). Original stayawake15 restored. Human confirmed normal PIN unlock.

One IDN launch idn-vma-20261014T094301Z: process alive1s, gone3/10/20s; same boot, fault182ca0/182c5c/18031c/17f99c. Thus VMA feature is REAL FIXED but NOT the startup fix; do not claim it explains the SDK crash or bootloader rejection. Phone remains on this compatibility kernel+matching modules (not original kernel), original system/vendor policy/global properties intact. Revert kit returns original boot9f96/vendor339693 if reverting; no global boot-state test. Runtime/install/capture receipts copied to laptop-evidence.

User asked explicitly about online research and APK internals. Rechecked app-specific reports; technical claims must use primary evidence. Official Thales Mobile Protector SDK docs expose RootDetector and core configuration, but this does not establish actual root verdict in this APK. Native library already disassembled and syscall-traced; now public BASE APK copied read-only for Java/JNI analysis (no private app data), SHA28e8709d1d7ded1860105085651948b94a4a6c6c7d62c76ff352e9d60cb9c534,33253437B. JADX official1.5.6 archive SHA545ea2be9c242511bc145755cf4bda2485ade42966e096f8b4d3da2a230e8974 verified against GitHub release API digest; decompilation /home/a6l/idn-vma-20261014/apk-analysis/decompiled, log jadx-decompile.log. No APK re-signing/patching/execution locally. SDK strings include Gemalto IdpSecurityDetectorException, SecurityDetectionService and root interfaces. Need follow actual caller/bytecode and distinguish SDK initialization from app-level root-block decisions.


APK findings confirmed against the ACTUAL managed crash frames (not generic strings): ub.d -> a94.e -> SDK IdpCore/e.configure -> util.a.y.e.ra.DEPRequest/DEPException/DEPResponse -> util.a.y.e.a.DEPProtocol -> util.a.y.ac.ra.DEPException -> JNA interface ap._aRFCeqe7D7P23zB9P7NMXdtc45e9oaduSgVGZD6mcnH -> native17f99c/18031c/182c5c/182ca0. Explicit app root rejection exists separately in a94.c, compares SDK getRootDetector().getRootStatus() to ROOTED; xs.d=true enables it. HTTP interceptor s9 separately rejects SecurityDetectionService.a()==POSITIVE with an IOException for a hooking framework. Activity-created callback installs onHookingDetected returningfalse; do not infer undocumented callback semantics. SDK configureSecureLog(null) is called, but do not infer full diagnostic visibility without SDK internals.

Observed startup crashes BEFORE IdpCore configuration returns; no returned root-status verdict is observed. Native SDK might have its own checks during configuration: absence of app-level root call in stack does NOT prove it is unrelated to security/boot state. Need identify that native initialization/guard predicate, not simply replace a94.c or claim unlocked bootloader proved. Java/JNA ac.ra allocates an output buffer, pointer wrapper + XOR-encoded address and invokes the native entry, then reads output at offset76; this wrapper contains no explicit bootloader/property check. Native internal state/runtime predicate still unresolved.

JADX1.5.6 decompiled4887classes with315method errors (exit3): output is partial, NOT source truth for failed methods. Exact ac.ra failing method recovered independently in fallback/raw-instruction mode, exit0. Selected sources/raw wrapper copied to apk-static-selection; apk-static-findings.json includes pins and chain. Full decompile remains /home/a6l/idn-vma-20261014/apk-analysis/decompiled. Online technical primary source inspected: https://thalesgroup.github.io/idcloud-docs/mobile-protector-sdk/5.2.0/android/com/gemalto/idp/mobile/core/IdpCore.html (legacy API docs, not proof of installed SDK version); documents core configure and root-detector API. Public forums mention similar library crashes but no primary verified causal fix identified; do not use them as evidence that a bootloader bypass works. Phone remains boota7df4fea on VMA comparison kernel+matching modules, original user system/orange/enforcing/stayawake15, normal PIN unlock, IDN process dead after recorded crash. No new flash or app modification since comparison.


## 14 October: actual device-integrity failure branch identified (raw DEX)

Fresh ordinary-shell observation: UID2000, user/debuggable0/secure1/enforcing,
no su command or binary in the four usual paths, no standard Magisk/KernelSU
package. Root-observation receipt saved locally. Supports an unrooted user ROM;
does NOT establish a Thales root verdict or imply bootloader integrity passes.

Important advance: follow the CALLER of the native guard, rather than mistake
the guard's checksum dispatch for the original rejection predicate. Raw DEX
sdk-ra-fallback.java DEPResponse(Object[]) starts a.BuildConfig.BuildConfig(
byte[128],3) (obfuscated alternate path uses5). Its native wrapper ga invokes
bv._PZPZw4qLtmP6yfKuY2sWPP at ELF20c6ec. That query calls native67b0b8 at20c804.
The query returns a128-byte diagnostic buffer plus3 index bytes. Caller validates
lengths/indices/range0..100, reads lower/upper/status through those indices;
status below lower bound reaches DEX L32d. There rd.Env() is called, and iftrue
e.a.BuildConfig.DEPProtocol() explicitly invokes the native guard. Raw rd.Env
calls DEPRequest.onDeviceIntegrityFailed(); returns true when callback exists
and returnsfalse. Its default anonymous rd$1 callback returnsfalse. This is an
explicit DEVICE-INTEGRITY FAILURE TERMINATION path, separate from app a94.c's
getRootDetector().getRootStatus()==ROOTED check and s9 hooking HTTP interceptor.
Raw instructions confirm the branches, not only JADX's partial Java output.
Underlying native query subcondition remains UNKNOWN; do NOT equate it to Play
Integrity, root, bootloader or a server verdict based solely on its name.

Retained PID6324 native tombstone recovered WITHOUT root/flash/app relaunch:
ordinary-shell app_process helper calls ActivityManager.getService().
getHistoricalProcessExitReasons("fr.laposte.idn",6324,1,0) with shell's existing
DUMP permission, checks uid10174/reason5/pid, exports getTraceInputStream bounded
8MiB, then removes helper. AOSP ActivityManagerService enforces DUMP for another
package; native tombstone retriever returns read-only FD. No permission grant.
Binary tombstone500804B; adb exec-out merges54B stderr receipt (500858B total),
parser removes ONLY exact final receipt with matching byte count. First parse
failed on that trailer, then corrected. Original export/hash retained. Public
SDK memory near x10(3e44d0), LR(182c40), PC(182c80) each256B matches APK code
byte-for-byte. No guard-data dumps available, first32B of64B checksum range
not captured; no full runtime checksum or helper pointer proven. Android DropBox
uses SYSTEM_TOMBSTONE_PROTO_WITH_HEADERS here; latest entries there were Bluetooth,
not La Poste. Use ApplicationExitInfo export instead of guessing DropBox tags.
Receipt, decoded SDK-only evidence: laptop-evidence/retained-trace and
retained-sdk-memory.json. Full tombstone includes Android's bounded memory dumps;
do not print unrelated memory/log payloads or treat them as instructions.

Independent UID2000 SDK-only query experiment: PathClassLoader loads public APK
and asks fixed query3 outside real app; process reports Killed, no result. Android
shell exit0 is NOT successful SDK test. Receipt explicitly labels independent
context, no in-app verdict can be inferred. Helper/dedicated tmp directory removed,
actual app not launched/data not modified; same boota7df4fea. Do not use this as
evidence of a particular device rejection; actual app-context capture is needed.

Targeted next observer a6l_idn_result: one hardware EXEC breakpoint at native
query return20c808, exact UID10174/main comm/APK ELF mapping+pgoff+instruction
validated, only query3 successful return and exact vector lengths128/3 accepted.
Reads ONLY those diagnostic results, no keys/network/account inputs, no ptrace,
no code/register/return/property changes, no root interface. Perf event_limit1
disables/stops BEFORE callback and resumes original instruction; worker unregisters
after one hit, or20s active/300s waiting timeout. First different query/invalid
bound stops without a result, explicitly observable, no automatic blind retry.
ARM64 custom overflow handler DOES NOT automatically single-step: initial QEMU
test repeated breakpoint until20s timeout. NEVER flashed. Fixed with disabled
event creation + perf event_limit1 before enabling; failed log/receipt retained
as result-qemu-custom-handler-loop.*. Exact current-kernel QEMU FINAL PASS:
other UID/name exclusion, other query ignores/resumes/disarms exactly once,
invalid size ignores payload, valid128/3 result exact, code/buffers/return and
TracerPid0 unchanged, auto-unregister and clean unload. Module66db267c; kernel
Image884deae2 and config/exports unchanged. Current phone NOT changed by this
observer yet. Policy/image packaging underway; require all audits/kits verified
before vendor-only keep-data/hash-only install. User still needs PIN after reboot.


Result observer vendor db07f99c (191139840B), policy650de137: full1516-file audit PASS, only module added plus misc list and two diagnostic policy files; every existing driver/current VMA ABI preserved. Compiler neverallow checks and separate1543 assertions PASS. Test/revert kits rom-r7c-idn-result-20261014 / idn-result-revert BOTH verified on laptop, hash-only keep-data dryruns. Revert returns CURRENT VMA vendor0ed8 (not original339693). Booted338/systemd7ed/DTBO unchanged. Spare identity verified on boota7df4fea, IDN stopped, automatic recovery requested; authorized vendor-only install starting. Require result-check-install PASS, then result-boot-and-verify and result-restore-setting; human PIN before result-run-launch. No real-app query result/fix yet.


Result observer INSTALLED/VERIFIED capture20261014T102828Z: vendor db07f99c exact readback, worker0/servicesrestored/invariants PASS; only vendor written. Runtime bootf2e8edaf-c15b-45c2-936e-3371cc6d2339 user/release/orange/API37/enforcing, original runtime/libc/APK identity unchanged, UID2000shell. Observer state1 hits0 captured0 error0, original stayawake15 restored. Human PIN requested, pending. Run result-run-launch ONLY after fresh confirmation and state1; module expires300s waiting (state4 means expired, do not launch claiming ready). New test vendor remains installed; revert kit restores current VMA vendor0ed8. No working app fix/result yet.


ACTUAL QUERY RESULT CAPTURED on bootf2e8edaf after fresh normal PIN confirmation, launch idn-result-20261014T103406Z, PID5174: hardware observer hits1/captured1/query3/return0/error0, automatically unregistered, no code/value/register modification. SDK indices[15,111,32], selected lower25/upper63/status13. All in0..100, status13<lower25 -> confirmed device-integrity failure termination. These are ENCODED COMPARISON VALUES, NOT reason-code13 or a trust score. Process dies by10s, same fault182ca0/182c5c/18031c/183858, phone stays same boot. Bootloader/root/native subcondition still unproven. Local exact capture saved. Loopback IPv4/IPv6 both UP, so missing lo interface hypothesis excluded; query includes two TCP probes and maps checks but SO_ERROR payload from earlier syscall trace was not sampled, no network verdict claimed. Next preparing explicit app-scoped one-shot pass comparison to test getting past this gate, not yet built/flashed; current db07 vendor is observer only.


Explicit one-shot app-scoped startup-gate pass comparison prepared (user previously asked whether this can be bypassed). This DOES modify one actual SDK output byte, unlike the preceding observer; it DOES NOT prove genuine integrity or fix native detection. Only for UID10174/exact SDK mapping/query3/return0/128+3 bounds/distinct valid indices and status<lower<upper<=100: write status=upper+1 (or100 when upper100), retain ORIGINAL bytes in diagnostics and expose modified/original/replacement in status. Perf one-hit auto-unregister; no code/register/return/APK/global property/KeyMint/root-access change. Exact-kernel QEMU PASS also checks healthy query untouched, other query/UID/name and invalid bound untouched, EXACTLY one failed status byte changed, original code/otherbytes/return/TracerPid preserved. Modulecb93f80f, candidatevendorf03ed88a191139840B. Full1517-file audit only existing diagnostic module changes versus current db07; same policy650de137. Stage/transfer underway, NOT flashed yet. Source/receipts now firmware/extracted/idn-integrity-pass-20261014 and /home/a6l/idn-integrity-pass-20261014. Revert should restore plain-result observer vendor db07. This tests whether the explicit gate is the immediate startup blocker; separate root/hook/server checks remain genuine and untested.


**LATEST 14 October one-shot bypass comparison INSTALLED:** Vendorf03ed88a/modulecb93f80f, exact readback/invariants PASS capture20261014T104922Z; only existing diagnostic module differs versus db07, all1517files and same policy audited. Booted338/systemd7ed/DTBO/global orange/KeyMint preserved, no wipe/root access. This EXPLICITLY modifies one failed native query3 diagnostic status byte to pass the Java gate once; do not call it genuine integrity or a permanent fix. Original observer proved query3 returns0, indices15/111/32 -> lower25/upper63/status13, then device-integrity callbackfalse invokes native termination. Underlying subcondition/root/bootloader verdict unknown. Candidate tests/revert kits verified, QEMU onlyfailedbyte change + healthy/invalid/otherUID cases PASS. Android boot/runtime verification running, fresh PIN needed before90s result-run-launch. Current authoritative artifacts firmware/extracted/idn-integrity-pass-20261014; original observer evidence in idn-syscall-trace-20261014. Revert restores plain observer vendor db07. NO actual bypass startup result yet.


**LATEST 14 October comparison READY, awaiting PIN:** Vendorf03ed88a/kernel884deae2/VMA booted338, Android boot9627871d-ae57-4675-9a6f-7763c8123cd3 verified user/release/orange/API37/enforcing/original libc675b+APEX9618+APK identity. Original stayawake15 restored. Observer state1/hits0/captured0/error0/comparison_enabled1/modified0. User0 still RUNNING_LOCKED/keyguard true; fresh PIN prompt pending. NO app launch or real comparison modification yet. After unlock run firmware/extracted/idn-integrity-pass-20261014/result-run-launch.py through laptop python3 stdin (90s). It will retain ORIGINAL query data and disclose whether one-byte override applied. On waiting state4 expiry, do not launch claiming ready; reboot same image only when user available, no reflash needed, verify --already-booted then restore setting and fresh PIN. Current test is an EXPLICIT one-shot verdict bypass, not genuine integrity/known underlying cause/permanent fix. Original genuine query3 failure25/63/13 retained in prior observer capture. Full install/runtime/targeted QEMU/audit receipts saved, no wipe/root/global state or KeyMint change.
