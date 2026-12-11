# Late/noirq PM callback-prefix diagnostic: compiled and packaged, not flashed

Default-off extension of the installed ordinary-prefix diagnostic kernel (boot `d1ecec46…`, Image `5acabc3b…`). It is a diagnostic unwind trial, not a suspend fix. Nothing here touched the phone, adb/fastboot, the laptop, SSH or any flashing tool.

| Artifact | SHA256 |
|---|---|
| `boot-pm-late-noirq.img` (64 MiB, flash candidate) | `7bb0aa8147da8a1e0dfafad09fcab49fc86739002eb40a03aaccd9b8d09b21fb` |
| `Image` (30,648,832 B) | `1bb823c8c05bb715f4c86ccc7f35809622f295ff531a3ccf93995106fdcb21b9` |
| `late-noirq-prefix.patch` (delta over the installed prefix source) | `37bf48fdb879d66b18fe47005dd4d42e199b658ca34a83bddf75b5fa8b2f8c05` |
| installed boot it replaces | `d1ecec46e10d1bf072f3ac91192e1b01cefe7d4354d4eaa4877a8fa84e75c33f` |

All file hashes are in `SHA256SUMS`.

## Why

After camera video recording, `pm_test=devices` returns but `pm_test=platform` hard-hangs within seconds. Without video, `platform` passes. `platform` adds `dpm_suspend_late`, `s2idle prepare`, `dpm_suspend_noirq`, `s2idle prepare_late`, a 5 s wait with all devices noirq-suspended, and the matching resumes. This kernel walks the late and noirq callbacks one prefix at a time.

## Contract

A new root-only (0600) one-shot parameter is added: `/sys/module/suspend/parameters/a6l_prefix_late_noirq`. It defaults to -1 (off) and accepts -1..2048. It shares the existing setter, which checks bounds, returns EBUSY while `system_transition_mutex` is held, and now writes through `kp->arg`.

* **Arming.** `enter_state` reads the parameter right after it takes the mutex, as the ordinary parameter already does. An armed value is consumed together with `a6l_prefix_callbacks` (both become -1). The trial is accepted only if all of these hold: state s2idle, `pm_test_level == TEST_PLATFORM`, compatible `hisense,hlte730t`, and `a6l_prefix_callbacks == -1`. Otherwise the kernel prints `A6L_PM_LN refused: …` and the write returns EINVAL. If the parameter is -1, the existing ordinary path runs unchanged. The host fixture shows the transcript is byte-identical to the installed source (see below).
* **What is counted.** Non-null `suspend_late` callbacks are counted first, then non-null `suspend_noirq` callbacks, as one ordinal sequence 1..T (T = L + M). Counting happens in `dpm_run_callback`, under the phase markers set in `dpm_suspend_late` and `dpm_noirq_suspend_devices`. Before callback N+1 runs, the kernel logs `boundary before` and returns -ECANCELED instead of calling it. The existing error unwind then runs: `dpm_resume_early` (late case), or `dpm_resume_noirq` → `s2idle restore` → `dpm_resume_early` (noirq case), then the ordinary resume and complete.
* **Limit beyond all callbacks** (N ≥ T, e.g. 2048). Every late and noirq callback runs, then `after-all` is logged and the noirq phase returns -ECANCELED. So an armed trial **never** reaches `s2idle prepare_late`, the `pm_test` wait or `s2idle_loop`.
* **Errors and skips.** A native callback error keeps its own errno, and a counted callback that returned an error still counts as attempted. A wakeup during late gives -EBUSY (inconclusive). Null callbacks, syscore, direct-complete and smart-suspend skips are not counted. The layer and symbol identify the top-level wrapper actually selected (for example `genpd_suspend_noirq`).
* **Synchronous dispatch.** As in the existing design, `is_async` and `dpm_wait` treat dispatch as synchronous for the whole armed trial, including the ordinary phase. `pm_async_enabled` is never written. In late/noirq mode the ordinary-phase callbacks are neither logged nor counted, and that phase finishes natively.
* **Resume records.** `resume_noirq` and `resume_early` callbacks get paired before/after records with their own ordinal sequence. They are never gated.
* **Logging.** All records are normal `pr_info` (console verbosity unchanged; cmdline `loglevel=6 log_buf_len=4M`). Device names are capped at 96 characters and layers at 32. Printing stops after ordinal 2048 in each direction. The kernel's own `late/noirq suspend of devices failed` and `failed to suspend …: error -125` messages also appear, and `/sys/power/suspend_stats` records the boundary device as failed with -125. This is expected.

## Attended trial contract (for the parent)

Preconditions:

* Boot `boot-pm-late-noirq.img` in place of `d1ecec46` (boot partition only).
* `uname -r` reports `7.2.3-a6l-probe+`.
* Both parameters exist, are root 0600, and read `-1`:
  * `/sys/module/suspend/parameters/a6l_prefix_callbacks`
  * `/sys/module/suspend/parameters/a6l_prefix_late_noirq`
* `/sys/power/mem_sleep` shows `[s2idle]`.

One trial, as root:

```sh
echo platform > /sys/power/pm_test
echo -1 > /sys/module/suspend/parameters/a6l_prefix_callbacks      # must be off
echo N  > /sys/module/suspend/parameters/a6l_prefix_late_noirq     # 0..2048
echo mem > /sys/power/state       # expected: write fails with ECANCELED ("Operation canceled")
echo none > /sys/power/pm_test
cat /sys/module/suspend/parameters/a6l_prefix_late_noirq           # expect -1 (consumed)
dmesg | grep -E 'A6L_PM_LN|suspend of devices failed|failed to suspend|PM: suspend (entry|exit)'
```

If the attempt is rejected before the mutex is taken, the trial has not started and the arm is **retained**. This covers EBUSY from a concurrent transition, EAGAIN for test level core/cpus, and EINVAL from an invalid state. In that case run `echo -1 > …/a6l_prefix_late_noirq` explicitly.

Expected markers in order, for a returned trial (all prefixed `PM: `):

1. `A6L_PM_LN begin limit=N effective_async=0 underlying_async=<0|1>`
2. For k = 1..min(N,T): `A6L_PM_LN before phase=<late|noirq> ordinal=k device=<dev> layer=<late …|noirq …> callback=<sym>`, immediately followed by `A6L_PM_LN after … retval=<rc>`
3. `A6L_PM_LN phase-end phase=late suspend_count=L' resume_count=0 error=<0|-125|errno>`
4. Exactly one of:
   * `A6L_PM_LN boundary before phase=<late|noirq> ordinal=N+1 device=… layer=… callback=…` (the next callback, **not** invoked), or
   * `A6L_PM_LN boundary after-all count=T late=L noirq=M`
5. `A6L_PM_LN phase-end phase=noirq … error=-125`, only if the noirq phase was entered
6. `resume_noirq` pairs, then `phase-end phase=resume_noirq …`
7. `resume_early` pairs, then `phase-end phase=resume_early …`
8. `A6L_PM_LN end attempted_suspend_callbacks=X late=L' noirq=M' resumed_callbacks=R underlying_async=…`

`fixture-sample.log` shows complete host transcripts for N = 1, 5 and 2048.

A trial counts as diagnostic success only if the write returned, `begin` and `end` are both present, every `before` has its `after`, and the system stays healthy afterwards. Error codes:

* `error=-16` (EBUSY) is a wakeup race: repeat the trial.
* Any `retval` other than 0 and -125 is a native driver error, attributed to the device in that `after` record.

Suggested sequence:

1. **Calibration (fresh boot, no video): N=2048.** Expect a return with `after-all`. Record T, L and M, plus the ordinal → device/layer/symbol map. This also shows that serialized late/noirq works without video.
2. **Control (after video): N=0.** No late callback runs, only the serialized ordinary phase and its resume. Expect a return.
3. **After video: N=2048.**
   * **Hang (watchdog):** the culprit is among the late/noirq suspend callbacks or their noirq/early resumes. Bisect.
   * **Return:** every late/noirq callback and its resume is fine when serialized after video. The hang is then in what plain `platform` adds: `s2idle prepare_late`, the 5 s noirq wait, `restore_early`, or async concurrency. Next discriminators, both outside this kernel's arm: an unarmed `platform` test with `echo 0 > /sys/power/pm_async`, and a shorter `pm_test_delay`.
4. **Bisect** (new video before every trial, since the video state is the precondition). If N returns, callbacks 1..N with their resumes are cleared, so the culprit ordinal is above N. If N hangs, the culprit is at or below N. Converge to k where N=k-1 returns and N=k hangs. That implicates device k's late/noirq suspend callback or its matching resume. If the hang is cumulative, k is the device that completes the hanging set. With T of about 100–200 this takes roughly 7–8 trials.

Device order can change between boots through probe or hotplug. Compare device/layer identities from each boot's records (or its calibration), not bare ordinals.

## Verification done (host + build, no phone)

### Source and patch

* `source/` is `baseline/` plus `late-noirq-prefix.patch`. `baseline/` is byte-identical to the installed prefix source (`pm-ordinary-prefix-candidate-20261005/source`). See `source-pins.json`.
* `combined-ordinary-plus-late-noirq.patch` is the full delta from the original kernel source. Both patches were dry-run and reproduce `source/` exactly.

### Host replay (1610 assertions, strict and ASan/UBSan)

`replay.py` extracts 39 **actual** bodies verbatim from both trees (`inc-source/`, `inc-baseline/`): the helper block, the parameter block, every late/noirq/early/ordinary suspend and resume function and its `async_*` wrapper, `__dpm_async`, `dpm_async_fn`, `dpm_run_callback`, `is_async`, `dpm_wait`, `pm_*_op`, `suspend_enter`, `suspend_devices_and_enter` and `enter_state`. It then runs `fixture.c` (receipt: `fixture-receipt.json`). Cases covered:

* every limit 0..9, 2047 and 2048: before-first, mid-late, late/noirq edge, mid-noirq, exact-all, beyond-all
* native late and noirq errors, resume_noirq and resume_early errors, ordinary-phase error
* wakeup during late, s2idle prepare error, sync/freezer/prepare/platform-begin/unsupported errors
* type/class/bus/domain layers; null, syscore, direct-complete, legacy and smart-suspend skips
* forced synchronous dispatch and a preserved independent `pm_async` change
* arm attempts refused from inside callbacks; one-shot consumption
* scope refusals and dual-arm refusal; rejections before the mutex retaining the arm
* parameter registration, bounds and separate storage

After every run it checks that all lists returned, flags are clear, refcounts and runtime-PM depth are balanced, IRQs are resumed, and platform prepare/restore calls pair up.

**Unarmed equals baseline.** The `--compare` transcript is byte-identical between the candidate bodies and the installed-kernel bodies (and under ASan). It covers unarmed none/platform/devices/freezer at async 0 and 1, native errors in every phase, ordinary-prefix limits 0..5 and 2048, ordinary errors and refusals, the setter and `dpm_wait`.

### Kernel build (`build.py`, `kernel-build/build-receipt.json`)

* **Locks:** took `kernel-source-exclusive.lock` and `incremental-build.lock`.
* **New output:** `/home/a6l/pm-retention-work/pm-late-noirq-kernel-20261006/out-ln`, cloned from `out-prefix`.
* **Source tree (deviation from the instructions):** the delta was applied temporarily to the same isolated source cache the installed prefix Image was built from, `pm-debug-kernel-20261004/source`. That cache is byte-identical to canonical `/home/a6l/kernel/a6l-rom-r5-src` (`diff -rq` clean before and after), and `out-prefix` was compiled against its path. The canonical tree was **never written**; its touched paths' hash, mode and mtime are unchanged.
* **Reproduction step:** the clone first rebuilt the installed prefix inputs. The result is identical to Image `5acabc3b` except the 20-byte NT_GNU_BUILD_ID, which differs because DWARF embeds the new O= path. System.map and debug-stripped objects are identical.
* **Candidate build:** only `suspend.o` and `main.o` recompiled.
* **Source restore:** every source byte, mode and mtime restored. Accepted cache (11,279 files), prior clone (11,279) and `out-a6l-rom-r5p` (22,398) hash-identical before and after.
* **Config and identity:** config `832da3c0…` with zero delta. Release `7.2.3-a6l-probe+`, build user/host/timestamp/version and signing key unchanged.
* **ABI** (`kernel-build/abi-audit.json`): `vmlinux.symvers` byte-identical (`83d17fed…`, 12,166 exports, no new or removed exports). All 127 product vendor modules match vermagic, and 6,228 core imports validate.
* **Parameter registration:** `vmlinux` contains both `suspend.a6l_prefix_callbacks` and `suspend.a6l_prefix_late_noirq` (`parameter-registration-audit.json`). Physical sysfs registration still needs checking on the device.
* **Failed first run kept:** `attempt1-reproduce-buildid-mismatch/` is the first run, which stopped on the strict whole-Image check before the build-ID finding. Sources were restored and the work dir removed.

### Boot packaging (`package.py`, `boot-report.json`)

* The installed boot `d1ecec46` was unpacked and the method first reproduced `d1ecec46` **byte-for-byte** from the installed Image.
* The candidate is the same gzip(Image, mtime 0) plus the unchanged DTB (`31ded744…`), unchanged ramdisk (`786413ff…`), cmdline, addresses, page size, header v1 and the retained second-address bytes.
* Re-unpacking `boot-pm-late-noirq.img` shows only the kernel changed. Header changes are limited to kernel_size and the legacy SHA1 id. The roundtrip is exact.

## Limits

* Host fixtures mock hardware, IRQs, runtime PM, device links, platform ops and scheduler concurrency.
* Serial dispatch can hide a concurrency-only hang.
* No record survives a hang. Localization comes only from the return/hang outcome across N.
* The diagnostic cannot separate a device's suspend callback from its own resume.
* Not booted, not flashed, not physically validated.

Files: `late-noirq-prefix.patch`, `combined-ordinary-plus-late-noirq.patch`, `baseline/`, `source/`, `source-pins.json`, `fixture.c`, `replay.py`, `inc-*/`, `fixture*.log`, `fixture-receipt.json`, `build.py`, `kernel-build/`, `package.py`, `boot-package/`, `boot-report.json`, `Image`, `boot-pm-late-noirq.img`, `SHA256SUMS`.
