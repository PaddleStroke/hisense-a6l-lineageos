# Camera "hardware ISP": picture quality against stock, then code review (11 Dec 2026)

Read-only review. Nothing was built, flashed, run on the phone or changed in the repository or in WSL.
This file is the only file created.

How to read the marks:

- **VERIFIED (me)**: I read the code path and, for register claims, compared it with the Qualcomm source mirror in
  WSL (`/home/a6l/isp-work-20261006/qti`, mm-camera isp2 modules for VFE 4.8).
- **VERIFIED (sub-review)**: read end to end by a delegated reviewer in this session; I re-checked the items that
  carry a recommendation (said so where done) but not every line reference.
- **UNVERIFIED**: stated as such. Nothing in this report was confirmed on hardware.

Sources reviewed:

| What | Where |
|---|---|
| Kernel ISP driver (final, "m4") | `firmware/extracted/hw-isp-20261006/m3/src-m4/camss-vfe-4-8-isp.c` (868 lines) and `.h`. Byte-identical to the copy in the last kernel build tree, WSL `/home/a6l/idn-vma-20261014/custom/camss/`. |
| Kernel hooks | diff of that tree against the pre-ISP base `/home/a6l/isp-work-20261006/camss-rom1` (`camss-vfe.c`, `camss-vfe-4-8.c`, `camss-vfe-gen1.c`, `camss-ispif.c`, `camss-video.c`, `camss.c`) |
| libcamera core r14 (installed `libcamera.so` c78bfe0a) | WSL `/home/a6l/hwisp-r6-20261006/core-r14/src-raw-calibration-link-r6z-20261004/` (`src/libcamera/software_isp/debayer_hwisp.cpp`, 1415 lines) |
| IPA r12 (installed `ipa_soft_simple.so`) | WSL `/home/a6l/camera-iq-20261008/ipa-r12/src-r6/src/ipa/simple/` |
| Installed tuning | `device/hisense/a6l/camera/libcamera/prebuilt/share/libcamera/ipa/simple/*_hwisp.yaml` |
| Stock tuning | `firmware/extracted/vendor/lib/libchromatix_*`, `libmmcamera_*`, `firmware/extracted/vendor/etc/camera/*.xml` |
| Earlier project analysis | `firmware/extracted/hw-isp-20261006/README.md`, `firmware/extracted/camera-iq-20261008/README.md`, `docs/upstreaming.md` |

Abbreviations for file references:

- **K** = `firmware/extracted/hw-isp-20261006/m3/src-m4/camss-vfe-4-8-isp.c`
- **HW** = `src/libcamera/software_isp/debayer_hwisp.cpp` in the core r14 tree
- **ST** = `src/libcamera/software_isp/swstats_cpu.cpp` in the core r14 tree
- **HAL** = `src/android/camera_device.cpp` in the core r14 tree
- **IPA/x** = `algorithms/x.cpp` in the IPA r12 tree

---

## 0. What the "hardware ISP driver" is

It is two pieces of this project's own code, both written on 6-12 October 2026:

1. **Kernel:** `camss-vfe-4-8-isp.c` plus hooks in qcom-camss. Upstream camss registers only the three raw-dump
   (RDI) lines on SDM660. This code adds the VFE pixel (PIX) line and programs the VFE 4.8 Bayer pipeline: demux,
   bad-pixel correction (BPC), Bayer noise filter (ABF), black level (BLS), demosaic with white-balance gains,
   3x3 colour matrix, RGB tone table (512 entries through the DMI port), RGB to YCbCr, then the upstream scaler,
   crop and NV12 write masters. It is driven by about 20 private V4L2 controls on `msm_vfe0_pix`.
2. **libcamera:** `DebayerHwIsp`, a backend inside the software-ISP class of the "simple" pipeline handler. It
   writes those controls from the IPA's parameters, rebuilds AE/AWB/AF statistics on the CPU from the 8-bit NV12
   the VFE wrote, and does CPU post-processing (chroma denoise, two-scale detail enhancer) while copying the
   frame to the output buffer.

**It is not in git.** `firmware/` is ignored, so the kernel source, kernel patches 0000-0004 and libcamera patches
0101-0119 exist only in the untracked `firmware/extracted/` folders and in root-owned WSL directories. Git holds
only the built `libcamera.so`, the IPA and the tuning files. `device/hisense/a6l/camera/libcamera/patches` stops
at 0029 and `device/hisense/a6l/kernel/camera/patches` has no hardware-ISP patch. See R1 in part B.

Overall verdict on the code: the register programming is correct (checked field by field, section B.1), the
pixel loops are clean, and it runs all three cameras at 27-30 fps. The picture gap to stock is mostly **missing
stages and missing per-sensor data**, plus one real noise-filter bug that changes quality from one camera session
to the next.

---

# PART A. Picture quality against stock

## A1. Stage by stage: stock against ours

Stock = Qualcomm mm-camera: VFE 4.8 hardware blocks, then the CPP post-processor, tuned by per-sensor "chromatix"
data. Stock values quoted below were decoded from the stock files in this session (section A2).

| Stage | Stock | Ours today | Gap |
|---|---|---|---|
| **Black level** | Main: linearization table, knee at 64.0-64.2 (RAW10) per channel. Front and wide: 64 split between linearization and BLS. | One offset of 64 for all channels in the VFE BLS block (IPA/blc:45-56, K:307-313). | None worth fixing. Our 64 is right. |
| **Lens shading** | VFE mesh rolloff, 17x13 grid per channel. Main corner gain R 2.88, G 2.76, B 2.56 (1.46 EV). Front 1.64 EV, wide 1.68 EV. Backed off in low light (main 0.40 EV). Per-unit correction from the sensor EEPROM, and a per-frame colour-shading adapter ("tintless"). | **None.** No rolloff block programmed (K:7-10), no LSC in the IPA. The AE target carries a x1.532 fudge for it (`imx576_a6l_hwisp.yaml`). | **Largest single gap.** Corners are up to 1.5 EV darker than stock and carry a colour shift (uncorrected corners: B/G +8 %, R/G -4 % on main). It also biases grey-world AWB. |
| **Bad pixels** | BPC, BCC, a second BPC stage and PDAF pixel correction, tuned per gain. | VFE BPC with Qualcomm reference thresholds, strength from the gain (K:514-529, HW:1362). | Small. Stock thresholds can be lifted. |
| **Bayer noise filter (ABF)** | ABF v3.4 with six gain regions of measured noise profile per sensor, radial strength, block matching. | Same hardware block, but with the reference profile of another sensor (IMX362 at 8x) scaled by one number, block matching level 0, **and a session bug** (B.2 K1): the profile is latched at stream start from whatever the previous session left. | Medium, and inconsistent between sessions. |
| **Green imbalance (GIC)** | On. | Off. | Small (fine maze pattern on flat areas at some gains). |
| **Demosaic** | demosaic48 with per-sensor, per-light parameters. | Same block with fixed reference parameters (K:330-341). | Small. |
| **White balance** | Grey-zone AWB around measured reference points for six illuminants (D65 to Horizon), gain limits, per-unit correction from EEPROM golden ratios. | Grey world on reconstructed statistics, capped at 4.0, damped (IPA/awb:142-195). The product turns on the sturdier statistics of patch 0106 (`libcamera-vendor.mk:35`, `persist.vendor.a6l.hwisp.awb=1`): clipped and crushed samples are left out and a "near grey under the current gains" zone is kept (ST:797-814). There is still no illuminant knowledge and no per-unit calibration. | **Large in some scenes.** A scene dominated by one colour is neutralised: the earlier desk test measured R/G 0.877 on a neutral object against stock's 1.007. |
| **Colour matrix** | Per illuminant and light level, interpolated by the AWB decision. | Main: the four stock matrices (A, TL84, D50, D65) interpolated on an uncalibrated colour-temperature estimate. Front and wide: one matrix each. | Medium on front and wide; on main the matrices are stock's but their selection depends on the weak AWB. |
| **Tone curve** | Three 512-entry gamma tables (default, low light, outdoor) plus **local tone mapping on main** (global tone mapping on front, both on wide). | One static 512-entry table per session for R, G and B, built from gamma, contrast and a black toe. DRC is off because the kernel reloads the table only at stream start. | Medium: no per-scene adaptation, so backlit scenes clip or go dark where stock compresses. |
| **Chroma processing** | Chroma enhancement tuned per illuminant, chroma suppression in highlights and shadows, skin and memory-colour enhancement, lateral chromatic-aberration correction. | Fixed BT.601 conversion (K:356-372); saturation 1.15 folded into the main CCM. | Small to medium (colour fringes at contrast edges, saturation of clipped highlights). |
| **Luma and chroma noise reduction** | CPP wavelet NR (multi-scale, luma and chroma) with Hisense-tuned noise profiles per mode. | No luma NR beyond the ABF. CPU chroma low-pass at half resolution (5x5, second wider pass from 4x gain). No temporal NR. | Medium in low light (coarser chroma blotches, more luma grain or more smear depending on the session bug). |
| **Sharpening** | CPP ASF 9x9 with gain regions, applied after an upscale to 12 MP. | CPU two-scale enhancer on 8-bit luma with coring and halo clamp (HW:158-274). The earlier offline test put it at 0.45-1.0 of stock's band power with matching edge width. | Small now. |
| **Multi-frame, HDR** | Hisense libraries for low-light multi-frame, HDR, super-resolution, beauty and AI scene detection are shipped. Whether they run by default is not shown by the files. | None. A still is one preview-cadence frame, up to 1/15 s. | Unknown size; out of reach at reasonable effort. |
| **AE** | Luma targets by light level, 367-entry exposure table, anti-banding. | Whole-frame mean on reconstructed luma every 4th frame, highlight cut of at most 0.5 EV, **no 50/60 Hz anti-banding** (no code for it in the IPA; the HAL still advertises the modes). Frame extension to 1/15 s starts at 4x gain. | Medium: banding under mains-powered lamps is possible; more motion blur than stock indoors (earlier test: 61.6 ms against stock's 33 ms). |
| **AF** | Closed AF with EEPROM infinity/macro calibration and PDAF on main. | CPU contrast AF at 7.5 Hz with hand-measured DAC range. | Slower; accuracy looked adequate in the earlier tests. |
| **JPEG** | Quality 98, 4:2:0 (measured on the three stock photos in `pictures/`). 12 MP file upscaled from the 2880x2156 binned frame. | Quality from the app, 95 when absent; native 2880x2156. | Negligible. |
| **Video range tag** | Correct. | VFE output is full-range BT.601, but the HAL sets no dataspace, so recordings are tagged limited BT.709. Still open in r14/r15 (no patch 0105-0119 touches it). | **Visible in every video:** crushed blacks, clipped highlights, about +16 % contrast and +14 % saturation on playback (measured in the earlier analysis). Preview: not checked. |
| **Per-sensor tuning** | About 13 chromatix libraries per sensor mode. | One yaml per sensor; front and wide have a single CCM and a tone curve without black toe. | Front and wide are the least tuned. |

## A2. Where the stock tuning lives and what can be lifted

Stock vendor files are in `firmware/extracted/vendor/` (the copy under `firmware/stock-files-20260914` is partial).
Every chromatix library carries version 0x0310.

| Type | Main IMX576 (2880x2156 mode) | Front S5K3T1 | Wide Hi-846 |
|---|---|---|---|
| Common (black, linearization, lens shading) | `lib/libchromatix_imx576_hmct_9ak04b_common.so` | `..._s5k3t1sp_hmct_hxsef02_common.so` | `..._hi846_hmct_d8h02f_common.so` |
| ISP (ABF, BPC, demosaic, CCM, gamma, tone, chroma) | `..._snapshot_quarter.so` | `..._snapshot.so` | `..._snapshot.so` |
| CPP (sharpening, wavelet NR) | `..._cpp_snapshot_quarter.so`, `..._cpp_preview_quarter.so`, `..._cpp_video.so` | `..._cpp_snapshot.so` etc. | same pattern |
| 3A (AWB, AEC, AF) | `..._default_preview.so`, `..._default_video.so` | `..._a3_zsl_preview.so` | `..._a3_zsl_preview.so` |
| Mode map | `etc/camera/imx576_hmct_9ak04b_chromatix.xml` | `etc/camera/s5k3t1sp_hmct_hxsef02_chromatix.xml` | `etc/camera/hi846_hmct_d8h02f_chromatix.xml` |
| EEPROM reader | `lib/libmmcamera_imx576_hmct_eeprom.so` | `lib/libmmcamera_s5k3t1sp_hmct_eeprom.so` | `lib/libmmcamera_hi846_hmct_eeprom.so` (in-sensor OTP) |

**Key finding of this review: the public Qualcomm 0x0310 header layout matches these libraries** when compiled
for 32-bit ARM. The October colour audit had concluded that the public offsets could not be used; that mismatch
came from compiling the headers on a 64-bit host. Three independent anchors match in the ISP library (colour
matrices, gamma at file 0x8920, GTM at 0xad20; struct size 70,460 = data size - 8) and three in the 3A library.
So most stock numbers can be read by parsing, with no reverse engineering. VERIFIED (sub-review; I did not re-run
the decoder scripts, which are in the session scratchpad and are not kept).

**Readable now by parsing (file offsets for the main sensor):**

| Data | Where | Decoded value (main) |
|---|---|---|
| Lens shading meshes, 17x13 x 4 channels, 14 tables | common library, from 0x5634 (3,540 bytes each): normal, low light, golden, LED | Only the TL84 table is populated per condition; the A, D65 and H tables are flat 1.0. Normal TL84 corner/centre: R 2.878, Gr 2.757, Gb 2.758, B 2.556. Low-light TL84: 1.32. |
| Black / linearization | common library 0x5094 / 0x51c4, BLS 0x5564 / 0x5584 | 64 RAW10 on all three sensors |
| Gamma tables (512 x 14 bit, same format as our kernel LUT control) | ISP library 0x8920 default, 0x9520 low light, 0xa120 outdoor | default: index 64 = 5886, 128 = 9317, 256 = 12736, 511 = 16336 |
| AWB reference points (R/G, B/G) | 3A library 0x4038 | D65 0.4000/0.6861, D50 0.4553/0.5407, TL84 0.5707/0.4187, CW 0.5198/0.4010, A 0.7196/0.3393, H 0.9445/0.2105; gain limits 0.5-3.99 |
| AWB golden-module ratios | 3A library 0x7b80 | R/Gr 0.5361, B/Gr 0.5498 (front 0.5439/0.6211, wide 0.4717/0.6240) |
| AE luma targets and exposure table | 3A library 0xe274, 0xcc04 | targets 54/50/45/33 of 255 by light level; 367-entry table |
| ABF v3.4, BPC/BCC, GIC, demosaic, chroma enhancement, chroma suppression, skin, CAC | ISP library, offsets 0x2308, 0x41cc, 0x3af0, 0x4534, 0x7350, 0x7d1c, 0x7d80, 0x7b88 from the VFE block at file 0x4030 | present and enabled on main; values not all dumped |
| Tone mapping switches | ISP library | main: GTM off, **LTM on**; front: GTM on, LTM off; wide: both on |

**Needs more work:**

- **CPP sharpening and wavelet NR tables.** The headers (`chromatix_cpp.h`) are public but were not in the local
  mirror; the structure was only recognised by size (six regions of 2,768 bytes for the 9x9 sharpener, noise
  profiles of 584 bytes). They are of limited use to us anyway: we have no CPP driver, so only the noise profiles
  would transfer, to a software filter. UNVERIFIED labels.
- **Per-unit calibration** (AWB unit ratios, lens-shading mesh, AF infinity/macro DAC). It is in the sensor
  EEPROM, not in any file. Stock reads it for all three sensors (`etc/camera/camera_config.xml`; three
  `qcom,eeprom` nodes in `firmware/extracted/device-trees/stock-00.dts:10318/10346/10374`; main at I2C 0xB0
  8-bit). **Our port reads no EEPROM at all**: no `nvmem`, `eeprom`, `otp` or `at24` in
  `device/hisense/a6l/kernel/camera/imx576_a6l.c`, `s5k3t1.c`, the hi846 patches or
  `device/hisense/a6l/kernel/a6l-camera-v75.dtso`. VERIFIED (sub-review, by search).
- **Tail of the 3A library** (AF tuning): the public struct is 44 bytes longer than the data. UNVERIFIED.
- **Hisense multi-frame, HDR, beauty libraries**: closed code; not liftable.

## A3. Hardware block or software: which route closes which gap

| Gap | VFE block available | Software alternative | Recommendation |
|---|---|---|---|
| Lens shading | `mesh_rolloff44`, registers at 0x6BC, tables through DMI channels 0x0E-0x15 (two banks). It sits after BLS and before demosaic, the right place. Qualcomm's table preparation is public (`isp2/hw/rolloff/mesh_rolloff44/`). The kernel already has a working DMI writer (gamma, ABF). | CPU gain map on the 8-bit NV12: wrong domain (after matrix and gamma), a full extra pass at 6 MP, and it can fix brightness only, not the colour shift. | **Hardware.** No sensible software route. |
| Bayer noise | ABF is already used. | - | **Fix the driver bug and load stock's per-gain profiles** into the existing block. |
| AWB | VFE statistics engines (BG grid) would give raw-domain statistics. | Keep the CPU statistics, add illuminant knowledge to the IPA. | **Software first** (IPA only). Hardware statistics are the long-term answer but a large job. |
| Tone, backlit scenes | LTM block (0x79C, DMI 0x22-0x35) and GTM (0x794). | Per-frame global curve through the existing RGB LUT once it can be reloaded while streaming. | **Existing LUT block with live reload** (the kernel path exists, default off, never tested). The LTM block needs Qualcomm's curve algorithm, which is not in the public source: not worth it. |
| Green imbalance, chroma suppression, CAC | `gic48` (0x6E8), `chroma_suppress40`, `cac47` | CPU versions cost a pass each. | Hardware, but low priority: small visible gain. |
| Luma/chroma NR, sharpening | The CPP. No mainline driver; the frame message is built by closed-era userspace code (public but large). | Current CPU filters. | **Stay in software.** A CPP driver is a project of its own. |
| Statistics (AE, AWB, AF) | BG, BHIST, BF engines with their own write masters. | Current CPU reconstruction from NV12 at 7.5 Hz. | Hardware, later: precise highlight metering, 30 Hz AF, less CPU. Large effort (kernel buffer nodes plus a new libcamera statistics path). |
| Video range | `color_xform46` encoder block is already programmed with an identity matrix (K:295-305). | Tag the buffers as full-range BT.601 in the HAL. | Either; the HAL tag is the smaller change and keeps stills untouched. |

General rule that comes out of this: **everything that must happen in the raw domain (shading, Bayer noise,
bad pixels, green imbalance) belongs in the VFE**, costs no CPU and no frame rate. **Decisions (AWB, AE, tone
choice) belong in the IPA** and need stock's numbers, which are now readable.

## A4. Ranked top five

Effort is agent work plus one attended phone session each. The IPA changes need the owner's IPA signing step.

| # | Change | What the owner would see | Effort | Confidence |
|---|---|---|---|---|
| 1 | **Lens shading correction in the VFE**, with stock's TL84 mesh per sensor and the low-light back-off. Then remove the x1.532 AE fudge. | Corners no longer dark (today up to 1.5 EV on main, 1.6-1.7 EV on front and wide); no bluish corners on white walls and skies; slightly steadier white balance. Corner noise rises at high gain, which is why stock backs off. | Medium: 3-5 days (kernel rolloff block + one array control + libcamera write + yaml). | High that the gap exists (stock data decoded, our code has no LSC). The register programming is new and unproven. |
| 2 | **ABF session bug (K1) and stock noise profiles.** Kernel: correct the blend direction, reload the noise table while streaming, enable the block at every stream start. Then load the per-gain profiles from stock. | Noise no longer depends on what the camera did before: today a night session after a daylight session has **no** Bayer noise filter, and a daylight session after a night session is smeared at about 60 % filter blend. | Small: 1-2 days for the bug, 1-2 more for the profiles. | High for the bug (verified on both sides). Medium for how much the stock profiles add. |
| 3 | **AWB with illuminant knowledge**: keep only samples close to the line through stock's six reference points, project the result onto that line, and derive the colour temperature from it. Later: per-unit correction from the EEPROM. | Fewer colour casts in scenes with one dominant colour (wood, grass, brick, skin close-ups) and in mixed light; more repeatable colour between shots; better matrix choice on main. | Medium: 2-4 days, IPA only. | Medium-high. The reference points are in sensor-ratio units and must be mapped to our gain convention; check with one grey-card shot per light. |
| 4 | **Video range tag** (HAL dataspace full-range BT.601, or limited-range output for video streams). | Videos stop looking over-contrasted with clipped highlights and orange-leaning skin. No change to photos. Preview: possibly the same improvement, not checked. | Small: about 1 day. | High on the defect (file evidence from October, code shows no fix). |
| 5 | **Per-scene tone**: validate `a6l_isp_live_lut=1` on the phone, then turn DRC back on and add 50 Hz anti-banding in the AE. Optional: start from stock's three gamma tables. | Backlit scenes keep more highlight and shadow detail; no rolling dark bands under LED or fluorescent light. | Medium: 2-3 days; the live LUT path has a known weakness (K3) to fix first. | Medium. |

Cheap extras, each under an hour of work: JPEG default 98 instead of 95; stock demosaic and BPC constants per
sensor; raise `frameExtensionGain` so indoor stills use more gain before 1/15 s (stock used 33 ms at ISO 364
where we used 61.6 ms); give front and wide a small black toe so the shadow slope limit applies.

Not recommended now: CPP driver, LTM block, full-resolution 24 MP mode (stock does not use it either),
multi-frame capture.

### How to compare objectively against stock

The main phone still runs stock and the spare runs the port, so a side-by-side is possible. Both phones on a
support, same position, same minute, same light. Useful scripts already exist in
`firmware/extracted/camera-iq-20261008/scripts/` (`iq-capture.sh`, `iq-analyze.py`) and `.../detail/`
(`edges.py`, `spectrum`, `tone.py`).

| Property | Scene | Measure | Target |
|---|---|---|---|
| Vignetting, colour shading | Evenly lit white wall or a white screen through a diffuser, defocused | Luma ratio corner/centre; R/G and B/G at the four corners relative to the centre | Within 0.15 EV and 2 % of stock |
| White balance | Grey card or white paper filling a third of the frame, in daylight, warm LED, fluorescent; then the same card on a wooden desk and on grass | R/G and B/G of the card in the JPEG; spread over five re-opened shots | Within 3 % of 1.00 and of stock |
| Colour | Printed colour chart, same three lights | Mean colour difference per patch against stock | Report only |
| Tone | Scene with a window and a dark corner | Luma percentiles p5/p50/p95; share of pixels at 255 and at 0 | p5 and p95 within 10 codes of stock |
| Noise | Flat grey area at three light levels (bright, room light, dim), note ISO and exposure from EXIF | Standard deviation of luma and of chroma on the flat area; repeat after a daylight session and after a dim session (bug K1) | Equal across sessions; within 25 % of stock |
| Detail | Printed text and a slanted black/white edge at 1 m | Edge 10-90 % width, MTF50, Laplacian variance | Already close (October) |
| Video | 10 s clip of the tone scene | Luma histogram of decoded frames; colour tags with `ffprobe` | Tags match the data |
| Banding | Room lit by one LED bulb, bright enough for exposure under 10 ms | Row-mean profile of a frame; look for periodic bands | None |

---

# PART B. Code review

## B.0 Map: who does what in the image path

| Stage | Component | Whose code |
|---|---|---|
| Sensor (RAW10, exposure, gain, binning) | `imx576_a6l.c`, `s5k3t1.c` (project), `hi846` (upstream + project patches) | project / upstream |
| CSIPHY, CSID, ISPIF | upstream qcom-camss + `camss-sdm660-rom1.patch` (clocks, ISPIF for 660, write-master limits) | upstream + project fixes |
| VFE: **hardware processing** on the PIX line (default for all three cameras). Raw dump on RDI remains as fallback (`persist.vendor.a6l.hwisp=0`). | `camss-vfe-4-8-isp.c` + hooks | **project (hardware ISP, kernel half)** |
| VFE statistics engines | not used | - |
| Statistics for AE/AWB/AF | CPU, from the 8-bit NV12, by inverting the tone table, matrix and gains (`swstats_cpu.cpp`) | **project** |
| Pipeline handler | libcamera "simple" + `DebayerHwIsp` | upstream + **project (hardware ISP, user half)** |
| IPA (AE, AWB, CCM choice, tone table, AF) | libcamera simple IPA, heavily patched (0030-0039, 0108, 0110, 0114) | upstream + project |
| Demosaic, WB gains, CCM, gamma, Bayer NR, BPC | VFE hardware | programmed by project code |
| Chroma NR, sharpening, scaling for preview, JPEG | CPU (libcamera core, HAL, libyuv, libjpeg) | project + upstream |
| Software demosaic (CPU soft ISP) | only in the RDI fallback | upstream + project patches 0004-0029 |

## B.1 Register programming: checked and correct

Compared field by field with the Qualcomm register headers and module code in the WSL mirror. VERIFIED (me).

| Block | Kernel lines | Reference | Result |
|---|---|---|---|
| BLS offset [11:0], scale [27:16] Q11, scale below 2.0 | K:307-313 | `black_level48_reg.h`, `black_level48.c:191-202` | match |
| Demux period, black in/out [15:4]/[31:20], 15-bit Q10 gains, even/odd patterns | K:271-293 | `demux48/include48/demux_reg.h` | match |
| Demosaic config bits (dynamic G clamp = bit 8), WB gains g[11:0] b[27:16] r[11:0], lambda [15:8], w_n [9:0], a_n [31:20] | K:315-341 | `demosaic48/include48/demosaic_reg.h`, `demosaic48.c:172-186` | match |
| Colour matrix order C0..C8 = GG, GB, GR, BG, BB, BR, RG, RB, RR; signed 12 bit; right half at bit 16 | K:343-354 | `color_correct46.c:50-59`, `include47/color_correct_reg.h` | match |
| Gamma entry `(delta << 14) + value`, delta clamp +-8192, last entry against 16384, bank select bits 0-2, clock-gate override 0x34 bit 3 | K:374-408 | `gamma44.c` (`gamma44_get_hi_lo_gamma_bits`, `gamma44_get_last_gamma_value`), `include47/gamma_reg.h` | match |
| ABF config word, radial block, noise table `x[8:0] | delta << 9` with x = 8192/(std x softness) capped 511, DMI channels 0x0C/0x0D, clock-gate override 0x2C bit 7 | K:161-189, 426-497 | `abf48_reg.h`, `abf48.c:512-540, 570-720` | match (see K1 for the blend meaning, K5 for the tuning values) |
| BPC black [14:3], ratio registers 17 bit Q12, offsets [14:0]/[30:16], Fmax/Fmin/threshold | K:514-529 | `bpc48/include48/bpc_reg.h` | match |
| Write-master MAX address for the two NV12 planes | `camss-vfe-gen1.c` `a6l_pix_plane_size`, `camss-vfe-4-8.c:20-39` | stock `(addr + size) & ~0x1f` | consistent; scratch buffer is large enough for both planes |
| Power sequencing of control writes | K:650-664, 720-730; `camss-vfe.c` `vfe_put` | - | A control write cannot reach an unclocked VFE: `live` is cleared under `output_lock` before the clocks go off |

Not re-checked by me: chroma conversion (K:356-372) and encoder colour transform (K:295-305) field layouts. The
October colour-bar test on the phone showed correct hues, which covers them in practice.

## B.2 Kernel: confirmed defects, by severity

**K1 (medium-high). ABF strength: wrong direction, and latched from the previous session.** VERIFIED (me, both
sides).

- K:445-451: `s = 80 * nr / nr_session` is written to registers 0x644/0x648. Those hold abf48's
  noise-**preserve** weight (`abf48.c`: `noisePrsvCfg.lo_grgb = 256 * filter_strength_lo`; a smaller value
  filters more). So a higher control value weakens the filter. libcamera works around it by writing
  `nrSession^2 / target` (HW:1362-1371).
- K:595-599: the block is enabled, and its noise table built, only at stream start and only if the control is
  non-zero at that moment. K:534: a new table while streaming needs `a6l_isp_live_lut=1` (default 0).
- libcamera leaves "the true target" in the control at stop (HW:1403-1408) and reads it back as the next
  session's strength (HW:892).
- Consequences:
  - A session that ends in bright light (gain <= 1.4, target 0) leaves 0. The next session has **no ABF at any
    gain**: kernel `nr_session = 0`, K:533 skips everything, and the user-space fix is skipped too
    (`nrSession_ > 0` is false).
  - A session that ends at 8-16x leaves 192-255. In the next bright session the target is 0, the written value
    caps at 255, and `s = 80 * 255 / 192 = 106/256`: the filter runs at about 59 % blend with the 8x noise
    profile on a clean image.
  - Only the blend follows the gain; the thresholds stay at the latched profile.
  - First session after boot: profile 96 (`a6l_isp_nr_def`).
- Fix (kernel): compute `s` as a preserve weight that falls as the strength rises (256 = filter off); always
  enable the block when `a6l_isp_nf & 1`; rebuild the table into the inactive bank whenever the quantised
  strength changes (the bank switch code exists at K:534-539, see K3 before enabling it). Then set
  `persist.vendor.a6l.hwisp.abffix=0`. Interim fix in libcamera only: write a non-zero strength for this camera
  in `configure()` before STREAMON, as 0115 does for the tone table.

**K2 (low). Control values are stored outside the lock that the stream-start path holds.** VERIFIED (me).

- K:675-714 writes `isp->black`, `wb[]`, `ccm[]`, `lut[]` (512-entry `memcpy` at K:700) before taking
  `output_lock` at K:720. `vfe48_isp_configure()` reads them under `output_lock` at stream start.
- A LUT control written at the same moment as STREAMON from another thread can be programmed half old, half new.
  libcamera writes it in `configure()` before start, on one thread, so this does not trigger today.
- Fix: move the stores inside the locked region.

**K3 (low today, blocks improvement 5). Live table reload can write the bank that is still in use.**
VERIFIED (me) by reading; never run.

- K:396 and K:407: `gamma_bank` flips as soon as the registers are written, but the hardware switches banks only
  when the REG_UPDATE latches at the next frame start. A second LUT write inside the same frame targets the bank
  the hardware is still reading. Same pattern for the ABF bank (K:463, 537-538).
- The three 512-entry DMI loads run with interrupts off under `output_lock` (K:720-730 calling K:394-408): about
  1,540 register writes per LUT change inside the VFE interrupt lock.
- Fix: keep a "pending bank" flag that is cleared in the reg-update interrupt and reject or queue a second reload
  until then; do the DMI load outside the spinlock with only the bank select and REG_UPDATE inside it.

**K4 (low). Controls accept values that produce a broken image.** VERIFIED (me).

- K:792-793 and the green balance control allow gain 0 (a black channel). libcamera clamps its own writes, so
  this only matters for other clients of the node.
- Fix: minimum 1 (or 64 = 0.5x).

**K5 (tuning, not a bug). ABF and demosaic run on another sensor's reference values.** VERIFIED (me) for what is
programmed; effect UNVERIFIED.

- K:163 `ISP48_ABF_CFG_REF 0x06363005` sets both block-matching levels to 0; K:185-189 is the IMX362 8x profile;
  K:470 radial words were computed for 2880x2156 and are reused for the other two sensors (harmless while the
  radial table is flat); the per-channel curve offset is 0 although the ABF sees data with the black pedestal
  still present.
- Stock's values for all of these are readable now (A2).

Checked and found sound: PIX clock bound by the link rate (`camss-vfe.c` `a6l_pix_clock`), 4096-pixel width
limit, STREAMON error unwinding in `camss-video.c`, genpd NULL guard in `camss.c`, control handler error paths,
ping/pong handling with the scratch buffer, reg-update interrupt handling for control-triggered updates.

## B.3 libcamera: confirmed defects, by severity

VERIFIED (sub-review). I re-checked L1 (flush path and missing `start()` override) and L2 (exclusion only in the
"robust" branch, and the product property) in the source.

**L1 (medium). A restart without `configure()` loses the per-session state.**

- HAL:428-443 `flush()` calls `camera_->stop()`; HAL:1518-1523 restarts with `camera_->start()` and no
  configure. HW:1410 sets `nrSession_ = -1` in `stop()`, and `DebayerHwIsp` has no `start()` override
  (`debayer_hwisp.h:84-98`), so nothing re-reads the kernel state.
- After a flush the ABF workaround is off and raw targets are written, which with K1 inverts the adaptation
  (more gain, weaker filter). The tone-table model is not refreshed either; harmless only while the table is
  static.
- Fix: move the per-session part of `configure()` (read noise, read LUT, read state, program own state) into an
  overridden `start()`.

**L2 (low in the shipped product, medium without the property). Clipped and crushed pixels are counted in the
AWB sums unless a property is set.**

- ST:788-793 accumulates every sample into the plain sums. The exclusion (`dmax < 245 && dmax > 6`, ST:797-799)
  exists only in the robust path, whose code default is off (HW:790). The product sets
  `persist.vendor.a6l.hwisp.awb=1` (`libcamera-vendor.mk:35`), so the shipped phone should be on the robust
  path; a build, a test binding or a cleared property falls back to the plain sums without any log warning.
- On the plain path a pixel at display white inverts to "grey under the current gains" and votes for keeping
  them; a highlight with one clipped channel biases the grey-world ratio.
- Fix: make the robust path the code default (or exclude clipped samples on both paths).

**L3 (low). A failed control write is never retried.**

- HW:917-922 stores `lastParams_ = params` before the write; the failure branch (HW:1013) leaves it set, so the
  hardware keeps the old WB/CCM until the IPA output changes again. After three failures writing stops for the
  session.
- Fix: store `lastParams_` only after the write succeeds.

**L4 (low; not triggered by today's allocators). No size check on two-plane buffers.**

- HW:1075-1080 checks sizes only when a buffer has fewer than two planes.
- Fix: check plane 0 >= stride x height and plane 1 >= stride x height / 2 on both input and output.

**Still open from October: video range tag.** See A1 and top-five item 4.

Checked and found correct by the sub-review: fixed-point conversions and clamps to the kernel control ranges,
singular-matrix fallback, inverse tone table, the 9-row ring and 5x5 min/max bounds, NEON edge loops, row-band
threading, stride handling, frame/state association by timestamps.

Suspicions, UNVERIFIED:

- Exposure and VBLANK go to the sensor in one unsynchronised control list (`simple.cpp:1218-1220`); a long
  exposure may be clamped to the old frame length for one update.
- The x3 mid-band gain of the enhancer on 8-bit luma may show 1-code contouring in skies.
- Front and wide: `blackPoint: 0` also disables the shadow slope limit, so the first table steps are steep and
  amplify deep-shadow noise more than on main.

## B.4 Robustness

**R1. The hardware ISP source is not under version control.** VERIFIED (me): `git ls-files` returns nothing for
`firmware/extracted/hw-isp-20261006` and `camera-iq-20261008`, and no tracked file matches
`camss-vfe-4-8-isp`, `debayer_hwisp`, `0101-libcamera` or `0004-camss`. The WSL working trees are root-owned.
A lost WSL image or a cleaned `firmware/extracted` would leave only binaries. Where the release build takes
`qcom-camss.ko` from was not traced (UNVERIFIED); the documents name module "m4" (sha 3a6a3c0f).
Fix: commit the kernel patch series 0000-0004 under `device/hisense/a6l/kernel/camera/patches` and libcamera
patches 0030-0039 and 0101-0119 under `device/hisense/a6l/camera/libcamera/patches`.

**R2. Shared hardware state across three cameras.** All three cameras use `msm_vfe0_pix`, whose controls persist
between sessions and are hard-coded by name (HW:728). The October fixes (0105, 0113, 0115) handle black, matrix
and tone table; the noise filter is the remaining case (K1).

**R3. About 15 `a6l_*` module parameters, several writable at run time** (`a6l_isp_live_lut`, `a6l_isp_nf`,
`a6l_isp_xform`, `a6l_pixwm`, `a6l_pixmax`). Each is a code path that was tested in one setting only.

**R4. Statistics lag.** Parameters reach the hardware about two frames plus one statistics period (four frames)
after the frame they were computed from. It works because of the damping added in 0114; it limits AE and AWB
speed.

## B.5 Limits on frame rate and CPU (by design)

- One full-size stream: with a JPEG stream configured the VFE delivers 2880x2156 at 30 fps and the preview is a
  CPU copy (9.3 MB per frame) plus a libyuv scale. Measured in October: the ISP worker took 30 % of a core
  before 0116, estimated true cost 0.6-0.85 core.
- Four capture buffers, processed in order: a backlog of up to three frames adds latency.
- Band threads are created and joined on every frame (HW:1297-1304).
- A second VFE output (the "view" path of the VFE, registers 0x98C/0x9AC/0xA04) would give a scaled preview
  from hardware and remove the copy. It needs a second video node and libcamera multi-stream work: large.

---

# PART C. What cannot be judged without the phone

1. Whether the installed kernel module is exactly the reviewed "m4" source (documents say so; binary not compared).
2. The visible size of every gap in A1. The stock numbers are decoded; our side is known from code; the
   side-by-side in A4 has not been shot since October.
3. K1 in practice: the two session sequences (bright then dim, dim then bright) with a flat grey target.
4. Whether `a6l_isp_live_lut=1` is stable (K3): never run on hardware.
5. The rolloff block: DMI table format on this VFE revision, and whether enabling it needs a clock-gate
   override like gamma and ABF.
6. Mapping of stock's AWB reference points to our gain convention.
7. Banding under 50 Hz light, and the real value of `persist.vendor.a6l.hwisp.awb` on the phone.
8. Preview colour range (only video files were analysed in October).
9. Whether stock's multi-frame low-light and local tone mapping actually run in the default photo mode.
10. EEPROM content of this unit (needs an I2C read at 0x58 on the main sensor's bus).
