// SPDX-License-Identifier: Apache-2.0
/* NEON kernels of eink_logic.c (section 10) against the scalar code they replace: the outputs must be the same bytes.
 * Review of 11 Dec 2026 (docs/review-20261211/eink.md 5.2 step A).
 *
 *   cc -O2 -o t_simd test_simd.c ../src/eink_logic.c && ./t_simd
 *   aarch64-linux-gnu-gcc -O2 -static -o t_simd_a64 test_simd.c ../src/eink_logic.c && qemu-aarch64 ./t_simd_a64
 *
 * Every case runs the same call twice, with eink_simd_set(0) and eink_simd_set(1), on separate copies of the
 * destination (guard bytes around it), and compares everything. On a build without the kernels (x86) both runs are
 * the scalar code: such a run checks the new functions against the models below and says "neon_built=0"; it proves
 * nothing about NEON. The last line carries a digest of every output of the second run, so that two runs (x86 scalar,
 * arm64 NEON) can be compared with each other as well. */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../src/eink_logic.h"

static int fails, checks, neon_h_geoms, geoms;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails < 40) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)
static uint32_t rs = 0x1234567u;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs >> 8; }
static int rr(int lo, int hi) { return lo + (int)(rnd() % (uint32_t)(hi - lo + 1)); }
static uint64_t digest = 1469598103934665603ull;
static void dig(const uint8_t *p, size_t n) { for (size_t i = 0; i < n; i++) digest = (digest ^ p[i]) * 1099511628211ull; }
static double mono(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static uint8_t model_luma(int r, int g, int b) { return (uint8_t)((r * 77 + g * 150 + b * 29) >> 8); }

/* ---- fixed pictures (grey, w x h) ---- */
enum { PAT_RANDOM, PAT_THIN_FONT, PAT_RULES, PAT_RULES_INV, PAT_RAMP_H, PAT_RAMP_V, PAT_CHECKER, PAT_EDGES, PAT_N };
static const char *pat_name[PAT_N] = {"random", "thin-font", "one-pixel-rules", "one-pixel-rules-inverted", "ramp-across", "ramp-down", "checkerboard", "flat-with-edges"};
static void fill_gray(uint8_t *g, int w, int h, int pat) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t v;
        switch (pat) {
        case PAT_RANDOM: v = (uint8_t)rnd(); break;
        case PAT_RULES: v = (y % 7 == 3 || x % 5 == 2) ? 0 : 255; break;
        case PAT_RULES_INV: v = (y % 11 == 0 || x % 13 == 6) ? 255 : 0; break;
        case PAT_RAMP_H: v = (uint8_t)(w > 1 ? (long)x * 255 / (w - 1) : 0); break;
        case PAT_RAMP_V: v = (uint8_t)(h > 1 ? (long)y * 255 / (h - 1) : 0); break;
        case PAT_CHECKER: v = ((x ^ y) & 1) ? 255 : 0; break;
        case PAT_EDGES: v = (x < w / 3) ? 0 : (x < 2 * w / 3) ? (y < h / 2 ? 255 : 128) : 37; break;
        default: v = 245; break;	/* PAT_THIN_FONT: paper, strokes drawn below */
        }
        g[(size_t)y * w + x] = v;
    }
    if (pat != PAT_THIN_FONT) return;
    /* glyph-like cells of 12 x 20: one-pixel stems, bars and diagonals in dark grey with a lighter pixel beside each
     * (what a rasteriser's anti-aliasing leaves), the thin strokes the 1.5 / 1.625 reduction turns into mid greys */
    for (int cy = 2; cy + 20 <= h; cy += 22) for (int cx = 2; cx + 12 <= w; cx += 13) {
        unsigned k = rnd();
        for (int i = 0; i < 16; i++) {
            int x = cx + 1 + (int)(k % 9), y = cy + 2 + i;
            if (k & 0x100) { g[(size_t)y * w + x] = 30; g[(size_t)y * w + x + 1] = (uint8_t)(120 + k % 90); }		/* stem */
            if ((k & 0x200) && i < 10) { g[(size_t)(cy + 9) * w + cx + 1 + i] = 30; g[(size_t)(cy + 10) * w + cx + 1 + i] = (uint8_t)(150 + k % 60); }	/* bar */
            if ((k & 0x400) && i < 10) { g[(size_t)(cy + 4 + i) * w + cx + 1 + i] = 45; g[(size_t)(cy + 4 + i) * w + cx + 2 + i] = 170; }	/* diagonal */
        }
    }
}

/* ---- destination with guard bytes ---- */
#define GUARD 64
static uint8_t *guarded(size_t n, uint8_t fill) { uint8_t *p = malloc(n + 2 * GUARD); if (!p) { puts("out of memory"); exit(2); } memset(p, 0xC3, n + 2 * GUARD); memset(p + GUARD, fill, n); return p; }
static int guards_ok(const uint8_t *p, size_t n) { for (int i = 0; i < GUARD; i++) if (p[i] != 0xC3 || p[GUARD + n + i] != 0xC3) return 0; return 1; }

/* ---- 1. luma for every colour ---- */
static void test_luma_all_colours(void) {
    const int W = 4096, H = 4096; size_t n = (size_t)W * H;
    uint8_t *px = malloc(n * 4), *a = guarded(n, 0), *b = guarded(n, 0);
    if (!px) { puts("out of memory"); exit(2); }
    for (size_t i = 0; i < n; i++) { px[4 * i] = (uint8_t)i; px[4 * i + 1] = (uint8_t)(i >> 8); px[4 * i + 2] = (uint8_t)(i >> 16); px[4 * i + 3] = (uint8_t)(i * 7); }
    for (int bgr = 0; bgr < 2; bgr++) {
        eink_simd_set(0); luma_convert(a + GUARD, W, px, (size_t)W * 4, W, H, bgr, NULL);
        eink_simd_set(1); luma_convert(b + GUARD, W, px, (size_t)W * 4, W, H, bgr, NULL);
        CHECK(!memcmp(a, b, n + 2 * GUARD), "luma of all 16,777,216 colours, %s order: the two paths differ", bgr ? "BGR" : "RGB");
        size_t bad = 0;
        for (size_t i = 0; i < n; i++) { int c0 = (int)(i & 255), c1 = (int)((i >> 8) & 255), c2 = (int)((i >> 16) & 255); if (b[GUARD + i] != (bgr ? model_luma(c2, c1, c0) : model_luma(c0, c1, c2))) bad++; }
        CHECK(!bad, "luma of all colours, %s order: %zu differ from (77 r + 150 g + 29 b) >> 8", bgr ? "BGR" : "RGB", bad);
        dig(b + GUARD, n);
    }
    free(px); free(a); free(b);
}

/* ---- 2. plane_compose ---- */
static int compose_pair(int gw, int gh, const struct plane_geo *q, const struct plane_fb *fb, const uint8_t *bg, const char *what) {
    size_t n = (size_t)gw * gh; uint8_t *a = guarded(n, 0), *b = guarded(n, 0);
    memcpy(a + GUARD, bg, n); memcpy(b + GUARD, bg, n);
    eink_simd_set(0); int ra = plane_compose(a + GUARD, gw, gh, q, fb);
    eink_simd_set(1); int rb = plane_compose(b + GUARD, gw, gh, q, fb);
    int same = ra == rb && !memcmp(a, b, n + 2 * GUARD) && guards_ok(b, n);
    CHECK(same, "compose %s: canvas %dx%d plane %d,%d %dx%d src %.0f,%.0f bgr=%d alpha=%d blend=%d: the two paths differ (rc %d/%d)",
          what, gw, gh, q->cx, q->cy, q->cw, q->ch, q->sx, q->sy, fb->bgr, fb->has_alpha, q->blend, ra, rb);
    dig(b + GUARD, n); free(a); free(b);
    return same;
}
/* every alpha, luma and background value through both blend equations, against the integer division itself */
static void test_blend_exhaustive(void) {
    static uint8_t px[256 * 256 * 4], bg[256 * 256], a[256 * 256], b[256 * 256];
    for (int blend = PLANE_BLEND_PREMULTI; blend <= PLANE_BLEND_COVERAGE; blend++) {
        size_t bad_paths = 0, bad_model = 0;
        for (int al = 0; al < 256; al++) {
            for (int d = 0; d < 256; d++) for (int lv = 0; lv < 256; lv++) {
                uint8_t *p = px + ((size_t)d * 256 + lv) * 4; p[0] = p[1] = p[2] = (uint8_t)lv; p[3] = (uint8_t)al;	/* luma of (lv, lv, lv) = lv */
                bg[(size_t)d * 256 + lv] = (uint8_t)d;
            }
            struct plane_geo q = {0, 0, 256, 256, 0, 0, 256, 256, PLANE_ROT_0, 0xffff, blend};
            struct plane_fb fb = {px, 256 * 4, 256, 256, 4, 0, 1};
            memcpy(a, bg, sizeof a); memcpy(b, bg, sizeof b);
            eink_simd_set(0); plane_compose(a, 256, 256, &q, &fb);
            eink_simd_set(1); plane_compose(b, 256, 256, &q, &fb);
            if (memcmp(a, b, sizeof a)) bad_paths++;
            for (int d = 0; d < 256; d++) for (int lv = 0; lv < 256; lv++) {
                int want = blend == PLANE_BLEND_COVERAGE ? (al * lv + (255 - al) * d + 127) / 255 : lv + ((255 - al) * d + 127) / 255;
                if (want > 255) want = 255;
                if (b[(size_t)d * 256 + lv] != want) bad_model++;
            }
            dig(b, sizeof b);
        }
        CHECK(!bad_paths && !bad_model, "%s blend, all 256 x 256 x 256 alpha/luma/background values: %zu alpha values where the paths differ, %zu results off the integer formula",
              blend == PLANE_BLEND_COVERAGE ? "coverage" : "pre-multiplied", bad_paths, bad_model);
    }
}
static void rgba_from_gray(uint8_t *px, const uint8_t *g, int w, int h, size_t pitch, int alpha_mode) {
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        uint8_t v = g[(size_t)y * w + x], *p = px + (size_t)y * pitch + (size_t)x * 4;
        p[0] = v; p[1] = (uint8_t)(v ^ (uint8_t)(x * 3)); p[2] = (uint8_t)(255 - v + y);
        p[3] = alpha_mode == 0 ? 255 : alpha_mode == 1 ? 0 : alpha_mode == 2 ? (uint8_t)rnd() : (uint8_t)(w > 1 ? (long)x * 255 / (w - 1) : 255);
    }
}
static void test_compose(void) {
    /* the front screen: one full plane and a status-bar sized plane over it, every picture, every blend and order */
    const int GW = 1080, GH = 2340; size_t pitch = (size_t)GW * 4 + 64;	/* a pitch wider than the picture */
    uint8_t *g = malloc((size_t)GW * GH), *px = malloc(pitch * GH), *bg = malloc((size_t)GW * GH);
    if (!g || !px || !bg) { puts("out of memory"); exit(2); }
    for (int pat = 0; pat < PAT_N; pat++) {
        fill_gray(g, GW, GH, pat); fill_gray(bg, GW, GH, (pat + 3) % PAT_N);
        for (int blend = 0; blend < 3; blend++) for (int v = 0; v < 4; v++) {
            int bgr = v & 1, has_alpha = v >> 1;
            rgba_from_gray(px, g, GW, GH, pitch, has_alpha ? 2 + (pat & 1) : 0);
            struct plane_fb fb = {px, (uint32_t)pitch, GW, GH, 4, bgr, has_alpha};
            struct plane_geo full = {0, 0, GW, GH, 0, 0, GW, GH, PLANE_ROT_0, 0xffff, blend};
            compose_pair(GW, GH, &full, &fb, bg, pat_name[pat]);
            struct plane_geo bar = {0, 0, GW, 75, 0, 0, GW, 75, PLANE_ROT_0, 0xffff, blend};	/* the 1080 x 75 status bar layer */
            compose_pair(GW, GH, &bar, &fb, bg, "status bar");
        }
    }
    free(g); free(px); free(bg);
    /* odd sizes, pitches, positions and clipping */
    for (int k = 0; k < 4000; k++) {
        int fw = rr(1, 90), fh = rr(1, 12), gw = rr(1, 100), gh = rr(1, 14); size_t fpitch = (size_t)fw * 4 + (size_t)rr(0, 23);
        uint8_t *gg = malloc((size_t)fw * fh), *pp = malloc(fpitch * fh + 8), *bb = malloc((size_t)gw * gh);
        fill_gray(gg, fw, fh, k % PAT_N); for (size_t i = 0; i < (size_t)gw * gh; i++) bb[i] = (uint8_t)rnd();
        memset(pp, 0x5a, fpitch * fh + 8); rgba_from_gray(pp, gg, fw, fh, fpitch, k % 4);
        int sx = rr(0, fw - 1), sy = rr(0, fh - 1), cw = rr(1, fw - sx), ch = rr(1, fh - sy);
        struct plane_geo q = {rr(-20, gw), rr(-6, gh), cw, ch, sx, sy, cw, ch, PLANE_ROT_0, 0xffff, k % 3};
        struct plane_fb fb = {pp, (uint32_t)fpitch, fw, fh, 4, (k >> 2) & 1, (k >> 3) & 1};
        if (k % 17 == 5) { fb.bpp = 2; fb.pitch = (uint32_t)(fw * 2); }			/* RGB565: scalar in both runs */
        if (k % 19 == 7) q.alpha16 = 0x8000;						/* plane alpha: the general path */
        if (k % 23 == 9) q.rotation = PLANE_ROT_180;					/* rotation: the general path */
        compose_pair(gw, gh, &q, &fb, bb, "odd sizes");
        free(gg); free(pp); free(bb);
    }
}

/* ---- 3. area_resize ---- */
static int resize_pair(const uint8_t *src, int gw, int gh, int ow, int oh, int ox, int oy, int dw, int dh, const uint8_t *lut, const char *what) {
    size_t n = (size_t)ow * oh; uint8_t *a = guarded(n, 0xA5), *b = guarded(n, 0xA5);
    struct area_resizer ra, rb; memset(&ra, 0, sizeof ra); memset(&rb, 0, sizeof rb);
    eink_simd_set(0); int r0 = area_resize(&ra, src, gw, gh, a + GUARD, ow, oh, ox, oy, dw, dh, lut);
    eink_simd_set(1); int r1 = area_resize(&rb, src, gw, gh, b + GUARD, ow, oh, ox, oy, dw, dh, lut);
    int r2 = area_resize(&rb, src, gw, gh, b + GUARD, ow, oh, ox, oy, dw, dh, lut);	/* again with the cached tables */
    CHECK(r0 == r1 && r1 == r2 && !memcmp(a, b, n + 2 * GUARD) && guards_ok(b, n), "resize %s: %dx%d -> %dx%d at %d,%d in %dx%d: the two paths differ (rc %d/%d)",
          what, gw, gh, dw, dh, ox, oy, ow, oh, r0, r1);
    int blocks = rb.nh_blocks; geoms++; if (blocks > 0) neon_h_geoms++;
    dig(b + GUARD, n); area_resizer_free(&ra); area_resizer_free(&rb); free(a); free(b);
    return blocks;
}
static void test_resize(void) {
    uint8_t ident[256], tone[256], inv[256];
    for (int i = 0; i < 256; i++) ident[i] = (uint8_t)i;
    tone_lut(tone, 0, TONE_DEFAULT_BLACK, TONE_DEFAULT_WHITE, TONE_DEFAULT_GAMMA);
    tone_lut(inv, 40, TONE_DEFAULT_BLACK, TONE_DEFAULT_WHITE, TONE_DEFAULT_GAMMA); tone_lut_invert(inv);
    const uint8_t *luts[3] = {ident, tone, inv};
    /* the two orientations of the front screen, each fit */
    struct { int gw, gh, ow, oh; } scr[2] = {{1080, 2340, 720, 1440}, {2340, 1080, 1440, 720}};
    for (int o = 0; o < 2; o++) {
        int gw = scr[o].gw, gh = scr[o].gh, ow = scr[o].ow, oh = scr[o].oh;
        uint8_t *g = malloc((size_t)gw * gh); if (!g) { puts("out of memory"); exit(2); }
        for (int pat = 0; pat < PAT_N; pat++) {
            fill_gray(g, gw, gh, pat);
            for (int fit = 0; fit < 3; fit++) {
                int ox, oy, dw, dh; fit_geometry(gw, gh, ow, oh, fit, &ox, &oy, &dw, &dh);
                int blocks = resize_pair(g, gw, gh, ow, oh, ox, oy, dw, dh, luts[(pat + fit) % 3], pat_name[pat]);
                /* the phone's own geometries must really take the NEON horizontal pass: all blocks of 8 but the last */
                if (fit == FIT_STRETCH) CHECK(!eink_simd_available() || blocks == dw / 8 - 1, "%dx%d -> %dx%d: NEON horizontal pass on %d of %d blocks", gw, gh, dw, dh, blocks, dw / 8);
            }
        }
        free(g);
    }
    /* a source that the crop cuts on the left and right (negative x offset), and one cut top and bottom */
    { int gw = 1200, gh = 2340, ox, oy, dw, dh; uint8_t *g = malloc((size_t)gw * gh); fill_gray(g, gw, gh, PAT_THIN_FONT);
      fit_geometry(gw, gh, 720, 1440, FIT_CROP, &ox, &oy, &dw, &dh); resize_pair(g, gw, gh, 720, 1440, ox, oy, dw, dh, tone, "crop sides");
      resize_pair(g, gw, gh, 720, 1440, -37, -51, 800, 1500, ident, "crop all sides"); free(g); }
    /* odd sizes: factors from enlarging to 6 times smaller, destinations that clip */
    for (int k = 0; k < 1500; k++) {
        int gw = rr(1, 260), gh = rr(1, 40), dw, dh;
        switch (k % 6) {
        case 0: dw = gw; dh = gh; break;						/* factor 1 */
        case 1: dw = (gw * 2 + 2) / 3; dh = (gh * 8 + 12) / 13; break;			/* about 1.5 and 1.625, as on the phone */
        case 2: dw = (gw * 8 + 12) / 13; dh = (gh * 2 + 2) / 3; break;			/* the other orientation */
        case 3: dw = rr(1, gw); dh = rr(1, gh); break;					/* any reduction */
        case 4: dw = rr(gw, gw * 2 + 3); dh = rr(gh, gh + 5); break;			/* enlarging */
        default: dw = (gw + rr(2, 5)) / rr(2, 6); dh = (gh + 1) / 2; break;		/* factors of 2 and more */
        }
        if (dw < 1) dw = 1;
        if (dh < 1) dh = 1;
        int ow = rr(1, dw + 20), oh = rr(1, dh + 6), ox = rr(-dw, ow), oy = rr(-dh, oh);
        if (k % 3 == 0) { ow = dw; oh = dh; ox = oy = 0; }
        uint8_t *g = malloc((size_t)gw * gh); fill_gray(g, gw, gh, k % PAT_N);
        uint8_t l[256]; for (int i = 0; i < 256; i++) l[i] = (uint8_t)rnd();
        resize_pair(g, gw, gh, ow, oh, ox, oy, dw, dh, k % 2 ? l : luts[k % 3], "odd sizes");
        free(g);
    }
}

/* ---- 4. luma_convert, lut_apply: odd widths and strides, against the model ---- */
static void test_luma_rows(void) {
    for (int k = 0; k < 3000; k++) {
        int w = rr(1, 75), h = rr(1, 9), bgr = k & 1; size_t ss = (size_t)w * 4 + (size_t)rr(0, 29), ds = (size_t)w + (size_t)rr(0, 9);
        if (k == 0) { w = 720; h = 1440; ss = 720 * 4; ds = 720; }	/* the rear-sized buffer of step B */
        if (k == 1) { w = 720; h = 1440; ss = 736 * 4; ds = 720; }	/* ... with a padded stride */
        uint8_t *src = malloc(ss * h), *a = guarded(ds * h, 0x11), *b = guarded(ds * h, 0x11), lut[256];
        for (size_t i = 0; i < ss * h; i++) src[i] = (uint8_t)rnd();
        for (int i = 0; i < 256; i++) lut[i] = (uint8_t)rnd();
        const uint8_t *l = k % 3 ? lut : NULL;
        eink_simd_set(0); luma_convert(a + GUARD, ds, src, ss, w, h, bgr, l);
        eink_simd_set(1); luma_convert(b + GUARD, ds, src, ss, w, h, bgr, l);
        size_t bad = 0;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) { const uint8_t *p = src + (size_t)y * ss + (size_t)x * 4; uint8_t lv = bgr ? model_luma(p[2], p[1], p[0]) : model_luma(p[0], p[1], p[2]);
                if (b[GUARD + (size_t)y * ds + x] != (l ? l[lv] : lv)) bad++; }
            for (size_t x = (size_t)w; x < ds; x++) if (b[GUARD + (size_t)y * ds + x] != 0x11) bad++;	/* stride padding untouched */
        }
        CHECK(!memcmp(a, b, ds * h + 2 * GUARD) && guards_ok(b, ds * h) && !bad, "luma_convert %dx%d strides %zu/%zu bgr=%d lut=%d: paths differ or %zu bytes off the model", w, h, ss, ds, bgr, l != NULL, bad);
        dig(b + GUARD, ds * h);
        /* lut_apply, also in place */
        size_t n = (size_t)rr(0, 300); uint8_t *in = malloc(n + 1), *o0 = guarded(n, 0), *o1 = guarded(n, 0);
        for (size_t i = 0; i < n; i++) in[i] = (uint8_t)rnd();
        eink_simd_set(0); lut_apply(o0 + GUARD, in, n, lut);
        eink_simd_set(1); lut_apply(o1 + GUARD, in, n, lut);
        bad = 0; for (size_t i = 0; i < n; i++) if (o1[GUARD + i] != lut[in[i]]) bad++;
        memcpy(o0 + GUARD, in, n); lut_apply(o0 + GUARD, o0 + GUARD, n, lut);
        CHECK(!bad && !memcmp(o0, o1, n + 2 * GUARD), "lut_apply n=%zu: %zu off the model, or in place differs", n, bad);
        free(src); free(a); free(b); free(in); free(o0); free(o1);
    }
}

/* ---- timing of the two paths on this machine (information only: not the phone) ---- */
static void timing(void) {
    const int GW = 1080, GH = 2340; uint8_t *g = malloc((size_t)GW * GH), *px = malloc((size_t)GW * GH * 4), *canvas = malloc((size_t)GW * GH), *out = malloc(720 * 1440), ident[256];
    for (int i = 0; i < 256; i++) ident[i] = (uint8_t)i;
    fill_gray(g, GW, GH, PAT_THIN_FONT); rgba_from_gray(px, g, GW, GH, (size_t)GW * 4, 2);
    struct plane_geo q = {0, 0, GW, GH, 0, 0, GW, GH, PLANE_ROT_0, 0xffff, PLANE_BLEND_NONE};
    struct plane_fb fb = {px, GW * 4, GW, GH, 4, 1, 0}; struct area_resizer r; memset(&r, 0, sizeof r);
    for (int on = 0; on <= eink_simd_available(); on++) {
        eink_simd_set(on); double t0 = mono();
        for (int i = 0; i < 5; i++) plane_compose(canvas, GW, GH, &q, &fb);
        double t1 = mono(); fb.has_alpha = 1; q.blend = PLANE_BLEND_PREMULTI;
        for (int i = 0; i < 5; i++) plane_compose(canvas, GW, GH, &q, &fb);
        double t2 = mono(); fb.has_alpha = 0; q.blend = PLANE_BLEND_NONE;
        area_resize(&r, g, GW, GH, out, 720, 1440, 0, 0, 720, 1440, ident); double t3 = mono();
        for (int i = 0; i < 5; i++) area_resize(&r, g, GW, GH, out, 720, 1440, 0, 0, 720, 1440, ident);
        double t4 = mono();
        for (int i = 0; i < 5; i++) luma_convert(out, 720, px, 720 * 4, 720, 1440, 0, ident);
        double t5 = mono();
        printf("info timing on THIS machine (%s): compose opaque %.1f ms, compose pre-multiplied %.1f ms, resize 1080x2340 -> 720x1440 %.1f ms, luma 720x1440 %.2f ms\n",
               on ? "NEON" : "scalar", (t1 - t0) * 200, (t2 - t1) * 200, (t4 - t3) * 200, (t5 - t4) * 200);
    }
    area_resizer_free(&r); free(g); free(px); free(canvas); free(out);
}

int main(int argc, char **argv) {
    int built = eink_simd_available();
    eink_simd_set(1); CHECK(eink_simd_enabled() == built, "the run-time switch follows the build (%d/%d)", eink_simd_enabled(), built);
    eink_simd_set(0); CHECK(eink_simd_enabled() == 0, "the run-time switch turns the kernels off");
    if (argc > 1 && !strcmp(argv[1], "timing")) { timing(); return 0; }
    test_luma_all_colours(); test_blend_exhaustive(); test_compose(); test_resize(); test_luma_rows();
    CHECK(!built || neon_h_geoms > 20, "the NEON horizontal pass ran in only %d of %d resize geometries", neon_h_geoms, geoms);
    if (!built) printf("info neon_built=0: both runs of every case used the scalar code; this run proves nothing about NEON\n");
    printf("%s checks=%d failures=%d neon_built=%d neon_horizontal_geometries=%d/%d digest=%016llx\n", fails ? "A6L_SIMD_TEST FAIL" : "A6L_SIMD_TEST PASS",
           checks, fails, built, neon_h_geoms, geoms, (unsigned long long)digest);
    return fails != 0;
}
