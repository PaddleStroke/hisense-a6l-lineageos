# Intermittent two-press LCD wake — 16 October 2026

**Current finding:** the captured two-press sequence is explained by an awake,
zero-brightness LCD, not a discarded Power interrupt. The leftover debug setting
`stay_on_while_plugged_in=15` prevented automatic sleep. At manual brightness
0.014550098, Android's default DIM subtraction of 0.04 produced brightness 0.
The first press then slept the already-awake phone; the second woke it.
Normal automatic sleep has been restored persistently (`15 -> 0`, read back).
The owner subsequently confirmed that a debug setting had disabled normal locking/sleep.
This closes the captured two-press report as a debugging-configuration effect;
no lost Power event or kernel wake failure was found. The targeted three-float
brightness candidate was **cancelled, never installed**, and its production
source changes withdrawn. Historical build details below are not deployment instructions.
**Cleanup is complete:** `rom-r7c-wake-power-diag-revert-20261016` restored
normal booted338859/vendor4ddfbd57 with the touch fix retained. Readback and
protected-region checks passed. Android completed boot at20:36UTC; Stay Awake0.
No collector or updater is running. See the final cleanup receipt below.
Details and exact failed-capture timeline are below. Earlier uncertainty in this
document records the investigation before that decisive sample.

## Evidence before diagnostics

The reviewed charger-mode touch update is installed (vendor4ddfbd57, booted338859).
The owner reports reliable USB-connected taps/swipes and reliable touch after
approximately 20 minutes asleep. That wake required two Power presses. USB
returned and boot ID2ad6ecdd-e80d-4e71-98a5-4f3a0e557774 remained unchanged.
A subsequent owner-controlled single-press test after roughly seven minutes
asleep woke normally. The owner then deliberately put it back to sleep and woke
it again; the temporary lack of USB during that interval was not a crash.

At this earlier investigation stage, two-press wake was not yet causally explained (superseded by the finding above).
The touch improvement must not be reported as a Power-button fix.

The existing `a6l_dualux` / PowerManager / display logs show only one down/up
pair reaching userspace per recorded wake. They do not establish where the
first unsuccessful press was lost. Consumed wake events are often short-press
replays: down/up arrive almost together after resume. Android's Power action is
ordinary sleep, with multi-press Power actions disabled. On the LCD, dualux does
not grab the physical Power button. The PMIC driver already includes upstream
missed-press simulation; simply adding that existing fix again cannot help.

Source inspection found hypotheses, not phone measurements: software debounce
uses CLOCK_MONOTONIC (stopped during suspend), and input-core suspend releases
keys independently of the PMIC driver's `last_status`. Neither is proven to
cause the owner's observed failure. Do not claim missing wake locks, debounce,
stale state, USB or logging as the confirmed cause without a failed-press trace.

## Targeted diagnostic capture

An isolated diagnostic image is prepared. It changes no button, debounce,
wakeup, charger or display decisions. Its purpose is to record the first failed
press at the kernel boundary rather than add more undirected wake comparisons.

- PM8941 driver: an A6L/KEY_POWER-only read-only sysfs snapshot with counters and
  a 16-entry IRQ ring. Each entry records boottime/monotonic time, debounce
  deadline, raw register status or read error, cached/input key state, and
  whether a synthetic short press was selected. Suspend/resume counts and
  `enable_irq_wake`/`disable_irq_wake` return codes are included. No printk in
  IRQ handling, register writes, touch coordinates or PIN/keypad events.
- Diagnostic dualux copy: its separate worker reads those snapshots and existing
  scalar touch/charger counters after LCD wake, then writes narrowly tagged
  logcat rows. Physical Power/e-ink events additionally include kernel event
  time and grab/awake/screen state. A blocked read cannot block the key loop.
  Existing SELinux policy is retained; no release-shell access was granted.
  In this first diagnostic binary the physical-event field is named
  `event_mono_us`, but the daemon's evdev fd uses the default CLOCK_REALTIME.
  Treat that field as realtime, not monotonic; the kernel IRQ ring explicitly
  records both boottime and monotonic time correctly. Do not infer a latency
  from subtracting that mislabeled field from `handled_mono_ms`.
- The worker takes no wake lock and does not poll while the phone sleeps.
  Its three post-wake samples run after cumulative100/500/2000ms delays.

Reproducible opt-in patches and host tests are maintained under
`device/hisense/a6l/eink/switcher/experiments/wake-power/`; the maintained
runner also passed from the untouched checksum-pinned kernel source.

Production source and Android/kernel build outputs are untouched: private
kernel overlays and an isolated two-object Android compilation were used.
Diagnostic sources, scripts, receipts and tests are retained locally under
`firmware/extracted/wake-two-press-20261016/` and
`/home/a6l/wake-two-press-20261016/` in WSL. Selected phone logs are under laptop
`~/A6L-usb-20260915/wake-two-press-20261016/`.

Checks passed:

- 5,000 real IRQ-function comparisons under ASan/UBSan: diagnostic and original
  driver produce identical decisions/events for normal, debounced, failed-read,
  replayed-short-press and stale-input-state cases.
- 200 switch-state-machine checks; blocked-read/main-thread-signals/shutdown test;
  multi-line IRQ ring and charger-counter logging test.
- Offline QEMU boot:13 compatibility assertions and134 module checks,132 loaded
  plus two expected no-hardware results. This does not test real PMIC wake.
- Kernel configuration and every exported module CRC unchanged; same release
  `7.2.3-a6l-probe+` and exact installed RAM disk, DTB and command line retained.
- 1,516 vendor records compared: only `bin/a6l_dualux` changes. The reviewed touch
  module a5cf9191 and all other files, metadata, policy and apps are retained.

| Diagnostic artifact | SHA-256 |
|---|---|
| kernel Image |13338a321097c722d9161c4ba8c3ac72dc000cb43f9a158c33963f6f6f53f31d|
| boot |890a0afc4a1425e306708101ecf7402c6bd3daacab6e5d3943807ddff2aa40ea|
| vendor |0327f57e740215e316b91325948cbca3c1f69577255bca4db5276afd8273baca|
| diagnostic dualux |38ccc3dcc0d65f5154099f10deabca0afa91a94483c214dd092ad81f9a1d6b00|

The no-wipe kits `rom-r7c-wake-power-diag-20261016` and
`rom-r7c-wake-power-diag-revert-20261016` are stage/checksum/dry-run verified on
the laptop. Revert returns to booted338859/vendor4ddfbd57, retaining the touch
update. Installation uses the standard coordinator with `--backup-policy
hash-only`; no large development-image backup is needed.

Diagnostic installation passed boot/vendor readback and protected-region checks
at 13:20 UTC. Android boot 5bdec573-53a9-4314-8960-21d7b7647060 completed, owner
unlocked, user/release-keys/orange/debuggable0/Enforcing retained. Both new PMIC
and existing touch counters were readable by the worker at startup. The initial
snapshot reports 15,625 us debounce, zero PMIC IRQs/errors, and no suspend cycles.
The bounded 15-minute laptop collector (PID1003824) has exited; a stop marker
was also placed. No host collector/tester remains active. The owner's eventual
wake was collected directly before log rotation. No wake fix has been applied.

## First recorded diagnostic wake: healthy

The owner reports a normal first-press wake. The IRQ ring measures 2619.924 s
between the lock release and wake press (about 43 min 40 s). Boot ID is unchanged.
There are exactly four IRQ records: lock down/up, then wake down/up; raw status
is 1/0, with no synthetic press, debounce rejection, cached/input-state mismatch
or register-read error. There are 54 suspend callbacks and 54 resume callbacks; the
last IRQ wake enable/disable return codes are 0. Android reports 591 ms screen-on.
The wake debounce deadline was 159136617 us and the wake IRQ monotonic time was
353092297 us, so this wake was well outside the debounce window. These healthy
measurements do not exclude an intermittent failure on another wake.

Touch snapshots confirm charger mode: sample 1 after wake still has
`chg=1 chg_applied=0`; sample 2 has `chg=1 chg_applied=1 chg_writes=2 chg_errors=0`,
and sample 3 retains that state. The firmware accepts the charger register and
the driver successfully reapplies it after LCD wake. This complements the
owner's physical touch pass; it does not prove every missed-touch case is fixed.

Selected trace and analysis: local ignored
`firmware/extracted/wake-two-press-20261016/diagnostic-first-wake-{result,analysis}.json`
and the matching laptop folder. The diagnostic image is left installed for a
real recurrence during ordinary use; no additional blind change or flash was
made after this successful comparison. On a failed first press, wait 10 seconds
and record that observation; then one second press can wake the device so the ring is collected.
Do not reboot before collecting it. Compare which IRQs were recorded, whether
debounce/errors/state suppressed one, and when InputReader/PowerManager saw the
event. Remove the temporary diagnostics after a targeted fix is established.

## Captured two-press sequence: zero-brightness DIM while awake

The owner reported two presses after leaving the phone for over an hour. The
same boot remained active and USB returned. The driver ring retains every
Power edge since boot, with zero debounce rejections, register errors or key
state discrepancies. The decisive display/PowerManager history (Paris time):

- 16:07:28: previous successful first-press wake; manual brightness 0.014550098.
- 16:08:25: policy changes to DIM and brightness becomes **0**, while display
  state stays ON and Android stays Awake. Stay Awake is enabled on USB.
- 17:30:03: IRQ5/6 records the first recent down/up pair. Dualux is `awake=1`,
  `screen=0` (LCD), `grabbed=0`. PowerManager says **Going to sleep**.
- 17:30:06: IRQ7/8 records the second pair. PowerManager says **Waking up**;
  screen-on takes 594 ms. Both presses worked according to the logical state.

The phone did not actually enter system suspend during that hour-long black
interval: monotonic and boottime advance together between the two recorded
wakes. This matches the display history and PowerManager's keep-awake state.

Live `dumpsys display` independently reproduces policy=DIM, brightness0,
display ON; `dumpsys power` shows Awake and `mStayOn=true`. The same source
formula in Android 17 `DisplayDimModifier` is:

```text
max(min(currentBrightness - minimumDimAmount, dimBrightness), 0)
max(min(0.014550098 - 0.04, 0.05), 0) = 0
```

The A6L overlay copied old integer brightness values but did not override the
modern float DIM resources. Its old comment incorrectly said all float variants
default to -2; DIM actually defaults to 0.05 and minimum subtraction to 0.04.

Evidence: laptop/local ignored `failed-first-wake-20261016T153105Z.json`,
`after-two-press-display-state.json`, `restore-normal-auto-sleep.json`.

## Automatic-sleep correction and cancelled brightness experiment

The immediate persistent correction is applied: `stay_on_while_plugged_in=0`.
This removes the old debugging setting and restores the owner's normal 60-second
automatic sleep. A normal first-press wake after this change is pending owner
confirmation; do not silently re-enable Stay Awake during the acceptance test.

The following brightness experiment was built before the owner clarified the debug
configuration, then **cancelled without installation**. The three resources were
removed again from production source (commit30cb366). Retain this section only
as historical build evidence; do not deploy its kits.

The experiment changed three float resources:

- minimum brightness 0.000006;
- DIM brightness 0.000006;
- minimum additional DIM subtraction 0.0.

For the A6L's unknown-scale/passthrough 4095-step WLED, the deployed compositor's
HLG conversion maps that nonzero floor to 17 backlight steps, close to stock's
1/255 minimum. DIM never becomes brighter than the user's BRIGHT setting and
does not subtract low brightness down to 0. OFF continues through Android's
separate screen-off path; no Power/input/suspend algorithm is changed.

Only the small auto-generated vendor framework-overlay APK was rebuilt. Its
deployed unsigned entries exactly matched retained product output before the
change. The final APK resource audit changes exactly those three floats; every
other resource and the binary manifest are unchanged. Release certificate
matches the deployed APK, and signature verification passes. Existing overlay
checks: 47 pass. Their obsolete blanket-`cp` staging assertion was updated to
the existing `sync-rom-inputs.py` command; staging behavior itself is unchanged.

Cancelled, uninstalled candidate:

| Artifact | SHA-256 |
|---|---|
| normal boot restored |ed33885970bafa8122a57361056aa797a28ea38ca1447c69e4e893eae55ce524|
| vendor with corrected DIM overlay |f91e405efc09526e88d41cd9490cfae65330378323d7524e4029e0395db8f4a4|
| corrected overlay APK |53b7a4afa88d398ad4c0fd5aca066915798aace9d0de946c0c792aad5f532223|

Compared with normal touch vendor4ddfbd57, a 1,516-record audit changes only
`overlay/framework-res__lineage_gsi_a6l__auto_generated_rro_vendor.apk`.
The final installer also restores the normal kernel and production dualux,
removing the temporary diagnostics. Touch module a5cf9191, all other modules,
system/DTBO, SELinux, release keys and app/account data are retained.

Laptop kits `rom-r7c-dim-wake-20261016` and `rom-r7c-dim-wake-revert-20261016`
pass checksums, stage verification and dry runs. The candidate predecessor is
the installed diagnostic boot890a0afc/vendor0327f57e. Revert restores normal
booted338859/vendor4ddfbd57 while retaining the touch fix. Use the guarded
coordinator with hash-only backup, no wipe. These kits were **never flashed and are cancelled**. Diagnostic removal uses the
separate `rom-r7c-wake-power-diag-revert-20261016` kit, which restores the exact
normal kernel/logger with the reviewed touch fix and no brightness-resource change.


## Final diagnostic cleanup — 16 October20:36UTC

The owner woke the spare and USB returned. The guarded hash-only updater
completed session `capture-rom-update-update-20261016T203301Z` with worker_exit0,
services_restored=true, readback_verified=true, invariants_unchanged=true, no error.
Only boot and vendor were written; system and DTBO were unchanged and skipped.
No userdata wipe, account/app reset, or partition backup was performed.

Normal booted338859 and vendor4ddfbd57 remove the temporary PMIC diagnostic
counters and diagnostic dualux worker while retaining touch module a5cf9191.
Android booted successfully as user/release-keys/API37/orange/debuggable0/Enforcing,
boot ID `4162e831-d05a-4234-b147-2c2b052f810c`; `stay_on_while_plugged_in=0` was read back.
The release-shell denial reading `/vendor/bin/a6l_dualux` was left intact;
removal is established by complete boot/vendor readback, not by relaxing policy.
No app launch or unlock test was required for this cleanup. Normal automatic
sleep is enabled; no collector, updater or other background test is running.

Small receipts are stored locally under ignored
`firmware/extracted/wake-two-press-20261016/diagnostics-removal-receipt.json`
and `diagnostics-removal-android-verification.json`, also in the matching laptop
folder. Cancelled DIM installers remain historical artifacts, not deployment targets.
