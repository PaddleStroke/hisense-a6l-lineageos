# Own work that exists only outside git (audit of 11 Dec 2026)

Question: "make sure everything is committed and on GitHub". This report lists the project's own sources, patches,
recipes and tuning data that are on this machine but not in the repository, and says where the source of every
project-built binary is.

**Result in short.** `main` is pushed (no unpushed commit, no stash, no other work tree). The Android tree and the
kernel source trees hold nothing that the repository lacks. What is missing is narrower and more serious: the sources of
**12 of the 135 kernel modules the release ships**, the **five source files and the configuration of the shipped kernel
Image**, the two patches of the tracked `diag-router` binary, the recipes that built the installed module set, and the
pinned Android manifest. All of it sits in git-ignored `firmware/extracted/` folders or in WSL. A fresh clone cannot
make a release today: `tools/build-rom-runtime-modules.sh` itself reads a source file from a git-ignored folder.

## Method and limits

- Reference = the tree at commit `394127a` (3618 tracked files; `main` has since moved to `94852ff`, a docs commit).
  Every candidate file was compared by git blob hash against that tree and against all 7706 objects of the history.
- Files that did not match were checked line by line: an added line counts as "in the repository" when the same line
  (white space normalised, 8 characters or more) is in any tracked text file. This shows that content is present; it
  does not prove that a tracked patch series applies cleanly and gives the same file. Nothing was built.
- Kernel copies were compared against the tree of commit `e47d622cb` file by file (blob hash), then by added lines.
- Scripts and intermediate results are in the session scratchpad, folder `audit` (not kept).

## A. Tracked binaries that the project built

19 files. **One has no tracked source (diag-router); two are of unknown revision.**

| Tracked binary | Source | Status |
|---|---|---|
| `device/hisense/a6l/hals/prebuilt/diag-router` (647 KiB, sha `bf32c096`, identical to `firmware/extracted/radio2-20260923/bin/diag-router`) | linux-msm `diag` at `23c12c1` + `firmware/extracted/radio-20260923/src/diag-router-a6l-sysfs.patch` (123 of 171 added lines not in git) + `firmware/extracted/radio2-20260923/src/diag-router-a6l-qrtr.patch` (51 of 66) + libqrtr at `29e36ae` | **source outside git only** (both patches) |
| `device/hisense/a6l/rom/prebuilt/vendor/lib/modules/hi846.ko` (sha `e6759525`) | `drivers/media/i2c/hi846.c` + tracked `kernel/camera/patches/hi846-*.patch`; the hash matches neither build in `firmware/extracted/hi846-rom-20260929` | **unknown** which revision; a stray file, the staging script overwrites this path |
| `research/claude-adsp/checks/candidate-adsp-merged.dtb` | a merged device tree of a September research round | **unknown**, research artefact, not shipped |
| `device/hisense/a6l/camera/libcamera/prebuilt/lib64/libcamera.so`, `libcamera-base.so`, `hw/camera.libcamera.so`, `libcamera/ipa/ipa_soft_simple.so`, `libexec/libcamera/soft_ipa_proxy` | libcamera v0.7.2 (git.libcamera.org `191e202`) + `camera/libcamera/patches` 0001-0029 + `camera/libcamera/hwisp` (0030-0039, 0101-0119, `src/`) | source tracked as a patch series (committed today); not rebuilt here |
| `.../ipa/ipa_soft_simple.so.sign` | signature made with `ipa-priv-key.pem`, which exists only in WSL build folders (section D) | regenerable: a rebuild makes a new key pair |
| `device/hisense/a6l/kernel/camera/ovl/a6l_cam_ovl.ko` | `a6l_cam_ovl.c`, `Kbuild` next to it | source tracked |
| `device/hisense/a6l/kernel/kvoice/ovl/a6l-voice-onbase-v75.dtbo` | `kernel/kvoice/dt/` | source tracked |
| `firmware/extracted/voice-speaker-20261009/daemon/a6l-q6voiced` | `a6l_q6voiced.c` next to it | source tracked |
| `firmware/extracted/voice-speaker-20261009/kernel/modules/q6cvp.ko`, `q6voice.ko` | `kernel/kvoice` series + `0003-q6voice-rx-volume-fallbacks.patch` next to them | source tracked |
| `firmware/extracted/voice-speaker-20261009/kernel/modules/snd-soc-tfa98xx.ko` | NXP tfa98xx v6.7.14 (github msm8916-mainline/tfa98xx `d2cd129`) + `kernel/tfa98xx-a6l/apply-a6l-patches.sh` + `kernel/a6l-tfa98xx-000[245]-*.patch` | recipe tracked; the third-party base is pinned by commit only |
| `research/claude-haptics/isolated-test/t` | `int_pwm_ilim_encoding_test.c` | source tracked |
| `research/eink-bridge-20260922/v72/src/a6l_mmio` | `device/hisense/a6l/diagnostic/a6l_mmio.c` | source tracked (today's revision) |
| `tools/volte4-pdc/gmf-fix/libgmffix.so`, `t_gmf` | `gmf_fix.c`, `t_gmf.c` | source tracked |

Not built by the project: 4 `.der` test fixtures, 11 `reviewed-source.zip`, 5 `research/eink-bridge-20260922/v72/*.a6lepd`
data files (66 MiB). `stock-eink.a6lepd` (39 MiB) is described as a capture of the stock e-ink stream; whether a
public repository should hold it was not judged here.

### A2. Binaries the release ships that are not tracked at all

The release (`tools/release/build-release.sh`, `A6L_KERNEL=installed`) takes its kernel, modules and Mesa from local
folders. Their sources:

| Shipped binary | Taken from | Source status |
|---|---|---|
| Kernel Image `662f91f1` (= `884deae2` objects relinked with the MPM driver) | `/home/a6l/sleep-wake-20261124/kernel-mpm/result/Image`, objects `/home/a6l/idn-vma-20261014/out` | **partly outside git**: 5 overlay files, the `.config`, the build recipe (section E) |
| `venus-core.ko`, `venus-dec.ko`, `venus-enc.ko` | rebuilt at each release from `/home/a6l/idn-vma-20261014/custom/venus` + one tracked patch | **base outside git**: only `kernel/venus/base-SHA256SUMS` is tracked (36 files, none in git) |
| `a6l_cpufreq_osm.ko` | rebuilt from `firmware/extracted/cpufreq-20261007/kmod/osm/` | **outside git** (490 lines of `a6l-cpufreq-osm.c`) |
| `a6l_cpr3.ko` | `/home/a6l/idn-vma-20261014/modules` | **outside git** (`cpr3.c` 154 lines, `cpr-common.c` 17, beyond the tracked `cpr-sdm660/r5` patches) |
| `pinctrl-lpass-lpi.ko`, `pinctrl-sdm660-lpass-lpi.ko` | same module folder | **outside git**: `a6l-lpi-resume-restore.patch` (97 lines) |
| `msm.ko` | same | **outside git**: GPU CP-reset source overlay |
| `ath10k_core.ko` | same | **outside git**: `0005-ath10k-wcn3990-disassoc-quirks.patch` (71 lines) |
| `qcom-wdt.ko` | same | **outside git**: stop-on-reboot patch (8 lines) |
| `tps65185.ko` | same | partly: tracked latched-fault patch, plus 19 untracked lines (irq-less ADC) |
| `qcom-camss.ko` | same (built in `/home/a6l/hwisp-r6-20261006/m4/build`) | tracked except 6 lines of `camss.c` (`genpd_link`), to be compared with patch 0004 |
| the other 123 modules | same, or rebuilt by `tools/build-rom-runtime-modules.sh` | every source line found in tracked files or in the base commit |
| 8 Mesa libraries | `firmware/extracted/mesa-backport-r6g-20261002` | Mesa of the pinned Android tree + upstream cherry-picks whose list is outside git (B11) |
| tools in `/vendor/a6l` (`a6l_epdd*`, `a6l_eink_mirror`, `a6l-qmi-static`, `a6l_camcap`, tinyalsa tools, `rmtfs`, `tqftpserv`...) | `/home/a6l/rom-v1/src` (September bundles) | own tools have tracked sources of a later revision; the exact revision of each binary was **not checked** |

## B. Own work outside git that should be committed

Ranked by what its loss would cost. Sizes are for the source and patch files only; leave build outputs and logs behind.
Privacy: no serial number, address or account was found in the files named below. Build logs and receipts in the same
folders hold local paths with the Windows user name (already present in tracked scripts); copy sources and patches,
not logs.

1. **Venus video driver (hardware video encode and decode).**
   `firmware/extracted/venus-impl-20261006/kmod/0001..0015-*.patch` and `apply_*.py` (15 cumulative patches; 0015 alone
   has 479 added lines absent from git), and the 36 patched base files in `/home/a6l/idn-vma-20261014/custom/venus`
   that the release build compiles (19 MiB with objects, sources under 1 MiB). Also `venus-impl-20261006/dt/*.dts.diff`
   and `test/*.c`. Destination: `device/hisense/a6l/kernel/venus/series/` and `kernel/venus/base/`.
2. **CPU frequency and core voltage modules.** `firmware/extracted/cpufreq-20261007/kmod/{osm,cpr3,diag}`,
   `tools/` (`patch-osm.py`, `patch-cpr3.py`, `build-kmods.sh`, checkers), `dt/*.dts.diff`, `rom/0001-*.patch`,
   `test/run-cpufreq.sh` (under 1 MiB). WSL copy: `/home/a6l/cpufreq-work-20261007/src`. Destination:
   `device/hisense/a6l/kernel/cpr-sdm660/osm-20261007/`; then point `tools/build-rom-runtime-modules.sh` line 76 at
   it. Do not take `evidence/reference-msm-4.4-*` and `kmod/orig` (Qualcomm and upstream copies).
3. **Shipped kernel Image: overlay files, configuration, recipe** (section E).
   - `firmware/extracted/pm-logging-20261005/pm-late-noirq-prefix-20261006/source/` (`drivers/base/power/main.c`,
     `kernel/power/suspend.c`, `include/linux/a6l_pm_prefix.h`), `combined-ordinary-plus-late-noirq.patch`, `build.py`;
     `pm-logging-20261005/usb-ep0-failclosed-candidate/source/drivers/usb/dwc3/gadget.c`;
     `pm-logging-20261005/usb-parent-context-candidate/dwc3-qcom-legacy.c` and `usb-parent-context.patch`.
     The five hashes are those of `vma-kernel-build-receipt.json`.
   - `/home/a6l/idn-vma-20261014/out/.config` (sha `3ea199c1`) and
     `/home/a6l/sleep-wake-20261124/kernel-mpm/out-upper/.config` (`adc0719e`): WSL only. Also
     `firmware/extracted/kernel-r5-20260930/config` and `phone-kernel-v67-candidate-20260919/config`, `config-input`:
     git holds fragments only.
   - `firmware/extracted/idn-syscall-trace-20261014/build-vma-kernel.py`, `build-vma-base-modules.py`,
     `build-vma-custom-modules.py`, `build-vma-overrides.py`, `collect-vma-modules.py`, `audit-vma-modules.py`,
     `package-vma-images.py`, and the receipts `vma-kernel-build-receipt.json`, `vma-custom-build-receipt.json`,
     `vma-final-module-audit.json` (they name the source folder and hash of every module group).
   Destination: `device/hisense/a6l/kernel/installed-884deae2/` (`overlay/`, `config`, `config-mpm`, `recipes/`).
4. **GPU reset fix in `msm.ko`.** `firmware/extracted/pm-logging-20261005/gpu-cp-reset-fix-20261006/source/` and
   `source-pins.json` (the folder is 40 MiB with builds; sources are small). Patch form:
   `/home/a6l/rom-v2/kit-r7c-touch-charger-revert-20261016/rom-v2/extra/gpu-cp-reset.patch` (24 lines, none in git).
   Destination: `device/hisense/a6l/kernel/rom-v2/`.
5. **Wi-Fi driver patches.** `firmware/extracted/wifi-20261008/0005-ath10k-wcn3990-disassoc-quirks.patch` (installed)
   and `0004-ath10k-wait-wmi-mgmt-tx-on-flush.patch`, with `README.md`. Destination: `device/hisense/a6l/kernel/wifi/`.
6. **Audio pin restore after suspend.** `firmware/extracted/audio-silent-20261008/fix/a6l-lpi-resume-restore.patch`,
   `build.sh`, `lpi-restore-test*.sh`. Destination: `device/hisense/a6l/kernel/audfix/`.
7. **diag-router patches** (source of a tracked binary): the two patches of table A plus
   `radio-20260923/src/make-board2.py`, `run.sh`. Destination: `device/hisense/a6l/hals/diag-router/`.
   `diag-src.tgz` in the same folder is the upstream source: not needed.
8. **Pinned Android source revisions.** `lineage-manifest/a6l-source-revisions.xml` (300 KiB; same file in the Android
   tree). The README says it is "not published". Without it the Android patches have no defined base, and the
   compiler `clang-r584948` used for the kernel is not pinned either. It holds project names and commit ids only.
   Add one line for `vendor/gapps`: MindTheGapps `bfa45ac`, which is not in the manifest. Destination:
   `device/hisense/a6l/rom/android/manifest/`.
9. **Watchdog patches.** `firmware/extracted/reboot-hang-20261006/fix-B-watchdog-stop-on-reboot/qcom-wdt-stop-on-reboot.patch`
   (installed) and `crash-20261009/patches/0002-qcom-wdt-a6l-bark-panic.patch`. Destination: `device/hisense/a6l/watchdog/`.
10. **E-ink power chip.** `firmware/extracted/eink-r6l-20261003/tps65185-adc/irq-less-adc.patch` (16 lines) and the
    installed source `/home/a6l/idn-vma-20261014/custom/tps/tps65185.c`. Destination: next to
    `kernel/a6l-tps65185-0001-clear-latched-faults.patch`.
11. **Mesa backport list.** `firmware/extracted/gpu-upstream-20261002/*.diff`, `backport-check.json`, and
    `/home/a6l/mesa-blitfix-20261002/applied-patches.json`, `build-arm.sh`, `build-arm64.sh`. The diffs are upstream
    Mesa commits; the choice and the build scripts are own. Destination: `device/hisense/a6l/rom/mesa-backport/`.
12. **Fuel gauge patch of 9 Oct.** `firmware/extracted/bms-20261009/0001-pmi8998_fg-live-charger-status-and-fallback-sign.patch`
    (29 lines, none in git). It was in the installed module; since 1 Dec the release rebuilds `pmi8998_fg.ko` from the
    base plus `power/fg/pmi8998_fg-a6l-battery-soc.patch` only, so this change is no longer shipped. Commit it and
    decide whether the drop was meant.
13. **Lower value, cheap to keep** (a `tools/archive` or `research` folder is enough):
    camera tools `firmware/extracted/hw-isp-20261006/{m3,m4}/tools/a6l_ispcap.c`, `a6l_lccap.cpp`; camera simulators
    `camera-iq-20261008/{af-sim,ae-sim,lut-session,hal-test}` and `core-patch/edit-0116.py`;
    `eink-native-overlap-runtime-20261003/full-overlap-default-off.patch` (840 lines, an unmerged default-off feature);
    `rom-r7c-20261004/pm-retention-review/kernel-candidate/a6l-persistent-pm-breadcrumbs.patch`;
    `crash-20261009` diagnostic modules `a6l_bcl.c`, `a6l_warmreset.c`; the September bridge driver
    `/home/a6l/kernel/a6l-display-modules-v67/tc358762-a6l.c` (8 KiB); `thermal-20261012/sf/0007`, `0008` (two
    display-compositor patches that are not applied in the tree).

## C. Looks like own work, but is superseded or reproducible

- **Kernel source copies** `a6l-rom-r5-src`, `a6l-rom-r5-cpr-src`, `a6l-7.2-cpr`, `a6l-7.2-voice`,
  `scratch/kcfg/v67tree`, and `/home/a6l/pm-retention-work/pm-debug-kernel-20261004/source` (the tree the installed
  kernel was built from; its diff against the base is byte-identical to that of `a6l-rom-r5-src`): 28 to 30 changed
  and 20 to 27 added files each; of 1477 to 5495 added lines, the only ones absent from git are three marker files and
  2 lines of an older revision of the headset patch. The marker `A6L-ROM-SERIES-APPLIED` names 12 patches: 10 have the
  hash of the tracked file, one older revision is in history (`744d0ce`), one (headset, `1ab8915c`) is not.
- **Android tree**: 18 projects with changes, 111 changed or new files, no local commit; every added line is in a
  tracked patch. One leftover backup (`build/make/.../init.vndk-nodef.rc.a6l-orig`).
- **Device tree copy in the Android tree**: 937 of 951 text files identical to git. Of the 14 others, 6 scripts and
  init files have every line in git (line endings or an older revision), 7 are staged or generated files, and
  `README.md` is a September stub.
- **99 git checkouts in WSL work folders**: no local-only work. 51 have no line outside git; the others are earlier
  revisions of tracked files in clones of this repository (largest: `eink-round2-work-20261006/verify`, 341 lines over
  96 files) or third-party sources (the Aperture camera app in `hwisp-r7-20261007/revtest`).
- **libcamera work trees** (`libcamera-work/src-*`, `hwisp-r6-20261006/core-*`, `camera-iq-20261008/tap/*`): upstream
  files plus lines that are all in the tracked patches (0 to 2 lines apart per tree).
- **Camera tuning trials**: 17 variants of `imx576_a6l_hwisp.yaml` and others under `camera-iq-20261008/tuning`,
  `camera-round*-20261006/tuning`; at most 19 lines differ from the tracked tunings.
- **E-ink patch folders** `firmware/extracted/eink-round*`, `eink-lockscreen-20261006`: intermediate revisions; the
  largest remainder is 75 of 5579 lines.
- **Small kernel module folders** (`a6l-display-modules-v67`, `a6l-panels-v67`, `a6l-epd-v73`, `android-gaps-build`,
  `data2-build`, `data3-build`, `cpr-r5-work`, `framework-v7x-r*`): sources tracked or earlier revisions; the rest is
  build output. Exception: `tc358762-a6l.c` (B13).
- **`sleep-wake-20261124/smbx-work`, `src-ref`**: working copies of drivers; the changes are the tracked
  `power/smbx/*.patch` and touch patches that the release build applies.
- **Third-party series**: `/home/a6l/kernel/kvoice-src/export*` (IPA v2 and q6voice series of other mainline
  projects), `/home/a6l/kernel/ack-src` (Android common kernel files), `tools/a6l-recovery-kit/deps` and
  `/home/a6l/rom-v1/verify-r8` (the `edl` tool), `cpufreq-20261007/evidence/reference-msm-4.4-*`.

## D. Keep local (private backup, not the public repository)

| What | Size | Why |
|---|---|---|
| `firmware/raw-backup-20260914` | 12 GiB | partition backup of the phone: proprietary, and holds its identity and calibration data |
| `firmware/programmer` | 3.5 GiB | Firehose programmer |
| `firmware/extracted` (338 folders) | 16 GiB | stock extracts, kits, logs, decompiled applications; minus the items of section B |
| `firmware/stock-files-20260914`, `references` | 15 MiB, 142 MiB | stock files, reference material |
| `captures`, `logs`, `.relay` | 8.2 GiB, 301 MiB, 151 MiB | logs and evidence; about 3700 one-off scripts |
| `pictures`, `videos-for-review` | 128 MiB, 15 MiB | personal |
| WSL `/home/a6l/rom-v1/src`, `stockimg`, `fw-dl` | 1.9 GiB and more | stock firmware that the release ships (ADSP, Venus, amplifier, sensor registry, e-ink library) |
| WSL `/home/a6l/idn-*`, `wake-google-20261015`, `isp-work-20261006/qti` | - | decompiled third-party applications and vendor source |
| WSL `/home/a6l/idn-vma-20261014` (6.5 GiB), `sleep-wake-20261124/kernel-mpm` | - | **the only copies of the shipped kernel objects and of the 135 installed modules**; the MPM relink needs these objects |

Key material, paths only (not read): `/home/a6l/.android-certs`, `/home/a6l/a6l-release-keys-20260927.tar.gz`,
`/home/a6l/.retrostone-keys`, and `ipa-priv-key.pem` in the build folders of `/home/a6l/libcamera-work`,
`/home/a6l/isp-work-20261006`, `/home/a6l/hwisp-r6-20261006`. The release keys decide whether a later update installs
over an earlier one, so they belong in the private backup first. `references/lineage-build` holds only the public
Android test keys.

## E. Can the shipped kernel be rebuilt from upstream 7.2.3 plus what is tracked?

**No, for four reasons.**

1. **The base is not kernel.org 7.2.3.** Commit `e47d622cb` is the tip of branch `qcom-sdm660-7.2.y` of
   `github.com/sdm660-mainline/linux` ("fixup! Add GitHub Actions CI", 12 Sep 2026). The local clone is shallow (one
   commit; 513 MiB in `/home/a6l/kernel/a6l-mainline/.git`, the other two trees are its work trees), so the difference
   to 7.2.3 is not on this machine, and a branch with "fixup!" commits is one that gets rebased: the commit may
   disappear upstream. Keep it: push it to a fork under a tag, or put a `git bundle` in the private backup. The local
   repository also holds one older commit, `a587e4f18` (6.19 era, work tree already removed).
2. **Five source files of the Image are outside git** (B3): the build of 14 Oct laid them over the tree and removed
   them afterwards. `kernel/mpm/build-kernel-mpm.sh` says so and reuses the old objects for that reason.
3. **The configuration is outside git** (B3): only fragments are tracked.
4. **The recipe is outside git** (B3), and the MPM relink is not byte-reproducible by its own account.

What does hold: the source tree at rest equals the base commit plus tracked patches (section C), and the device tree
is built from tracked sources. For the modules, 12 of 135 lack tracked source (table A2).

## F. Not examined

- `firmware/extracted`: 338 folders were scanned by program, not read one by one. Markdown, text, JSON and XML files
  (about 8000) were hashed but not compared line by line, except YAML tunings.
- The exact revision of the tool binaries in `/home/a6l/rom-v1/src`, and whether each tracked source rebuilds its
  tracked binary. Nothing was compiled.
- Whether the tracked patch series apply in order and reproduce the trees (line presence only).
- `tools/Prepare-RomV2Boot.py` inputs (ramdisk, first-stage module), `/home/a6l/release-build` and `/home/a6l/rom-v2`
  beyond their scripts, `captures/` beyond a hash pass, `C:\Users\Pierre\Dropbox`, the laptop, the phone.
- `out/`, `out-user/`, kernel build folders, Python environments, and third-party library sources were skipped.
- Whether material already in the public repository is proprietary (`stock-eink.a6lepd`, `voice-speaker-20261009`).
