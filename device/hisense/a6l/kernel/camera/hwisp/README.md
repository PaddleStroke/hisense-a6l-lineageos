# Hardware ISP: kernel side (SDM660 VFE 4.8 pixel pipeline)

Written 6 Oct 2026; put under version control on 11 Dec 2026 (until then the sources lived only in git-ignored working
folders, `firmware/extracted/hw-isp-20261006` and WSL `/home/a6l/hwisp-r6-20261006`).

- `src/camss-vfe-4-8-isp.c`, `.h`, `-gamma.h`, `-lsc.h`, `-abf.h`: the current version ("m8", 13 Dec 2026 = m4 +
  patches 0005 to 0008). Programs the VFE pixel path: CAMIF, demux, black level, bad pixel correction, Bayer noise filter (ABF),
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
- `patches/0008` (13 Dec, from the review of the branch), two things:
  New read-only control "ISP State" (capability bit 0x8): a bit mask of what the driver does at the moment of the
  read: streaming, lens shading allowed by `a6l_isp_lsc`, lens shading on in this stream, mesh changes followed
  while streaming, ABF on, ABF table from a profile. libcamera uses it instead of reading the module parameter from
  sysfs and guessing when that fails: it compensates the exposure statistics only for a correction the driver
  reports. Without a stream only the "allowed" bit is set.
  The table bank guard no longer assumes 15 fps. A bank was rewritten when 200 ms had passed since it was put in
  use; at 5 fps that is one frame, and libcamera's `persist.vendor.a6l.hwisp.minfps` goes down to 1. Now a bank is
  rewritten only after 200 ms AND three completed frames of the pixel output since the last switch (three, because
  the first completion counted may belong to the frame before the switch took effect; the comment in the source
  goes through the cases). While only frames are missing the pending load is retried every 50 ms. The frame count
  restarts with each stream.
- `patches/0009` (15 Dec, "m9", from review defect K3 and the second picture-quality round): the gamma LUT can be
  loaded while the stream runs. Before, a LUT written while streaming was only stored (it took effect at the next
  stream start); the old parameter `a6l_isp_live_lut=1` loaded it into the bank in use, 3 x 512 table words
  under one lock with interrupts off, with nothing to say which frames had which LUT (K3). Now user space asks per
  stream with the new control "ISP Live LUT" (base + 10; the parameter `a6l_isp_live_lut` is 0 never, 1 always,
  2 = when asked, the default); a written LUT then goes into the bank that is not in use, one channel per lock
  section (stream and generation checked again before each), followed by one bank switch, and not before the
  bank guard of 0008 (200 ms and 3 completed frames since the last switch) allows it; a 50 ms delayed work
  retries. The read-only control "ISP LUT State" (base + 11, four words) reports the generation stored, the
  generation the hardware was told to use, the frame counter at that bank switch and the frame counter now, so
  user space knows that frames up to that counter had the old LUT and frames from counter + 3 on the new one.
  Capability bit 0x10 and state bit 0x40 announce it. All control stores now happen under the output lock (K2).
  Without the request nothing changes against m8. `src/` is m8 + 0009.
- `tests/`: host tests, no kernel tree needed: `bash tests/run-tests.sh`. The driver file is compiled unchanged
  against `tests/shim/` and its register and table writes are compared with values worked by hand (216 checks:
  ABF session sequences, rolloff grid for three frame sizes, the register and table stream for a known mesh, bank
  switching, the switches, resampling against a floating-point reference, worst difference 1/1024; for 0007 the
  table and noise-preserve words of two known profiles, a rising and a falling weight, the limits, the wait for
  the bank guard, withdrawal of the profile and the switch; for 0008 a second change at 5 fps and a mesh change at
  1 fps that must wait for the frames, frames that stop, many frames in little time, a new stream, and the state
  bits in each situation; for 0009 section G: no load without the request, the load into the other bank and its
  one switch, the wait for the guard, a second LUT while the first waits, stream stop and restart, the state
  words at each step; 317 checks in all). `run-tests.sh` then builds the driver once more with the frame condition
  taken out and requires the same test to fail (12 checks do), and for 0009 three more variants (no guard before
  the load, no stream check, the table being written loaded instead of its snapshot) that must fail in section G.
- `SHA256SUMS`: hashes of everything here.

Which binary is installed: the `qcom-camss.ko` shipped in release rel4 is m4 (it exports exactly the eight `a6l_isp*`
parameters of that source; checked on 11 Dec 2026 by strings, not by a rebuild). m6 was built on 11 Dec against the
installed kernel's build tree (WSL `/home/a6l/camera-iq-20261211/out/qcom-camss.ko`, 0 warnings with W=1, same
version magic, no unresolved symbol), m7 the same way (`.../out-de/qcom-camss.ko`), m8 on 13 Dec
(`/home/a6l/camera-iq-20261213/out/qcom-camss.ko`; the recipe was first checked by rebuilding m7: equal to the
11 Dec module except the 20 bytes of the build id, which depend on the source folder's path). m9 on 15 Dec in a scratch folder (0 warnings with W=1, same version magic; against m8 two more
undefined symbols, `mod_delayed_work_on` and `system_wq`, both resolved by the kernel build tree's symbol list).
None has run on a
phone. An m8 module needs libcamera with patch 0125 for lens shading, and the old libcamera (r14) needs
`persist.vendor.a6l.hwisp.abffix=0` with any module from 0005 on: see "Installing" in
`../../../camera/libcamera/hwisp/README.md`.

Not proven without a phone: that black level subtraction runs before the rolloff block (taken from the register
order 0x6B8 / 0x6BC and from the ABF and BPC having their own black level fields; if it did not, the correction would
lift the blacks in the corners); table bank switching while streaming on this VFE; the rolloff clock override bit;
that the frame counter the bank guard reads (`output.sequence` of the pixel line, counted in the write-master done
interrupt) advances once per output frame on the phone as it does in the driver source.

Design notes, register map sources and test evidence: `firmware/extracted/hw-isp-20261006/README.md` (not in git).
Review of 11 Dec 2026 (picture quality against stock, then defects): `docs/review-20261211/camera-isp.md`.
