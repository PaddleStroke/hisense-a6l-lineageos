# Hardware ISP: libcamera side (DebayerHwIsp) and the camera patches after 0029

Written 6-12 Oct 2026; put under version control on 11 Dec 2026 (until then only the built `prebuilt/` binaries were
in git; the sources lived in git-ignored working folders and in WSL).

- `patches/0030..0039`: software ISP and IPA tuning rounds of 6-7 Oct (continue `../patches/0001..0029`).
- `patches/0101..0119`: the hardware-ISP integration (0101, 0102), HAL changes (0103, 0104, 0109, 0118, 0119) and the
  picture-quality rounds of 8-12 Oct (0105..0117). 0116 and 0117 are the final copies from
  `camera-iq-20261008/core-patch`, not the superseded drafts.
- `patches/0120..0122`: the picture-quality fixes of 11 Dec 2026 (below), on top of r14 + 0118 + 0119.
- `src/debayer_hwisp.cpp`, `.h`, `a6l_lsc.h`: the current hardware-ISP class (r14 + 0120 + 0122).
- `src/R14-TREE-SHA256SUMS`: hashes of the 94 source files of the r14 tree under `src/libcamera/software_isp`,
  `src/ipa/simple`, `src/android` and `src/libcamera/pipeline/simple`, so a tree rebuilt from the patches can be
  compared with what was built.
- `tools/extract_stock_tuning.py`: reads the stock tuning tables this port uses out of the stock libraries.
- `tests/`: host tests, `bash tests/run-tests.sh <patched libcamera tree>`.
- `SHA256SUMS`: hashes of everything here.

## 11 Dec 2026: 0120, 0121, 0122

- **0120 noise filter strength per session** (review K1, L1; kernel patch 0005 is the main fix). With a kernel that
  reports the capability, the true strength is written and the 0112 workaround is skipped. With an older kernel
  every session starts from a fixed strength (96) written before the stream starts and left behind at stop, instead
  of the last session's value. `start()` now also begins the session state (restart after a HAL flush).
  Note: the installed libcamera (r14) on the new kernel needs `persist.vendor.a6l.hwisp.abffix=0`.
- **0121 video colour tag.** The VFE output is full-range BT.601 (kernel `isp48_write_ce()`), and one output feeds
  preview, JPEG and video. The HAL left the dataspace the video encoder asked for (limited range), so recordings
  played back with crushed blacks and clipped highlights. The tag is changed, not the data (JPEG needs full-range
  601): the HAL sets the dataspace of video-encoder streams to `HAL_DATASPACE_V0_JFIF`. Switch
  `persist.vendor.a6l.camds`: 1 (default) encoder streams, 2 all implementation-defined streams, 0 off.
- **0122 lens shading correction** with the stock meshes through the kernel's rolloff block (kernel patch 0006).
  Stock has one populated mesh per light level (TL84 normal and low light; its A, D65 and Horizon meshes are all 1.0
  because its per-frame colour-shading adapter starts from TL84), so there is nothing to interpolate by illuminant;
  the adapter itself is not reproduced. The low-light mesh takes over between two sensor gains (stock uses its lux
  index there, which this port does not have: the default 8 to 12 is a guess). The exposure statistics are divided
  by the frame-mean gain of the mesh, so the centre is exposed as before (the exposure targets of the tuning files
  carry a "missing-LSC" factor; the frame-mean gain computed here is that factor times the centre gain for all three
  cameras). Assumption: the sensor modes in use show the full sensor area.
  Switches: `persist.vendor.a6l.hwisp.lsc` (percent, 100; 0 = off), `.lsc.llstart` / `.lsc.llend` (gain x 100, 800 /
  1200; start 0 = never), `.lsc.ae` (1; 0 = statistics not scaled, for a tuning file without the factor).

## Stock tuning tables

The meshes are the device maker's tuning. They are not in this repository and not in the libcamera binary:

    python3 tools/extract_stock_tuning.py --vendor-lib firmware/extracted/vendor/lib \
        --out firmware/extracted/camera-iq-20261211/tables

writes `imx576_a6l_stock.yaml`, `s5k3t1_stock.yaml`, `hi846_stock.yaml` into the git-ignored folder. libcamera
reads `<tuning>_stock.yaml` from the folder of `<tuning>_hwisp.yaml` (`/vendor/share/libcamera/ipa/simple/`); without
the file there is no lens shading correction and nothing else changes. The image build has to copy the three files
from the git-ignored folder (a `PRODUCT_COPY_FILES` line per file in `../libcamera-vendor.mk`; not done yet, and
whether they may be published is the owner's decision).

The parser's offsets are checked on every run (version word, table size words, flags, ordered trigger points) and by
`tests/test_extract.py`: a synthetic library, 48 values read by hand with `od`, the generated files read back, and
Qualcomm's labelled reference header of another sensor (imx362) against that sensor's stock library (12,376 gains in
56 tables equal), which proves offsets, table order and channel order.

Which binary this is: `prebuilt/lib64/libcamera.so` is still r14 and `prebuilt/lib64/hw/camera.libcamera.so` r15 (log
strings, checked on 11 Dec 2026, not by a rebuild). The binaries with 0120..0122 are in WSL
`/home/a6l/camera-iq-20261211/out/` (built with the public key of `prebuilt/ipa-public-key.pem`, so the installed
IPA module's signature still verifies) and have NOT run on a phone. NOT checked: that applying 0001..0119 to
libcamera v0.7.2 gives exactly the r14 tree; the full tree is still in WSL
(`/home/a6l/hwisp-r6-20261006/core-r14/src-raw-calibration-link-r6z-20261004`).

The device-side patches of the October rounds (0201..0205a) changed files of this repository and are not kept here.
Review of 11 Dec 2026: `docs/review-20261211/camera-isp.md`.
