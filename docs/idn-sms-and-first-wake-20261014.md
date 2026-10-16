# La Poste after SMS and first-wake delay — 14 October 2026

The startup-only comparison let the user reach setup. Setup did **not** complete:
the SDK later terminated the main app during security-token creation. The saved
browser error also exposes a separate Jelly redirect bug.

Evidence is under
`firmware/extracted/idn-integrity-pass-20261014/laptop-evidence/idn-sms-error-20261014T125526Z`.
`findings-redacted.json` contains the shareable interpretation. Raw logs and the
requested screenshot include OAuth callback parameters; do not reproduce their
values in reports, web searches, test commands or tracked files. No saved code
was replayed. This investigation did not reboot, relaunch or modify the phone.

## SMS return and later termination

- Screenshot `screenshot-2.png` is the user's copied error text in Google:
  `net::ERR_UNKNOWN_URL_SCHEME` for a `laposteidn://loginrepair/success` callback.
- A dummy URL resolves uniquely to La Poste's `OAuthCodeEntrypoint`. Real logs
  prove Jelly delivered the callback at 14:48:52 Paris time. The app reached its
  pairing flow. There is no basis to label this an invalid SMS or server rejection.
- At 14:49:44 the original process PID3616 crashed on Thread-13/TID9759 in the SDK
  fatal routine at native PC182ca0. Managed frames lead through `a94.w`,
  `util.a.y.bo.ma.createToken`, `util.a.y.av.mb.DEPResponse`, and the SDK's
  termination wrapper. Public APK code in that method performs diagnostic query3
  and calls `rd.Env()` / `onDeviceIntegrityFailed()` when it rejects the result.
- This is the same type of SDK device-integrity gate encountered at startup, now
  reached during token provisioning. Its actual later result bytes were **not**
  observed: the one-shot observer had already unregistered after the startup hit.
  Do not reuse the startup encoded values as a purported pairing measurement.
- Subsequent callback launch and ordinary launch also crash at the original
  startup gate, as expected with the one-shot override disarmed. Android itself
  remains on boot32600b6f; this is not a phone reboot or loss of user credentials.

The next comparison must cover the relevant worker thread and later queries;
simply increasing the initial waiting timeout or changing browsers cannot cover
the token-provisioning failure. Do not describe the existing test as a permanent
fix or claim account activation succeeded. Preserve the signed APK and app data,
global orange state and KeyMint inputs. Underlying native rejection is still
unknown; bootloader, root and Play Integrity causality are not established.

## Jelly redirect fix prepared

The actual tree's `WebClient.shouldOverrideUrlLoading()` calls
`startActivityForUrl()` successfully, then requires `!request.isRedirect` to
return true. For an app-only HTTP redirect this both launches the handler and
returns false, allowing WebView to try loading the unsupported scheme too.

Prepared patch:
`device/hisense/a6l/rom/android/patches/packages/apps/Jelly/0001-consume-custom-scheme-redirect.patch`.
It also returns true for a successfully dispatched non-WebView scheme redirect;
the existing treatment of ordinary web redirects is preserved. Existing generic
ROM patch preparation picks up the project directory. `git apply --check` passes
against the actual Jelly tree. The browser APK has **not** been compiled or
installed; current Jelly checkout uses Gradle and has no root Android.bp. Resolve
the actual ROM browser build recipe before claiming a new APK is included.

Android's official callback documentation describes this return-to-app flow:
https://developer.chrome.com/docs/android/custom-tabs/guide-auth-tab . The local
browser source and actual callback activity logs establish this specific bug.
Installing a Custom Tabs browser could be a comparison, but does not address the
proven SDK token-creation termination.

## First wake after every reboot

User reports roughly ten seconds for the first wake, with later wakes normal,
since the signed user ROM. Earlier attended testing measured about 7.2 seconds
of console resume delay; setting console verbosity to1 made wake immediate.
That write lives in `rom/debug/init.a6l.bootlog-debug.rc`, installed only in
userdebug/eng by `rom/debug/bootlog.mk`. The actual user ROM's common vendor init
contains no corresponding console-verbosity write. Its release cmdline retains
the verbose boot console. This is a strong regression explanation, **not yet a
new physical timing measurement**. The enforcing shell cannot read live printk
or the console parameters; permission-denied receipts are retained.

The source fix moves `write /proc/sys/kernel/printk 1` into common
`rom/init/init.qcom.rc` at boot completion, removing the redundant debug-only
copy. This controls console output, retains kernel-ring records, and uses the
existing vendor_init write permission for `proc_a6l_printk`. No shell permission
or root access is added.

A vendor-only candidate has already been built without an Android rebuild:

- WSL `/home/a6l/idn-sms-followup-20261014/vendor-quiet.erofs`.
- SHA256 `2f8e389fa74ce7b6efdfa82ca1b67e691a8d476bf2b53a3c4d8324904b1791bb`.
- Existing installed diagnostic vendorf03ed88a is its exact baseline.
- Audit checks1517 records: only `etc/init/hw/init.qcom.rc` changes; modes,
  owners, labels, policy, modules and every other file are preserved.
- New init action passes host_init_verifier syntax validation; image mount
  cleanup passes. Receipts/build script are in
  `firmware/extracted/idn-sms-followup-20261014`.

**Not installed, not physically validated.** It still contains the unchanged
one-shot startup module and does not fix pairing. Bundle the runtime-check
comparison before the next changed-partition-only, keep-data, hash-only install
to avoid another unnecessary flash cycle. Then measure the first wake after a
fresh boot and compare later wakes.
