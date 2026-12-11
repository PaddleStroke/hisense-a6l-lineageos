# Hardware ISP: kernel side (SDM660 VFE 4.8 pixel pipeline)

Written 6 Oct 2026; put under version control on 11 Dec 2026 (until then the sources lived only in git-ignored working
folders, `firmware/extracted/hw-isp-20261006` and WSL `/home/a6l/hwisp-r6-20261006`).

- `src/camss-vfe-4-8-isp.c`, `.h`, `-gamma.h`, `-lsc.h`, `-abf.h`: the current version ("m7", 11 Dec 2026 = m4 +
  patches 0005, 0006 and 0007). Programs the VFE pixel path: CAMIF, demux, black level, bad pixel correction, Bayer noise filter (ABF),
  lens shading (mesh rolloff), demosaic with white-balance gains, colour correction, tone LUT, RGB to YCbCr, scaler,
  NV12 write masters.
- `patches/0001..0004-*-rom1.patch`: the work of October as a series against the ROM kernel's camss (m1, m2a, m3, m4).
- `patches/0005` (11 Dec, review item K1/K3): the "ISP Noise Filter" control is the wanted strength at any time.
  Before, the noise table was built once per stream from whatever the last camera session left in the control (0 =
  no filter for the whole session) and later writes went to the noise-preserve weight in the wrong direction. Now
  the ABF is on in every stream, the table follows the control while streaming (inactive bank, then the bank bit, at
  most every 200 ms), strength 0 means preserve weight 1.0. New read-only control "ISP Capabilities" tells libcamera.
  Switch: `a6l_isp_abf_live` (1; 0 = one table per stream for the default strength, blend only).
- `patches/0006` (11 Dec): lens shading correction in the mesh rolloff block (0x6BC, table banks 0x0E/0x0F and
  0x12/0x13). New control "ISP Lens Shading Mesh": u16[884] = R, Gr, Gb, B meshes of 17 x 13 gains over the full
  sensor area, Q12, the layout of the stock tuning. The driver resamples it onto the hardware grid of the frame size
  (`-lsc.h`, the arithmetic of Qualcomm's mesh_rolloff44, file and line references in the header). An all-1.0 mesh
  (the default) leaves the block off. Switch: `a6l_isp_lsc` (2; 1 = no table change while streaming; 0 = off).
  The driver holds no tuning data: libcamera sends the mesh.
- `patches/0007` (11 Dec): ABF noise profile. New control "ISP Noise Profile": u16[72] = what stock's abf48 holds
  after it has blended its tuning for the current gain: 65 products "noise std x edge softness" (Q5), the
  noise-preserve weights below and above the two anchors for Gr/Gb and R/B, the anchors, a valid flag. The driver
  builds the noise table and the three noise-preserve words from it (`-abf.h`, with the file and line of Qualcomm's
  abf48.c for every step) and loads them like the strength table: other bank, bank bit, at most every 200 ms, table
  and weights together. With a profile the "ISP Noise Filter" control only switches the filtering on (not 0) or off
  (0). No profile (all 0, an older libcamera): the behaviour of patch 0005. Capability bit 0x4.
  Switch: `a6l_isp_np` (1; 0 = ignore the profile control). The driver holds no tuning data.
  Not taken from the stock tuning: the radial tables (the driver keeps the flat reference ones; stock's main camera
  filters slightly more towards the corners), block matching and the single-pixel BPC of the ABF block.
- `tests/`: host tests, no kernel tree needed: `bash tests/run-tests.sh`. The driver file is compiled unchanged
  against `tests/shim/` and its register and table writes are compared with values worked by hand (156 checks:
  ABF session sequences, rolloff grid for three frame sizes, the register and table stream for a known mesh, bank
  switching, the switches, resampling against a floating-point reference, worst difference 1/1024; for 0007 the
  table and noise-preserve words of two known profiles, a rising and a falling weight, the limits, the wait for
  the bank guard, withdrawal of the profile and the switch).
- `SHA256SUMS`: hashes of everything here.

Which binary is installed: the `qcom-camss.ko` shipped in release rel4 is m4 (it exports exactly the eight `a6l_isp*`
parameters of that source; checked on 11 Dec 2026 by strings, not by a rebuild). m6 was built on 11 Dec against the
installed kernel's build tree (WSL `/home/a6l/camera-iq-20261211/out/qcom-camss.ko`, 0 warnings with W=1, same
version magic, no unresolved symbol), m7 the same way (`.../out-de/qcom-camss.ko`). Neither has run on a phone.

Not proven without a phone: that black level subtraction runs before the rolloff block (taken from the register
order 0x6B8 / 0x6BC and from the ABF and BPC having their own black level fields; if it did not, the correction would
lift the blacks in the corners); table bank switching while streaming on this VFE; the rolloff clock override bit.

Design notes, register map sources and test evidence: `firmware/extracted/hw-isp-20261006/README.md` (not in git).
Review of 11 Dec 2026 (picture quality against stock, then defects): `docs/review-20261211/camera-isp.md`.
