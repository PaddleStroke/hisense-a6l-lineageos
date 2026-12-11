# Hardware ISP: libcamera side (DebayerHwIsp) and the camera patches after 0029

Written 6-12 Oct 2026; put under version control on 11 Dec 2026 (until then only the built `prebuilt/` binaries were
in git; the sources lived in git-ignored working folders and in WSL).

- `patches/0030..0039`: software ISP and IPA tuning rounds of 6-7 Oct (continue `../patches/0001..0029`).
- `patches/0101..0119`: the hardware-ISP integration (0101, 0102), HAL changes (0103, 0104, 0109, 0118, 0119) and the
  picture-quality rounds of 8-12 Oct (0105..0117). 0116 and 0117 are the final copies from
  `camera-iq-20261008/core-patch`, not the superseded drafts.
- `src/debayer_hwisp.cpp`, `.h`: the last version of the hardware-ISP class ("core r14", 12 Oct 11:26), as a reference
  copy of the file the review of 11 Dec read.
- `src/R14-TREE-SHA256SUMS`: hashes of the 94 source files of the r14 tree under `src/libcamera/software_isp`,
  `src/ipa/simple`, `src/android` and `src/libcamera/pipeline/simple`, so a tree rebuilt from the patches can be
  compared with what was built.
- `SHA256SUMS`: hashes of everything here.

Which binary this is: `prebuilt/lib64/libcamera.so` contains log strings that exist in the r14 source and not in r13
(4 of 6 tested). Checked on 11 Dec 2026 by strings, not by a rebuild. NOT checked: that applying 0001..0119 to
libcamera v0.7.2 gives exactly the r14 tree; the full tree is still in WSL
(`/home/a6l/hwisp-r6-20261006/core-r14/src-raw-calibration-link-r6z-20261004`).

The device-side patches of the same rounds (0201..0205a) changed files of this repository and are not kept here.
Review of 11 Dec 2026: `docs/review-20261211/camera-isp.md`.
