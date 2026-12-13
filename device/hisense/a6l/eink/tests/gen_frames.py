#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Synthetic raw screencap frames (u32 w,h,format=1 RGBA,dataspace + pixels) for the mirror/epdd host test.
Scenario (frame index -> content): 0 static page A, 8 page B (a tap), 16..30 a list scrolling 60 px per frame,
31.. static (missing indices repeat the last existing file, as a6l_eink_mirror --source files: does).
S1 (11 Dec 2026): "gen_frames.py OUT --epd" writes instead the pictures a6l_epdd itself receives, as 8-bit PGM (P5) for
its "frametest"/"show" commands (tests/test_epdd_stream.c): p0/p1 the two pages and p2..p5 four scroll steps reduced to
720x1440, p6 a grey ramp, p7 an 8-pixel checkerboard, p8 noise, p9 a 1440x720 (landscape) ramp."""
import os, struct, sys
import numpy as np
W, H = 1080, 2340
out = sys.argv[1] if len(sys.argv) > 1 else "frames"
os.makedirs(out, exist_ok=True)
def page(seed, shift=0):
    img = np.full((H, W), 245, np.uint8)
    rng = np.random.default_rng(seed)
    for row in range(0, 4000, 120):          # "text lines" of a long list
        y = row - shift
        if 0 <= y < H - 40:
            n = rng.integers(200, 900)
            img[y:y + 36, 60:60 + n] = 30
    img[0:90, :] = 60                        # status bar
    return img
def save(i, g):
    rgba = np.dstack([g, g, g, np.full_like(g, 255)])
    with open(os.path.join(out, "f%d.raw" % i), "wb") as f:
        f.write(struct.pack("<4I", W, H, 1, 0)); f.write(rgba.tobytes())
def pgm(i, g):
    with open(os.path.join(out, "p%d.pgm" % i), "wb") as f:
        f.write(b"P5\n%d %d\n255\n" % (g.shape[1], g.shape[0])); f.write(np.ascontiguousarray(g, np.uint8).tobytes())
if "--epd" in sys.argv[2:]:
    EW, EH = 720, 1440
    small = lambda g: g[np.arange(EH) * H // EH][:, np.arange(EW) * W // EW]   # nearest: the test needs pictures, not quality
    pgm(0, small(page(1))); pgm(1, small(page(2)))
    for k in range(4): pgm(2 + k, small(page(3, shift=60 * (k + 1))))
    pgm(6, np.tile((np.arange(EW) * 255 // (EW - 1)).astype(np.uint8), (EH, 1)))
    yy, xx = np.mgrid[0:EH, 0:EW]; pgm(7, (((xx // 8 + yy // 8) & 1) * 255).astype(np.uint8))
    pgm(8, np.random.default_rng(9).integers(0, 256, (EH, EW), dtype=np.uint8))
    pgm(9, np.tile((np.arange(EH) * 255 // (EH - 1)).astype(np.uint8), (EW, 1)))
    print("epd pictures in", out); sys.exit(0)
save(0, page(1)); save(8, page(2))
for k, i in enumerate(range(16, 31)): save(i, page(3, shift=60 * (k + 1)))
print("frames in", out)
