# Sources that lived outside git until 11 Dec 2026

The audit `docs/review-20261211/outside-git.md` found that the release shipped kernel parts whose source existed only
in working folders on the build machine. They were copied here on 11 Dec 2026, sources and patches only (no build
output, no logs, no firmware). The serial number of the test phone in three test scripts was replaced by `A6LSERIAL`.

| Folder | What | Came from | Ships in the release |
|---|---|---|---|
| `venus/series`, `venus/base` | hardware video codec driver: 15 cumulative patches with their apply scripts, tests, and the 36 patched files the release compiles | `venus-impl-20261006/kmod`, WSL `idn-vma-20261014/custom/venus` | `venus-core.ko`, `venus-dec.ko`, `venus-enc.ko` |
| `cpr-sdm660/osm-20261007` | CPU frequency (OSM) and core voltage (CPR3) modules, their patch tools, device-tree diffs, test | `cpufreq-20261007` | `a6l_cpufreq_osm.ko`, `a6l_cpr3.ko` |
| `installed-884deae2` | the shipped kernel Image: five overlay source files, both configurations, the build recipes and two receipts | `pm-logging-20261005`, `idn-syscall-trace-20261014`, WSL `idn-vma-20261014/out/.config`, `kernel-mpm/out-upper/.config` | `Image` in boot |
| `rom-v2/gpu-cp-reset` | GPU reset fix | `pm-logging-20261005/gpu-cp-reset-fix-20261006` | `msm.ko` |
| `wifi` | ath10k patches (0005 is installed) | `wifi-20261008` | `ath10k_core.ko` |
| `audfix/lpi-resume-restore` | audio pins restored after suspend | `audio-silent-20261008/fix` | `pinctrl-lpass-lpi.ko` |
| `tps65185` | e-ink power chip: ADC without interrupt, and the installed source | `eink-r6l-20261003`, WSL `idn-vma-20261014/custom/tps` | `tps65185.ko` |
| `../watchdog/kernel-patches` | watchdog stop on reboot (installed), bark-panic | `reboot-hang-20261006`, `crash-20261009` | `qcom-wdt.ko` |
| `../hals/diag-router` | the two patches behind the tracked `diag-router` binary | `radio-20260923/src`, `radio2-20260923/src` | `diag-router` |
| `../power/fg/0001-...-not-shipped.patch` | fuel gauge patch of 9 Oct; installed until 1 Dec, not shipped since (the release rebuilds the module from the base plus `pmi8998_fg-a6l-battery-soc.patch`). Whether the drop was meant is open | `bms-20261009` | no |
| `../rom/android/manifest` | pinned revisions of every Android project (also pins the compiler). Not in it: `vendor/gapps` = MindTheGapps `bfa45ac` | `lineage-manifest/` | - |
| `../rom/mesa-backport` | the upstream Mesa commits picked, the check and the build scripts | `gpu-upstream-20261002`, WSL `mesa-blitfix-20261002` | 8 Mesa libraries |
| `research/unmerged-20261211` (repository root) | unmerged or diagnostic pieces kept for reference | various | no |

## What this does not yet give

- **The build still reads the working folders**, not these copies (for example `tools/build-rom-runtime-modules.sh`
  reads `firmware/extracted/cpufreq-20261007`). Pointing the build at the tracked copies, and proving the result is
  identical, is still to do.
- **The kernel base** is commit `e47d622cb6d2440a9eacdc8bb2df32c037bec7b8` of branch `qcom-sdm660-7.2.y` of
  `github.com/sdm660-mainline/linux`, not kernel.org 7.2.3. On 11 Dec 2026 it was still an ancestor of that branch
  (88 commits behind its tip). The local clone is shallow. If the branch is ever rebased, the commit can disappear:
  a fork with a tag, or a `git bundle` in a private backup, would secure it.
- **The Image relink with the MPM driver is not byte-reproducible** (`mpm/build-kernel-mpm.sh`), so the shipped Image
  and the 135 installed modules themselves exist only as build output in WSL and inside the release images.
- Not checked: that each patch series applies cleanly to the base.
