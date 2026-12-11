# Hardware ISP: kernel side (SDM660 VFE 4.8 pixel pipeline)

Written 6 Oct 2026; put under version control on 11 Dec 2026 (until then the sources lived only in git-ignored working
folders, `firmware/extracted/hw-isp-20261006` and WSL `/home/a6l/hwisp-r6-20261006`).

- `src/camss-vfe-4-8-isp.c`, `.h`, `-gamma.h`: the last version ("m4", 6 Oct 23:16). Programs the VFE pixel path:
  CAMIF, demux, black level, bad pixel correction, Bayer noise filter (ABF), demosaic with white-balance gains,
  colour correction, tone LUT, RGB to YCbCr, scaler, NV12 write masters.
- `patches/0001..0004-*-rom1.patch`: the same work as a series against the ROM kernel's camss (m1, m2a, m3, m4).
- `SHA256SUMS`: hashes of everything here.

Which binary this is: the `qcom-camss.ko` shipped in release rel4 exports exactly the eight `a6l_isp*` module
parameters of this source (`a6l_isp_black`, `_bpc_def`, `_dbg`, `_live_lut`, `_nf`, `_nr_def`, `_xform`,
`a6l_ispif_pixlb`); the m3 source has no `a6l_isp_nf`. Checked on 11 Dec 2026 by strings, not by a rebuild.

Design notes, register map sources and test evidence: `firmware/extracted/hw-isp-20261006/README.md` (not in git).
Review of 11 Dec 2026 (picture quality against stock, then defects): `docs/review-20261211/camera-isp.md`.
No lens shading (rolloff) block is programmed yet.
