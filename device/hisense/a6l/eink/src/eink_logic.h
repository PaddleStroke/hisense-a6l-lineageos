// SPDX-License-Identifier: Apache-2.0
/* eink_logic.h — pure (hardware-free, unit-tested) logic of the Hisense A6L rear e-ink stack (agent eink3, 24 Sep 2026):
 *   1. mirror refresh policy (which waveform to send when: auto modes, reading mode),
 *   2. e-ink side key (code 616) -> mode state machine,
 *   3. rear touch (ft5x06, 720x1440) -> front display (1080x2340) coordinate mapping.
 * Used by a6l_eink_mirror (vendor service); tested on the host by tests/test_eink_logic.c. No libc beyond string/math. */
#pragma once
#include <stdint.h>

/* ---------------- 1. refresh policy ---------------- */
/* waveform names understood by a6l_epdd ("show"/"frame" commands) */
#define POL_QUALITY "quality"	/* GC16 full, 39 frames */
#define POL_READING "reading"	/* REGAL 16-grey partial, 39 frames, little ghosting (stock "reading" = 3) */
#define POL_FASTEST "fastest"	/* A2 black/white, ~10 frames (stock "fast" = 6/8) */
#define POL_FAST    "fast"	/* DU-like, 23 frames */

enum pol_kind { POL_NONE = 0, POL_SHOW, POL_REFRESH, POL_CLEAN_SHOW };
struct pol_action { enum pol_kind kind; const char *mode; };

struct pol_cfg {
    int quiet_ms;		/* a discrete change is sent once the content is quiet this long (default 300) */
    int settle_ms;		/* after a burst: quiet this long -> one clean update (default 1000) */
    int min_gap_ms;		/* minimum gap between the end of one update and the next command (default 150) */
    int clear_every;		/* every N updates: force GC16 of the new page (0 = never; default 10) */
    int max_per_min;		/* rate limit (default 120); one in-flight update still bounds drive rate */
    const char *active_mode;	/* burst waveform (default fastest = A2) */
    int fixed_fast;		/* explicit fast/fastest: use that waveform for taps too, no GC16 settle */
    int reading;		/* 1 = reading mode: no bursts, REGAL partial updates, periodic forced GC16 */
    int reading_refresh_every;	/* reading: every N partial updates one forced GC16 "refresh" (default 8) */
    double reading_full_frac;	/* reading: a change bigger than this fraction of the tiles -> GC16 instead of REGAL (0.6) */
    int stock;			/* 1 = stock-like: every change = one REGAL update of the latest capture, no quiet wait, no A2,
				 * no GC16 settle; forced REGAL cleanup after clear_every updates, only once idle (settle_ms) */
    int release_quiet_ms;	/* after a touch-drag release (pol_gesture_released): send nothing until the content has been
				 * unchanged this long (one identical capture pair) and this long has passed since the release
				 * (default 90; 0 = off). The app's settled frame, not the last drag position, is shown. */
    int release_max_ms;		/* ... bounded: after this long since the release the normal policy applies even if the
				 * content still moves (fling) (default 700) */
};
struct pol_state {
    struct pol_cfg cfg;
    double last_change, win_t, done_t;
    double release_t;		/* time of the last touch-drag release (0 = none) */
    int consec, burst, fast_on_panel, clean_n, win_n, reading_n, primed, fast_n;
};
void pol_default_cfg(struct pol_cfg *c);
void pol_init(struct pol_state *s, const struct pol_cfg *c, double now);
/* one step per capture. moving = changed-tile fraction vs the previous capture (1.0 if no previous);
 * vs_panel = changed-tile fraction vs the picture last sent to the panel (1.0 if none); busy = a command is outstanding.
 * Returns what to send now (kind POL_NONE = nothing). The caller then calls pol_sent() when it really sent it, and
 * pol_done() when the panel finished. */
struct pol_action pol_step(struct pol_state *s, double now, double moving, double vs_panel, int busy);
/* eink-round4: pol_step() = pol_observe() (motion history of one capture taken at time t) + pol_decide(). The mirror now
 * captures while a6l_epdd still drives the previous update (the capture is staged and decided at the ACK), so the two
 * halves run at different times. */
void pol_observe(struct pol_state *s, double t, double moving);
struct pol_action pol_decide(struct pol_state *s, double now, double vs_panel, int busy);
void pol_sent(struct pol_state *s, const struct pol_action *a, double now);
void pol_done(struct pol_state *s, double now);
int pol_in_burst(const struct pol_state *s);
/* The mirror held captures during a touch drag (sys.a6l.eink.no_animations) and the finger has just been lifted. */
void pol_gesture_released(struct pol_state *s, double now);

/* dualux (25 Sep): user refresh modes (persist.vendor.eink.refresh) -> policy knobs. Returns 0 if the name is known.
 *   auto    = default policy (GC16 when still, A2 bursts while moving, one clean update when it settles)
 *   quality = GC16 only, once the content is still (no A2, no REGAL)
 *   partial = REGAL partial updates (stock "reading" 3), periodic GC16 refresh, GC16 on page turns
 *   fast    = DU-like fast waveform for all changes, without automatic GC16 settle
 *   fastest = A2 waveform for all changes, without automatic GC16 settle
 *   stock   = what the stock firmware was filmed doing (eink-stock-analysis-20261006): REGAL for every change,
 *             including while scrolling (latest frame each time the panel is free), never A2/GC16 in normal use
 * Explicit fast modes honour periodic forced GC16 cleanup (clear_every counts their page updates).
 * Manual full clears remain separate from this policy.
 * clear_every / max_per_min / min_gap_ms are kept. */
int pol_apply_refresh_mode(struct pol_cfg *c, const char *name);

/* ---------------- 2. key / mode state machine ---------------- */
enum eink_mode { EINK_OFF = 0, EINK_MIRROR = 1 };
enum key_action { KA_NONE = 0, KA_TOGGLE, KA_CLEAR };
struct key_state { int down; double t_down; int long_fired; int long_ms; };
void key_init(struct key_state *k, int long_ms);	/* long press threshold (default 800 ms) */
/* value: 1 down, 0 up, 2 autorepeat (ignored). Short press (released before long_ms) -> TOGGLE on release;
 * long press -> CLEAR as soon as long_ms is reached (once), nothing on release. */
enum key_action key_event(struct key_state *k, int value, double now);
enum key_action key_tick(struct key_state *k, double now);	/* call periodically: fires the long press while held */
int mode_parse(const char *s, int def);			/* "off"/"0" -> OFF, "mirror"/"on"/"1" -> MIRROR, else def */
const char *mode_name(int m);

/* ---------------- 3. rear touch -> front mapping ---------------- */
struct tmap {
    int touch_w, touch_h;	/* rear touch axis ranges (720 x 1440) */
    int swap_xy, inv_x, inv_y;	/* raw rear touch -> panel portrait (camera on top, as the viewer sees it) */
    int panel_w, panel_h;	/* panel picture size (720 x 1440 portrait) */
    int img_x, img_y, img_w, img_h;	/* where the front picture sits on the panel (letterbox: 27,0,665,1440) */
    int front_w, front_h;	/* front display, physical orientation (1080 x 2340) */
};
/* raw rear coordinates -> front coordinates (always clamped into the front picture); returns 0 when the touch was
 * outside the mirrored picture (the white letterbox bars) */
int tmap_apply(const struct tmap *m, int rx, int ry, int *fx, int *fy);
enum fit_mode { FIT_LETTERBOX = 0, FIT_CROP = 1, FIT_STRETCH = 2 };
/* Same geometry for pixels and rear touch. Stretch retains every control and fills the panel. */
void fit_geometry(int gw, int gh, int pw, int ph, int fit, int *ox, int *oy, int *dw, int *dh);
int tmap_parse_transform(struct tmap *m, const char *s);	/* "", "swap", "invx", "invy", combos "swap,invx" */

/* ---------------- 4. KMS plane composition (drm capture source; r5 review round4 F41) ---------------- */
/* The mirror rebuilds the front picture from the LCD CRTC's planes. It must apply what the compositor programs per plane
 * (drm_hwcomposer DrmPlane: "rotation", "alpha", "pixel blend mode"), per the kernel's plane composition rules:
 * the source rectangle is reflected, then rotated counter-clockwise, then scaled to the CRTC rectangle; blending is
 *   None:     out = pa*fg + (1 - pa)*bg                 (pixel alpha ignored)
 *   Premulti: out = pa*fg + (1 - pa*fg.alpha)*bg        (fg already multiplied by its alpha)
 *   Coverage: out = pa*fg.alpha*fg + (1 - pa*fg.alpha)*bg
 * with pa = plane alpha / 0xffff. Unknown rotation bits / blend modes are rejected (no plausible wrong picture). */
#define PLANE_ROT_0 (1u << 0)
#define PLANE_ROT_90 (1u << 1)
#define PLANE_ROT_180 (1u << 2)
#define PLANE_ROT_270 (1u << 3)
#define PLANE_REFLECT_X (1u << 4)
#define PLANE_REFLECT_Y (1u << 5)
enum plane_blend { PLANE_BLEND_NONE = 2, PLANE_BLEND_PREMULTI = 0, PLANE_BLEND_COVERAGE = 1 };	/* DRM_MODE_BLEND_* ABI */
struct plane_geo {
    int cx, cy, cw, ch;		/* CRTC rectangle */
    double sx, sy, sw, sh;	/* source rectangle (pixels, from 16.16) */
    uint32_t rotation;		/* property value; default PLANE_ROT_0 */
    uint32_t alpha16;		/* plane alpha 0..0xffff; default 0xffff */
    int blend;			/* enum plane_blend; default PLANE_BLEND_PREMULTI */
};
struct plane_fb { const uint8_t *base; uint32_t pitch; int w, h; int bpp; int bgr; int has_alpha; };	/* bpp 4 = 8888, 2 = RGB565 */
int plane_supported(const struct plane_geo *q);	/* 0 = rotation/blend understood */
/* composite one plane over gray (gw x gh, luma); planes in ascending zpos order over a black background. -1 = unsupported */
int plane_compose(uint8_t *gray, int gw, int gh, const struct plane_geo *q, const struct plane_fb *fb);

/* A valid opaque 1:1 full-screen plane makes all lower z-order planes irrelevant. */
int plane_opaque_fullscreen(const struct plane_geo *q, int fw, int fh, int gw, int gh);

/* ---------------- 5. tone curve (mirror grey LUT, applied before the e-ink quantisation) ---------------- */
/* eink-round2-20261006: the filmed panel reaches the same black as stock on solid black content, but Material light
 * surfaces (grey cards ~230-245), onSurfaceVariant text and thin glyphs averaged by the 1080 -> 720 resize arrive as
 * mid greys (filmed Settings text: ink/paper 1.7 vs stock 2.4-4.6). The curve: black point = max(contrast * 60 / 100,
 * black_clip), white point = min(255 - contrast * 60 / 100, white_clip), then out = 255 * x^(gamma_x100 / 100).
 * contrast/black 0, white 255, gamma 100 = identity; contrast c with clips 0/255 and gamma 100 = the old linear LUT. */
#define TONE_DEFAULT_BLACK 24
#define TONE_DEFAULT_WHITE 232
#define TONE_DEFAULT_GAMMA 150
void tone_lut(uint8_t lut[256], int contrast, int black_clip, int white_clip, int gamma_x100);
/* eink-round11: inverted rendering. lut[i] becomes the tone of (255 - i): a dark UI (near-black background, light text)
 * comes out as black text on white paper with the same text-darkening curve. Used with the e-ink theme "Follow the LCD"
 * and a dark LCD theme: the e-ink needs no Android theme/uiMode change, so the LCD -> e-ink switch skips the relaunch of
 * the foreground app (7 Oct 19:24:47: 1.11 s handshake with the theme change, 0.13 s without, 6 Oct 16:11:38). Photos
 * and coloured artwork come out as negatives: opt-in (persist.sys.a6l.eink.invert = 1). */
void tone_lut_invert(uint8_t lut[256]);

/* ---------------- eink-round9: idle capture back-off ----------------
 * On the e-ink the mirror captured every 100 ms (rc --interval 100) whatever happened. One drm capture + resize costs
 * 0.25-0.5 s of CPU (round 15: copy 150-380 ms, compose 60-180 ms, resize 40-60 ms), so captures ran back to back and
 * held about one CPU core for a page that does not change. Back-off: after `knee` captures in a row with no change the
 * interval steps to 250 ms, after 2*knee to 500 ms, after 3*knee to 1000 ms (capped by max_ms, never below base). Any
 * change, input, key, screen switch or appearance request resets it to the base interval. While backed off, the mirror
 * reads the LCD plane set every base interval (FB ids + geometry, one ioctl per plane, no pixel copy) and captures at
 * once when a buffer was flipped: what an app draws is seen as fast as before, typing and scrolling keep their latency.
 * max_ms <= base disables it (persist.vendor.eink.idle_max_ms, default 1000; persist.vendor.eink.idle_knee, default 10). */
struct idle_bo { int base_ms, knee, max_ms; unsigned unchanged; };
void idle_bo_init(struct idle_bo *b, int base_ms, int knee, int max_ms);
void idle_bo_capture(struct idle_bo *b, int unchanged);	/* after each capture: unchanged = no damage vs the previous one */
void idle_bo_reset(struct idle_bo *b);			/* change, input, switch */
int idle_bo_interval_ms(const struct idle_bo *b);
int idle_bo_backed_off(const struct idle_bo *b);		/* interval above the base: probe the scanout */

/* ---------------- 6. capture integrity and CRTC following (eink-round3-20261006) ---------------- */
#include <stddef.h>
/* A scanout buffer is copied out of write-combined memory in 60-180 ms per 1080x2340 plane (logged "copy=" stage), i.e.
 * across 4-11 vblanks. Comparing the plane set (FB ids, geometry) only before and after cannot see a BufferQueue slot
 * that flips away and comes back (A -> B -> A): the copy then mixes rows of two different frames and is accepted
 * ("capture tuple stable ... producer reuse unproved"). guarded_copy() copies in chunks and calls still_same(ctx)
 * after every chunk; a displayed FB stays committed for at least one refresh (16.7 ms at 60 Hz), so with chunks shorter
 * than that every flip is observed. Returns n when the whole buffer was copied with every check passing, -1 as soon as a
 * check fails (dst then holds a partial copy and must be discarded). *checks = number of checks made. */
long guarded_copy(void *dst, const void *src, size_t n, size_t chunk, int (*still_same)(void *ctx), void *ctx, int *checks);
#define GUARDED_COPY_CHUNK (1u << 20)	/* 1 MiB: ~6 ms at the measured ~170 MB/s WC read rate */

/* The e-ink CRTC must follow the front (LCD) CRTC: when Android turns the LCD CRTC off (sleep, also while the e-ink is
 * the active screen) the e-ink CRTC is switched off too, so a system suspend never saves/restores an enabled lessee
 * CRTC (the 6 Oct 16:07 LCD scan-out corruption). front_follow_step() returns 1 exactly once per front-off period. */
struct front_follow { int off; };
int front_follow_step(struct front_follow *f, int front_off);

/* ---------------- 7. capture acceptance without starvation (eink-round4-20261006) ---------------- */
/* Round 3 (0014) discarded a capture when ANY plane of the KMS plane set changed during the copy. A plane that redraws
 * continuously (6 Oct 17:01: "changed plane 2" = the status bar layer, 75 discards in 15.4 s, 94 in 45.5 s) then
 * starved the mirror: a swipe back or a pulled shade never reached the e-ink. Round 4 classifies each capture:
 *   CAPK_OK     every plane's copy saw that plane's FB/geometry unchanged and the LCD layout is the same at the end;
 *               other planes may have flipped content (each one is still a consistent picture of itself) -> accept
 *   CAPK_LAYOUT the set of LCD planes or a plane's geometry/z-order/blend changed (a window appearing or a shade frame
 *               mid-animation) -> discard, retry at the next interval
 *   CAPK_TORN   a plane flipped during its own copy on every retry (A->B->A guard, the round-3 drawer artefact) -> discard
 * and never starves: once max_discards captures in a row were discarded, or max_ms passed since the first of them, the
 * newest capture is accepted anyway (CV_FORCE). The next consistent capture differs where the forced one was off and is
 * sent by the normal damage path (the cleanup update). max_discards 0 = accept everything (no discards). */
enum capk { CAPK_OK = 0, CAPK_LAYOUT = 1, CAPK_TORN = 2 };
enum cap_verdict { CV_ACCEPT = 0, CV_DISCARD = 1, CV_FORCE = 2 };
struct cap_guard { unsigned discards; double first_t; int max_discards, max_ms; unsigned forced; };
void cap_guard_init(struct cap_guard *g, int max_discards, int max_ms);
enum cap_verdict cap_guard_step(struct cap_guard *g, enum capk kind, double now);
void cap_guard_reset(struct cap_guard *g);	/* front screen off / mirror restart: a new streak starts */
#define CAP_GUARD_MAX_DISCARDS 3
#define CAP_GUARD_MAX_MS 400

/* ---------------- 8. fixed-point area resize (eink-round4-20261006) ---------------- */
/* The mirror's 1080x2340 -> 720x1440 area average cost ~100 ms per capture in doubles (logged "resize=100-104 ms"),
 * twice on the critical path after a finger lift (the release settle needs two captures). Same box filter with integer
 * weights (each output's source weights sum to exactly 4096 per axis): within 1 grey level of the double version
 * (host-tested against it), exact on flat areas. Weights are cached per geometry. */
struct area_axis { int first, n, off; };
struct area_resizer {
    int gw, gh, dw, dh;			/* cached geometry */
    struct area_axis *hx, *vy; uint16_t *hw, *vw; uint32_t *acc, *row; size_t acc_n;
    /* section 10 (NEON horizontal pass): the first nh_blocks blocks of 8 outputs read 16 source bytes at nh_base[b] and
     * pick tap k of output j with the byte index nh_idx[(b * taps + k) * 8 + j], weight nh_w[same]. Built with the
     * geometry on arm64, unused (NULL, 0) elsewhere. */
    int nh_blocks; int *nh_base; uint8_t *nh_idx; uint16_t *nh_w;
};
/* src gw x gh grey -> dst (ow x oh, already filled with the letterbox colour) at ox,oy with size dw x dh, through lut.
 * Returns 0, -1 on allocation failure / bad geometry. */
int area_resize(struct area_resizer *r, const uint8_t *src, int gw, int gh, uint8_t *dst, int ow, int oh,
                int ox, int oy, int dw, int dh, const uint8_t lut[256]);
void area_resizer_free(struct area_resizer *r);

/* ---------------- 9. per-plane copy policy: never a torn plane (eink-round5-20261006) ---------------- */
/* Round 4 (0018) guarded each plane's copy by its own tuple, but (a) with --copy-guard-kib 0 it made NO check at all
 * (guarded_copy() without a checker, and the end-of-capture comparison ignores FB_ID): every torn copy was accepted.
 * The 6 Oct 21:18 test ran exactly so (the mirror had been started with persist.vendor.eink.copy_guard_kib=0 and was
 * not restarted when the property was cleared), hence the drawer artefacts "fully back". (b) With the guard on, a plane
 * that flipped during its final retry was either shown from a cached copy of the SAME FB id only (rare with a 3-slot
 * BufferQueue) or copied to the end unguarded (torn), and the never-starve rule then sent that torn picture.
 * plane_copy_policy():
 *   - every copy is checked against the plane's own buffer in chunks; --copy-guard-kib 0 now means the default 1 MiB
 *     (the guard cannot starve the mirror any more, so it can no longer be switched off; one check per plane would miss
 *     an A->B->A flip during the ~90 ms copy);
 *   - up to `retries` whole-plane retries from the buffer shown now;
 *   - final attempt: a STITCHED copy. When the check after a chunk sees a flip, that chunk (it may have been read after
 *     the old buffer was released to the producer) and everything below it are copied from the new buffer, which is on
 *     screen. Every band of rows was read while its buffer was displayed, the bands are consecutive frames, so the plane
 *     has at most a clean one-frame seam per flip (like a vsync tear) - never rows of a buffer being re-rendered (the
 *     A->B->A "artefacts that draw themselves around and move");
 *   - PCOPY_TORN only after max_switches flips during one plane copy (> 12 at 60 Hz = longer than any plane copy).
 * ops->open(ctx, &px, &gen): map the buffer the plane shows NOW; 0 = ok, 2 = ok but the plane geometry/format changed
 *   since the previous open (the copy restarts at 0), 1 = the plane left the CRTC, -1 = error. ops->close(ctx) unmaps.
 * ops->still(ctx, gen): 1 = the plane still shows gen, 0 = it flipped (or its geometry changed), -1 = query error. */
struct pcopy_ops {
    int (*open)(void *ctx, const uint8_t **px, uint32_t *gen);
    void (*close)(void *ctx);
    int (*still)(void *ctx, uint32_t gen);
};
enum pcopy_res { PCOPY_ERR = -1, PCOPY_OK = 0, PCOPY_STITCHED = 1, PCOPY_TORN = 2, PCOPY_GONE = 3 };
struct pcopy_stats { int attempts, checks, switches, geometry_changes; size_t first_seam; int benign; };
/* eink-round8 (round 15, 8 Oct: EVERY capture on the e-ink was discarded once and forced 0.4-1.0 s later - "capture
 * discarded (a plane flipped during each copy of it (stitched))" then "capture forced after 1 discards (0.5 s)", 14-23
 * times per 40 s switch window, all combos): an LCD layer redraws ~20 times a second while the page itself does not
 * change (10 buffer switches in 29 vblanks during one capture; the e-ink saw no motion), so every plane copy saw a flip,
 * retried twice, stitched, and the capture guard then held the picture back for its never-starve time. That was 0.5-2 s
 * of the 1.2-3 s from mirror ON to the first e-ink page, and the same again on every page swipe.
 * A flip is BENIGN when the new buffer reads the same as EVERYTHING copied so far, up to and including the chunk the flip
 * was detected in (eink-round8b: 0045 compared only that chunk, and round 17 showed tear lines: a picture change above
 * the seam chunk was let through). The copy then continues from that chunk in the new buffer (on screen, so never a
 * buffer being re-rendered); the result is an exact copy of the buffer shown at the end, so a capture whose flips were
 * all benign is consistent (PCOPY_OK). Any difference: handled as before (retry, then stitch, then the guard).
 * pcopy_set_benign(0) (--benign-flips 0, persist.vendor.eink.benign_flips) restores the round-5 behaviour. */
#define PCOPY_MAX_BENIGN 64
void pcopy_set_benign(int on);
#define PCOPY_RETRIES 2				/* whole-plane retries before stitching (as round 4's PLANE_RETRIES) */
#define PCOPY_MAX_SWITCHES 12
#define PCOPY_STITCH_CHUNK (256u << 10)		/* final attempt: at most 256 KiB between checks (~60 rows of 1080 px) */
size_t pcopy_chunk(size_t knob_bytes, size_t n);	/* --copy-guard-kib in bytes: 0 -> GUARDED_COPY_CHUNK, else the knob */
int plane_copy_policy(uint8_t *dst, size_t n, size_t chunk, int retries, int max_switches,
                      const struct pcopy_ops *ops, void *ctx, struct pcopy_stats *st);
/* last consistent copy of a plane: usable instead of a stitched/torn one only if it is recent and of the same buffer
 * geometry (any FB id of that plane: a BufferQueue cycles 3 buffers, round 4 required the same id) */
int pcache_usable(double age_s, int same_geometry);
int pcache_usable_instead_of_stitch(double age_s, int same_geometry);	/* eink-round8c */
#define PCACHE_MAX_AGE_S 0.5
/* eink-round8c (round 18: one line artefact per ~30 s on the keyguard): a STITCHED or TORN plane is never sent to the
 * e-ink while the plane's last consistent copy is at most this old - a slightly stale but whole picture instead of
 * bands of different frames. Beyond it (the plane changed during every copy for 3 s) the stitch is used, with a WARN. */
#define PCACHE_STITCH_MAX_AGE_S 3.0

/* ---------------- 10. arm64 NEON kernels (review 11 Dec 2026, docs/review-20261211/eink.md 5.2 step A) ---------------- */
/* plane_compose() (the 1:1 integer path, 8888 formats), area_resize() and luma_convert() / lut_apply() have NEON
 * versions on arm64. The scalar code is kept: it is the reference the NEON output is compared with, byte for byte
 * (tests/test_simd.c, run natively and under qemu-aarch64), and the fallback (other CPUs, -DEINK_NO_NEON, anything the
 * kernels do not cover: RGB565, scaled or rotated planes, resize factors of about 1.85 and above, row tails).
 * No rounding differs: the NEON code computes the same integers (luma (77 r + 150 g + 29 b) >> 8 in 16 bits, blends with
 * an exact division by 255, resize sums in 32 bits). eink_simd_set(0) selects the scalar code at run time
 * (a6l_eink_mirror --neon 0, rc: persist.vendor.eink.neon). */
int eink_simd_available(void);	/* 1 = this build contains the NEON kernels */
void eink_simd_set(int on);	/* default: on when available */
int eink_simd_enabled(void);

/* ---------------- 11. 8888 rows -> luma (fenced capture, 5.2 step B) ---------------- */
/* src: h rows of w 4-byte pixels, src_stride bytes apart (R,G,B,x in memory; bgr = B,G,R,x); dst: h rows of w bytes,
 * dst_stride apart. Same luma as plane_compose(). lut != NULL: dst = lut[luma] (the tone curve), else the luma. */
void luma_convert(uint8_t *dst, size_t dst_stride, const uint8_t *src, size_t src_stride, int w, int h, int bgr,
                  const uint8_t *lut);
void lut_apply(uint8_t *dst, const uint8_t *src, size_t n, const uint8_t lut[256]);	/* dst[i] = lut[src[i]]; dst may be src */

/* ---------------- 12. fenced capture: protocol with the system side (review 11 Dec 2026, 5.2 step B) ---------------- */
/* The mirror (vendor) is the client of a unix stream socket that system_server listens on (abstract name
 * FCAP_SOCKET_NAME; frameworks/base patch 0011, class A6lEinkCapture). While a client is connected the system side keeps
 * a rear-sized virtual display on the front screen's layer stack; the compositor renders every changed front frame
 * into it and each buffer comes with a completion fence. The mirror asks for the newest COMPLETED frame when it wants
 * to capture: it never reads memory the compositor is still writing or the panel is scanning.
 *
 * Every message is FCAP_MSG_SIZE bytes, little-endian, same layout in both directions:
 *    0 u32 magic 'A','6','F','C'    4 u16 version    6 u16 type     8 u32 seq      12 u32 flags
 *   16 u32 width                   20 u32 height    24 u32 stride (bytes per row)  28 u32 format
 *   32 u32 rotation (0..3)         36 u32 size (bytes)
 *   40 u64 t_queue_ns   48 u64 t_fence_ns   56 u64 t_send_ns      (CLOCK_MONOTONIC of the system side)
 * The exchange is strictly in step, the client speaks first, one request outstanding at most:
 *   HELLO (width, height wanted; flags FCAP_F_SECURE, FCAP_F_COPY)  ->  READY (width, height, format, flags granted)
 *   WANT (seq = last frame the client has, 0 = none)  ->  SAME (seq)            nothing newer is complete
 *                                                     or  FRAME (...) + buffer   the newest completed frame
 *   DONE (seq)                                        the client has finished reading; the buffer may be reused
 *   ERROR (flags = enum fcap_err) from either side, then the sender closes.
 * FRAME buffer: without FCAP_F_COPY the hardware buffer itself follows the header as one message
 * (AHardwareBuffer_sendHandleToUnixSocket); stride and size are 0 and come from the buffer. With FCAP_F_COPY the
 * header carries one file descriptor (SCM_RIGHTS) of shared memory holding size bytes, rows stride apart (the system
 * side copied the pixels; also what the host tests use). The system side keeps the frame until DONE. */
#define FCAP_SOCKET_NAME "a6l_eink_fcap"
#define FCAP_MAGIC 0x43463641u
#define FCAP_VERSION 1
#define FCAP_MSG_SIZE 64
enum fcap_type { FCAP_HELLO = 1, FCAP_READY = 2, FCAP_WANT = 3, FCAP_SAME = 4, FCAP_FRAME = 5, FCAP_DONE = 6, FCAP_ERROR = 7 };
enum { FCAP_F_SECURE = 1,	/* HELLO: secure windows shown (as the scan-out path shows them), not blanked */
       FCAP_F_COPY = 2 };	/* HELLO / READY / FRAME: pixels in shared memory, not the hardware buffer */
enum { FCAP_FMT_RGBA8888 = 1, FCAP_FMT_BGRA8888 = 2 };	/* byte order in memory */
enum fcap_err { FCAP_E_PROTOCOL = 1, FCAP_E_SIZE = 2, FCAP_E_DISPLAY = 3, FCAP_E_BUFFER = 4, FCAP_E_BUSY = 5 };
struct fcap_msg {
    uint16_t type; uint32_t seq, flags, width, height, stride, format, rotation, size;
    uint64_t t_queue_ns, t_fence_ns, t_send_ns;
};
void fcap_encode(uint8_t out[FCAP_MSG_SIZE], const struct fcap_msg *m);
/* 0 = decoded; -1 bad magic, -2 unknown version, -3 unknown type */
int fcap_decode(struct fcap_msg *m, const uint8_t in[FCAP_MSG_SIZE]);
/* A FRAME header the client will read pixels for: 0 = usable, else a reason (fcap_frame_reason()). copy = the
 * FCAP_F_COPY transport was asked for; then stride and size must describe a buffer that holds w x h pixels. */
int fcap_frame_check(const struct fcap_msg *m, uint32_t want_w, uint32_t want_h, int copy);
const char *fcap_frame_reason(int code);

/* which capture feeds the panel. drm: the existing scan-out read (default until the two have been compared on a
 * phone). fenced: the path above, with the existing one as the fallback whenever it is not usable. compare: the
 * existing path drives the panel, the fenced frame is fetched as well and only measured against it. */
enum fcap_mode { FCAP_MODE_DRM = 0, FCAP_MODE_FENCED = 1, FCAP_MODE_COMPARE = 2 };
enum fcap_mode fcap_mode_parse(const char *s);	/* "fenced", "compare"; anything else (unset, unknown) = drm */
const char *fcap_mode_name(enum fcap_mode m);
struct fcap_plan { int fetch, drive_fenced; const char *why; };	/* fetch: ask the system side; why: set when not fetched */
/* fit_stretch: the system side renders the whole front screen onto the whole panel, which is only --fit stretch;
 * landscape_source: a source wider than high needs the 1440x720 picture, not offered; may_try: fcap_health below */
struct fcap_plan fcap_select(enum fcap_mode mode, int fit_stretch, int landscape_source, int may_try);
/* The fenced source failed (not connected, timeout, bad frame): the existing capture is used and the connection is
 * tried again after 1, 2, 4 ... 30 s. A good frame resets it. */
struct fcap_health { unsigned fails, fallbacks, frames; double retry_at; };
void fcap_health_fail(struct fcap_health *h, double now);
void fcap_health_ok(struct fcap_health *h);
int fcap_health_may_try(const struct fcap_health *h, double now);

/* two pictures of the same size (compare mode): how far apart */
struct img_diff { uint32_t n, differ, over8, over32, max_abs, bw_flips; uint64_t sum_abs; };	/* bw_flips: opposite sides of 128 */
void img_diff_compute(struct img_diff *d, const uint8_t *a, const uint8_t *b, size_t n);
