// SPDX-License-Identifier: Apache-2.0
/* eink_logic.c — see eink_logic.h. Policy numbers come from the M1 mirror (docs/eink-mirror-milestone-20260923.md)
 * and the stock EpdManagerService/libtcon_eink disassembly (docs/eink-android-integration-20260923.md). */
#include "eink_logic.h"
#include <stdlib.h>
#include <string.h>

void pol_default_cfg(struct pol_cfg *c) {
    c->quiet_ms = 300; c->settle_ms = 1000; c->min_gap_ms = 150; c->clear_every = 10; c->max_per_min = 120;
    c->active_mode = POL_FASTEST; c->fixed_fast = 0; c->reading = 0; c->reading_refresh_every = 8; c->reading_full_frac = 0.6;
    c->stock = 0; c->release_quiet_ms = 90; c->release_max_ms = 700;
}
void pol_init(struct pol_state *s, const struct pol_cfg *c, double now) {
    memset(s, 0, sizeof *s); s->cfg = *c; s->win_t = now; s->done_t = now - 10; s->last_change = now - 10;
}
int pol_in_burst(const struct pol_state *s) { return s->burst; }
void pol_gesture_released(struct pol_state *s, double now) { s->release_t = now; }

void pol_observe(struct pol_state *s, double t, double moving) {
    if (moving > 0) { s->last_change = t; s->consec++; } else s->consec = 0;
}
struct pol_action pol_step(struct pol_state *s, double now, double moving, double vs_panel, int busy) {
    pol_observe(s, now, moving);
    return pol_decide(s, now, vs_panel, busy);
}
struct pol_action pol_decide(struct pol_state *s, double now, double vs_panel, int busy) {
    struct pol_action a = {POL_NONE, NULL};
    const struct pol_cfg *c = &s->cfg;
    if (now - s->win_t >= 60) { s->win_t = now; s->win_n = 0; }
    double quiet_ms = (now - s->last_change) * 1000;
    int can = !busy && (now - s->done_t) * 1000 >= c->min_gap_ms && s->win_n < c->max_per_min;
    if (!can) return a;
    /* eink-round2-20261006 (filmed): right after a drag release the first capture can still show the drag position
     * (the app has not drawn its settled frame yet); one REGAL cycle (~1.5 s) then shows a half-swiped home page or a
     * half-pulled shade. Wait for one unchanged capture pair after the release, bounded by release_max_ms. */
    if (s->release_t > 0 && c->release_quiet_ms > 0) {
        double since_ms = (now - s->release_t) * 1000;
        if (since_ms < c->release_max_ms && (since_ms < c->release_quiet_ms || quiet_ms < c->release_quiet_ms)) return a;
    }
    if (c->stock) {
        /* Stock A6L (filmed 2026-10-06): one REGAL update (39 frames, only changed pixels driven, white never
         * flashes) per change, of the newest capture, as soon as the panel is free. While scrolling this coalesces
         * to ~2 grey updates/s, like stock. Ghost cleanup = forced REGAL (mode kept: no 79-frame transition) of the
         * unchanged page after clear_every updates, deferred until the page has been still for settle_ms. */
        if (vs_panel > 0 && quiet_ms >= c->quiet_ms) { a.kind = POL_SHOW; a.mode = POL_READING; }
        else if (vs_panel == 0 && c->clear_every > 0 && s->reading_n >= c->clear_every && quiet_ms >= c->settle_ms) {
            a.kind = POL_REFRESH; a.mode = POL_READING;
        }
        return a;
    }
    if (c->fixed_fast) {
        if (vs_panel > 0) {
            a.kind = POL_SHOW; a.mode = c->active_mode;
            if (c->clear_every > 0 && (s->fast_n + 1) % c->clear_every == 0) a.kind = POL_CLEAN_SHOW;
        }
        return a;
    }
    if (c->reading) {
        /* reading mode: never chase motion; one update when the page is still, REGAL (partial, no flash) for small
         * changes, GC16 for page turns; every N partial updates a forced GC16 refresh of the same picture */
        if (vs_panel > 0 && quiet_ms >= c->settle_ms) {
            a.kind = POL_SHOW; a.mode = vs_panel > c->reading_full_frac || !s->primed ? POL_QUALITY : POL_READING;
            if (!strcmp(a.mode, POL_QUALITY) && c->clear_every > 0 && (s->clean_n + 1) % (c->clear_every * 2) == 0) a.kind = POL_CLEAN_SHOW;
        } else if (vs_panel == 0 && s->reading_n >= c->reading_refresh_every && quiet_ms >= c->settle_ms) {
            a.kind = POL_REFRESH; a.mode = POL_QUALITY;
        }
        return a;
    }
    if (vs_panel > 0 && quiet_ms >= (s->burst ? c->settle_ms : c->quiet_ms)) { a.kind = POL_SHOW; a.mode = POL_QUALITY; }
    else if (vs_panel > 0 && (s->burst || s->consec >= 2)) { a.kind = POL_SHOW; a.mode = c->active_mode; }
    else if (vs_panel == 0 && s->fast_on_panel && quiet_ms >= c->settle_ms) { a.kind = POL_REFRESH; a.mode = POL_QUALITY; }
    if (a.kind == POL_SHOW && !strcmp(a.mode, POL_QUALITY) && c->clear_every > 0 && (s->clean_n + 1) % c->clear_every == 0)
        a.kind = POL_CLEAN_SHOW;
    return a;
}
void pol_sent(struct pol_state *s, const struct pol_action *a, double now) {
    (void)now;
    int clean = a->kind == POL_CLEAN_SHOW || (a->mode && strcmp(a->mode, s->cfg.active_mode) != 0);
    if (s->cfg.reading) clean = 1;
    s->win_n++;
    s->primed = 1;
    if (s->cfg.stock) {	/* REGAL history: count partial updates; the forced cleanup resets the count */
        if (a->kind == POL_REFRESH || a->kind == POL_CLEAN_SHOW) s->reading_n = 0; else s->reading_n++;
        s->fast_on_panel = 0; s->burst = 0; return;
    }
    if (s->cfg.fixed_fast && a->kind != POL_REFRESH) s->fast_n++;
    if (a->kind == POL_REFRESH) { s->fast_on_panel = 0; s->reading_n = 0; s->burst = 0; return; }
    if (clean) {
        /* Ordinary Auto REGAL is settled gray history, not a full quality
         * cleanup. No partial-count forced refresh is added to Auto. */
        if(!s->cfg.reading&&a->mode&&!strcmp(a->mode,POL_READING)) {
            s->fast_on_panel=0;s->burst=0;return;
        }
        s->clean_n++; s->fast_on_panel = 0; s->burst = 0;
        if (s->cfg.reading) { if (!strcmp(a->mode, POL_READING)) s->reading_n++; else s->reading_n = 0; }
    } else { s->fast_on_panel = 1; s->burst = 1; }
}
void pol_done(struct pol_state *s, double now) { s->done_t = now; }

int pol_apply_refresh_mode(struct pol_cfg *c, const char *m) {
    if (!m || !*m) return -1;
    struct pol_cfg d; pol_default_cfg(&d);
    d.clear_every = c->clear_every; d.max_per_min = c->max_per_min; d.min_gap_ms = c->min_gap_ms;
    d.release_quiet_ms = c->release_quiet_ms; d.release_max_ms = c->release_max_ms;
    if (!strcmp(m, "auto")) { }
    else if (!strcmp(m, "quality")) { d.reading = 1; d.reading_full_frac = 0.0; d.settle_ms = 700; }
    else if (!strcmp(m, "partial") || !strcmp(m, "reading")) { d.reading = 1; }
    else if (!strcmp(m, "fast")) { d.active_mode = POL_FAST; d.fixed_fast = 1; d.quiet_ms = 200; d.settle_ms = 800; }
    else if (!strcmp(m, "stock")) {
        /* min_gap 0 (eink-round2): a6l_epdd ACKs only after its 20 tail idle scans and the rail switch-off, so the
         * panel is already free; the extra 150 ms only lengthened the filmed 1.6 s scroll update cycle (stock ~0.3 s) */
        d.stock = 1; d.active_mode = POL_READING; d.quiet_ms = 0; d.settle_ms = 1500; d.min_gap_ms = 0;
    }
    else if (!strcmp(m, "fastest")) { d.active_mode = POL_FASTEST; d.fixed_fast = 1; d.quiet_ms = 150; d.settle_ms = 600; }
    else return -1;
    *c = d; return 0;
}

void key_init(struct key_state *k, int long_ms) { memset(k, 0, sizeof *k); k->long_ms = long_ms > 0 ? long_ms : 800; }
enum key_action key_event(struct key_state *k, int value, double now) {
    if (value == 2) return key_tick(k, now);
    if (value == 1) { if (!k->down) { k->down = 1; k->t_down = now; k->long_fired = 0; } return KA_NONE; }
    if (!k->down) return KA_NONE;
    k->down = 0;
    if (k->long_fired) return KA_NONE;
    if ((now - k->t_down) * 1000 >= k->long_ms) return KA_CLEAR;	/* released late without a tick in between */
    return KA_TOGGLE;
}
enum key_action key_tick(struct key_state *k, double now) {
    if (k->down && !k->long_fired && (now - k->t_down) * 1000 >= k->long_ms) { k->long_fired = 1; return KA_CLEAR; }
    return KA_NONE;
}
int mode_parse(const char *s, int def) {
    if (!s || !*s) return def;
    if (!strcmp(s, "off") || !strcmp(s, "0") || !strcmp(s, "false")) return EINK_OFF;
    if (!strcmp(s, "mirror") || !strcmp(s, "on") || !strcmp(s, "1") || !strcmp(s, "true")) return EINK_MIRROR;
    return def;
}
const char *mode_name(int m) { return m == EINK_MIRROR ? "mirror" : "off"; }

void fit_geometry(int gw, int gh, int pw, int ph, int fit, int *ox, int *oy, int *dw, int *dh) {
    if (fit == FIT_STRETCH) { *ox = *oy = 0; *dw = pw; *dh = ph; return; }
    int crop = fit == FIT_CROP;
    double sx = (double)pw / gw, sy = (double)ph / gh, sc = crop ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
    int w = (int)(gw * sc + 0.5), h = (int)(gh * sc + 0.5);
    if (!crop) { if (w > pw) w = pw; if (h > ph) h = ph; }
    *dw = w; *dh = h; *ox = (pw - w) / 2; *oy = (ph - h) / 2;
}
int tmap_apply(const struct tmap *m, int rx, int ry, int *fx, int *fy) {
    /* raw -> panel portrait */
    double u = m->touch_w > 1 ? (double)rx / (m->touch_w - 1) : 0, v = m->touch_h > 1 ? (double)ry / (m->touch_h - 1) : 0;
    if (m->swap_xy) { double t = u; u = v; v = t; }
    if (m->inv_x) u = 1 - u;
    if (m->inv_y) v = 1 - v;
    double px = u * (m->panel_w - 1), py = v * (m->panel_h - 1);
    /* panel -> front picture (picture pixel centres map onto front pixel centres, corners exactly); the result is
     * always clamped into the picture, the return value says if the touch was inside it */
    if (m->img_w <= 1 || m->img_h <= 1 || m->front_w <= 0 || m->front_h <= 0) { *fx = *fy = 0; return 0; }
    double qx = (px - m->img_x) / (m->img_w - 1), qy = (py - m->img_y) / (m->img_h - 1);
    int inside = qx >= -1e-9 && qy >= -1e-9 && qx <= 1 + 1e-9 && qy <= 1 + 1e-9;
    if (qx < 0) qx = 0;
    if (qx > 1) qx = 1;
    if (qy < 0) qy = 0;
    if (qy > 1) qy = 1;
    int x = (int)(qx * (m->front_w - 1) + 0.5), y = (int)(qy * (m->front_h - 1) + 0.5);
    *fx = x; *fy = y; return inside;
}
int tmap_parse_transform(struct tmap *m, const char *s) {
    m->swap_xy = m->inv_x = m->inv_y = 0;
    if (!s) return 0;
    char buf[64]; strncpy(buf, s, sizeof buf - 1); buf[sizeof buf - 1] = 0;
    for (char *t = strtok(buf, ",+ "); t; t = strtok(NULL, ",+ ")) {
        if (!strcmp(t, "swap")) m->swap_xy = 1; else if (!strcmp(t, "invx")) m->inv_x = 1; else if (!strcmp(t, "invy")) m->inv_y = 1;
        else if (!strcmp(t, "none") || !strcmp(t, "0")) {} else return -1;
    }
    return 0;
}

/* ---------------- 10. arm64 NEON kernels (review 11 Dec 2026, 5.2 step A; see eink_logic.h) ---------------- */
/* Placed here because sections 4 and 8 call them. Each kernel does whole vectors only and returns how many pixels it
 * did; the scalar loop of the caller, which is the reference, finishes the row. */
#if defined(__aarch64__) && defined(__ARM_NEON) && !defined(EINK_NO_NEON)
#include <arm_neon.h>
#define EINK_HAVE_NEON 1
#else
#define EINK_HAVE_NEON 0
#endif
static int simd_on = EINK_HAVE_NEON;
int eink_simd_available(void) { return EINK_HAVE_NEON; }
void eink_simd_set(int on) { simd_on = on && EINK_HAVE_NEON; }
int eink_simd_enabled(void) { return simd_on; }
#if EINK_HAVE_NEON
/* 16 pixels: (77 r + 150 g + 29 b) >> 8. The sum is at most 255 * 256 = 65280: it fits 16 bits, as in luma8(). */
static inline uint8x16_t neon_luma16(uint8x16x4_t p, int bgr) {
    const uint8x16_t r = bgr ? p.val[2] : p.val[0], g = p.val[1], b = bgr ? p.val[0] : p.val[2];
    const uint8x8_t kr = vdup_n_u8(77), kg = vdup_n_u8(150), kb = vdup_n_u8(29);
    uint16x8_t lo = vmull_u8(vget_low_u8(r), kr), hi = vmull_u8(vget_high_u8(r), kr);
    lo = vmlal_u8(lo, vget_low_u8(g), kg); hi = vmlal_u8(hi, vget_high_u8(g), kg);
    lo = vmlal_u8(lo, vget_low_u8(b), kb); hi = vmlal_u8(hi, vget_high_u8(b), kb);
    return vcombine_u8(vshrn_n_u16(lo, 8), vshrn_n_u16(hi, 8));
}
/* t / 255 (integer division) for t <= 65534; the blends below give t <= 255 * 255 + 127 = 65152, and
 * t + 1 + (t >> 8) <= 65407 stays in 16 bits. Checked against the scalar '/ 255' for every alpha, luma and
 * background value by tests/test_simd.c. */
static inline uint16x8_t neon_div255(uint16x8_t t) {
    return vshrq_n_u16(vaddq_u16(vaddq_u16(t, vdupq_n_u16(1)), vshrq_n_u16(t, 8)), 8);
}
/* 256-entry table look-up: four 64-entry tables; an index outside a table's 0..63 gives 0, so the four results OR */
struct neon_lut { uint8x16x4_t t[4]; };
static inline void neon_lut_load(struct neon_lut *l, const uint8_t lut[256]) {
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++) l->t[i].val[j] = vld1q_u8(lut + 64 * i + 16 * j);
}
static inline uint8x16_t neon_lut16(const struct neon_lut *l, uint8x16_t v) {
    uint8x16_t r = vqtbl4q_u8(l->t[0], v);
    r = vorrq_u8(r, vqtbl4q_u8(l->t[1], vsubq_u8(v, vdupq_n_u8(64))));
    r = vorrq_u8(r, vqtbl4q_u8(l->t[2], vsubq_u8(v, vdupq_n_u8(128))));
    return vorrq_u8(r, vqtbl4q_u8(l->t[3], vsubq_u8(v, vdupq_n_u8(192))));
}
/* One row of plane_compose()'s 1:1 path, 4 bytes per pixel. mode 0: the plane replaces the background (no pixel alpha,
 * or blend None); 1: pre-multiplied, d = min(255, lv + ((255 - a) d + 127) / 255); 2: coverage,
 * d = (a lv + (255 - a) d + 127) / 255. With a = 255 both give lv, which is the scalar code's 's[3] == 255' case. */
static int neon_compose_row(uint8_t *d, const uint8_t *s, int n, int bgr, int mode) {
    int x = 0;
    for (; x + 16 <= n; x += 16) {
        const uint8x16x4_t p = vld4q_u8(s + 4 * (size_t)x);
        uint8x16_t lv = neon_luma16(p, bgr);
        if (mode) {
            const uint8x16_t a = p.val[3], na = vmvnq_u8(a), bg = vld1q_u8(d + x);	/* na = 255 - a */
            uint16x8_t tl = vmull_u8(vget_low_u8(na), vget_low_u8(bg)), th = vmull_u8(vget_high_u8(na), vget_high_u8(bg));
            if (mode == 2) { tl = vmlal_u8(tl, vget_low_u8(a), vget_low_u8(lv)); th = vmlal_u8(th, vget_high_u8(a), vget_high_u8(lv)); }
            tl = vaddq_u16(tl, vdupq_n_u16(127)); th = vaddq_u16(th, vdupq_n_u16(127));
            const uint8x16_t q = vcombine_u8(vmovn_u16(neon_div255(tl)), vmovn_u16(neon_div255(th)));
            lv = mode == 2 ? q : vqaddq_u8(lv, q);
        }
        vst1q_u8(d + x, lv);
    }
    return x;
}
#endif

/* ---------------- 4. KMS plane composition (r5 review round4 F41) ---------------- */
int plane_supported(const struct plane_geo *q) {
    uint32_t rot = q->rotation & 0xf;
    if (q->rotation & ~0x3fu) return -1;
    if (rot != PLANE_ROT_0 && rot != PLANE_ROT_90 && rot != PLANE_ROT_180 && rot != PLANE_ROT_270) return -1;
    if (q->blend != PLANE_BLEND_NONE && q->blend != PLANE_BLEND_PREMULTI && q->blend != PLANE_BLEND_COVERAGE) return -1;
    if (q->alpha16 > 0xffff) return -1;
    return 0;
}
static uint8_t luma8(int r, int g, int b) { return (uint8_t)((r * 77 + g * 150 + b * 29) >> 8); }	/* = the mirror's luma() */
/* Conservative fast-path proof: this plane replaces every output pixel.
 * Pixel alpha is ignored by KMS NONE blending. Source bounds must be valid. */
int plane_opaque_fullscreen(const struct plane_geo *q, int fw, int fh, int gw, int gh) {
    return gw > 0 && gh > 0 && fw >= gw && fh >= gh &&
           q->cx == 0 && q->cy == 0 && q->cw == gw && q->ch == gh &&
           q->sx == 0 && q->sy == 0 && q->sw == gw && q->sh == gh &&
           q->rotation == PLANE_ROT_0 && q->alpha16 == 0xffff &&
           q->blend == PLANE_BLEND_NONE;
}

int plane_compose(uint8_t *gray, int gw, int gh, const struct plane_geo *q, const struct plane_fb *fb) {
    if (plane_supported(q) || q->cw <= 0 || q->ch <= 0) return -1;
    /* Common LCD scanout: unrotated, 1:1 pixels with full plane alpha. Avoid
     * floating-point geometry/blending per pixel, including ARGB planes whose
     * format has alpha even when their content is opaque. The integer blend
     * equations below round identically (255 is odd, so no half-way tie).
     * Retain the general path for scaling/rotation/global-alpha planes. */
    if (q->rotation == PLANE_ROT_0 && q->alpha16 == 0xffff &&
        q->sx >= 0 && q->sy >= 0 && q->sx == (int)q->sx && q->sy == (int)q->sy &&
        q->sw == q->cw && q->sh == q->ch && q->sx + q->cw <= fb->w && q->sy + q->ch <= fb->h) {
        int x0 = q->cx < 0 ? 0 : q->cx, y0 = q->cy < 0 ? 0 : q->cy;
        int x1 = q->cx + q->cw < gw ? q->cx + q->cw : gw;
        int y1 = q->cy + q->ch < gh ? q->cy + q->ch : gh;
        if (x0 >= x1 || y0 >= y1) return 0;
        for (int y = y0; y < y1; y++) {
            const uint8_t *s = fb->base + (size_t)(y - q->cy + (int)q->sy) * fb->pitch +
                               (size_t)(x0 - q->cx + (int)q->sx) * fb->bpp;
            uint8_t *d = gray + (size_t)y * gw + x0;
            int x = x0;
#if EINK_HAVE_NEON
            if (simd_on && fb->bpp == 4) {	/* section 10: whole vectors of 16 pixels; the loop below does the rest */
                int done = neon_compose_row(d, s, x1 - x0, fb->bgr, !fb->has_alpha || q->blend == PLANE_BLEND_NONE ? 0 :
                                            q->blend == PLANE_BLEND_COVERAGE ? 2 : 1);
                x += done; s += (size_t)done * 4; d += done;
            }
#endif
            for (; x < x1; x++, s += fb->bpp, d++) {
                uint8_t lv;
                if (fb->bpp == 4) lv = fb->bgr ? luma8(s[2], s[1], s[0]) : luma8(s[0], s[1], s[2]);
                else { uint16_t v = (uint16_t)(s[0] | s[1] << 8); lv = luma8((v >> 11) << 3, ((v >> 5) & 63) << 2, (v & 31) << 3); }
                if (fb->bpp != 4 || !fb->has_alpha || q->blend == PLANE_BLEND_NONE || s[3] == 255) *d = lv;
                else if (q->blend == PLANE_BLEND_COVERAGE) *d = (uint8_t)((s[3] * lv + (255 - s[3]) * *d + 127) / 255);
                else { int v = lv + ((255 - s[3]) * *d + 127) / 255; *d = (uint8_t)(v > 255 ? 255 : v); }
            }
        }
        return 0;
    }
    const uint32_t rot = q->rotation & 0xf; const double pa = q->alpha16 / 65535.0;
    for (int y = q->cy < 0 ? 0 : q->cy; y < q->cy + q->ch && y < gh; y++) {
        for (int x = q->cx < 0 ? 0 : q->cx; x < q->cx + q->cw && x < gw; x++) {
            double u = (x - q->cx + 0.5) / q->cw, v = (y - q->cy + 0.5) / q->ch, xn, yn;	/* normalised destination */
            /* inverse of the counter-clockwise rotation, then of the reflection: normalised source coordinates */
            if (rot == PLANE_ROT_90) { xn = 1 - v; yn = u; }
            else if (rot == PLANE_ROT_180) { xn = 1 - u; yn = 1 - v; }
            else if (rot == PLANE_ROT_270) { xn = v; yn = 1 - u; }
            else { xn = u; yn = v; }
            if (q->rotation & PLANE_REFLECT_X) xn = 1 - xn;
            if (q->rotation & PLANE_REFLECT_Y) yn = 1 - yn;
            int sxx = (int)(q->sx + xn * q->sw), syy = (int)(q->sy + yn * q->sh);
            if (sxx < 0 || sxx >= fb->w || syy < 0 || syy >= fb->h) continue;
            const uint8_t *s = fb->base + (size_t)syy * fb->pitch + (size_t)sxx * fb->bpp; uint8_t lv; int a = 255;
            if (fb->bpp == 4) { lv = fb->bgr ? luma8(s[2], s[1], s[0]) : luma8(s[0], s[1], s[2]); if (fb->has_alpha) a = s[3]; }
            else { uint16_t w16 = (uint16_t)(s[0] | s[1] << 8); lv = luma8((w16 >> 11) << 3, ((w16 >> 5) & 63) << 2, (w16 & 31) << 3); }
            uint8_t *d = &gray[(size_t)y * gw + x];
            double A = q->blend == PLANE_BLEND_NONE ? 1.0 : a / 255.0, o;
            if (q->blend == PLANE_BLEND_COVERAGE) o = pa * A * lv + (1 - pa * A) * *d;
            else o = pa * lv + (1 - pa * A) * *d;	/* None (A = 1) and pre-multiplied */
            int iv = (int)(o + 0.5); *d = (uint8_t)(iv > 255 ? 255 : iv < 0 ? 0 : iv);
        }
    }
    return 0;
}

/* ---------------- 5. tone curve (eink-round2) ---------------- */
/* x^g for x in (0,1], g > 0 without libm (the host tests and the NO_DRM mirror build link no -lm): ln via range reduction
 * to [0.5,1) and the atanh series, exp via range reduction by ln 2 and Taylor. Accurate far below one grey level. */
static double tone_pow(double x, double g) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    const double LN2 = 0.69314718055994531;
    int k = 0; while (x < 0.5) { x *= 2; k++; }
    double z = (x - 1) / (x + 1), z2 = z * z, term = z, s = 0;
    for (int n = 1; n < 40; n += 2) { s += term / n; term *= z2; }
    double y = g * (2 * s - k * LN2);	/* <= 0 */
    int m = 0; while (y < -LN2) { y += LN2; m++; }
    double e = 1, t = 1; for (int n = 1; n < 20; n++) { t *= y / n; e += t; }
    while (m-- > 0) e *= 0.5;
    return e;
}
void idle_bo_init(struct idle_bo *b, int base_ms, int knee, int max_ms) {
    b->base_ms = base_ms > 0 ? base_ms : 100; b->knee = knee > 0 ? knee : 10; b->max_ms = max_ms; b->unchanged = 0;
}
void idle_bo_capture(struct idle_bo *b, int unchanged) { if (!unchanged) b->unchanged = 0; else if (b->unchanged < 1000000u) b->unchanged++; }
void idle_bo_reset(struct idle_bo *b) { b->unchanged = 0; }
int idle_bo_interval_ms(const struct idle_bo *b) {
    static const int ladder[4] = {0, 250, 500, 1000};
    if (b->max_ms <= b->base_ms) return b->base_ms;
    unsigned level = b->unchanged / (unsigned)b->knee; if (level > 3) level = 3;
    int v = level ? ladder[level] : b->base_ms;
    if (v > b->max_ms) v = b->max_ms;
    return v < b->base_ms ? b->base_ms : v;
}
int idle_bo_backed_off(const struct idle_bo *b) { return idle_bo_interval_ms(b) > b->base_ms; }
void tone_lut_invert(uint8_t lut[256]) {
    for (int i = 0; i < 128; i++) { uint8_t t = lut[i]; lut[i] = lut[255 - i]; lut[255 - i] = t; }
}
void tone_lut(uint8_t lut[256], int contrast, int black_clip, int white_clip, int gamma_x100) {
    if (contrast < 0) contrast = 0;
    if (contrast > 100) contrast = 100;
    if (gamma_x100 < 50) gamma_x100 = 50;
    if (gamma_x100 > 300) gamma_x100 = 300;
    int bp = contrast * 60 / 100, wp = 255 - contrast * 60 / 100;
    if (black_clip > bp) bp = black_clip;
    if (white_clip < wp) wp = white_clip;
    if (bp < 0) bp = 0;
    if (wp > 255) wp = 255;
    if (wp - bp < 32) { bp = contrast * 60 / 100; wp = 255 - contrast * 60 / 100; }	/* nonsense clips: ignore them */
    for (int i = 0; i < 256; i++) {
        int v;
        if (i <= bp) v = 0;
        else if (i >= wp) v = 255;
        else if (gamma_x100 == 100) v = (i - bp) * 255 / (wp - bp);	/* bit-identical to the pre-round2 linear LUT */
        else { v = (int)(255 * tone_pow((double)(i - bp) / (wp - bp), gamma_x100 / 100.0) + 0.5); if (v > 255) v = 255; }
        lut[i] = (uint8_t)v;
    }
}

long guarded_copy(void *dst, const void *src, size_t n, size_t chunk, int (*still_same)(void *ctx), void *ctx, int *checks) {
    size_t done = 0;
    int k = 0;
    if (!chunk) chunk = GUARDED_COPY_CHUNK;
    while (done < n) {
        size_t c = n - done < chunk ? n - done : chunk;
        memcpy((uint8_t *)dst + done, (const uint8_t *)src + done, c);
        done += c;
        k++;
        if (still_same && !still_same(ctx)) { if (checks) *checks = k; return -1; }
    }
    if (checks) *checks = k;
    return (long)n;
}
/* ---------------- 8. fixed-point area resize (eink-round4) ---------------- */
#define AREA_SH 12
/* Per output index: first source index and `taps` weights (zero padded, so every output reads exactly `taps` source
 * samples: constant trip count, no per-pixel branches). Weights of one output sum to exactly 1 << AREA_SH. */
static int area_axis_build(int src, int out, struct area_axis **ax, uint16_t **w, int *taps_out) {
    double f = (double)src / out; int taps = (int)f + 2; if (taps > src) taps = src;
    struct area_axis *a = malloc((size_t)out * sizeof *a); uint16_t *ww = calloc((size_t)out * taps, sizeof *ww);
    /* review 11 Dec 2026 (found by tests/test_simd.c): v was 'int v[16]' filled for k < 16 and read for k < n, so a
     * reduction by more than 14 (n > 16) read past it. The phone's factors are 1.5 and 1.625 (3 taps): unchanged. */
    int *v = malloc((size_t)taps * sizeof *v);
    if (!a || !ww || !v) { free(a); free(ww); free(v); return -1; }
    for (int o = 0; o < out; o++) {
        double lo = o * f, hi = lo + f; int i0 = (int)lo, i1 = (int)hi;	/* as the double version: last index clamped */
        if (i1 >= src) i1 = src - 1;
        if (i0 > i1) i0 = i1;
        int n = i1 - i0 + 1; if (n > taps) n = taps;
        int sum = 0, big = 0;
        for (int k = 0; k < n; k++) {
            int i = i0 + k; double ov = (i + 1 < hi ? i + 1 : hi) - (i > lo ? i : lo);
            if (k == n - 1 && i == src - 1 && hi > i + 1) ov = hi - i;	/* edge: the double version gives the clamped pixel the rest */
            if (ov < 0) ov = 0;
            v[k] = (int)(ov / f * (1 << AREA_SH) + 0.5); sum += v[k];
            if (v[k] > v[big]) big = k;
        }
        v[big] += (1 << AREA_SH) - sum;		/* exact unit sum: flat areas stay exact */
        int first = i0, shift = 0;
        if (first + taps > src) { shift = first + taps - src; first -= shift; }	/* keep all taps inside the image */
        for (int k = 0; k < n; k++) ww[(size_t)o * taps + k + shift] = (uint16_t)v[k];
        a[o] = (struct area_axis){first, taps, o * taps};
    }
    free(v);
    *ax = a; *w = ww; *taps_out = taps; return 0;
}
#if EINK_HAVE_NEON
/* Section 10, tables of the horizontal pass. Eight consecutive outputs read a short run of source bytes (at factor
 * 1.5: 13, at 1.625: 14), so one 16-byte load and one byte shuffle per tap replace the per-output gather. A block is
 * usable when its run fits the 16 bytes and the load stays inside the row; the usable blocks must be the leading ones
 * (the rest of the row, at least the last block near the right edge, is done by the scalar loop). */
static void area_neon_build(struct area_resizer *r) {
    int ht = r->hx[0].n, nb = r->dw / 8;
    r->nh_blocks = 0;
    if (ht < 1 || ht > 8 || nb <= 0) return;
    r->nh_base = malloc((size_t)nb * sizeof *r->nh_base); r->nh_idx = malloc((size_t)nb * ht * 8);
    r->nh_w = malloc((size_t)nb * ht * 8 * sizeof *r->nh_w);
    if (!r->nh_base || !r->nh_idx || !r->nh_w) {	/* not an error: the scalar pass does the whole row */
        free(r->nh_base); free(r->nh_idx); free(r->nh_w); r->nh_base = NULL; r->nh_idx = NULL; r->nh_w = NULL; return;
    }
    for (int b = 0; b < nb; b++) {
        const struct area_axis *a = r->hx + b * 8; int lo = a[0].first, hi = a[0].first;
        for (int j = 1; j < 8; j++) { if (a[j].first < lo) lo = a[j].first; if (a[j].first > hi) hi = a[j].first; }
        if (hi - lo + ht > 16 || lo + 16 > r->gw) break;
        r->nh_base[b] = lo;
        for (int k = 0; k < ht; k++) for (int j = 0; j < 8; j++) {
            r->nh_idx[((size_t)b * ht + k) * 8 + j] = (uint8_t)(a[j].first - lo + k);
            r->nh_w[((size_t)b * ht + k) * 8 + j] = r->hw[(size_t)a[j].off + k];
        }
        r->nh_blocks = b + 1;
    }
}
/* horizontal: d[x] = sum(w * src) for the first nh_blocks * 8 outputs of one row; returns that count */
static int area_neon_h(const struct area_resizer *r, const uint8_t *s, uint32_t *d, int ht) {
    const uint8_t *idx = r->nh_idx; const uint16_t *w = r->nh_w;
    for (int b = 0; b < r->nh_blocks; b++) {
        const uint8x16_t src = vld1q_u8(s + r->nh_base[b]);
        uint32x4_t lo = vdupq_n_u32(0), hi = vdupq_n_u32(0);
        for (int k = 0; k < ht; k++, idx += 8, w += 8) {
            const uint16x8_t p = vmovl_u8(vqtbl1_u8(src, vld1_u8(idx))), wk = vld1q_u16(w);
            lo = vmlal_u16(lo, vget_low_u16(p), vget_low_u16(wk)); hi = vmlal_u16(hi, vget_high_u16(p), vget_high_u16(wk));
        }
        vst1q_u32(d + 8 * b, lo); vst1q_u32(d + 8 * b + 4, hi);
    }
    return r->nh_blocks * 8;
}
/* vertical: row[x] = sum over the vt rows starting at s0 of w[k] * s[x], 4 outputs at a time; returns the count */
static int area_neon_v(uint32_t *row, const uint32_t *s0, int dw, const uint16_t *w, int vt) {
    int x = 0;
    for (; x + 4 <= dw; x += 4) {
        uint32x4_t v = vmulq_n_u32(vld1q_u32(s0 + x), w[0]);
        for (int k = 1; k < vt; k++) v = vmlaq_n_u32(v, vld1q_u32(s0 + (size_t)k * dw + x), w[k]);
        vst1q_u32(row + x, v);
    }
    return x;
}
/* rounding, clamp and tone table for 16 outputs at a time: o[x] = lut[min(255, (row[x] + 2^23) >> 24)] */
static int area_neon_out(uint8_t *o, const uint32_t *row, int n, const struct neon_lut *l) {
    int x = 0;
    for (; x + 16 <= n; x += 16) {
        const uint16x4_t a = vqmovn_u32(vrshrq_n_u32(vld1q_u32(row + x), 2 * AREA_SH)), b = vqmovn_u32(vrshrq_n_u32(vld1q_u32(row + x + 4), 2 * AREA_SH));
        const uint16x4_t c = vqmovn_u32(vrshrq_n_u32(vld1q_u32(row + x + 8), 2 * AREA_SH)), d = vqmovn_u32(vrshrq_n_u32(vld1q_u32(row + x + 12), 2 * AREA_SH));
        vst1q_u8(o + x, neon_lut16(l, vcombine_u8(vqmovn_u16(vcombine_u16(a, b)), vqmovn_u16(vcombine_u16(c, d)))));
    }
    return x;
}
#endif
void area_resizer_free(struct area_resizer *r) {
    free(r->hx); free(r->vy); free(r->hw); free(r->vw); free(r->acc); free(r->row);
    free(r->nh_base); free(r->nh_idx); free(r->nh_w); memset(r, 0, sizeof *r);
}
int area_resize(struct area_resizer *r, const uint8_t *src, int gw, int gh, uint8_t *dst, int ow, int oh,
                int ox, int oy, int dw, int dh, const uint8_t lut[256]) {
    if (gw <= 0 || gh <= 0 || dw <= 0 || dh <= 0 || dw > 8192 || dh > 8192 || gw > 8192 || gh > 8192) return -1;
    int ht = 0, vt = 0;
    if (r->gw != gw || r->gh != gh || r->dw != dw || r->dh != dh || !r->acc) {
        area_resizer_free(r);
        if (area_axis_build(gw, dw, &r->hx, &r->hw, &ht) || area_axis_build(gh, dh, &r->vy, &r->vw, &vt)) { area_resizer_free(r); return -1; }
        r->acc_n = (size_t)dw * gh; r->acc = malloc(r->acc_n * sizeof *r->acc); r->row = malloc((size_t)dw * sizeof *r->row);
        if (!r->acc || !r->row) { area_resizer_free(r); return -1; }
        r->gw = gw; r->gh = gh; r->dw = dw; r->dh = dh;
#if EINK_HAVE_NEON
        area_neon_build(r);
#endif
    }
    ht = r->hx[0].n; vt = r->vy[0].n;
#if EINK_HAVE_NEON
    const int neon = simd_on; struct neon_lut nl;
    if (neon) neon_lut_load(&nl, lut);
#endif
    /* horizontal: acc = sum(w * src), value x 4096 (<= 255 * 4096) */
    for (int y = 0; y < gh; y++) {
        const uint8_t *s = src + (size_t)y * gw; uint32_t *d = r->acc + (size_t)y * dw;
        const struct area_axis *a = r->hx; const uint16_t *w = r->hw;
        int xs = 0;	/* section 10: outputs [0, xs) done by the NEON pass, the scalar loops below do [xs, dw) */
#if EINK_HAVE_NEON
        if (neon && r->nh_blocks) { xs = area_neon_h(r, s, d, ht); w += (size_t)xs * ht; }
#endif
        if (ht == 3)	/* 1080 -> 720 (x1.5) and every factor in [1, 2): three taps */
            for (int x = xs; x < dw; x++, w += 3) { const uint8_t *p = s + a[x].first; d[x] = (uint32_t)w[0] * p[0] + (uint32_t)w[1] * p[1] + (uint32_t)w[2] * p[2]; }
        else
            for (int x = xs; x < dw; x++, w += ht) { const uint8_t *p = s + a[x].first; uint32_t v = 0; for (int k = 0; k < ht; k++) v += (uint32_t)w[k] * p[k]; d[x] = v; }
    }
    /* vertical, row by row (contiguous): sum(w * acc) <= 255 * 4096 * 4096 < 2^32 */
    for (int y = 0; y < dh; y++) {
        int yy = y + oy; if (yy < 0 || yy >= oh) continue;
        const struct area_axis *a = &r->vy[y]; const uint16_t *w = r->vw + a->off;
        uint32_t *row = r->row; const uint32_t *s0 = r->acc + (size_t)a->first * dw;
        int xv = 0;	/* section 10: as xs above */
#if EINK_HAVE_NEON
        if (neon) xv = area_neon_v(row, s0, dw, w, vt);
#endif
        if (vt == 3) {
            const uint32_t *s1 = s0 + dw, *s2 = s1 + dw; uint32_t w0 = w[0], w1 = w[1], w2 = w[2];
            for (int x = xv; x < dw; x++) row[x] = w0 * s0[x] + w1 * s1[x] + w2 * s2[x];
        } else {
            uint32_t w0 = w[0];
            for (int x = xv; x < dw; x++) row[x] = w0 * s0[x];
            for (int k = 1; k < vt; k++) { const uint32_t *s = s0 + (size_t)k * dw; uint32_t wk = w[k]; for (int x = xv; x < dw; x++) row[x] += wk * s[x]; }
        }
        uint8_t *o = dst + (size_t)yy * ow;
        int x0 = ox < 0 ? -ox : 0, x1 = dw + ox > ow ? ow - ox : dw;
#if EINK_HAVE_NEON
        if (neon && x1 > x0) x0 += area_neon_out(o + x0 + ox, row + x0, x1 - x0, &nl);
#endif
        for (int x = x0; x < x1; x++) {
            uint32_t v = (row[x] + (1u << (2 * AREA_SH - 1))) >> (2 * AREA_SH);
            o[x + ox] = lut[v > 255 ? 255 : v];
        }
    }
    return 0;
}

/* ---------------- 11. 8888 rows -> luma, tone table (fenced capture, 5.2 step B) ---------------- */
void luma_convert(uint8_t *dst, size_t dst_stride, const uint8_t *src, size_t src_stride, int w, int h, int bgr,
                  const uint8_t *lut) {
#if EINK_HAVE_NEON
    struct neon_lut nl;
    if (simd_on && lut) neon_lut_load(&nl, lut);
#endif
    for (int y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * src_stride; uint8_t *d = dst + (size_t)y * dst_stride; int x = 0;
#if EINK_HAVE_NEON
        if (simd_on) for (; x + 16 <= w; x += 16) {
            uint8x16_t lv = neon_luma16(vld4q_u8(s + 4 * (size_t)x), bgr);
            vst1q_u8(d + x, lut ? neon_lut16(&nl, lv) : lv);
        }
#endif
        for (s += 4 * (size_t)x; x < w; x++, s += 4) {
            uint8_t lv = bgr ? luma8(s[2], s[1], s[0]) : luma8(s[0], s[1], s[2]);
            d[x] = lut ? lut[lv] : lv;
        }
    }
}
void lut_apply(uint8_t *dst, const uint8_t *src, size_t n, const uint8_t lut[256]) {
    size_t i = 0;
#if EINK_HAVE_NEON
    if (simd_on) {
        struct neon_lut nl; neon_lut_load(&nl, lut);
        for (; i + 16 <= n; i += 16) vst1q_u8(dst + i, neon_lut16(&nl, vld1q_u8(src + i)));
    }
#endif
    for (; i < n; i++) dst[i] = lut[src[i]];
}

void cap_guard_init(struct cap_guard *g, int max_discards, int max_ms) {
    memset(g, 0, sizeof *g);
    g->max_discards = max_discards < 0 ? 0 : max_discards; g->max_ms = max_ms < 0 ? 0 : max_ms;
}
void cap_guard_reset(struct cap_guard *g) { g->discards = 0; g->first_t = 0; }
enum cap_verdict cap_guard_step(struct cap_guard *g, enum capk kind, double now) {
    if (kind == CAPK_OK) { g->discards = 0; return CV_ACCEPT; }
    if (!g->discards) g->first_t = now;
    /* this capture would be discard number discards + 1: past the count or the time bound -> accept it */
    if ((unsigned)g->max_discards <= g->discards || (g->discards && (now - g->first_t) * 1000 >= g->max_ms)) {
        g->discards = 0; g->forced++; return CV_FORCE;
    }
    g->discards++;
    return CV_DISCARD;
}
int front_follow_step(struct front_follow *f, int front_off) {
    if (!front_off) { f->off = 0; return 0; }
    if (f->off) return 0;
    f->off = 1;
    return 1;
}

/* ---------------- 9. per-plane copy policy (eink-round5) ---------------- */
size_t pcopy_chunk(size_t knob_bytes, size_t n) { (void)n; return knob_bytes ? knob_bytes : GUARDED_COPY_CHUNK; }
int pcache_usable(double age_s, int same_geometry) { return same_geometry && age_s >= 0 && age_s <= PCACHE_MAX_AGE_S; }
int pcache_usable_instead_of_stitch(double age_s, int same_geometry) { return same_geometry && age_s >= 0 && age_s <= PCACHE_STITCH_MAX_AGE_S; }
/* copy [from, n) from src in chunks, checking the plane after each one. Returns 0 = complete; 1 = flipped, *seam = start
 * of the chunk after which the flip was seen (that chunk is suspect: it is copied again from the new buffer); -1 = error */
static int pcopy_run(uint8_t *dst, const uint8_t *src, size_t from, size_t n, size_t chunk, const struct pcopy_ops *ops,
                     void *ctx, uint32_t gen, struct pcopy_stats *st, size_t *seam) {
    for (size_t done = from; done < n; ) {
        size_t c = n - done < chunk ? n - done : chunk;
        memcpy(dst + done, src + done, c);
        int s = ops->still(ctx, gen); st->checks++;
        if (s < 0) return -1;
        if (!s) { *seam = done; return 1; }
        done += c;
    }
    return 0;
}
static int pcopy_benign_on = 1;
void pcopy_set_benign(int on) { pcopy_benign_on = on != 0; }
int plane_copy_policy(uint8_t *dst, size_t n, size_t chunk, int retries, int max_switches,
                      const struct pcopy_ops *ops, void *ctx, struct pcopy_stats *st) {
    struct pcopy_stats z; if (!st) st = &z;
    memset(st, 0, sizeof *st);
    if (!chunk) chunk = n ? n : 1;
    const uint8_t *px = NULL; uint32_t gen = 0;
    for (int attempt = 0; ; attempt++) {
        int r = ops->open(ctx, &px, &gen);
        if (r < 0) return PCOPY_ERR;
        if (r == 1) return PCOPY_GONE;
        if (r == 2) st->geometry_changes++;
        st->attempts++;
        int final = attempt >= retries;
        size_t ch = final && chunk > PCOPY_STITCH_CHUNK ? PCOPY_STITCH_CHUNK : chunk, seam = 0;
        int c = pcopy_run(dst, px, 0, n, ch, ops, ctx, gen, st, &seam);
        while (c == 1 && pcopy_benign_on && st->benign < PCOPY_MAX_BENIGN) {	/* eink-round8: same pixels at the seam? */
            size_t len = n - seam < ch ? n - seam : ch;
            ops->close(ctx);
            r = ops->open(ctx, &px, &gen);
            if (r < 0) return PCOPY_ERR;
            if (r == 1) return PCOPY_GONE;
            if (r == 2) { st->geometry_changes++; seam = 0; break; }	/* other geometry: nothing above the seam is valid */
            /* eink-round8b (round 17, 8 Oct: tear lines on the e-ink with 0045): the new buffer must equal EVERYTHING copied
             * so far, not only the seam chunk. Then the result is an exact copy of the buffer on screen at the end (the
             * rows above the seam read the same in it), whatever the producer changed: never a mix of two frames.
             * Costs one more read of the copied part per flip, far below the guard's 0.4-1.0 s. */
            if (memcmp(dst, px, seam + len)) break;			/* any difference: the round-5 path (retry, stitch, guard) */
            st->benign++;
            c = pcopy_run(dst, px, seam, n, ch, ops, ctx, gen, st, &seam);
        }
        if (c <= 0) { ops->close(ctx); return c ? PCOPY_ERR : PCOPY_OK; }
        if (!final) { ops->close(ctx); continue; }	/* flipped during its own copy: copy the buffer it shows now */
        /* final attempt: stitch. Rows [0, seam) were read while `gen` was on screen (checked after each chunk). */
        st->first_seam = seam;
        while (st->switches < max_switches) {
            ops->close(ctx);
            r = ops->open(ctx, &px, &gen);
            if (r < 0) return PCOPY_ERR;
            if (r == 1) return PCOPY_GONE;
            st->switches++;
            if (r == 2) { st->geometry_changes++; seam = 0; }	/* other geometry: no seam across it, start over */
            c = pcopy_run(dst, px, seam, n, ch, ops, ctx, gen, st, &seam);
            if (c <= 0) { ops->close(ctx); return c ? PCOPY_ERR : PCOPY_STITCHED; }
        }
        memcpy(dst + seam, px + seam, n - seam);	/* still flipping after max_switches (never seen at 60 Hz) */
        ops->close(ctx);
        return PCOPY_TORN;
    }
}

/* ---------------- 12. fenced capture: protocol, selection, comparison (5.2 step B; see eink_logic.h) ---------------- */
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static void put64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t get64(const uint8_t *p) { return (uint64_t)get32(p) | (uint64_t)get32(p + 4) << 32; }
void fcap_encode(uint8_t out[FCAP_MSG_SIZE], const struct fcap_msg *m) {
    put32(out, FCAP_MAGIC); put16(out + 4, FCAP_VERSION); put16(out + 6, m->type); put32(out + 8, m->seq); put32(out + 12, m->flags);
    put32(out + 16, m->width); put32(out + 20, m->height); put32(out + 24, m->stride); put32(out + 28, m->format);
    put32(out + 32, m->rotation); put32(out + 36, m->size);
    put64(out + 40, m->t_queue_ns); put64(out + 48, m->t_fence_ns); put64(out + 56, m->t_send_ns);
}
int fcap_decode(struct fcap_msg *m, const uint8_t in[FCAP_MSG_SIZE]) {
    memset(m, 0, sizeof *m);
    if (get32(in) != FCAP_MAGIC) return -1;
    if (get16(in + 4) != FCAP_VERSION) return -2;
    m->type = get16(in + 6); if (m->type < FCAP_HELLO || m->type > FCAP_ERROR) return -3;
    m->seq = get32(in + 8); m->flags = get32(in + 12); m->width = get32(in + 16); m->height = get32(in + 20);
    m->stride = get32(in + 24); m->format = get32(in + 28); m->rotation = get32(in + 32); m->size = get32(in + 36);
    m->t_queue_ns = get64(in + 40); m->t_fence_ns = get64(in + 48); m->t_send_ns = get64(in + 56);
    return 0;
}
int fcap_frame_check(const struct fcap_msg *m, uint32_t want_w, uint32_t want_h, int copy) {
    if (m->type != FCAP_FRAME) return 1;
    if (!m->seq) return 2;
    if (m->width != want_w || m->height != want_h) return 3;
    if (m->format != FCAP_FMT_RGBA8888 && m->format != FCAP_FMT_BGRA8888) return 4;
    if (m->rotation > 3) return 5;
    if (!copy != !(m->flags & FCAP_F_COPY)) return 6;
    if (copy) {	/* widths are bounded first, so none of the products below can wrap */
        if (want_w == 0 || want_h == 0 || want_w > 8192 || want_h > 8192) return 3;
        if (m->stride < want_w * 4 || m->stride > want_w * 4 + 4096) return 7;
        if ((uint64_t)m->size < (uint64_t)m->stride * (want_h - 1) + (uint64_t)want_w * 4 || m->size > (64u << 20)) return 8;
    }
    return 0;
}
const char *fcap_frame_reason(int code) {
    static const char *const r[] = {"ok", "not a frame", "no sequence number", "not the size asked for", "unknown pixel format",
                                    "bad rotation", "not the transport asked for", "bad row stride", "buffer too small or too large"};
    return code >= 0 && code < (int)(sizeof r / sizeof r[0]) ? r[code] : "unknown";
}
enum fcap_mode fcap_mode_parse(const char *s) {
    if (s && !strcmp(s, "fenced")) return FCAP_MODE_FENCED;
    if (s && !strcmp(s, "compare")) return FCAP_MODE_COMPARE;
    return FCAP_MODE_DRM;
}
const char *fcap_mode_name(enum fcap_mode m) { return m == FCAP_MODE_FENCED ? "fenced" : m == FCAP_MODE_COMPARE ? "compare" : "drm"; }
struct fcap_plan fcap_select(enum fcap_mode mode, int fit_stretch, int landscape_source, int may_try) {
    struct fcap_plan p = {0, 0, NULL};
    if (mode == FCAP_MODE_DRM) return p;	/* why stays NULL: nothing to explain, it was not asked for */
    if (!fit_stretch) { p.why = "only --fit stretch is rendered by the system side"; return p; }
    if (landscape_source) { p.why = "a landscape source is not offered"; return p; }
    if (!may_try) { p.why = "the fenced source failed, waiting before the next try"; return p; }
    p.fetch = 1; p.drive_fenced = mode == FCAP_MODE_FENCED;
    return p;
}
void fcap_health_fail(struct fcap_health *h, double now) {
    double wait = h->fails >= 5 ? 30 : (double)(1u << h->fails);	/* 1, 2, 4, 8, 16, 30, 30 ... s */
    if (h->fails < 1000) h->fails++;
    h->retry_at = now + wait;
}
void fcap_health_ok(struct fcap_health *h) { h->fails = 0; h->retry_at = 0; h->frames++; }
int fcap_health_may_try(const struct fcap_health *h, double now) { return !h->fails || now >= h->retry_at; }
void img_diff_compute(struct img_diff *d, const uint8_t *a, const uint8_t *b, size_t n) {
    memset(d, 0, sizeof *d); d->n = (uint32_t)n;
    for (size_t i = 0; i < n; i++) {
        uint32_t x = a[i] > b[i] ? (uint32_t)(a[i] - b[i]) : (uint32_t)(b[i] - a[i]);
        if (!x) continue;
        d->differ++; d->sum_abs += x; if (x > 8) d->over8++; if (x > 32) d->over32++; if (x > d->max_abs) d->max_abs = x;
        if ((a[i] >= 128) != (b[i] >= 128)) d->bw_flips++;
    }
}
