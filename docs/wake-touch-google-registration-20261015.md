# Intermittent wake/touch and Google registration — 15 October 2026

**Latest16October:** the owner reports Google Play works again; cause unknown.
The proposed full-userdata wipe was not performed by this agent. Preserve the
working state. Earlier failed tests/pending states below are historical.

Both issues remain open; no fix is claimed. La Poste's working per-app
certificate compatibility configuration and activated data were preserved.
No new image was flashed. After the check-in alone failed, only Play Store
local storage was cleared; Play services, GSF and La Poste were not reset.

## Wake/touch

The owner reports that wake sometimes needs a second Power press and that the
front touch sometimes starts late or misses PIN taps. It is intermittent and
more likely after a long idle or on the first wake after reboot.

One attended LCD cycle succeeded. Physical Power events reached `a6l_dualux`,
Android logged WAKE_REASON_POWER_BUTTON and reported screen-on in590ms. The
owner confirmed normal touch in this cycle. This is not a first-boot or long-idle
validation and does not exclude the reported fault. No continuous adb polling,
new wake lock, input-coordinate trace or PIN logging was enabled for this test.

The installed vendor init contains `write /proc/sys/kernel/printk 1` at boot
completion. Shell cannot read its live value under the user ROM's enforcing
policy. Kernel log buffer is unavailable to shell; live touch counters and
module parameters also return permission denied. Therefore the previous
console-delay fix has not simply disappeared from the installed init file, but
its actual first-wake behavior still needs measurement.

The VMA kernel rebuild retained the earlier FT8719 touch fix, rather than
reverting to the upstream driver. The rebuild receipt records sourceSHA256
`6a7f860a504d49bef9266611f32186a931bde7f380b706e3c9dc53de45433043`,
93 matching imports and expected moduleSHA256
`3614169aa2dad1d2bafb0f43dfdbb99736e21bda4fb7fff874d656b5716a3e8c`.
This is build/audit evidence; live module hashing is denied to shell. Source
includes panel-following, contact release, settle/replay handling and the point
report check. Do not replace a working driver based only on the successful short
cycle, or claim the source proves the intermittent fault is fixed.

Next useful capture: a failing first/long-idle wake with physical Power,
PowerManager and display-stage timestamps, plus scalar touch counter snapshots.
A narrow logger is now implemented in the existing `a6l_dualux` source. It reads
only `a6l_stats` after a visible LCD wake (approximately0.1/0.5/2seconds) on a
separate worker, without a new wake lock or sleep/display-setting change. It
records contact/frame/error/recovery counts, not coordinates or PIN values.
Control signals remain blocked in that worker so the existing main-thread
watchdog/control handlers keep their original role.

The Android daemon compiled successfully (1m57s). A real-daemon host test with
its diagnostic read deliberately blocked still handled the physical Power key
and terminated cleanly; worker control-signal masks were verified. Existing
suspend/watchdog/restart regression also passed with the worker enabled.

A vendor-only image was built and audited against installed00e7eb2c. Exactly
`bin/a6l_dualux` changed among1516records; other bytes/owners/modes/mtimes/xattrs,
libraries, policy, modules, quiet-console init and La Poste configuration match.
Candidate vendorSHA256:
`aa2773409dcdab49404e8dfb873c9f0ad9ce08907cd2ab7267bf726b6aa76c92`.
It is **not installed and is a diagnostic, not a claimed wake fix**. Its actual
counter-file access still needs phone validation. Test/rollback kits use
unchanged-image hardlinks, retain data and change only vendor. Inspect their
stage/transfer receipts before installation. Wait for the owner's Store test
before taking over the phone for a recovery/first-wake test.

## Google registration

The owner confirmed the existing ID remains on Google's registration page.
Only its digest is recorded here:
`6193ce051c65969b3f78c701fea0c204381fbb4a8ac7516e9d2527180fe6c878`.
It matches the Android-ID field in EsimCloudBackupClient logs from9,11and12October.
This establishes historical consistency, not today's authoritative check-in ID.
No different current ID has been observed.

The warning was already reported14October, before the final permanent per-app
switch. Current fingerprint/type/orange boot state and Google package data
locations match the earlier diagnostic records. GMS/Store last update times
remain13October22:03/14:55. There is no evidence here of a Google data reset by
our installation work, but package inodes alone cannot prove an ID never changed.

A disposable non-root/no-network helper used normal READ_GSERVICES permission.
Its query returned one row/two columns for android_id with a null value. Adding
provider visibility did not change the result. The installed GSF APK's manifest
resources resolve to `gsfOwnsProviders=false` and authority
`com.google.android.gms.gservices.provider.do.not.use`. Its legacy implementation
is not the active public provider. A null public result does not establish a
missing or changed authoritative Google check-in ID. No raw ID/account value was
exported by the helper; it was uninstalled after this finding.

The check-in service is not currently running, so its read-only service dump
could not provide an ID comparison. No identity substitution or Play Integrity
workaround was applied to Google apps.

The initial normal `android.server.checkin.CHECKIN` request was blocked before
execution by automatic approval review because it sends device/account metadata
to Google. The owner subsequently **explicitly approved this exchange**. The
request ran15October17:04:09UTC (19:04Paris), completed delivery with result0 and
no permission denial, and fresh Google check-in start/success markers followed
at17:04:10–11UTC. No Google data was cleared or ID deliberately replaced.
Play Store was then stopped/reopened without clearing its data. The owner confirmed that the certification block persisted after that refresh;
a completed check-in alone did not restore Play Store access. No new raw ID was observed in these logs.

The old blanket clear-data instructions in release-prep and merge docs were
corrected. A keep-data flash is not itself evidence that the ID changed. Google
custom-ROM registration is also distinct from certification and Play Integrity.

Official references:
- https://www.google.com/android/uncertified/
- https://support.google.com/googleplay/answer/7165974?hl=en

## Evidence / continuation

Laptop: `~/A6L-usb-20260915/wake-google-20261015/`.
Initial power/input/package dumps remain private there. Redacted wake timeline,
provider-shape results, registered-ID hash comparison and check-in service
metadata are retained. Do not print surrounding raw account logs.
Local artifacts: `firmware/extracted/wake-google-20261015/` contains the helper
source/build receipts, public GSF APK, historical comparison and this status.
No background install/build/test is currently running. No approval request remains pending. The owner's Play Store functionality test
is pending, and wake/touch reproduction is still open.

## Play Store-only reset (22:29 Paris)

The owner reported that the check-in did not remove the block and suggested
clearing Google services/Play storage. A narrower Store-only reset was performed
with `pm clear --user 0 com.android.vending` at20:29:27UTC. It succeeded and the
Store reopened. GMS, GSF and La Poste directory inodes remained unchanged and
no reset command targeted those packages. No installed app was uninstalled by
this step. The owner's new Store search/certification-block test is pending.

Official Google support distinguishes the Store reset (local preferences/terms
may reset) from the broader Play services data clear, which may remove saved
information and require Google-account reauthentication. Broader service/GSF
reset has not been performed. Reference:
https://support.google.com/googleplay/answer/14121800?hl=en-EN .

The installed Play services APK was copied for read-only inspection of the
active Gservices provider implementation. Only program code was copied, not
private account databases. No Google APK/signature/provider/check or ID was
modified. This is to understand the null public query before another ID-reset
proposal, not an attempt to substitute an integrity verdict.

## Authoritative ID comparison (22:42 Paris)

The Store-only reset also failed according to the owner, who explicitly
requested clearing Play Store, Play services and GSF, then registration again
if needed. This does not authorize clearing other apps or the phone.

Recovery userdata was mounted ext4 read-only with noload/nosuid/nodev/noexec.
The active Google database is /data/data/com.google.android.gms/databases/gservices.db.
An attempted temporary database copy was rejected by automatic approval review
because it would include unrelated values; nothing was copied. A safer static
SQLite utility instead opened that one database read-only ON THE PHONE and
selected only `value FROM main WHERE name='android_id'`. It accepts no SQL or
path arguments. No database/journal was exported and no phone database modified.

The current decimal ID does NOT match the owner's registered ID. Its SHA256 is
`1d7b285f44d0781f51359e1daddddd0f8f34c76dd46ae4a2eeeb75bbdc06944a`.
This establishes an actual ID mismatch; historical logs alone had not done so.
It does not establish precisely when/why the ID changed or prove re-registration
alone will resolve the block. The earlier ordinary public query returned null
because current GMS explicitly hides android_id from unapproved callers.

The read-only mount was cleanly unmounted and Android boot requested. Next:
perform the authorized three-package reset, normal check-in and read the new ID
using the same ID-only utility, then register that exact ID. La Poste data/keys
and other apps must remain untouched. Wake diagnostic is still not installed.

Android returned normally (boot3ff03c16, boot_completed=1) and is RUNNING_LOCKED.
The owner was asked to enter the PIN before normal Google startup/reset/check-in
continues. GMS/GSF have NOT yet been reset. No active build/install/background
worker. La Poste and all other apps remain unchanged.

## Authorized three-package reset (22:51 Paris)

After the owner unlocked Android, pm clear --user0 succeeded for exactly
com.android.vending, com.google.android.gms and com.google.android.gsf at
20:51:36–38UTC. No other package was reset. La Poste was not targeted. The
unprivileged inode comparison was unavailable (both stat calls failed), so do
not describe those inode values as a successful preservation check. The exact
command allowlist is the evidence that no La Poste reset was issued.

Play Store reopened20:51:54UTC. The previously approved ordinary Google check-in
broadcast was delivered successfully. Delivery is not yet evidence of server
check-in success or certification. Next: fresh status markers, authoritative
post-reset ID read, then owner registration. No phone wipe or ROM flash.

At20:53UTC adb reboot recovery was requested. Recovery did not enumerate within
about a minute; a subsequent laptop check showed no phone USB entry. No mount,
post-reset ID read or flash occurred. Owner manual recovery requested with USB
unplugged before forced shutdown. Three-package clear succeeded; post-reset
Google ID and Store access remain unverified. No background task is running.

## Post-reset ID verified (23:18 Paris)

Owner restored recovery manually. The fixed SQLite reader ran on the phone,
with userdata ro,noload/nosuid/nodev/noexec, and returned one decimal android_id.
Its SHA256 is 1d7b285f44d0781f51359e1daddddd0f8f34c76dd46ae4a2eeeb75bbdc06944a:
it matches the pre-reset ID and differs from the owner's original registration.
Thus the three-package reset did not produce a different observed ID. No Google
database/journal was copied; the mount was cleanly unmounted and Android boot
requested. No flash or unrelated app reset occurred.

The current decimal ID was supplied privately to the owner for Google's
uncertified-device registration page. Owner registration and subsequent Store
functionality test are pending. Do not claim Store is fixed yet. Wake diagnostic
remains built/staged but not installed; intermittent wake/touch is unresolved.

## Current ID registered; functionality test pending (23:22 Paris)

The owner confirmed registration of the supplied current ID and unlocked Android.
Android is fully booted, RUNNING_UNLOCKED, boot5f603337-72b7-4af7-9bcb-0cbc3413a327.
Play Store was force-stopped/reopened21:22UTC, without another data reset or
Google-services restart. Owner app-search/certification-block test requested.
The authoritative current ID was read after reset in recovery; no additional
ID read is available through the restricted public Android provider. No claim
of a second live ID verification after this boot or successful Store access.

## Registration has not yet restored Store access (23:25 Paris)

Owner reported the certification block still present after current-ID
registration and Store reopen. Normal approved check-in delivered21:23UTC.
On-phone fixed-word log filtering contains multiple `checkin succeeded`/success
markers. The exact-epoch extractor was inconclusive, so this is not proof of
success of that particular latest request. A later timestamp-only extraction
was rejected by automatic approval review; no further broad/account log read
was performed. Public APK helper brmi confirms gservices.db migration from GSF
to GMS; no alternate database or certificate/identity modification proposed.

Waydroid's current primary documentation explicitly says to allow some minutes
for registration to take effect then restart:
https://docs.waydro.id/faq/google-play-certification . This is not a Google SLA
and does not prove delay is the only remaining cause. Google directly directs
custom-ROM owners to registration at:
https://www.google.com/android/uncertified/warningauto . Registration grants
Google-app access for custom-ROM users; it is distinct from manufacturer CTS
certification/Play Integrity. Do not promise the Store certification label will
become certified.

At21:25:43UTC only Store/GMS processes were stopped, ordinary check-in restarted
with include-stopped-packages, then Store reopened. Commands succeeded, no data
clear, no ID replacement, no account removal, no La Poste changes or ROM flash.
Allow propagation then get the owner's final functional Store test. Keep the
confirmed registration intact; avoid repeatedly clearing GSF/GMS.

Focused component after process refresh is Store's
com.google.android.gms.gmscompliance.ui.UncertifiedDeviceActivity. Thus this is
the blocking warning UI, not merely the About-page certification label.
Only public Store APK code was copied (SHA25699e272eb43df794fb96c5c60ca5dfc0b7b96b16465e120b00eda374c559ea272).
Its warning activity displays text/buttons; aple.i launches it. This inspection
did not establish the underlying rejection reason, an exemption refresh API or
a timeout. No Google app/check/verdict/signature was changed. Do not infer a
fresh server denial merely because this activity remains visible.

One normal Android reboot was requested after registration, process refresh
and several minutes, following the restart step in the primary Waydroid guide.
No additional data clear or flash. Await boot/PIN and final Store test before
claiming resolution. If still blocked, propagation remains a hypothesis rather
than a confirmed cause; keep registered ID intact instead of resetting again.

## Reboot and post-registration Store reset did not fix access (23:41 Paris)

Owner unlocked after the normal reboot. Android boot_completed=1,
RUNNING_UNLOCKED, bootc8205006-cb10-4097-bce4-14d693d7227d. Store reopened and
focused metadata again confirmed UncertifiedDeviceActivity.

At21:41:53UTC pm clear --user0 com.android.vending succeeded ONCE after
registration, then Store reopened. GMS/GSF/other apps were not reset. Focused
metadata still reports the blocking activity. Thus retained old Store-local
app data alone is not sufficient to explain the continued block. Current-ID
registration has not yet resolved access after reboot and fresh Store data.

Owner asked to verify the exact supplied decimal ID is present in the Google
page's registered-ID list, rather than only assuming form submission succeeded.
Further read-only public-code inspection targets the compliance check's source
and supported refresh, not any modification/bypass. Do not claim the ID mismatch
was the sole cause or that propagation is proven. No wake logger flash yet.

Owner explicitly checked the registration list and confirmed both original and
current supplied IDs are listed. A failed form submission is therefore ruled
out; stop asking for the same registration or resetting packages repeatedly.

Public Store adlp case6 initializes a bounded asynchronous Gmscore
GmsCompliance API call (wue case9), with a result adapter adgp case12. When the
optional API is absent the library reports GmsCompliance disabled. Our device
has the warning path active. Inspect the normal API result/failure handling to
distinguish a negative compliance result from an API/runtime compatibility
failure before concluding this is only registration propagation. This is code
inspection, not a plan to change/disable the compliance check.

## Owner hypothesis: leftovers from La Poste tests (15–16 October)

The owner linked the onset to the La Poste comparison flashes. This remains a
valid hypothesis; restored files alone cannot exclude a persistent Google policy
trigger or a common-framework regression. A read-only live audit found:

- Fingerprint/user/release-keys/debuggable0/secure1/orange/empty lock-state
  properties match the13October pre-test baseline receipt. API remains37.
- Installed ARM64 libc675b1cba and ARM32 libc2e0b7282 exactly match the clean
  baseline. The temporary property/JNI tracers are not the installed runtime.
- Old a6l_idn_result module absent; common vendor init has no IDN diagnostic hook.
- Framework8f51ae63 matches the intended per-app build. Secure compatibility
  values for GMS, GSF and Store are all absent. Source defaults only the original
  signer La Poste app on; absent Google values return false before certificate
  transformation. La Poste's own absent value selects its intended default.

This audit found no active global property spoof/runtime observer/module or
Google opt-in left behind. It does NOT prove every framework change harmless,
that earlier tests never affected Google persistent/server state, or that the
remaining block is simply propagation. No Google data was cleared in this audit.
Receipts: laposte-leftover-audit-live.json and laposte-leftover-runtime-audit.json.

Public GmsDeviceComplianceChimeraService exposes shouldAllowGmsFunctionality,
provisional/expiry and Gservices uncertified_status/expiry diagnostic fields.
Strict on-phone filtering of common/persistent API service dumps produced no
fields; empty filtered output is not a negative or positive compliance result.
Public cpte code uses the compliance backend and can fall back; negative state
is not simply the warning activity's own cached UI. Further result interpretation
requires the actual response/status, which was not obtained here.

A disposable no-network normal-permission reader requested only the two numeric
Gservices status keys. Its install timed out on Play Protect's consent dialog;
no flags were returned and the helper never installed. Back dismissed the prompt.
The only active shell-owned install session382909176 was created2.13seconds
after staging our sole APK; it was explicitly abandoned successfully. No other
app/session was removed and no verification consent was accepted. A shell-only
console alternative exited137 before emitting status; its temporary file was
removed. Do not describe either route as a successful policy read.

A fixed-path static read-only SQLite reader for ONLY uncertified_status and
uncertified_status_expiration_time_ms is prepared as compliance-readonly. It
requires the existing recovery's ro,noload userdata mount and exports no database,
account, ID or token. It has NOT been run. Use at the next recovery maintenance
opportunity rather than another Google reset. The wake-counter vendor diagnostic
also remains ready but uninstalled. Google access and intermittent wake/touch
remain unresolved; preserve activated La Poste and current Google registration.

## Full change audit requested16October

See [La Poste change audit](laposte-change-audit-20261016.md). The prior selective
live audit was not an audit of all changes. Completed manifest-wide read-only
Git inventory:1,237 Android projects,17 dirty,104 source paths;86 match saved
patch series exactly and18 build/graphics/host/pre-existing compatibility paths
were separately reviewed. Main repo has no new commits after13Octoberede802b;
work is uncommitted.572 experiment-code files inventoried for persistent writes.

Important remaining global changes: CONFIG_ANON_VMA_NAME kernel compatibility
and shared framework/ART code, plus intentional Settings/quiet-console changes.
Google per-app opt-out does not causally clear these global variables. Runtime
tracers/module are absent, and current SELinux precompiled52cd1529 / CIL82675125
match the genuine original user-ROM baseline (historical650de137 was diagnostic,
not the current policy). Independent GMS26.11.36->26.39.33 update13Oct22:03 also
confirmed. Original full wipe13Oct precedes the La Poste tests and old registered
ID evidence, so ID change need not have been caused by our test flashes.

Morning16October, without resets, Store still presents the blocking activity.
Root cause unproven. No flash/Google reset/source change during the audit; only
an explicit Store-open check. Controlled comparison or actual compliance state
is needed; do not claim an active leftover found or regression excluded.

## Original signed-ROM comparison, 16 October

The owner requested removal of all post-baseline variables before reintroducing
needed fixes separately. Verified keep-data comparison/return kits were staged
from existing signed images; no rebuild and no partition backups. The active
Settings update was saved/hash-verified and reverted with keep-data. Original
matched boot/vendor/system are being flashed with the hash-only coordinator.
The baseline temporarily lacks La Poste compatibility; activation data is kept.

The previously prepared compliance reader has now run successfully in recovery
on ro,noload userdata. It returned status 1 and expiry 1798579324000 (29 December
2026). Exact labeled-ID digest also confirms the currently registered ID is
unchanged. Thus a retained policy decision is a concrete confounder; an immediate
baseline failure alone cannot exclude persistent/backend state. Do not alter
that verdict or describe its expiry as proof of an immutable block until then.
No Google reset, Google-package downgrade, ID replacement or certificate change
was made in this comparison.

The baseline normal check-in broadcast completed, followed by a Store process
restart without a data reset. Store still showed UncertifiedDeviceActivity.
Delivery alone is not proof of a fresh successful server decision. Comparison
complete; no background tester or further flash running. Original baseline
remains installed for the next Google investigation; La Poste return kit saved.

Owner subsequently reported manually wiping Google data/cache and requested the
current ID. Recovery reconnected after a slow USB startup. The same fixed-field
reader on ro,noload userdata verified the current ID digest remains 1d7b285f;
it matches the already registered current ID. No further reset/flash was done
by the agent. Userdata unmounted and Android boot requested after the read.

Owner requested restoring latest fixes after noting Google account not signed in.
Latest booted338859/system4a2753bb/vendor00e7eb2c restored via hash-only no-wipe
updater; readback/protected invariants PASS. Exact Settings update d5c04705 also
reinstalled/verified; owner unlocked, App info opens, returned Home. No Google
reset/account action during restoration. Missing sign-in hypothesis and Store
outcome await owner test. No background task or pending reboot.

## Latest owner result and source cleanup

The owner reports continued failure after the latest restoration and attempted
Google sign-in. Missing sign-in is not a confirmed explanation or fix. Latest
ROM remains installed; no new phone/account action was taken during cleanup.

Prepared, uninstalled wake-counter source was converted into an opt-in patch
under eink/switcher/experiments/wake-touch-counters, with an isolated runner.
Production daemon is restored to its installed baseline. Unbuilt Jelly work was
moved from automatic android/patches to android/experiments/jelly-custom-scheme.
The current handoff supersedes the archived overlapping daily updates. The
kernel VMA API option is now in the maintained Android config fragment; future
kernel rebuilds must also rebuild all matching modules. No new image was built
or installed by this source cleanup.
