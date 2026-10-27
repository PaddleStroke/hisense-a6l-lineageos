# GitHub issue review — 27 October 2026

Reviewed all three open issues and their comments (none at review time).
Source fixes were pushed to `main` as commit74b64d2 at the owner's request.
This is not an updated binary release or remote hardware acceptance. No phone
was flashed and no user data was changed. The issues remain open pending feedback.

Follow-ups posted at the owner's request:
- [#1 installation details / vbmeta source](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/1#issuecomment-6436712050)
- [#2 modem diagnostics and retest](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/2#issuecomment-6436711202)
- [#3 haptic fix and cold-boot retest](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/3#issuecomment-6436707439)

Each bug follow-up makes clear that the downloadable October13 images have not
changed and asks whether the reporter can build source or needs a test image.

## #1 Windows 11 installation report

[Issue #1](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/1) reports
success on a second HLTE730T. No distinct new defect needs a code fix. README
now records the community A9 fastboot, USB2 hub and sparse chunking report.
Its vbmeta image source/hash are unknown; the release provides no vbmeta image.
Do not turn an unverified extra vbmeta write into a general installation step.
The reported first-install wipe must not be used for ordinary keep-data updates.
The Windows registry workaround remains attributed to the report, not independently tested.

## #2 Radio startup on a rootless user build

[Issue #2](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/2) reports
an unset `persist.vendor.a6l.radio` and stopped `a6l_radio` with a Rakuten Japan SIM.

The exact retained release vendor image matches the published SHA-256:
`339693b67f51a02c2ba15e7e03c7abf88b9810dafe3df6dc5a11a4bfbb0f228d`.
Read-only inspection finds **`persist.vendor.a6l.radio=1` in `/vendor/build.prop`**,
matching maintained source. This release was not built radio-off. The reported
unset runtime property is inconsistent with that default; its cause is not yet
established on the reporter's phone. Older RF-gate comments were stale and are corrected.

`a6l_radio` is a one-shot startup script. Its `init.svc.a6l_radio=stopped` state
is expected after it finishes, including success; it is not the modem's current
state. `vendor.a6l.radio.state` reports the outcome (`up`, `up:wifi-degraded`,
`disabled`, `failed:<reason>`, etc.). Likewise, registration on a new carrier
is a separate question from successful modem startup.

A defensive boot change fills an **absent/empty** enable property with1 in the
existing vendor `post-fs-data` action, after `load_persist_props`. It preserves
an explicit persisted0. Android init's `do_load_persist_props()` waits for
`ro.persistent_properties.ready=true`; its `ExpandProps()` implements the
`${persist.vendor.a6l.radio:-1}` empty-value fallback. Existing enforcing policy
already allows vendor_init to read/write this property. The change needs no
shell root, broad new property permissions or app privileges.

This does not bypass failed IPA/remoteproc/daemon prerequisites, restart a
crashed modem, overwrite EFS, or change carrier configuration. Standard Android
SIM/airplane-mode controls remain the normal radio UI. This is a startup default,
not a new Settings switch for stopping all modem companion services.

For a diagnostic follow-up, these commands require only authorized adb, no root
(use `adb -s <your-serial>` if multiple phones are connected):

```sh
adb shell getprop ro.vendor.a6l.rom.build
adb shell getprop persist.vendor.a6l.radio
adb shell getprop vendor.a6l.radio.state
adb shell getprop init.svc.a6l_radio
adb shell getprop init.svc.vendor.rmtfs
adb shell getprop init.svc.vendor.tqftpserv
adb shell getprop init.svc.vendor.diag_router
adb shell 'grep "^persist.vendor.a6l.radio=" /vendor/build.prop /vendor/etc/build.prop 2>/dev/null'
```

A stopped one-shot alone cannot justify closing this issue as fixed. The remote
unit still needs a runtime check of the reported unset property and, separately,
SIM registration/data/call testing. Avoid publishing IMEI/IMSI/ICCID, phone
numbers, PINs or unredacted broad telephony dumps in an issue.

## #3 Touch and keyboard haptics

[Issue #3](https://github.com/PaddleStroke/hisense-a6l-lineageos/issues/3) correctly
identifies the contradictory cached effect list and rejected `perform()` calls.
The GPIO motor's LED `on/off` path works, including charger feedback.

The exact shipped `vendor.qti.hardware.vibratorOL.impl.so` has SHA-256
`9890a053cd10f99d46b5e8ce4a912b6cc9124407d07cf4afa9abe714138d1ecd`.
Disassembly confirms the same getter behavior as current QTI source: if no LED
backend has been detected, it reports six FF effects **without checking whether
an FF effects backend exists**. Initially the misc module group has not loaded
the A6L GPIO motor. The HAL reports CAP_ON_CALLBACK only but still lists the six
effects. Android caches this information. The existing misc-complete restart
then discovers the LED motor; `perform()` correctly rejects prebaked effects.
Restarting the HAL does not itself replace the framework's cached VibratorInfo.
This startup sequence reproduces the inconsistency described by the reporter;
its exact boot timing still needs confirmation on that unit.

The maintained patch
`device/hisense/a6l/rom/android/patches/vendor/qcom/opensource/vibrator/0001-gpio-haptics-fallback.patch`
returns an explicitly empty effect list for LED or absent-FF-effects backends.
Real FF backends keep their existing six/ten effect lists. An output vector is
cleared rather than accidentally retaining earlier values.

Android's existing `PrebakedFallbackAdapter` replaces unsupported effects with
stock fallback waveforms when the AIDL-only path is enabled; the older
`PerformPrebakedVibratorStep` also retains its fallback path. This uses the
working timed LED on/off motor path. No arbitrary pulse lengths, fake amplitude
control, new kernel driver, or framework exception suppression were introduced.

The patch sits in the existing Android project patch tree, so
`tools/rom-v2-pipeline.sh` prep applies it idempotently. The same patch must be
applied when doing a targeted build without prep. Do not run full prep merely to
rebuild this one library; it stages many unrelated historical build inputs.

The existing GPIO/LED host test now extracts the **actual** production effect
getter as well as the LED methods. New cases cover pre-probe enumeration,
empty cached effects across service restart, reused vectors and unchanged real
FF/offload behavior. It fails five assertions on the unpatched source and passes
with the patch under ASan/UBSan, together with the existing motor cancellation,
15-second cap, suspend/resume, and removal checks.

Only `vendor.qti.hardware.vibratorOL.impl.so` was cross-built through the existing
five-step Ninja dependency chain (one compile, link, strip, copy, install).
Built library SHA-256:
`794a4eb8ee26d62ae379ea45e883dc99aa562dca570dca35cc7227b48f891908`.
It is a local build artifact, **not included in a newly published or flashed ROM**.
Physical keyboard/touch haptics after a cold boot still need acceptance.

## Validation and delivery state

- GPIO/LED and effect getter: 69 checks pass under ASan/UBSan; the regression
  fails five assertions on the original source and none after the patch.
- Existing radio-start suite: 103 checks pass, including disabled-radio,
  prerequisite failure and no-double-start cases.
- Android `host_init_verifier`: accepts the changed init script.
- Targeted arm64 vibrator library build: all five steps pass.
- The broader historical ROM static suite is **not green**: 100 checks pass and
  14 fail, identically on unchanged HEAD and these changes. Thirteen concern
  old debug boot-log simulations, one the obsolete log_buf_len=4M expectation.
  This issue fix does not repair those unrelated test failures. Baseline logs
  are saved alongside the changed-source run for comparison.


Private logs and the built library are in WSL
`/home/a6l/github-issues-20261027/`; compact copies are retained under ignored
`firmware/extracted/github-issues-20261027/` in the workspace.

No kernel/system rebuild or flash was needed for source validation. The radio
init change and new vibrator library require a vendor-image update before they
affect a phone. Keep the current normal kernel, touch fix, app compatibility,
release signatures, SELinux and app/account data when packaging that update.
Do not close the remote issues merely because host tests or compilation pass.
