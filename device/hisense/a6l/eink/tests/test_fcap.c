// SPDX-License-Identifier: Apache-2.0
/* Fenced capture (review of 11 Dec 2026, docs/review-20261211/eink.md 5.2 step B): the pure parts of eink_logic.c
 * section 12: message layout, frame validation, path selection, reconnect back-off, picture comparison.
 *   cc -O1 -Wall -Wextra -o t_fcap test_fcap.c ../src/eink_logic.c && ./t_fcap
 *   ./t_fcap vectors   prints 200 encoded messages in hex; FcapProtocolCheck.java prints the same from the Java
 *                      encoder of the system side (run-host-tests.sh compares the two outputs) */
#include <stdio.h>
#include <string.h>
#include "../src/eink_logic.h"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
static uint32_t rs = 20261211u;
static uint32_t rnd(void) { rs = rs * 1664525u + 1013904223u; return rs; }
static void random_msg(struct fcap_msg *m) {	/* the same sequence as FcapProtocolCheck.java */
    m->type = (uint16_t)(1 + (rnd() >> 8) % 7); m->seq = rnd(); m->flags = rnd(); m->width = rnd(); m->height = rnd();
    m->stride = rnd(); m->format = rnd(); m->rotation = rnd(); m->size = rnd();
    uint32_t hi = rnd(), lo = rnd(); m->t_queue_ns = (uint64_t)hi << 32 | lo;
    hi = rnd(); lo = rnd(); m->t_fence_ns = (uint64_t)hi << 32 | lo;
    hi = rnd(); lo = rnd(); m->t_send_ns = (uint64_t)hi << 32 | lo;
}
static int msg_eq(const struct fcap_msg *a, const struct fcap_msg *b) {
    return a->type == b->type && a->seq == b->seq && a->flags == b->flags && a->width == b->width && a->height == b->height && a->stride == b->stride &&
           a->format == b->format && a->rotation == b->rotation && a->size == b->size && a->t_queue_ns == b->t_queue_ns && a->t_fence_ns == b->t_fence_ns && a->t_send_ns == b->t_send_ns;
}
static void test_codec(void) {
    /* the layout, byte by byte: this is the contract with the Java side */
    struct fcap_msg m = {FCAP_FRAME, 0x01020304, 0x00000002, 720, 1440, 2944, FCAP_FMT_RGBA8888, 3, 4239360,
                         0x1112131415161718ull, 0x2122232425262728ull, 0x3132333435363738ull};
    static const uint8_t want[FCAP_MSG_SIZE] = {
        'A', '6', 'F', 'C', 1, 0, 5, 0, 4, 3, 2, 1, 2, 0, 0, 0,
        0xd0, 0x02, 0, 0, 0xa0, 0x05, 0, 0, 0x80, 0x0b, 0, 0, 1, 0, 0, 0,
        3, 0, 0, 0, 0x00, 0xb0, 0x40, 0x00,
        0x18, 0x17, 0x16, 0x15, 0x14, 0x13, 0x12, 0x11, 0x28, 0x27, 0x26, 0x25, 0x24, 0x23, 0x22, 0x21, 0x38, 0x37, 0x36, 0x35, 0x34, 0x33, 0x32, 0x31};
    uint8_t b[FCAP_MSG_SIZE]; memset(b, 0xEE, sizeof b); fcap_encode(b, &m);
    CHECK(!memcmp(b, want, sizeof b), "fixed message: bytes differ from the documented layout");
    struct fcap_msg d; CHECK(fcap_decode(&d, b) == 0 && msg_eq(&d, &m), "fixed message decodes to itself");
    for (int i = 0; i < 2000; i++) {
        struct fcap_msg r, o; random_msg(&r); fcap_encode(b, &r);
        CHECK(fcap_decode(&o, b) == 0 && msg_eq(&o, &r), "random message %d round trip", i);
    }
    fcap_encode(b, &m); b[0] ^= 1; CHECK(fcap_decode(&d, b) == -1, "bad magic refused");
    fcap_encode(b, &m); b[4] = 2; CHECK(fcap_decode(&d, b) == -2, "unknown version refused");
    fcap_encode(b, &m); b[6] = 0; CHECK(fcap_decode(&d, b) == -3, "type 0 refused");
    fcap_encode(b, &m); b[6] = 8; CHECK(fcap_decode(&d, b) == -3, "type 8 refused");
    fcap_encode(b, &m); b[7] = 1; CHECK(fcap_decode(&d, b) == -3, "type 0x0105 refused");
    memset(b, 0, sizeof b); CHECK(fcap_decode(&d, b) == -1, "all zero refused");
    CHECK(sizeof want == 64 && FCAP_MAGIC == 0x43463641u, "size and magic");
}
static void test_frame_check(void) {
    struct fcap_msg ok = {FCAP_FRAME, 7, FCAP_F_COPY, 720, 1440, 2880, FCAP_FMT_RGBA8888, 0, 2880 * 1440, 1, 2, 3}, m;
    CHECK(fcap_frame_check(&ok, 720, 1440, 1) == 0, "good copy frame");
    m = ok; m.stride = 2944; m.size = 2944 * 1439 + 2880; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 0, "padded stride, last row short: exactly enough");
    m.size--; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 8, "one byte short");
    m = ok; m.format = FCAP_FMT_BGRA8888; m.rotation = 3; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 0, "BGRA, rotation 3");
    m = ok; m.type = FCAP_SAME; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 1, "not a frame");
    m = ok; m.seq = 0; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 2, "sequence 0");
    m = ok; m.width = 1440; m.height = 720; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 3, "landscape buffer refused");
    m = ok; m.width = 721; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 3, "wrong width");
    m = ok; m.format = 0; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 4, "format 0");
    m = ok; m.format = 3; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 4, "format 3");
    m = ok; m.rotation = 4; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 5, "rotation 4");
    m = ok; m.flags = 0; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 6, "hardware buffer sent when a copy was asked for");
    m = ok; CHECK(fcap_frame_check(&m, 720, 1440, 0) == 6, "copy sent when the hardware buffer was asked for");
    m = ok; m.flags = 0; m.stride = 0; m.size = 0; CHECK(fcap_frame_check(&m, 720, 1440, 0) == 0, "hardware buffer frame: stride and size come from the buffer");
    m = ok; m.stride = 2879; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 7, "stride below 4 bytes per pixel");
    m = ok; m.stride = 2880 + 4097; m.size = 64u << 20; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 7, "absurd stride");
    m = ok; m.size = (64u << 20) + 1; CHECK(fcap_frame_check(&m, 720, 1440, 1) == 8, "absurd size");
    m = ok; m.size = 0xffffffffu; m.stride = 0xffffffffu; CHECK(fcap_frame_check(&m, 720, 1440, 1) != 0, "all ones");
    m = ok; m.width = 0xffffffffu; m.height = 0xffffffffu; CHECK(fcap_frame_check(&m, 0xffffffffu, 0xffffffffu, 1) == 3, "a size that would wrap is refused");
    for (int c = -2; c < 12; c++) CHECK(fcap_frame_reason(c) && fcap_frame_reason(c)[0], "reason %d has a text", c);
    for (int i = 0; i < 20000; i++) {	/* no header passes unless it describes a buffer that holds the picture */
        random_msg(&m); if (i & 1) { m.type = FCAP_FRAME; m.width = 720; m.height = 1440; m.format = 1 + (m.format & 1); m.rotation &= 3; m.flags = FCAP_F_COPY; m.stride = 2880 + (m.stride & 8191); m.size &= (128u << 20) - 1; }
        if (!m.seq) m.seq = 1;
        int r = fcap_frame_check(&m, 720, 1440, 1);
        if (!r) CHECK(m.stride >= 2880 && (uint64_t)m.size >= (uint64_t)m.stride * 1439 + 2880 && m.size <= (64u << 20), "random header %d accepted but too small", i);
    }
}
static void test_select(void) {
    CHECK(fcap_mode_parse(NULL) == FCAP_MODE_DRM && fcap_mode_parse("") == FCAP_MODE_DRM && fcap_mode_parse("drm") == FCAP_MODE_DRM, "unset = the existing path");
    CHECK(fcap_mode_parse("Fenced") == FCAP_MODE_DRM && fcap_mode_parse("fenced ") == FCAP_MODE_DRM && fcap_mode_parse("1") == FCAP_MODE_DRM, "anything unknown = the existing path");
    CHECK(fcap_mode_parse("fenced") == FCAP_MODE_FENCED && fcap_mode_parse("compare") == FCAP_MODE_COMPARE, "fenced, compare");
    for (int m = 0; m < 3; m++) CHECK(fcap_mode_parse(fcap_mode_name((enum fcap_mode)m)) == (enum fcap_mode)m, "name of mode %d parses back", m);
    for (int mode = 0; mode < 3; mode++) for (int fit = 0; fit < 2; fit++) for (int land = 0; land < 2; land++) for (int may = 0; may < 2; may++) {
        struct fcap_plan p = fcap_select((enum fcap_mode)mode, fit, land, may);
        int usable = mode != FCAP_MODE_DRM && fit && !land && may;
        CHECK(p.fetch == usable, "fetch (mode %d fit %d land %d may %d)", mode, fit, land, may);
        CHECK(p.drive_fenced == (usable && mode == FCAP_MODE_FENCED), "the fenced picture drives the panel only in fenced mode (mode %d fit %d land %d may %d)", mode, fit, land, may);
        CHECK((p.why != NULL) == (mode != FCAP_MODE_DRM && !usable), "a reason exactly when it was asked for and is not used (mode %d fit %d land %d may %d)", mode, fit, land, may);
        if (!p.fetch) CHECK(!p.drive_fenced, "never driven without a fetch");
    }
    struct fcap_plan d = fcap_select(FCAP_MODE_DRM, 1, 0, 1); CHECK(!d.fetch && !d.drive_fenced && !d.why, "default: the system side is never contacted");
}
static void test_health(void) {
    struct fcap_health h; memset(&h, 0, sizeof h);
    CHECK(fcap_health_may_try(&h, 0) && fcap_health_may_try(&h, 1e9), "fresh: may try");
    static const double wait[] = {1, 2, 4, 8, 16, 30, 30, 30};
    double t = 100;
    for (int i = 0; i < 8; i++) {
        fcap_health_fail(&h, t);
        CHECK(h.retry_at == t + wait[i], "failure %d: next try after %.0f s (got %.0f)", i + 1, wait[i], h.retry_at - t);
        CHECK(!fcap_health_may_try(&h, t) && !fcap_health_may_try(&h, t + wait[i] - 0.001) && fcap_health_may_try(&h, t + wait[i]), "failure %d: waits exactly that long", i + 1);
        t += wait[i];
    }
    for (int i = 0; i < 5000; i++) fcap_health_fail(&h, t);
    CHECK(h.retry_at == t + 30 && h.fails <= 1000, "many failures: still 30 s, counter bounded");
    fcap_health_ok(&h); CHECK(h.fails == 0 && fcap_health_may_try(&h, t) && h.frames == 1, "a good frame resets the back-off");
    fcap_health_fail(&h, t); CHECK(h.retry_at == t + 1, "and the next failure starts at 1 s again");
}
static void test_diff(void) {
    static uint8_t a[4096], b[4096]; struct img_diff d;
    for (int i = 0; i < 4096; i++) a[i] = b[i] = (uint8_t)(i * 7);
    img_diff_compute(&d, a, b, sizeof a);
    CHECK(d.n == 4096 && !d.differ && !d.sum_abs && !d.max_abs && !d.over8 && !d.over32 && !d.bw_flips, "equal pictures");
    memset(a, 100, sizeof a); memset(b, 100, sizeof b);
    b[0] = 101; b[1] = 91; b[2] = 109; b[3] = 133; b[4] = 67; b[5] = 255; a[6] = 127; b[6] = 128; a[7] = 128; b[7] = 127; a[8] = 0; b[8] = 255;
    img_diff_compute(&d, a, b, sizeof a);
    CHECK(d.differ == 9, "differing pixels %u", d.differ);
    CHECK(d.sum_abs == 1 + 9 + 9 + 33 + 33 + 155 + 1 + 1 + 255, "sum %llu", (unsigned long long)d.sum_abs);
    CHECK(d.max_abs == 255, "max %u", d.max_abs);
    CHECK(d.over8 == 6 && d.over32 == 4, ">8: %u, >32: %u", d.over8, d.over32);
    CHECK(d.bw_flips == 5, "pixels on opposite sides of mid-grey: %u", d.bw_flips);	/* 100/133, 100/255, 127/128, 128/127, 0/255 */
    img_diff_compute(&d, a, b, 0); CHECK(d.n == 0 && d.differ == 0, "empty");
}
int main(int argc, char **argv) {
    if (argc > 1 && !strcmp(argv[1], "vectors")) {
        for (int i = 0; i < 200; i++) {
            struct fcap_msg m; uint8_t b[FCAP_MSG_SIZE]; random_msg(&m); fcap_encode(b, &m);
            for (int k = 0; k < FCAP_MSG_SIZE; k++) printf("%02x", b[k]);
            printf("\n");
        }
        return 0;
    }
    test_codec(); test_frame_check(); test_select(); test_health(); test_diff();
    printf("%s checks=%d failures=%d\n", fails ? "A6L_FCAP_TEST FAIL" : "A6L_FCAP_TEST PASS", checks, fails);
    return fails != 0;
}
