# Hardware ISP: libcamera side (DebayerHwIsp) and the camera patches after 0029

Written 6-12 Oct 2026; put under version control on 11 Dec 2026 (until then only the built `prebuilt/` binaries were
in git; the sources lived in git-ignored working folders and in WSL).

- `patches/0030..0039`: software ISP and IPA tuning rounds of 6-7 Oct (continue `../patches/0001..0029`).
- `patches/0101..0119`: the hardware-ISP integration (0101, 0102), HAL changes (0103, 0104, 0109, 0118, 0119) and the
  picture-quality rounds of 8-12 Oct (0105..0117). 0116 and 0117 are the final copies from
  `camera-iq-20261008/core-patch`, not the superseded drafts.
- `patches/0120..0123`: the picture-quality fixes of 11 Dec 2026 (below), on top of r14 + 0118 + 0119.
- `patches/0124`: white balance hold, a patch of the IPA module's own tree (IPA r12 = the October IPA tree with
  0108, 0110, 0114; applying exactly those three reproduces the installed module byte for byte, checked 11 Dec).
- `patches/0125`: the review fixes of 13 Dec 2026 (below), on top of r14 + 0118..0123.
- `src/debayer_hwisp.cpp`, `.h`, `a6l_lsc.h`, `a6l_lsc_stats.h`, `a6l_abf.h`: the current hardware-ISP class (r14 +
  0120 + 0122 + 0123 + 0125). `src/swstats_cpu.cpp`, `.h`: the statistics (r14 + 0125; the header lives under
  `include/libcamera/internal/software_isp/` in the tree and is not in the r14 hash list below).
- `src/a6l_awb_locus.h`: the arithmetic of 0124 (the file the patch adds to `src/ipa/simple/algorithms/`).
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
  index there, which this port does not have: the default 8 to 12 is a guess). The mean brightness the exposure
  control sees is divided by the frame-mean gain of the mesh, so the centre is exposed as before (the exposure
  targets of the tuning files carry a "missing-LSC" factor; the frame-mean gain computed here is that factor times
  the centre gain for all three cameras). 0122 divided every sample; 0125 below corrects that. Assumption: the
  sensor modes in use show the full sensor area.
  Switches: `persist.vendor.a6l.hwisp.lsc` (percent, 100; 0 = off), `.lsc.llstart` / `.lsc.llend` (gain x 100, 800 /
  1200; start 0 = never), `.lsc.ae` (1; 0 = statistics not scaled, for a tuning file without the factor).

## 11 Dec 2026, second part: 0123, 0124

- **0123 stock noise profiles for the VFE noise filter (ABF)**, with kernel patch 0007. Until now the filter used
  one reference profile of another sensor, scaled by a strength made from the gain. The stock tuning has six
  regions per camera, each with a noise table (65 intensity bins), edge softness, noise-preserve weights and
  anchors, and a trigger pair; all three A6L tunings choose the region by the sensor gain (not by the lux index),
  so the stock rule is used as it is: below a trigger's start the region itself, between start and end a linear
  blend with the next region, the last region for everything above (`a6l_abf.h`, with the file and line of
  Qualcomm's abf48.c). The profile is recomputed when the gain moves by 1/8 stop and sent to the kernel, which
  builds the table. The reference is the analogue gain the IPA reports.
  Differences to stock that remain: stock's front and wide cameras run this filter in preview and video only above
  gain 8 to 9.6 (hysteresis) and always for stills; here it always runs. The radial tables, block matching and the
  filter's single-pixel correction are not taken over.
  Switches: `persist.vendor.a6l.hwisp.abf.stock` (1; 0 = reference profile as before); the existing
  `persist.vendor.a6l.hwisp.nr` scale multiplies the noise table (100 = stock, 0 = filter off).
- **0124 white balance held to the stock reference points** (IPA). The grey-world estimate may be at most a
  tolerance away from the line through stock's reference points for D75, D65, D50, cool white, TL84, A and Horizon
  (sensor R/G and B/G of a grey surface; estimate R/G = 1 / red gain). A point farther out is pulled back to that
  distance; inside nothing changes (`a6l_awb_locus.h`). It is in the IPA and not in DebayerHwIsp because the IPA
  also derives the colour temperature and the colour matrix from the gains: held gains with a matrix chosen for the
  unheld ones would be the worse picture. The tolerance of 15 % is a guess (it has to cover the difference between
  this unit and the tuning's reference unit, which stock corrects from the module EEPROM, and the error of the
  statistics rebuilt from NV12); the log line `A6L_AWB ... reference line distance` shows the distance of every
  estimate, so one grey-card shot per light settles it.
  Switch: `persist.vendor.a6l.hwisp.awblocus` (percent, 15; 0 = off).
  The module EEPROM (stock's per-unit white balance, shading and focus calibration): this port has no EEPROM driver
  and no dump of this unit's content, so it is not used; the golden-module ratios in the 3A library are only the
  reference to compare a unit's EEPROM values with and say nothing about this unit.

## 13 Dec 2026: 0125, fixes from the review of the branch

- **Highlights with lens shading on.** 0122 divided every statistics sample by the frame-mean gain (1.59 main, 1.65
  front, 1.94 wide), so a clipped pixel read 0.63 / 0.61 / 0.52 of white and the exposure control's highlight limit
  (0.9 x white, 0031) and clip detection (0.92 x white, 0114) could never trigger: a bright sky stayed blown out.
  Now the statistics (`swstats_cpu.cpp`, arithmetic in `a6l_lsc_stats.h`) build the luminance histogram from the
  real values and then move only the samples that do not matter for highlights: the bins from 0.88 x white up and
  the brightest 2 x (1 - highlightQuantile) of the samples stay where they are, all other samples are moved
  towards black by one factor chosen so that the mean the exposure control computes is the real mean divided by
  the gain, as before. The colour sums and the focus measure are divided as before. The IPA module is not changed
  (its signature stays valid).
  Limits: when the bright part alone holds more light than mean / gain allows (a large clipped sky), as many of its
  samples stay as the mean allows (never fewer than the quantile needs) and the clipped share reads lower than it
  is; limit and clip detection still trigger. The exposure control now sees the highlights of the corrected
  picture, which are up to three times brighter in the corners than without the correction: it will cut exposure
  (by at most highlightMaxCut, 0.5 EV) in more scenes than r14 did. That is the tuning's intent, but the look has
  not been judged on a phone.
- **What the kernel really applies** is read from the kernel (kernel patch 0008, read-only control "ISP State"), not
  from `/sys/module/qcom_camss/parameters/a6l_isp_lsc` with a guess when the read fails. Before the stream: the
  mesh is sent only when the kernel says its switch is on. At the first frame of every stream: the statistics are
  compensated, and a low-light mesh is sent later, only when the kernel reports the block on in that stream (and
  following the gain only when it reports that too). Unknown counts as off: a kernel without the control (m6, m7)
  gets the all-1.0 mesh, so with it there is no lens shading correction.
- **Switches for a first run** (next section): `.lsc.live` and `.abf.live` are new.
- `updateLsc()` no longer hands a gain that is not a number to `lround()`; such a gain counts as normal light, as in
  `updateAbfProfile()`.

Tests: `tests/test_stats_lsc.cpp` is compiled together with the tree's real `swstats_cpu.cpp` (only logging, shared
memory and the buffer mapping are stubbed) and feeds NV12 frames through `SwStatsCpu::processFrame()`: an even
scene, a clipped sky (30 %), clipped lamps (2 %), a nearly clipped area, a light source too small to count, sweeps
over the exposure, white and black frames, centre-weighted metering, for the three cameras' gains and tuning values.
The exposure control's own formulas (copied from the signed module's `agc.cpp`, named in the test) are then applied
to the histogram: mean = real mean / gain within 1 %, the clip detection and the highlight limit true where they
should be, exposure cut; 210 checks. `run-tests.sh` also builds the test with the gain handed over the 0122 way and
requires it to fail (83 of 207 checks fail: every highlight check, and a few of the 1 % mean checks where all
samples fall into one bin; the same result on the unchanged 11 Dec tree). What it
does not cover: `debayer_hwisp.cpp` itself is not run on the host (the decision "what is applied" is in `a6l_lsc.h`
and tested in `test_lsc.cpp`, 48 checks; the calls around it are only compiled), and the real control loop over
several frames.

## 15 Dec 2026: second picture-quality round (kernel 0009, 0126, 0127)

Written after the owner compared rel8 with the stock phone: backlit scenes darker than stock, slower focus, colours a
little flat, live view softer. No phone was available: everything below is host-tested, simulated or
cross-compiled, and **nothing of it has run on a phone**. Every change has a switch; with the defaults only the
preview sharpening is active.

- `patches/0126` (core tree, after 0125) and `patches/0127` (IPA tree, after 0124; the IPA module changes and must
  be signed again by the owner). Both carry the two shared headers `debayer_params.h` and `swisp_stats.h`, which
  must be the same in both trees. Kernel: `../../../kernel/camera/hwisp/patches/0009` (module "m9").
- New sources: `src/a6l_tone_follow.h` (core: steps of the tone curve, which LUT made a frame),
  `src/a6l_preview_sharp.h`, `src/a6l_look.h` (same file in both trees), and copies of the IPA tree's
  `a6l_tone_ae.h`, `a6l_af_fast.h`, `af_search.h`, `a6l_aeawb.h` for the host tests (`run-round2.sh` compares them
  with an IPA tree named by `A6L_IPA_TREE`). `src/a6l_lut_session.h` is now the tree's file with the tone gain.
- `src/R14-TREE-SHA256SUMS` still describes the r14 tree; it was not redone for this round.

### A. Tone curve that follows the scene (`tone`, default 0 = off)

Before: one tone LUT per stream and an exposure that may go at most `highlightMaxCut` (0.5 EV) under the mean
target, so a window clips, and what the mean does to a room in front of it nothing gives back.

Now, with the switch on and a kernel module with patch 0009 (the core asks for live LUT loads through the new
control and says so in the log; with an older module the switch has no effect):

- The exposure control (`a6l_tone_ae.h`, called from `agc.cpp`) may cut the exposure further for clipped
  highlights, up to `toneMaxCut` (1.3 EV), but never more than `highlightMaxCut` beyond what the tone curve of the
  frame it is looking at already gives back, and it holds the exposure down while the curve is still on its way
  back (no dip and no flash). When the median of the picture is under half its mean (backlit) it raises the
  exposure by up to `toneBacklightExposure` (2 EV) and asks for up to `toneBacklightMax` (0.7 EV) of lift. The
  measured cut and backlight are smoothed and held inside a band of `toneHold` (0.12 EV), so a scene that stands
  still gives an exposure and a curve that stand still. All of it fades out between analogue gain 4 and 12.
- The wish goes to the core as a tone gain G: the LUT becomes the session's curve read at G x / (1 + (G - 1) x)
  (shadows and mid-tones lifted by up to G, white stays white). The core (`a6l_tone_follow.h`) moves the LUT in
  steps of 0.04 to 0.12 EV, at least 6 frames apart, not before the kernel reports the previous LUT in use, with a
  dead band of 0.05 EV and 0.12 EV to turn round.
- The statistics are linearised with the LUT that made each frame: the kernel reports the generation in the
  hardware and the frame counter at its bank switch; the two frames after a switch may be either and are left
  out of white balance and exposure.

`tests/sim_tone.cpp` runs the real headers in a model of sensor, kernel guard and scene. Its figures (reference
surface, 8-bit output code; "today" = switch off): desk to a window 40 times brighter over 35 % of the frame: room
2.9 today, 52.6 with the switch, never under 50.8 on the way, no flash when the window leaves; front camera, face
before a lamp: 36 today, 102 with the switch (133 without the lamp); a still backlit scene with 3 % noise: one LUT
in 20 s; a window appearing at once: the room ends at 74 (today 28) after settling at 64 and rising for about 3 s.
The largest change of the picture by one LUT switch is 4.8 codes. These are properties of the model: the balance
between room and window (`toneBacklightExposure`, `toneMaxCut`) is a guess that needs the owner's eye, and the
share of the frame at white grows with it (1.5 % to 15 % in the first scene).

Not done: face detection or any metering window; local tone mapping; the stock tone data was not used.
Found on the way: front and wide have `clipBoost: 3.0` (main was set to 1.0 on 12 Oct because a small blown-out
window blacked out the room); in the simulation that is what takes the face before a lamp from 134 to 36. The
switch `aeclip` (tenths; default -1 = the tuning file) overrides it at run time: `aeclip 10` is the main camera's
value. With `tone` on the boost only counts inside the bounded cut.

### B. Focus (`affast`, default 0 = off)

How long a refocus takes today, from the code (`af.cpp`, `af_search.h`, main tuning; 30 frames a second, one focus
sample per statistics frame = every 4th frame = 133 ms): noticing the change needs the median of 5 samples to cross
(3 samples) and then 6 medians in a row, about 8 samples = 1.07 s (0.8 s when the brightness changed too); then up
to 4 samples (0.53 s) until two medians agree; the local climb takes 8 frames per lens position (settle, 2
samples), typically 2 or 3 positions = 0.5 to 0.8 s. Together 1.6 to 2.4 s; when the local climb fails, a full
sweep follows (5 or 6 coarse positions of 4 frames, 3 fine ones of 8 frames) = about 1.5 s more. Most of the time
is waiting for samples, not moving the lens.

With the switch the core measures the focus window on every frame (`swstats_cpu.cpp`, same arithmetic, tagged
with the frame number) and the IPA module uses those samples: 1 = while watching a focused scene (median of 7
frames, 9 in a row, about 0.4 s instead of 1.07 s), the search as today; 2 = in the search too (3 samples per
position, 6 frames instead of 8); 3 = and 3 frames of settling instead of 4.

`tests/sim_af.cpp` (the real search, a model of the glue, lens and noise; 400 sessions per row). Refocus after a
pan, median, mid noise: today 1.27 s (far to near) and 1.80 s (near to far); switch 1: 0.87 and 1.27 s; switch 2:
0.73 and 1.03 s; switch 3: 0.67 and 0.93 s, with the same accuracy, **if the noise of the measure is independent
from frame to frame**. That is not known: the only logs are 133 ms apart. If the noise is the same for four
frames (the other bound), every level of the switch costs accuracy and stability in the simulation (rescans on a
still scene 0.5 to 0.7 a minute against 0, lens further than 20 DAC from the peak at the end in 6 to 15 % of the
pans against 0 to 6 %) for the same gain in time. With the switch on the IPA logs the spread and the frame-to-frame
correlation of the measure at a still lens (`A6L_AF_FAST noise ...`): that line decides which level is right.
The lens model (there two frames after the move) and the 3-frame settle of level 3 are not measured either.

Phase detection: the stock phone uses it on the main sensor. Here the sensor driver
(`kernel/camera/imx576_a6l.c`) has three modes whose register tables are the stock ones; each writes 0x3e20 = 1
and 0x3e37 = 1, which on related Sony sensors are the phase-detection output settings (from memory of those
sensors' drivers, not verified for this one). So the sensor may already be sending phase data on a second CSI-2
data type, but nothing exposes it: the driver has one source pad, one media bus code and no frame descriptor, the
camss path of this port captures the picture's data type into one video node, and no code reads phase pixels.
Using it needs the data type and layout of that output, a second capture path (an RDI line of camss) for it, the
calibration (the stock phone's is in its proprietary tuning) and a phase-to-defocus algorithm: not small, not
started.

### C. Colour and contrast (`look`, percent, default 0 = off)

From the tuning files and the tone code, not from pictures (there are no picture pairs): front and wide use
gamma 3.2 with contrast 1.3 and no black point. Without a black point the LUT has no toe, so a level of 2 % of
the range is shown at code 39 (main, with black point 0.012: about 8): lifted, grey shadows are the most likely
reason those two look flat. Main: stock matrices with saturation 1.15 and contrast 1.125; nothing stands out, a
little more of both is a matter of taste. `a6l_look.h` at 100: contrast + 0.03, saturation + 5 %, black point at
least 0.003 (which on front and wide brings the toe in: 2 % goes to about code 17, mid-grey from 122 to 110).
Other values scale the contrast and saturation; the toe is there at any value above 0. A proposal to look at.

### D. Preview sharpening (`lightsharp`, percent, default 100 = on; 0 = the plain copy of 0116)

`a6l_preview_sharp.h`: c + amount x core(c - blur) with a 3 x 3 kernel on pixels two apart: it lifts detail of
about four pixels (two on the screen after the HAL's scaling), leaves the pixel-to-pixel pattern and anything
under 1.5 codes alone, and limits a fringe to 5 codes. Amount 0.55 up to gain 2, 0.2 at gain 16. Saved pictures
are untouched. Cost: 2.65 ms for a 2880 x 2156 frame on one core of the build machine (vectorised; the phone's
compiler vectorises it too, checked in the arm64 object, and the arm64 build passes the test under qemu). On the
phone that is an estimate of 13 to 20 ms of one fast core, split over the four copy threads about 4 to 6 ms per
preview frame of a 33 ms period. Not measured on the phone: if the live view stutters or the phone gets warmer,
set `lightsharp` to 0.

### Round 2 switches

Read at every camera open, like the others (`persist.vendor.a6l.hwisp.`; all five have an exact-name entry in
`camera/sepolicy/system_ext/private/property_contexts`):

| Property | Default | Values |
|---|---|---|
| `tone` | 0 | percent of the full strength; 100 to try. Needs kernel module m9, new `libcamera.so` and the new IPA module. |
| `affast` | 0 | 1 watching, 2 and the search, 3 and the shorter settle. Needs new `libcamera.so` and the new IPA module. |
| `look` | 0 | percent; 100 to try. Core and IPA module. |
| `lightsharp` | 100 | percent; 0 = off. Core only. |
| `aeclip` | -1 | tenths of `clipBoost`; -1 = the tuning file (main 1.0, front and wide 3.0). IPA module only. |

Log lines (`logcat | grep A6L_`): `A6L_HWISP: round 2 switches: ...` at every open; `A6L_TONE: the kernel loads LUT
changes into this stream ...`, `A6L_TONE frame N: LUT n with tone gain x EV ...`, `A6L_TONE: n LUTs loaded in this
stream ...` (core) and `A6L_TONE frame N cut wanted ...` (IPA); `A6L_AF_FAST: switch ...` and `A6L_AF_FAST noise
...`; `A6L_LOOK: switch ...`; `A6L_HWISP: preview sharpening N/64 ...`.

Partial sets (read from the code, not tried): new `libcamera.so` with the installed IPA module: `tone`, `affast`
and `look` (its saturation part) do nothing or half; the shared structures keep their size (the new statistics
fields sit in former padding, the new parameter is appended and reads 0 = no wish). New IPA module with the old
`libcamera.so`: the flags are never set, so tone and fast focus stay off. Kernel m8: `tone` logs "kernel without
live LUT loads: no effect".

Tests: `tests/run-round2.sh`, called by `run-tests.sh`: `test_tone.cpp` (119 checks), `sim_tone.cpp` (32),
`sim_af.cpp` (64), `test_preview_sharp.cpp` (15), 25 more checks in `test_stats_lsc.cpp` (structure layout, tone
flag, focus measure on the frames between) and the kernel's section G. Each is also built against weakened code
(nine variants for the tone path, one each for the others) and must then fail on a named check.

## Switches of the three new hardware features

All are read at every camera open (`configure()`), so `setprop` followed by closing and opening the camera is
enough; no root and no kernel parameter is needed. Defaults: everything on.

| Property (`persist.vendor.a6l.hwisp.`) | Default | Effect of the other value |
|---|---|---|
| `lsc` | 100 | 0: lens shading off. The all-1.0 mesh is written (the kernel leaves the block off, and another camera's mesh cannot stay), nothing is compensated. 1..99: that share of the correction. |
| `lsc.live` | 1 | 0: the mesh of the stream start stays for the whole stream; the kernel's mesh table is never changed while streaming. |
| `lsc.ae` | 1 | 0: correction on, exposure statistics not compensated. |
| `abf.live` | 1 | 0: the noise table is never changed while streaming: one strength (96) per stream, written before the stream starts, no stock profile. This is the fixed-strength behaviour of 0120. Bad pixel correction still follows the gain. |
| `abf.stock` | 1 | 0: no stock noise profiles; the reference profile scaled by the strength, which still follows the gain while streaming (0120 with kernel 0005). |
| `nr` | 100 | 0: noise filter off. |
| `awblocus` | 15 | 0: white balance hold off (IPA 0124; the IPA reads it at every camera open too). |

`adb shell setprop` and the SELinux policy: `persist.vendor.a6l.*` is a vendor-internal property type in this tree
(`hals/sepolicy/property.te`), the camera service may read it, and only vendor init and four A6L services may set
it. On a user build under enforcing, `setprop` from the adb shell is therefore refused until the policy allows it
(not part of this folder, NOT done). On a build with a root shell it works as it is.

## Installing

One set, built together: `qcom-camss.ko` (m8), `lib64/libcamera.so` (r14 + 0118..0123 + 0125),
`lib64/hw/camera.libcamera.so` (0121; 0125 does not change it), `lib64/libcamera/ipa/ipa_soft_simple.so` with its
`.sign` (0124), the three `<tuning>_stock.yaml` tables next to the tuning files. `libcamera.so` must carry the
public key that made the `.sign` (`prebuilt/ipa-public-key.pem`).

What a partial set does (none of it tried on a phone; "expected" = read from the code):

| Installed | Result |
|---|---|
| new kernel module (m5 or later) + old `libcamera.so` (r14, the one in `prebuilt/` today) | **Noise filter strength inverted** (r14 applies its 0112 workaround to a control that is now the true strength: more gain, less filtering) unless `persist.vendor.a6l.hwisp.abffix=0` is set. No lens shading, no stock profiles (r14 sends none; the kernel defaults leave both off). |
| new kernel module + `libcamera.so` of 11 Dec (0120..0123 without 0125, WSL `camera-iq-20261211/out-de`) | Lens shading on, but the highlight defect above. Do not install it. |
| new `libcamera.so` + installed kernel module (m4) | The 0120 fallback: fixed noise strength per stream, no lens shading, no stock profiles, statistics untouched. |
| new `libcamera.so` + m6 or m7 kernel module | Noise filter fine (profiles with m7). No lens shading (no state control: all-1.0 mesh). Table reloads guarded by time only (see the kernel README: not safe below 10 fps). |
| new `libcamera.so` + old IPA module (r12, installed) with its old `.sign` | Works as before, without the white balance hold. Expected. |
| new IPA module without its new `.sign`, or with a `libcamera.so` carrying another public key | The signature does not verify: libcamera then does not load the module into the camera service but tries to run it in a separate process through `libexec/libcamera/soft_ipa_proxy`, a path not tested here. It must not be installed that way. |
| new IPA module + `.sign` + old `libcamera.so` (r14, same public key) | Expected to work with the hold (0124 changes no interface); not tried. |
| no `<tuning>_stock.yaml`, or a section missing | That correction is off (lens shading, stock profiles, hold: one section each); nothing else changes. |
| old HAL (r15, installed) + new `libcamera.so` | Not tried. The new HAL only adds the video colour tag (0121) to r15 + 0118 + 0119. |

Nothing enforces the first row. Two cheap ways to make the new kernel safe with the old library by default, neither
implemented (no test yet):

1. Ship `persist.vendor.a6l.hwisp.abffix=0` as a default property in every image that carries a kernel module with
   patch 0005. r14 then writes the true strength; libcamera with 0120 or later ignores the property on such a
   kernel. It would be wrong only for the pair "m4 module + this property", which an image build cannot produce.
2. In the kernel: keep the m4 meaning of the "ISP Noise Filter" control until user space has read "ISP
   Capabilities" (r14 never reads it, libcamera from 0120 on reads it when it opens the control node), and forget
   that at the last close. This needs the m4 path kept next to the new one and host tests for both orders.

## Stock tuning tables

The meshes, noise profiles and reference points are the device maker's tuning. They are not in this repository and not in the libcamera binary:

    python3 tools/extract_stock_tuning.py --vendor-lib firmware/extracted/vendor/lib \
        --out firmware/extracted/camera-iq-20261211/tables

writes `imx576_a6l_stock.yaml`, `s5k3t1_stock.yaml`, `hi846_stock.yaml` into the git-ignored folder. libcamera
reads `<tuning>_stock.yaml` from the folder of `<tuning>_hwisp.yaml` (`/vendor/share/libcamera/ipa/simple/`); without
the file (or without one of its sections `lsc`, `abf`, `awb`) that correction is off and nothing else changes.
`../libcamera-vendor.mk` copies the files into the image from `$(A6L_STOCK_TUNING_DIR)` in the build tree (default
`vendor/hisense/a6l-stock-tuning`); a missing file gives a build warning, not an error. The release prep has to put
the three files there (not done yet; the copy rule was tried with GNU make only, not in an image build). Whether
the tables may be published is the owner's decision.

The parser's offsets are checked on every run (version word, table size words, flags, ordered trigger points, rising
noise tables, reference points in colour-temperature order) and by `tests/test_extract.py`: synthetic libraries, 87
values read by hand with `od`, the generated files read back, and Qualcomm's labelled reference headers of another
sensor (imx362) against that sensor's stock libraries (12,376 gains in 56 tables, and all 640 numbers of the ABF
section, equal), which proves offsets, table order, channel order and the ABF field layout. For the white balance
reference points no labelled reference was found: their place comes from the field order of the public 3A header and
is checked only by what the numbers must be. The real profiles go through the libcamera and the kernel arithmetic
and are compared with stock's arithmetic written again in floating point (worst difference 1 table step).

Which binary this is: `prebuilt/lib64/libcamera.so` is still r14 and `prebuilt/lib64/hw/camera.libcamera.so` r15 (log
strings, checked on 11 Dec 2026, not by a rebuild). The binaries with 0120..0122 are in WSL
`/home/a6l/camera-iq-20261211/out/` (built with the public key of `prebuilt/ipa-public-key.pem`, so the installed
IPA module's signature still verifies), those with 0123 and the IPA module with 0124 in `.../out-de/`. The IPA
module with 0124 was signed on 13 Dec (`out-de/ipa_soft_simple.so.sign`, by the owner; the signing key is readable
by root only). The binaries with 0125 are in WSL `/home/a6l/camera-iq-20261213/out/` (13 Dec, same recipe and same
public key; the recipe was first proved by rebuilding the 11 Dec `libcamera.so` and HAL byte for byte): a new
`libcamera.so`, the HAL (identical to the `out-de` one), `qcom-camss.ko` m8, and unchanged copies of the signed
IPA module and its `.sign`, which `openssl dgst -sha256 -verify prebuilt/ipa-public-key.pem` accepts.
None of this has run on a phone. NOT checked: that applying 0001..0119 to
libcamera v0.7.2 gives exactly the r14 tree; the full tree is still in WSL
(`/home/a6l/hwisp-r6-20261006/core-r14/src-raw-calibration-link-r6z-20261004`).

The device-side patches of the October rounds (0201..0205a) changed files of this repository and are not kept here.
Review of 11 Dec 2026: `docs/review-20261211/camera-isp.md`.
