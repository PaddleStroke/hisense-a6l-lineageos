// SPDX-License-Identifier: MIT
// venus-dec-bench: static ARM64 tool for the A6L (SDM660) upstream Venus V4L2 stateful DECODER.
// Decodes an Annex-B H.264 / H.265 elementary stream or an IVF (VP8/VP9) file, reports fps and frame count, and the MD5
// of all decoded frames as tightly packed visible NV12 (same bytes as: ffmpeg -i IN -f rawvideo -pix_fmt nv12 - | md5sum).
// Safety: only opens a node whose sysfs name is "qcom-venus-decoder" with of_node /soc@0/video-codec@cc00000 on a
// "hisense,hlte730t" board. Bounded: 1 s poll timeouts (2 s with no progress = error), max 20000 frames.
// usage: venus-dec-bench -i in.{h264,264,hevc,265,ivf} [-c h264|hevc|vp8|vp9] [-n max_frames] [-o out.nv12]
//                        [-D /dev/videoN] [-L steplog] [-q]
// v2: -N  no CPU readback / MD5 (pure decode throughput, what Codec2 playback needs: frames go to the GPU, not the CPU)
//     -d  capture buffers are DMABUFs from /dev/dma_heap/system (cached, DMA_BUF_IOCTL_SYNC around reads) like Codec2;
//         default is the driver's MMAP buffers (write-combined: CPU reads from them are slow)
//     visible rectangle: -W/-H > driver G_SELECTION (if smaller than coded) > SPS frame_cropping / HEVC conformance
//         window / IVF header > coded size (the HFI 3xx firmware reports no crop, so the driver says 1920x1088)
//     -e N expected frames, -m MD5 reference: pass requires them; empty/error capture buffers without LAST (VP8/VP9
//         hidden frames) are counted, not fatal; -I input buffer count (default 8); -P parse the bitstream only (host)
//     JSON adds fps_steady (first->last frame) and time spent in QBUF/DQBUF/poll/sync/copy/md5
//     v2.3: -U = -C with the OUTPUT size -1x-1 exactly as V4L2Decoder sends it (ui::Size()), b11 hang
//     v2.2: -C = V4L2 Codec2 order: S_FMT OUTPUT 0x0 / 16 MB, 16 DMABUF input buffers, STREAMON before any input,
//         G_FMT CAPTURE before the headers (reported as gfmt_cap_early_errno), DMABUF capture
//     v2.1: on a fatal error still one JSON line (why="die: <call>: <errno>"); -Z ms pauses once at half the stream
//         with the session open (paused playback: the decoder device runtime-suspends after 2 s idle)
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define MAXBUF 32
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))
static _Thread_local volatile unsigned char tls_anchor __attribute__((aligned(64)));
static int fd = -1, quiet, steplog = -1;

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int xio(unsigned long c, void *a) { int r; do r = ioctl(fd, c, a); while (r < 0 && errno == EINTR); return r; }
static int g_frames;            // decoded frames so far (for the die() JSON)
static double g_t0;
static void die(const char *what) {
    int e = errno; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    fprintf(stderr, "venus-dec-bench: %s: %s\n", what, strerror(e));
    // v2.1: still one JSON line, so stage summaries show where it died
    printf("{\"tool\":\"venus-dec-bench\",\"version\":2,\"frames\":%d,\"at_s\":%.3f,\"errno\":%d,\"fatal\":1,"
           "\"why\":\"die: %s: %s\",\"pass\":false}\n", g_frames, g_t0 > 0 ? t.tv_sec + t.tv_nsec / 1e9 - g_t0 : 0.0, e, what,
           strerror(e));
    fflush(stdout); exit(2);
}
static void step(const char *fmt, ...) {
    char m[256], l[320]; va_list ap; va_start(ap, fmt); vsnprintf(m, sizeof m, fmt, ap); va_end(ap);
    int n = snprintf(l, sizeof l, "[%.3f] STEP %s\n", now_s(), m);
    if (!quiet) fputs(l, stderr);
    if (steplog >= 0) { if (write(steplog, l, (size_t)n) < 0) {} fsync(steplog); }
}

// ---------------- MD5 (RFC 1321) ----------------
typedef struct { uint32_t s[4]; uint64_t n; uint8_t b[64]; } md5_t;
// unrolled RFC 1321 rounds (b11d: the loop form ran at ~30 MB/s on the phone and dominated every readback test)
#define MD5_F(x, y, z) ((z) ^ ((x) & ((y) ^ (z))))
#define MD5_G(x, y, z) ((y) ^ ((z) & ((x) ^ (y))))
#define MD5_H(x, y, z) ((x) ^ (y) ^ (z))
#define MD5_I(x, y, z) ((y) ^ ((x) | ~(z)))
#define MD5_STEP(f, a, b, c, d, x, t, s) do { (a) += f((b), (c), (d)) + (x) + (t); (a) = ((a) << (s)) | ((a) >> (32 - (s))); (a) += (b); } while (0)
static void md5_blk(md5_t *c, const uint8_t *p) {
    uint32_t w[16], a = c->s[0], b = c->s[1], cc = c->s[2], d = c->s[3];
    memcpy(w, p, 64);   // little-endian (arm64, x86)
    MD5_STEP(MD5_F, a, b, cc, d, w[0], 0xd76aa478, 7);   MD5_STEP(MD5_F, d, a, b, cc, w[1], 0xe8c7b756, 12);
    MD5_STEP(MD5_F, cc, d, a, b, w[2], 0x242070db, 17);  MD5_STEP(MD5_F, b, cc, d, a, w[3], 0xc1bdceee, 22);
    MD5_STEP(MD5_F, a, b, cc, d, w[4], 0xf57c0faf, 7);   MD5_STEP(MD5_F, d, a, b, cc, w[5], 0x4787c62a, 12);
    MD5_STEP(MD5_F, cc, d, a, b, w[6], 0xa8304613, 17);  MD5_STEP(MD5_F, b, cc, d, a, w[7], 0xfd469501, 22);
    MD5_STEP(MD5_F, a, b, cc, d, w[8], 0x698098d8, 7);   MD5_STEP(MD5_F, d, a, b, cc, w[9], 0x8b44f7af, 12);
    MD5_STEP(MD5_F, cc, d, a, b, w[10], 0xffff5bb1, 17); MD5_STEP(MD5_F, b, cc, d, a, w[11], 0x895cd7be, 22);
    MD5_STEP(MD5_F, a, b, cc, d, w[12], 0x6b901122, 7);  MD5_STEP(MD5_F, d, a, b, cc, w[13], 0xfd987193, 12);
    MD5_STEP(MD5_F, cc, d, a, b, w[14], 0xa679438e, 17); MD5_STEP(MD5_F, b, cc, d, a, w[15], 0x49b40821, 22);
    MD5_STEP(MD5_G, a, b, cc, d, w[1], 0xf61e2562, 5);   MD5_STEP(MD5_G, d, a, b, cc, w[6], 0xc040b340, 9);
    MD5_STEP(MD5_G, cc, d, a, b, w[11], 0x265e5a51, 14); MD5_STEP(MD5_G, b, cc, d, a, w[0], 0xe9b6c7aa, 20);
    MD5_STEP(MD5_G, a, b, cc, d, w[5], 0xd62f105d, 5);   MD5_STEP(MD5_G, d, a, b, cc, w[10], 0x02441453, 9);
    MD5_STEP(MD5_G, cc, d, a, b, w[15], 0xd8a1e681, 14); MD5_STEP(MD5_G, b, cc, d, a, w[4], 0xe7d3fbc8, 20);
    MD5_STEP(MD5_G, a, b, cc, d, w[9], 0x21e1cde6, 5);   MD5_STEP(MD5_G, d, a, b, cc, w[14], 0xc33707d6, 9);
    MD5_STEP(MD5_G, cc, d, a, b, w[3], 0xf4d50d87, 14);  MD5_STEP(MD5_G, b, cc, d, a, w[8], 0x455a14ed, 20);
    MD5_STEP(MD5_G, a, b, cc, d, w[13], 0xa9e3e905, 5);  MD5_STEP(MD5_G, d, a, b, cc, w[2], 0xfcefa3f8, 9);
    MD5_STEP(MD5_G, cc, d, a, b, w[7], 0x676f02d9, 14);  MD5_STEP(MD5_G, b, cc, d, a, w[12], 0x8d2a4c8a, 20);
    MD5_STEP(MD5_H, a, b, cc, d, w[5], 0xfffa3942, 4);   MD5_STEP(MD5_H, d, a, b, cc, w[8], 0x8771f681, 11);
    MD5_STEP(MD5_H, cc, d, a, b, w[11], 0x6d9d6122, 16); MD5_STEP(MD5_H, b, cc, d, a, w[14], 0xfde5380c, 23);
    MD5_STEP(MD5_H, a, b, cc, d, w[1], 0xa4beea44, 4);   MD5_STEP(MD5_H, d, a, b, cc, w[4], 0x4bdecfa9, 11);
    MD5_STEP(MD5_H, cc, d, a, b, w[7], 0xf6bb4b60, 16);  MD5_STEP(MD5_H, b, cc, d, a, w[10], 0xbebfbc70, 23);
    MD5_STEP(MD5_H, a, b, cc, d, w[13], 0x289b7ec6, 4);  MD5_STEP(MD5_H, d, a, b, cc, w[0], 0xeaa127fa, 11);
    MD5_STEP(MD5_H, cc, d, a, b, w[3], 0xd4ef3085, 16);  MD5_STEP(MD5_H, b, cc, d, a, w[6], 0x04881d05, 23);
    MD5_STEP(MD5_H, a, b, cc, d, w[9], 0xd9d4d039, 4);   MD5_STEP(MD5_H, d, a, b, cc, w[12], 0xe6db99e5, 11);
    MD5_STEP(MD5_H, cc, d, a, b, w[15], 0x1fa27cf8, 16); MD5_STEP(MD5_H, b, cc, d, a, w[2], 0xc4ac5665, 23);
    MD5_STEP(MD5_I, a, b, cc, d, w[0], 0xf4292244, 6);   MD5_STEP(MD5_I, d, a, b, cc, w[7], 0x432aff97, 10);
    MD5_STEP(MD5_I, cc, d, a, b, w[14], 0xab9423a7, 15); MD5_STEP(MD5_I, b, cc, d, a, w[5], 0xfc93a039, 21);
    MD5_STEP(MD5_I, a, b, cc, d, w[12], 0x655b59c3, 6);  MD5_STEP(MD5_I, d, a, b, cc, w[3], 0x8f0ccc92, 10);
    MD5_STEP(MD5_I, cc, d, a, b, w[10], 0xffeff47d, 15); MD5_STEP(MD5_I, b, cc, d, a, w[1], 0x85845dd1, 21);
    MD5_STEP(MD5_I, a, b, cc, d, w[8], 0x6fa87e4f, 6);   MD5_STEP(MD5_I, d, a, b, cc, w[15], 0xfe2ce6e0, 10);
    MD5_STEP(MD5_I, cc, d, a, b, w[6], 0xa3014314, 15);  MD5_STEP(MD5_I, b, cc, d, a, w[13], 0x4e0811a1, 21);
    MD5_STEP(MD5_I, a, b, cc, d, w[4], 0xf7537e82, 6);   MD5_STEP(MD5_I, d, a, b, cc, w[11], 0xbd3af235, 10);
    MD5_STEP(MD5_I, cc, d, a, b, w[2], 0x2ad7d2bb, 15);  MD5_STEP(MD5_I, b, cc, d, a, w[9], 0xeb86d391, 21);
    c->s[0] += a; c->s[1] += b; c->s[2] += cc; c->s[3] += d;
}
static void md5_init(md5_t *c) { c->s[0]=0x67452301; c->s[1]=0xefcdab89; c->s[2]=0x98badcfe; c->s[3]=0x10325476; c->n=0; }
static void md5_upd(md5_t *c, const uint8_t *p, size_t n) {
    size_t o = c->n & 63; c->n += n;
    if (o) { size_t k = 64 - o < n ? 64 - o : n; memcpy(c->b + o, p, k); p += k; n -= k; if (o + k < 64) return; md5_blk(c, c->b); }
    for (; n >= 64; n -= 64, p += 64) md5_blk(c, p);
    memcpy(c->b, p, n);
}
static void md5_fin(md5_t *c, char hex[33]) {
    uint64_t bits = c->n * 8; uint8_t pad = 0x80, z = 0, l[8];
    md5_upd(c, &pad, 1); while ((c->n & 63) != 56) md5_upd(c, &z, 1);
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (8*i));
    md5_upd(c, l, 8);
    for (int i = 0; i < 16; i++) sprintf(hex + 2*i, "%02x", (c->s[i/4] >> (8*(i%4))) & 0xff);
}

// ---------------- bitstream -> access units ----------------
enum codec { C_H264, C_HEVC, C_VP8, C_VP9 };
struct au { size_t off, len; };
static struct au *aus; static size_t naus, capaus;
static void add_au(size_t off, size_t len) {
    if (!len) return;
    if (naus == capaus) { capaus = capaus ? capaus * 2 : 1024; aus = realloc(aus, capaus * sizeof *aus); if (!aus) die("realloc"); }
    aus[naus].off = off; aus[naus].len = len; naus++;
}
static void split_annexb(const uint8_t *b, size_t n, enum codec c) {
    size_t i = 0, au_start = (size_t)-1; int au_has_vcl = 0;
    while (i + 3 < n) {
        if (!(b[i] == 0 && b[i+1] == 0 && (b[i+2] == 1 || (b[i+2] == 0 && i + 3 < n && b[i+3] == 1)))) { i++; continue; }
        size_t sc = i, hdr = i + (b[i+2] == 1 ? 3 : 4);
        if (hdr + 2 >= n) break;
        int vcl, first, newau_nonvcl;
        if (c == C_H264) {
            int t = b[hdr] & 0x1f; vcl = (t >= 1 && t <= 5); first = vcl && (b[hdr+1] & 0x80);
            newau_nonvcl = (t == 6 || t == 7 || t == 8 || t == 9 || (t >= 14 && t <= 18));
        } else {
            int t = (b[hdr] >> 1) & 0x3f; vcl = t <= 31; first = vcl && (b[hdr+2] & 0x80);
            newau_nonvcl = (t == 32 || t == 33 || t == 34 || t == 35 || t == 39 || (t >= 41 && t <= 44));
        }
        if (au_start == (size_t)-1) au_start = sc;
        else if ((first && au_has_vcl) || (newau_nonvcl && au_has_vcl)) { add_au(au_start, sc - au_start); au_start = sc; au_has_vcl = 0; }
        if (vcl) au_has_vcl = 1;
        i = hdr;
    }
    if (au_start != (size_t)-1) add_au(au_start, n - au_start);
}
static int split_ivf(const uint8_t *b, size_t n, enum codec *c) {
    if (n < 32 || memcmp(b, "DKIF", 4)) return -1;
    if (!memcmp(b + 8, "VP80", 4)) *c = C_VP8; else if (!memcmp(b + 8, "VP90", 4)) *c = C_VP9; else return -1;
    size_t o = b[6] | b[7] << 8;
    while (o + 12 <= n) {
        size_t len = b[o] | b[o+1] << 8 | b[o+2] << 16 | (size_t)b[o+3] << 24;
        if (o + 12 + len > n) break;
        add_au(o + 12, len); o += 12 + len;
    }
    return 0;
}

// ---------------- device ----------------
static int read_small(const char *path, char *buf, size_t n) {
    int f = open(path, O_RDONLY | O_CLOEXEC); if (f < 0) return -1;
    ssize_t r = read(f, buf, n - 1); close(f); if (r < 0) return -1; buf[r] = 0; return (int)r;
}
static int board_ok(void) {
    char c[512]; int n = read_small("/sys/firmware/devicetree/base/compatible", c, sizeof c);
    for (int i = 0; i < n; i += (int)strlen(c + i) + 1) if (!strcmp(c + i, "hisense,hlte730t")) return 1;
    return 0;
}
static int is_venus_decoder(const char *node) {
    char p[PATH_MAX], v[256], real[PATH_MAX];
    snprintf(p, sizeof p, "/sys/class/video4linux/%s/name", node);
    if (read_small(p, v, sizeof v) <= 0) return 0;
    v[strcspn(v, "\n")] = 0;
    if (strcmp(v, "qcom-venus-decoder")) return 0;
    snprintf(p, sizeof p, "/sys/class/video4linux/%s/device/of_node", node);
    if (!realpath(p, real)) return 0;
    const char *sfx = "/soc@0/video-codec@cc00000"; size_t a = strlen(real), b = strlen(sfx);
    return a >= b && !strcmp(real + a - b, sfx);
}
static int find_decoder(char *path, size_t n) {
    DIR *d = opendir("/sys/class/video4linux"); struct dirent *e; int f = 0;
    if (!d) return 0;
    while ((e = readdir(d))) if (!strncmp(e->d_name, "video", 5) && is_venus_decoder(e->d_name)) { snprintf(path, n, "/dev/%s", e->d_name); f = 1; break; }
    closedir(d); return f;
}

// ---------------- visible rectangle from the bitstream (3xx firmware sends no crop with the sequence change) ----------
struct crop { int ok, cw, ch, x, y, w, h; };      // coded size and visible rectangle
struct br { const uint8_t *p; size_t nbits, pos; int err; };
static uint32_t rbits(struct br *b, int k) {
    uint32_t v = 0;
    while (k-- > 0) { v <<= 1; if (b->pos < b->nbits) v |= (b->p[b->pos >> 3] >> (7 - (b->pos & 7))) & 1; else b->err = 1; b->pos++; }
    return v;
}
static uint32_t rue(struct br *b) {
    int z = 0; while (z < 32 && !rbits(b, 1)) z++;
    if (z >= 32 || b->err) { b->err = 1; return 0; }
    return (uint32_t)(((1ull << z) - 1) + rbits(b, z));
}
static int32_t rse(struct br *b) { uint32_t k = rue(b); return (k & 1) ? (int32_t)((k + 1) / 2) : -(int32_t)(k / 2); }
static size_t unescape(const uint8_t *s, size_t n, uint8_t *d) {     // drop emulation-prevention 0x03 of 00 00 03
    size_t o = 0; int z = 0;
    for (size_t i = 0; i < n; i++) {
        if (z >= 2 && s[i] == 3) { z = 0; continue; }
        z = s[i] ? 0 : z + 1; d[o++] = s[i];
    }
    return o;
}
static int h264_sps(struct br *b, struct crop *c) {
    uint32_t prof = rbits(b, 8); rbits(b, 16); rue(b);
    uint32_t chroma = 1, sep = 0;
    if (prof == 100 || prof == 110 || prof == 122 || prof == 244 || prof == 44 || prof == 83 || prof == 86 || prof == 118 ||
        prof == 128 || prof == 138 || prof == 139 || prof == 134 || prof == 135) {
        chroma = rue(b); if (chroma == 3) sep = rbits(b, 1);
        rue(b); rue(b); rbits(b, 1);
        if (rbits(b, 1)) for (int i = 0; i < (chroma != 3 ? 8 : 12); i++) if (rbits(b, 1)) {
            int sz = i < 6 ? 16 : 64, last = 8, nxt = 8;
            for (int j = 0; j < sz; j++) { if (nxt) nxt = (last + rse(b) + 256) % 256; last = nxt ? nxt : last; }
        }
    }
    rue(b); uint32_t poc = rue(b);
    if (poc == 0) rue(b);
    else if (poc == 1) { rbits(b, 1); rse(b); rse(b); uint32_t n = rue(b); for (uint32_t i = 0; i < n && !b->err; i++) rse(b); }
    rue(b); rbits(b, 1);
    uint32_t wmb = rue(b) + 1, hmu = rue(b) + 1, fmo = rbits(b, 1);
    if (!fmo) rbits(b, 1);
    rbits(b, 1);
    uint32_t l = 0, r = 0, t = 0, bo = 0;
    if (rbits(b, 1)) { l = rue(b); r = rue(b); t = rue(b); bo = rue(b); }
    if (b->err) return -1;
    int ux = 1, uy = 2 - (int)fmo;
    if (chroma && !sep) { ux = chroma == 3 ? 1 : 2; uy = (chroma == 1 ? 2 : 1) * (2 - (int)fmo); }
    c->cw = (int)wmb * 16; c->ch = (int)hmu * 16 * (2 - (int)fmo);
    c->x = ux * (int)l; c->y = uy * (int)t; c->w = c->cw - ux * (int)(l + r); c->h = c->ch - uy * (int)(t + bo);
    return 0;
}
static int hevc_sps(struct br *b, struct crop *c) {
    rbits(b, 4); uint32_t msl = rbits(b, 3); rbits(b, 1);
    rbits(b, 8); rbits(b, 32); rbits(b, 4); rbits(b, 32); rbits(b, 12); rbits(b, 8);     // general PTL: 88 bits + level
    int pp[8] = {0}, lp[8] = {0};
    for (uint32_t i = 0; i < msl; i++) { pp[i] = (int)rbits(b, 1); lp[i] = (int)rbits(b, 1); }
    if (msl > 0) for (uint32_t i = msl; i < 8; i++) rbits(b, 2);
    for (uint32_t i = 0; i < msl; i++) { if (pp[i]) { rbits(b, 32); rbits(b, 32); rbits(b, 24); } if (lp[i]) rbits(b, 8); }
    rue(b); uint32_t chroma = rue(b); if (chroma == 3) rbits(b, 1);
    uint32_t w = rue(b), h = rue(b), l = 0, r = 0, t = 0, bo = 0;
    if (rbits(b, 1)) { l = rue(b); r = rue(b); t = rue(b); bo = rue(b); }
    if (b->err || !w || !h) return -1;
    int ux = (chroma == 1 || chroma == 2) ? 2 : 1, uy = chroma == 1 ? 2 : 1;
    c->cw = (int)w; c->ch = (int)h; c->x = ux * (int)l; c->y = uy * (int)t;
    c->w = (int)w - ux * (int)(l + r); c->h = (int)h - uy * (int)(t + bo);
    return 0;
}
static void find_crop(const uint8_t *bs, size_t n, enum codec c, struct crop *cr) {
    memset(cr, 0, sizeof *cr);
    if (c == C_VP8 || c == C_VP9) {          // IVF header carries the display size
        cr->w = cr->cw = bs[12] | bs[13] << 8; cr->h = cr->ch = bs[14] | bs[15] << 8; cr->ok = cr->w > 0 && cr->h > 0; return;
    }
    for (size_t i = 0; i + 4 < n; i++) {
        if (!(bs[i] == 0 && bs[i+1] == 0 && bs[i+2] == 1)) continue;
        size_t h = i + 3; int sps = c == C_H264 ? (bs[h] & 0x1f) == 7 : ((bs[h] >> 1) & 0x3f) == 33;
        if (!sps) continue;
        size_t e = h + 3; while (e + 2 < n && !(bs[e] == 0 && bs[e+1] == 0 && (bs[e+2] == 1 || bs[e+2] == 0))) e++;
        if (e + 2 >= n) e = n;
        size_t hl = c == C_H264 ? 1 : 2, len = e - h - hl; if (len > 4096) len = 4096;
        uint8_t rb[4096]; size_t rl = unescape(bs + h + hl, len, rb);
        struct br b = {.p = rb, .nbits = rl * 8};
        if ((c == C_H264 ? h264_sps(&b, cr) : hevc_sps(&b, cr)) == 0 && cr->w > 0 && cr->h > 0 && cr->x + cr->w <= cr->cw &&
            cr->y + cr->h <= cr->ch) { cr->ok = 1; return; }
        memset(cr, 0, sizeof *cr);
    }
}

// ---------------- buffers ----------------
struct a6l_heap_alloc { uint64_t len; uint32_t fd, fd_flags; uint64_t heap_flags; };
#define A6L_DMA_HEAP_IOCTL_ALLOC _IOWR('H', 0x0, struct a6l_heap_alloc)
struct a6l_dmabuf_sync { uint64_t flags; };
#define A6L_DMA_BUF_IOCTL_SYNC _IOW('b', 0, struct a6l_dmabuf_sync)
#define A6L_SYNC_READ 1u
#define A6L_SYNC_WRITE 2u
#define A6L_SYNC_START 0u
#define A6L_SYNC_END 4u

struct buf { void *p; size_t len; int dfd; };
struct q { enum v4l2_buf_type type; unsigned n, memory; struct buf b[MAXBUF]; };
static struct q in = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP},
                out = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP};
static double t_qbuf, t_dqbuf, t_poll, t_sync, t_copy, t_md5;     // seconds spent per category
static int n_qbuf;
static void q_free(struct q *q) {
    for (unsigned i = 0; i < q->n; i++) {
        if (q->b[i].p) munmap(q->b[i].p, q->b[i].len);
        if (q->b[i].dfd > 0) close(q->b[i].dfd);
    }
    memset(q->b, 0, sizeof q->b); q->n = 0;
}
static void reqbufs(struct q *q, unsigned want, size_t dma_len) {
    q_free(q);
    struct v4l2_requestbuffers rb = {.count = want, .type = q->type, .memory = q->memory};
    if (xio(VIDIOC_REQBUFS, &rb)) die("REQBUFS");
    if (!want) return;
    if (rb.count < 1 || rb.count > MAXBUF) { errno = ERANGE; die("REQBUFS count"); }
    q->n = rb.count;
    int heap = -1;
    if (q->memory == V4L2_MEMORY_DMABUF) { heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC); if (heap < 0) die("/dev/dma_heap/system"); }
    for (unsigned i = 0; i < q->n; i++) {
        if (q->memory == V4L2_MEMORY_DMABUF) {
            struct a6l_heap_alloc a = {.len = ALIGN(dma_len, 4096), .fd_flags = O_RDWR | O_CLOEXEC};
            if (ioctl(heap, A6L_DMA_HEAP_IOCTL_ALLOC, &a)) die("DMA_HEAP_IOCTL_ALLOC");
            q->b[i].dfd = (int)a.fd; q->b[i].len = (size_t)a.len;
            q->b[i].p = mmap(NULL, q->b[i].len, PROT_READ | PROT_WRITE, MAP_SHARED, q->b[i].dfd, 0);
            if (q->b[i].p == MAP_FAILED) die("mmap dmabuf");
            continue;
        }
        struct v4l2_plane pl[VIDEO_MAX_PLANES] = {0};
        struct v4l2_buffer vb = {.index = i, .type = q->type, .memory = V4L2_MEMORY_MMAP, .m.planes = pl, .length = VIDEO_MAX_PLANES};
        if (xio(VIDIOC_QUERYBUF, &vb)) die("QUERYBUF");
        if (vb.length != 1) { errno = EINVAL; die("expected single-plane buffers"); }
        q->b[i].len = pl[0].length;
        q->b[i].p = mmap(NULL, q->b[i].len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
        if (q->b[i].p == MAP_FAILED) die("mmap");
    }
    if (heap >= 0) close(heap);
}
static void qbuf(struct q *q, unsigned i, size_t used, uint64_t ts_us) {
    struct v4l2_plane pl = {.bytesused = (uint32_t)used, .length = (uint32_t)q->b[i].len};
    if (q->memory == V4L2_MEMORY_DMABUF) pl.m.fd = q->b[i].dfd;
    struct v4l2_buffer vb = {.index = i, .type = q->type, .memory = q->memory, .m.planes = &pl, .length = 1};
    vb.timestamp.tv_sec = ts_us / 1000000; vb.timestamp.tv_usec = ts_us % 1000000;
    double a = now_s();
    if (xio(VIDIOC_QBUF, &vb)) die(q->type == in.type ? "QBUF bitstream" : "QBUF frame");
    t_qbuf += now_s() - a; n_qbuf++;
}
static int dqbuf(struct q *q, struct v4l2_buffer *vb, struct v4l2_plane *pl) {
    memset(vb, 0, sizeof *vb); memset(pl, 0, sizeof *pl);
    vb->type = q->type; vb->memory = q->memory; vb->m.planes = pl; vb->length = 1;
    double a = now_s(); int r = xio(VIDIOC_DQBUF, vb); t_dqbuf += now_s() - a;
    if (r) { if (errno == EAGAIN) return 0; if (errno == EPIPE) return -2; if (errno == EIO) return -3; die("DQBUF"); }
    return 1;
}
static void dsync(struct q *q, unsigned i, uint32_t f) {
    if (q->memory != V4L2_MEMORY_DMABUF) return;
    struct a6l_dmabuf_sync s = {.flags = (f & A6L_SYNC_WRITE) ? f : (f | A6L_SYNC_READ)}; double a = now_s();
    if (ioctl(q->b[i].dfd, A6L_DMA_BUF_IOCTL_SYNC, &s)) die("DMA_BUF_IOCTL_SYNC");
    t_sync += now_s() - a;
}

static void fill_in(unsigned i, const uint8_t *src, size_t len) {
    if (in.memory == V4L2_MEMORY_DMABUF) dsync(&in, i, A6L_SYNC_START | A6L_SYNC_WRITE);
    memcpy(in.b[i].p, src, len);
    if (in.memory == V4L2_MEMORY_DMABUF) dsync(&in, i, A6L_SYNC_END | A6L_SYNC_WRITE);
}

int main(int argc, char **argv) {
    const char *inpath = NULL, *outpath = NULL, *cname = NULL, *refmd5 = NULL; char dev[PATH_MAX] = "";
    int maxframes = 20000, opt, noread = 0, parse_only = 0, uw = 0, uh = 0, expect = 0, inbufs = 8, pause_ms = 0, paused = 0, c2mode = 0, c2unknown = 0, gfmt_early = 0;
    tls_anchor = 0; g_t0 = now_s();
    while ((opt = getopt(argc, argv, "i:c:n:o:D:L:qNdPW:H:e:m:I:Z:CU")) != -1) switch (opt) {
        case 'i': inpath = optarg; break; case 'c': cname = optarg; break; case 'n': maxframes = atoi(optarg); break;
        case 'o': outpath = optarg; break; case 'D': snprintf(dev, sizeof dev, "%s", optarg); break;
        case 'L': steplog = open(optarg, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644); break;
        case 'q': quiet = 1; break; case 'N': noread = 1; break; case 'd': out.memory = V4L2_MEMORY_DMABUF; break;
        case 'P': parse_only = 1; break; case 'W': uw = atoi(optarg); break; case 'H': uh = atoi(optarg); break;
        case 'e': expect = atoi(optarg); break; case 'm': refmd5 = optarg; break;
        case 'I': inbufs = atoi(optarg); if (inbufs < 2 || inbufs > MAXBUF) inbufs = 8; break;
        case 'C': c2mode = 1; break;
        case 'U': c2mode = 1; c2unknown = 1; break;
        case 'Z': pause_ms = atoi(optarg); if (pause_ms < 0 || pause_ms > 60000) pause_ms = 0; break;
        default: fprintf(stderr, "bad option\n"); return 64;
    }
    if (!inpath) {
        fprintf(stderr, "usage: venus-dec-bench -i file [-c h264|hevc|vp8|vp9] [-n N] [-o out.nv12] [-N] [-d] [-W w -H h] [-e frames]"
                        " [-m md5] [-I inbufs] [-P] [-D dev] [-L log] [-q]\n");
        return 64;
    }
    int f = open(inpath, O_RDONLY | O_CLOEXEC); struct stat st;
    if (f < 0 || fstat(f, &st)) die(inpath);
    size_t fsz = (size_t)st.st_size; const uint8_t *bs = mmap(NULL, fsz, PROT_READ, MAP_PRIVATE, f, 0);
    if (bs == MAP_FAILED) die("mmap input"); close(f);
    enum codec c = C_H264;
    if (fsz >= 32 && !memcmp(bs, "DKIF", 4)) { if (split_ivf(bs, fsz, &c)) { fprintf(stderr, "bad IVF\n"); return 5; } }
    else {
        const char *e = strrchr(inpath, '.');
        if ((cname && !strcmp(cname, "hevc")) || (!cname && e && (!strcmp(e, ".hevc") || !strcmp(e, ".265") || !strcmp(e, ".h265")))) c = C_HEVC;
        split_annexb(bs, fsz, c);
    }
    if (cname && !strcmp(cname, "vp8")) c = C_VP8; else if (cname && !strcmp(cname, "vp9")) c = C_VP9;
    static const uint32_t fourcc[] = {V4L2_PIX_FMT_H264, V4L2_PIX_FMT_HEVC, V4L2_PIX_FMT_VP8, V4L2_PIX_FMT_VP9};
    static const char *cn[] = {"h264", "hevc", "vp8", "vp9"};
    struct crop sc; find_crop(bs, fsz, c, &sc);
    if (parse_only) {
        printf("{\"input\":\"%s\",\"codec\":\"%s\",\"aus\":%zu,\"bitstream_crop\":%s,\"coded\":\"%dx%d\",\"visible\":\"%dx%d+%d+%d\"}\n",
               inpath, cn[c], naus, sc.ok ? "true" : "false", sc.cw, sc.ch, sc.w, sc.h, sc.x, sc.y);
        return sc.ok ? 0 : 1;
    }
    if (!board_ok()) { fprintf(stderr, "not a hisense,hlte730t board\n"); return 3; }
    if (dev[0]) { const char *nd = strrchr(dev, '/'); nd = nd ? nd + 1 : dev; if (!is_venus_decoder(nd)) { fprintf(stderr, "%s is not the Venus decoder\n", dev); return 3; } }
    else if (!find_decoder(dev, sizeof dev)) { fprintf(stderr, "no qcom-venus-decoder node (venus-dec loaded?)\n"); return 4; }
    size_t maxau = 0; for (size_t i = 0; i < naus; i++) if (aus[i].len > maxau) maxau = aus[i].len;
    step("input %s: %s, %zu access units, max %zu bytes; bitstream visible %dx%d+%d+%d (%s); device %s; capture %s%s", inpath,
         cn[c], naus, maxau, sc.w, sc.h, sc.x, sc.y, sc.ok ? "ok" : "none", dev,
         out.memory == V4L2_MEMORY_DMABUF ? "DMABUF(system heap, cached)" : "MMAP", noread ? ", no readback" : "");
    if (!naus) { fprintf(stderr, "no access units\n"); return 5; }

    fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) die(dev);
    struct v4l2_event_subscription sub = {.type = V4L2_EVENT_SOURCE_CHANGE};
    if (xio(VIDIOC_SUBSCRIBE_EVENT, &sub)) die("SUBSCRIBE source change");
    sub.type = V4L2_EVENT_EOS; xio(VIDIOC_SUBSCRIBE_EVENT, &sub);
    struct v4l2_format fo = {.type = in.type};
    fo.fmt.pix_mp.pixelformat = fourcc[c]; fo.fmt.pix_mp.num_planes = 1;
    fo.fmt.pix_mp.width = sc.ok ? (uint32_t)sc.cw : 1920; fo.fmt.pix_mp.height = sc.ok ? (uint32_t)sc.ch : 1088;
    fo.fmt.pix_mp.plane_fmt[0].sizeimage = (uint32_t)ALIGN(maxau + 4096, 4096) > (2u << 20) ? (uint32_t)ALIGN(maxau + 4096, 4096) : (2u << 20);
    if (c2mode) {   // V4L2Decoder::setupInputFormat(): size unknown (0x0), 16 MB input buffers (<= 1080p), 16 DMABUF
        fo.fmt.pix_mp.width = c2unknown ? 0xffffffffu : 0; fo.fmt.pix_mp.height = c2unknown ? 0xffffffffu : 0;   // -U: ui::Size() = -1x-1
        fo.fmt.pix_mp.plane_fmt[0].sizeimage = 16u << 20;
        in.memory = V4L2_MEMORY_DMABUF; out.memory = V4L2_MEMORY_DMABUF; inbufs = 16;
    }
    step("S_FMT OUTPUT %s %ux%u sizeimage %u", cn[c], fo.fmt.pix_mp.width, fo.fmt.pix_mp.height, fo.fmt.pix_mp.plane_fmt[0].sizeimage);
    if (xio(VIDIOC_S_FMT, &fo)) die("S_FMT bitstream");
    step("REQBUFS OUTPUT %d", inbufs);
    step("S_FMT OUTPUT returned %ux%u sizeimage %u", fo.fmt.pix_mp.width, fo.fmt.pix_mp.height, fo.fmt.pix_mp.plane_fmt[0].sizeimage);
    reqbufs(&in, (unsigned)inbufs, fo.fmt.pix_mp.plane_fmt[0].sizeimage);
    size_t next = 0;
    double t0 = now_s(), tfirst = 0, tlast = t0, last_progress = t0, tstop = 0;
    int t = in.type;
    if (c2mode) {   // Codec2 order: STREAMON with nothing queued, then the CAPTURE G_FMT that failed in round 17
        step("STREAMON OUTPUT (nothing queued, Codec2 order)");
        if (xio(VIDIOC_STREAMON, &t)) die("STREAMON bitstream (empty)");
        struct v4l2_format gf = {.type = out.type};
        gfmt_early = xio(VIDIOC_G_FMT, &gf) ? errno : 0;
        step("G_FMT CAPTURE before headers: %s", gfmt_early ? strerror(gfmt_early) : "ok");
    }
    for (unsigned i = 0; i < in.n && next < naus; i++, next++) { fill_in(i, bs + aus[next].off, aus[next].len); qbuf(&in, i, aus[next].len, next * 33333); }
    if (!c2mode) {
        step("STREAMON OUTPUT (%zu AUs queued)", next);
        if (xio(VIDIOC_STREAMON, &t)) die("STREAMON bitstream");
    }

    md5_t md; md5_init(&md); int of = outpath ? open(outpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644) : -1;
    int cap_on = 0, frames = 0, stop_sent = 0, done = 0, fatal = 0, empty = 0, errflag = 0, srcchg = 0, w = 0, h = 0, cx = 0, cy = 0,
        bpl = 0, fh = 0, cw = 0, ch = 0;
    const char *eos = "none", *crop_src = "none", *why = "";
    uint8_t *packed = NULL;
    struct rusage ru0, ru1; getrusage(RUSAGE_SELF, &ru0);
    while (!done) {
        if (pause_ms && !paused && next >= naus / 2 && cap_on) {   // -Z: playback paused with the session open
            paused = 1; step("pause %d ms at AU %zu (session open, decoder idle)", pause_ms, next);
            usleep((useconds_t)pause_ms * 1000); last_progress = now_s(); step("resume");
        }
        if (!stop_sent && next >= naus && cap_on) {
            struct v4l2_decoder_cmd cmd = {.cmd = V4L2_DEC_CMD_STOP};
            if (xio(VIDIOC_DECODER_CMD, &cmd)) { step("DECODER_CMD STOP failed: %s", strerror(errno)); fatal++; why = "stop_failed"; break; }
            stop_sent = 1; tstop = now_s(); step("all %zu AUs queued, DECODER_CMD STOP", naus);
        }
        struct pollfd pf = {.fd = fd, .events = POLLIN | POLLOUT | POLLPRI};
        double pa = now_s(); int pr = poll(&pf, 1, 500); t_poll += now_s() - pa;
        if (pr < 0 && errno != EINTR) die("poll");
        if (now_s() - last_progress > 2.0) {
            if (stop_sent && expect > 0 && frames == expect) { eos = "no_last_after_all_frames"; step("no LAST within 2 s after STOP, but all %d frames decoded", frames); }
            else { step("no progress for 2 s (frames %d, AUs queued %zu/%zu, stop %d)", frames, next, naus, stop_sent); fatal++; why = "stall"; }
            break;
        }
        if (pf.revents & POLLPRI) {
            struct v4l2_event ev;
            while (!xio(VIDIOC_DQEVENT, &ev)) {
                if (ev.type == V4L2_EVENT_EOS) { step("EOS event"); continue; }
                if (ev.type != V4L2_EVENT_SOURCE_CHANGE) continue;
                srcchg++;
                struct v4l2_format fc = {.type = out.type};
                if (xio(VIDIOC_G_FMT, &fc)) die("G_FMT frame");
                if (fc.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_NV12) {
                    fc.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12;
                    if (xio(VIDIOC_S_FMT, &fc)) die("S_FMT NV12 frame");
                }
                cw = (int)fc.fmt.pix_mp.width; ch = (int)fc.fmt.pix_mp.height;
                bpl = (int)fc.fmt.pix_mp.plane_fmt[0].bytesperline; fh = ch;
                size_t sizeimage = fc.fmt.pix_mp.plane_fmt[0].sizeimage;
                struct v4l2_selection sel = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE};
                int dx = 0, dy = 0, dw = cw, dh = ch;
                if (!xio(VIDIOC_G_SELECTION, &sel)) { dx = sel.r.left; dy = sel.r.top; dw = (int)sel.r.width; dh = (int)sel.r.height; }
                // visible rect: user > driver (if it really crops) > bitstream > coded
                if (uw > 0 && uh > 0) { cx = 0; cy = 0; w = uw; h = uh; crop_src = "user"; }
                else if (dw < cw || dh < ch) { cx = dx; cy = dy; w = dw; h = dh; crop_src = "driver"; }
                else if (sc.ok && sc.x + sc.w <= cw && sc.y + sc.h <= ch) { cx = sc.x; cy = sc.y; w = sc.w; h = sc.h; crop_src = "bitstream"; }
                else { cx = dx; cy = dy; w = dw; h = dh; crop_src = "coded"; }
                if (w > cw - cx) w = cw - cx;
                if (h > ch - cy) h = ch - cy;
                cx &= ~1; cy &= ~1;
                struct v4l2_control ctl = {.id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE};
                int minb = xio(VIDIOC_G_CTRL, &ctl) ? 4 : ctl.value;
                step("SOURCE_CHANGE: coded %dx%d bpl %d sizeimage %zu; driver rect %dx%d+%d+%d; using %dx%d+%d+%d (%s); min capture bufs %d",
                     cw, ch, bpl, sizeimage, dw, dh, dx, dy, w, h, cx, cy, crop_src, minb);
                if (cap_on) { t = out.type; xio(VIDIOC_STREAMOFF, &t); cap_on = 0; }
                reqbufs(&out, (unsigned)(minb + 2 > MAXBUF ? MAXBUF : minb + 2), sizeimage);
                for (unsigned i = 0; i < out.n; i++) qbuf(&out, i, 0, 0);
                t = out.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON frame");
                cap_on = 1; free(packed); packed = malloc((size_t)w * h * 3 / 2); if (!packed) die("malloc");
                step("STREAMON CAPTURE with %u buffers", out.n);
            }
        }
        struct v4l2_buffer vb; struct v4l2_plane pl; int r;
        while ((r = dqbuf(&in, &vb, &pl)) == 1) {
            last_progress = now_s();
            if (next < naus) { fill_in(vb.index, bs + aus[next].off, aus[next].len); qbuf(&in, vb.index, aus[next].len, next * 33333); next++; }
        }
        if (r == -3) { step("DQBUF bitstream: EIO"); fatal++; why = "eio_in"; break; }
        if (!cap_on) continue;
        while ((r = dqbuf(&out, &vb, &pl)) == 1) {
            last_progress = now_s();
            if (pl.bytesused && !(vb.flags & V4L2_BUF_FLAG_ERROR)) {
                if (!noread) {
                    dsync(&out, vb.index, A6L_SYNC_START);
                    double a = now_s();
                    const uint8_t *s = (const uint8_t *)out.b[vb.index].p + pl.data_offset;
                    size_t uvoff = (size_t)bpl * ALIGN(fh, 32);
                    if ((size_t)fh * bpl >= uvoff) uvoff = (size_t)bpl * fh;
                    for (int y = 0; y < h; y++) memcpy(packed + (size_t)y * w, s + (size_t)(y + cy) * bpl + cx, w);
                    for (int y = 0; y < h / 2; y++)
                        memcpy(packed + (size_t)w * h + (size_t)y * w, s + uvoff + (size_t)(y + cy / 2) * bpl + cx, w);
                    double b2 = now_s(); t_copy += b2 - a;
                    dsync(&out, vb.index, A6L_SYNC_END);
                    b2 = now_s();
                    md5_upd(&md, packed, (size_t)w * h * 3 / 2);
                    if (of >= 0 && write(of, packed, (size_t)w * h * 3 / 2) < 0) die("write nv12");
                    t_md5 += now_s() - b2;
                }
                if (!frames) { tfirst = now_s(); step("first decoded frame"); }
                frames++; g_frames = frames; tlast = now_s();
            } else if (!(vb.flags & V4L2_BUF_FLAG_LAST)) {
                if (vb.flags & V4L2_BUF_FLAG_ERROR) errflag++; else empty++;     // hidden/undisplayed frames, not fatal
            }
            if (vb.flags & V4L2_BUF_FLAG_LAST) { eos = "last"; done = 1; step("LAST frame buffer (%.3f s after STOP)", stop_sent ? now_s() - tstop : -1.0); break; }
            if (frames >= maxframes) { done = 1; eos = "max_frames"; break; }
            qbuf(&out, vb.index, 0, 0);
        }
        if (r == -2) { eos = "epipe"; done = 1; }
        if (r == -3) { step("DQBUF frame: EIO"); fatal++; why = "eio_out"; break; }
    }
    getrusage(RUSAGE_SELF, &ru1);
    double tend = now_s();
    t = in.type; xio(VIDIOC_STREAMOFF, &t); t = out.type; xio(VIDIOC_STREAMOFF, &t);
    if (of >= 0) close(of);
    char hex[33]; md5_fin(&md, hex);
    if (noread) strcpy(hex, "not_computed");
    double span = tlast - t0, steady = tlast - tfirst,
           cpu = (ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec) + (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec) / 1e6 +
                 (ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec) + (ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;
    int md5_ok = noread || !refmd5 || !strcmp(refmd5, hex), count_ok = !expect || frames == expect;
    int eos_ok = !strcmp(eos, "last") || !strcmp(eos, "epipe") || !strcmp(eos, "no_last_after_all_frames") || !strcmp(eos, "max_frames");
    int pass = !fatal && frames > 0 && eos_ok && md5_ok && count_ok;
    if (!pass && !*why) why = !frames ? "no_frames" : !eos_ok ? "no_eos" : !md5_ok ? "md5" : !count_ok ? "frame_count" : "?";
    printf("{\"tool\":\"venus-dec-bench\",\"version\":2,\"device\":\"%s\",\"codec\":\"%s\",\"input\":\"%s\",\"aus\":%zu,"
           "\"capture\":\"%s\",\"readback\":%s,\"coded\":\"%dx%d\",\"bpl\":%d,\"width\":%d,\"height\":%d,\"crop\":\"%dx%d+%d+%d\","
           "\"crop_src\":\"%s\",\"frames\":%d,\"expected\":%d,\"empty_bufs\":%d,\"error_bufs\":%d,\"source_changes\":%d,"
           "\"wall_s\":%.3f,\"fps\":%.2f,\"steady_s\":%.3f,\"fps_steady\":%.2f,\"startup_s\":%.3f,\"cpu_s\":%.3f,"
           "\"t_qbuf_s\":%.3f,\"n_qbuf\":%d,\"t_dqbuf_s\":%.3f,\"t_poll_s\":%.3f,\"t_sync_s\":%.3f,\"t_copy_s\":%.3f,\"t_md5_s\":%.3f,"
           "\"c2mode\":%d,\"gfmt_cap_early_errno\":%d,\"md5_nv12\":\"%s\",\"md5_ref\":\"%s\",\"eos\":\"%s\",\"fatal\":%d,\"why\":\"%s\",\"pass\":%s}\n",
           dev, cn[c], inpath, naus, out.memory == V4L2_MEMORY_DMABUF ? "dmabuf" : "mmap", noread ? "false" : "true", cw, ch, bpl,
           w, h, w, h, cx, cy, crop_src, frames, expect, empty, errflag, srcchg, span, span > 0 ? frames / span : 0, steady,
           steady > 0 && frames > 1 ? (frames - 1) / steady : 0, tfirst > 0 ? tfirst - t0 : 0, cpu, t_qbuf, n_qbuf, t_dqbuf, t_poll,
           t_sync, t_copy, t_md5, c2mode, gfmt_early, hex, refmd5 ? refmd5 : "", eos, fatal, why, pass ? "true" : "false");
    (void)tend;
    return pass ? 0 : 1;
}
