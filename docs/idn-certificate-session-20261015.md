# Repeated certificate comparison — 15 October 2026

**LATEST: USER CONFIRMS SETUP AND SMS LOGIN SUCCESS.** User reports being logged
in and is using the app for INPI. They expressly requested no further phone
actions. Do not reboot, flash, close/relaunch apps, change settings or fetch
phone traces until they finish and authorize resuming.

Last monitor output showed seven genuine query3 results, all accepted, on main
thread3797 and workers6803/7153, seven fresh-copy substitutions, observerstate2.
This confirms progress through user-observed login, not permanent compatibility
or completed INPI filing. SDK verdicts/APK/stored keys/real boot state unchanged.

At09:49:03UTC (11:49 Paris), only laptop monitor PID4169395 and its logcat client
PID4169519 were SIGTERM-stopped after exact command/start-time checks. No adb or
phone commands were issued, and the app was not closed. This prevents the
runner's error cleanup from force-stopping the app. Host-only receipt is laptop
kit logs/user-confirmed-login.json. Capture result.json may still show the
earlier startup checkpoint and capture_complete=false; do not mislabel the
intentional host stop as an app crash or ignore the subsequent user success.

Kernel limits remain unchanged:15 minutes from approximately09:44:36UTC,
expiring approximately09:59:36UTC (11:59 Paris), or16 queries/64 leaf reads/error/
process exit earlier. User was warned a later security check may fail after
expiry; an existing INPI session might continue, not guaranteed. No host monitor
or automation remains. Do not change the phone while the user uses it.

After user authorizes resuming, retrieve retained traces and prepare a
maintainable persistent integration. None is built. Read-only Android source
inspection found engineGetCertificateChain directly parses the leaf; a future
framework wrapper is only a design possibility. No Android source changed.
Never globally spoof boot state or modify KeyMint/PIN seed.

**Live update:** vendor9fcde56e is installed, exact readback/invariants/worker0/
services restored PASS (capture20261015T094044Z), only vendor written,
hash-only/no wipe. Android bootb83d90ad-5644-4825-b9ed-801cb92f8deb verified
original user/release/API37/orange/Enforcing/APK/APEX/libc/ART; original
stay-awake15 restored. Actual fresh unlock observed. session-run.py is RUNNING
in host execsession17745, captureidn-cert-session-20261015T094436Z. First real
query3 accepted with one fresh leaf substitution, observerstate2 and no error.
User asked to continue setup through SMS; outcome is **pending**. Do not reflash,
reboot, launch another runner or kill the app while active. Save final evidence
before claiming activation. Older preparation-only status below is historical.

The preceding live four-case experiment established strong evidence that the
certificate's unlocked/Unverified fields trigger the local SDK startup rejection:
unchanged failed; lock-only, boot-only and both accepted, with welcome usable.
See [completed comparison](idn-certificate-comparison-20261015.md).

This next experiment extends the **temporary serialized-copy** comparison to
repeated calls during setup. It is not real bootloader locking, genuine hardware
attestation, a newly signed certificate or a permanent compatibility feature.
Original signed APK, global boot state, stored certificates/keys, PIN and app data
remain unchanged. Native SDK query verdicts are observed, never forced.

Sources/artifacts: `firmware/extracted/idn-cert-session-20261015`.
Module dd89258738444cf2344826fb26c7a5bfb48966d9beb6df0de0f3f509eed8449d.
Vendor 9fcde56e96427cf312996a1412a874f32545ca25dcf72ef00f095dd5db5e37ab,
191188992 bytes. Not yet installed. Audit checks1517 files/metadata and changes
only lib/modules/a6l_idn_result.ko; kernel/system/boot/policy/init unchanged.

Scope: exact UID10174 / original main process mm, original pinned native split
and ART instructions, leaf chain index0, expected KeyMint/attestation500 fields,
only the two RootOfTrust scalar bytes. All opaque refs/raw DER stay transient
inside the module, never exported. Ordinary shell fixed-name helper selects one
session, without writable sysfs or root interface. No automatic rearm/relaunch.

Bounds:15 minutes from app discovery,16 native query returns,64 leaf-copy reads,
or process exit/error/metadata overflow, whichever comes first.75 ART uprobes
preserve typed API outcomes and change eligible serialized native-copy fields;
an additional inode/offset/mm-filtered SDK uprobe observes genuine query returns
on **all threads of that process**, avoiding main-thread-only hardware-breakpoint
coverage. Session stops and restores all76 instructions. Helper expires60s and
host removes its own uploaded file. No root manager is added.

Validation PASS before any flash: parser ASan/UBSan with20k malformed inputs,
prefixes/duplicate RootOfTrust/public roots; actual scalar-copy function exact
byte differences, partial-write rollback and explicit rollback failure.
Exact unchanged-kernel QEMU:16 alternating main/worker queries,48 leaf reads,
16 fresh-copy substitutions/32 already-presented unchanged copies,384 metadata
records/2016 typed calls/no overflow, original API returns/native pointers/query
vectors/TracerPid preserved; other UID/process/mm/fork excluded;76 instruction
restore, exact query limit, no rearm and clean unload. Public-root QEMU refuses
all writes and stops with explicit error. These are synthetic validation results,
not evidence of completed real setup/SMS activation.

Pending: finalize pins/selector, stage/verify/transfer, spare baseline preflight,
vendor-only hash-only keep-data flash/readback, runtime verification and restore
stay-awake15, fresh PIN, then one setup session. Capture startup before asking
user to continue through SMS. Preserve genuine verdicts and phase timing; do not
claim server acceptance from process survival. Stop if app exits or bounds hit;
save trace before any reboot. A remaining native rejection or backend requirement
needs separate evidence; do not silently override verdicts or reset credentials.
