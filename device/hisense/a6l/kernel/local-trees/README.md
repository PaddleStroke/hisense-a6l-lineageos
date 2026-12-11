# Local changes of the kernel work trees (saved 11 Dec 2026)

The kernel trees live outside this repository (WSL, `/home/a6l/kernel`). Two of them are git checkouts of Linux 7.2.3
(commit `e47d622cb6d2440a9eacdc8bb2df32c037bec7b8`) whose A6L changes were never committed anywhere. These patches are
those changes as they stood on 11 Dec 2026: the tracked diff plus every untracked file.

- `a6l-baseline-7.2-on-e47d622cb.patch`: the tree the ROM's device tree and modules are built against
  (`tools/build-rom-v2-dt.sh`). 14 files: DSI changes, sdhci-msm, pmdomain, UDC core, the early console, device trees.
- `a6l-mainline-on-e47d622cb.patch`: the September bring-up ("probe") tree. 19 files.

Apply with `git apply` on that commit. Part of the content is also tracked elsewhere in this repository (the device
trees, patches under `kernel/`); nothing was removed there.

NOT covered here: the plain (non-git) 7.2.3 source copies in the same folder (`a6l-rom-r5-src`, `a6l-rom-r5-cpr-src`,
`a6l-7.2-cpr`, `a6l-7.2-voice`) and the module build folders. Whether upstream 7.2.3 plus the patches of this
repository gives exactly the shipped kernel has not been checked yet.
