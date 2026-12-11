// SPDX-License-Identifier: MIT
// c2-dec-test: decode a stream through the REAL Android codec stack (NDK AMediaCodec -> CCodec -> Codec2 HAL ->
// c2.v4l2.*.decoder -> venus-dec), no surface (ByteBuffer output), and print one JSON line with the codec name,
// frame count, fps, the output format and the MD5 of the visible frames as tightly packed NV12 - the same value as
// `ffmpeg -i IN -f rawvideo -pix_fmt nv12 - | md5sum` and venus-dec-bench (dec/reference.txt).
// Input: Annex-B H.264 / HEVC elementary stream or IVF (VP8/VP9), split into access units like venus-dec-bench.
// usage: c2-dec-test -i in.{h264,hevc,ivf} [-n codec-name | default: the platform's first decoder for the MIME]
//                    [-s (SPS/PPS(/VPS) also as csd-0/csd-1, like an MP4 extractor / ExoPlayer)] [-e frames] [-m md5]
//                    [-t timeout_s (30)] [-S (Surface output through an AImageReader = BufferQueue, like playback)] [-F per-frame-md5.txt] [-q]
//                    [-N (no readback: frames are released unread -> pure decode fps, what playback needs)]
//                    [-R ref.framemd5 (one MD5 per line, `ffmpeg -f framemd5 -pix_fmt nv12` col. 6): per-frame check in
//                        the tool, replaces the whole-stream MD5 (-m) so each frame is hashed once]
// JSON (b11d): fps = first->last frame, wall_s, fps_wall (start->last frame), readback, frames_good/first_bad with -R.
// Exit: 0 pass, 1 decode ran but failed checks, 2 codec could not be created/configured/started (JSON "stage").
// Dynamic NDK executable (libmediandk + libbinder_ndk are platform libraries); run from adb shell (root on A6L).
#define main venus_dec_bench_main
#include "venus-dec-bench.c"       // AU splitters, SPS/IVF crop parser, MD5 (its main() is renamed and unused)
#undef main

#include <dlfcn.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>
#include <media/NdkImageReader.h>

struct mi_plane { uint32_t off; int32_t col, row; uint32_t hs, vs; };
struct media_image2 { int32_t type; uint32_t planes, w, h, depth, depth_alloc; struct mi_plane p[4]; };

static int g_noread, g_nref, g_good, g_first_bad = -1, g_fidx;   // -N, -R
static char (*g_ref)[33];
static double g_wall_s, g_fps_wall;
static void out_json(const char *stage, const char *name, const char *mime, int frames, double fps, const char *md5,
                     const char *fmt, int pass, const char *why) {
    printf("{\"tool\":\"c2-dec-test\",\"version\":2,\"stage\":\"%s\",\"codec\":\"%s\",\"mime\":\"%s\",\"frames\":%d,\"fps\":%.2f,"
           "\"wall_s\":%.3f,\"fps_wall\":%.2f,\"readback\":%s,\"frames_ref\":%d,\"frames_good\":%d,\"first_bad\":%d,"
           "\"md5_nv12\":\"%s\",\"format\":\"%s\",\"why\":\"%s\",\"pass\":%s}\n",
           stage, name, mime, frames, fps, g_wall_s, g_fps_wall, g_noread ? "false" : "true", g_nref, g_good, g_first_bad,
           md5, fmt, why, pass ? "true" : "false");
    fflush(stdout);
}

static FILE *g_ff;   // -F: one MD5 per frame (compare with `ffmpeg -f framemd5 -pix_fmt nv12`)
static void frame_md5(const uint8_t *p, size_t n) {
    if (!g_ff && !g_ref) return;
    md5_t m; char h[33]; md5_init(&m); md5_upd(&m, p, n); md5_fin(&m, h);
    if (g_ff) { fprintf(g_ff, "%s\n", h); fflush(g_ff); }
    if (g_ref) {
        if (g_fidx < g_nref && !strcmp(h, g_ref[g_fidx])) g_good++; else if (g_first_bad < 0) g_first_bad = g_fidx;
    }
    g_fidx++;
}
static void stream_md5(md5_t *md, const uint8_t *p, size_t n) {   // whole-stream MD5 (-m) only without -R
    if (!g_ref) md5_upd(md, p, n);
    frame_md5(p, n);
}
static int pack_image(AImage *img, md5_t *md, uint8_t **buf, size_t *bsz, char *desc, size_t dsz) {
    AImageCropRect cr; int32_t w = 0, h = 0, fmtc = 0;
    AImage_getWidth(img, &w); AImage_getHeight(img, &h); AImage_getFormat(img, &fmtc);
    if (AImage_getCropRect(img, &cr) != AMEDIA_OK || cr.right <= cr.left || cr.bottom <= cr.top) { cr.left = cr.top = 0; cr.right = w; cr.bottom = h; }
    int vw = cr.right - cr.left, vh = cr.bottom - cr.top; size_t need = (size_t)vw * vh * 3 / 2;
    if (need > *bsz) { free(*buf); *buf = malloc(need); *bsz = need; if (!*buf) return -1; }
    uint8_t *pd[3]; int pl[3]; int32_t rs[3], ps[3];
    for (int i = 0; i < 3; i++) {
        if (AImage_getPlaneData(img, i, &pd[i], &pl[i]) != AMEDIA_OK) return -1;
        AImage_getPlaneRowStride(img, i, &rs[i]); AImage_getPlanePixelStride(img, i, &ps[i]);
    }
    if (desc && !desc[0]) snprintf(desc, dsz, "surface %dx%d fmt %#x crop %d,%d-%d,%d rowstride %d/%d pixstride %d/%d", w, h, fmtc,
                                   cr.left, cr.top, cr.right, cr.bottom, rs[0], rs[1], ps[0], ps[1]);
    uint8_t *o = *buf;
    for (int y = 0; y < vh; y++) {
        const uint8_t *src = pd[0] + (size_t)(y + cr.top) * rs[0] + (size_t)cr.left * ps[0];
        if (ps[0] == 1) memcpy(o + (size_t)y * vw, src, vw); else for (int x = 0; x < vw; x++) o[(size_t)y * vw + x] = src[(size_t)x * ps[0]];
    }
    uint8_t *uv = o + (size_t)vw * vh;
    if (ps[1] == 2 && ps[2] == 2 && rs[1] == rs[2] && pd[2] == pd[1] + 1)   // NV12 underneath: copy chroma rows
        for (int y = 0; y < vh / 2; y++)
            memcpy(uv + (size_t)y * vw, pd[1] + (size_t)(y + cr.top / 2) * rs[1] + (size_t)(cr.left / 2) * 2, vw);
    else
        for (int y = 0; y < vh / 2; y++)
            for (int x = 0; x < vw / 2; x++) {
                uv[(size_t)y * vw + 2 * x] = pd[1][(size_t)(y + cr.top / 2) * rs[1] + (size_t)(x + cr.left / 2) * ps[1]];
                uv[(size_t)y * vw + 2 * x + 1] = pd[2][(size_t)(y + cr.top / 2) * rs[2] + (size_t)(x + cr.left / 2) * ps[2]];
            }
    stream_md5(md, o, need);
    return 0;
}

int main(int argc, char **argv) {
    const char *inpath = NULL, *cname = NULL, *refmd5 = NULL; int opt, csd = 0, expect = 0, timeout_s = 30, surface = 0;
    while ((opt = getopt(argc, argv, "i:n:se:m:t:qSF:NR:")) != -1) switch (opt) {
        case 'i': inpath = optarg; break; case 'n': cname = optarg; break; case 's': csd = 1; break;
        case 'e': expect = atoi(optarg); break; case 'm': refmd5 = optarg; break; case 't': timeout_s = atoi(optarg); break;
        case 'S': surface = 1; break;
        case 'F': g_ff = fopen(optarg, "w"); break;
        case 'N': g_noread = 1; break;
        case 'R': {
            FILE *rf = fopen(optarg, "r"); char line[128]; int cap = 0;
            if (!rf) { perror(optarg); return 64; }
            while (fgets(line, sizeof line, rf)) {
                char *t = line; while (*t == ' ') t++;
                if (strlen(t) < 32) continue;
                if (g_nref == cap) { cap = cap ? cap * 2 : 512; g_ref = realloc(g_ref, (size_t)cap * sizeof *g_ref); if (!g_ref) die("realloc"); }
                memcpy(g_ref[g_nref], t, 32); g_ref[g_nref][32] = 0; g_nref++;
            }
            fclose(rf);
            if (!g_nref) { fprintf(stderr, "%s: no MD5 lines\n", optarg); return 64; }
            break;
        }
        case 'q': quiet = 1; break; default: fprintf(stderr, "bad option\n"); return 64;
    }
    if (!inpath) { fprintf(stderr, "usage: c2-dec-test -i file [-n codec] [-s] [-e frames] [-m md5] [-t s]\n"); return 64; }
    int f = open(inpath, O_RDONLY | O_CLOEXEC); struct stat st;
    if (f < 0 || fstat(f, &st)) die(inpath);
    size_t fsz = (size_t)st.st_size; const uint8_t *bs = mmap(NULL, fsz, PROT_READ, MAP_PRIVATE, f, 0);
    if (bs == MAP_FAILED) die("mmap input");
    close(f);
    enum codec c = C_H264;
    if (fsz >= 32 && !memcmp(bs, "DKIF", 4)) { if (split_ivf(bs, fsz, &c)) { fprintf(stderr, "bad IVF\n"); return 5; } }
    else {
        const char *e = strrchr(inpath, '.');
        if (e && (!strcmp(e, ".hevc") || !strcmp(e, ".265") || !strcmp(e, ".h265"))) c = C_HEVC;
        split_annexb(bs, fsz, c);
    }
    static const char *mimes[] = {"video/avc", "video/hevc", "video/x-vnd.on2.vp8", "video/x-vnd.on2.vp9"};
    const char *mime = mimes[c];
    struct crop sc; find_crop(bs, fsz, c, &sc);
    if (!naus || !sc.ok) { fprintf(stderr, "no access units / no size in the bitstream\n"); return 5; }

    {   // Codec2 AIDL HAL callbacks (onWorkDone) arrive on binder threads: start the process's binder thread pool
        // (ABinderProcess_* are platform-only, not in the NDK stubs -> dlsym from libbinder_ndk.so)
        void *h = dlopen("libbinder_ndk.so", RTLD_NOW);
        bool (*setmax)(uint32_t) = h ? (bool (*)(uint32_t))dlsym(h, "ABinderProcess_setThreadPoolMaxThreadCount") : NULL;
        void (*startp)(void) = h ? (void (*)(void))dlsym(h, "ABinderProcess_startThreadPool") : NULL;
        if (setmax) setmax(4);
        if (startp) startp(); else fprintf(stderr, "c2-dec-test: no ABinderProcess_startThreadPool (%s)\n", dlerror());
        step("binder thread pool %s", startp ? "started" : "NOT started");
    }

    AMediaCodec *mc = cname ? AMediaCodec_createCodecByName(cname) : AMediaCodec_createDecoderByType(mime);
    if (!mc) { out_json("create", cname ? cname : "", mime, 0, 0, "", "", 0, "create failed"); return 2; }
    char *nm = NULL; AMediaCodec_getName(mc, &nm);
    char name[128]; snprintf(name, sizeof name, "%s", nm ? nm : "?"); if (nm) AMediaCodec_releaseName(mc, nm);
    AMediaFormat *fmt = AMediaFormat_new();
    AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, mime);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, sc.w);
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, sc.h);
    size_t maxau = 0; for (size_t i = 0; i < naus; i++) if (aus[i].len > maxau) maxau = aus[i].len;
    AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_MAX_INPUT_SIZE, (int32_t)(maxau + 4096));
    if (csd && (c == C_H264 || c == C_HEVC)) {          // parameter sets of the first AU as csd-0 (+ csd-1 for AVC)
        static uint8_t c0[4096], c1[4096]; size_t l0 = 0, l1 = 0; const uint8_t *b = bs + aus[0].off; size_t n = aus[0].len;
        for (size_t i = 0; i + 3 < n; i++) {
            if (!(b[i] == 0 && b[i+1] == 0 && b[i+2] == 1)) continue;
            size_t h = i + 3, e2 = h + 1; while (e2 + 2 < n && !(b[e2] == 0 && b[e2+1] == 0 && (b[e2+2] == 1 || b[e2+2] == 0))) e2++;
            if (e2 + 2 >= n) e2 = n;
            int t = c == C_H264 ? (b[h] & 0x1f) : ((b[h] >> 1) & 0x3f);
            int to0 = c == C_H264 ? t == 7 : (t == 32 || t == 33 || t == 34), to1 = c == C_H264 && t == 8;
            size_t len = e2 - h;
            if (to0 && l0 + len + 4 <= sizeof c0) { memcpy(c0 + l0, "\0\0\0\1", 4); memcpy(c0 + l0 + 4, b + h, len); l0 += len + 4; }
            if (to1 && l1 + len + 4 <= sizeof c1) { memcpy(c1 + l1, "\0\0\0\1", 4); memcpy(c1 + l1 + 4, b + h, len); l1 += len + 4; }
            i = h;
        }
        if (l0) AMediaFormat_setBuffer(fmt, "csd-0", c0, l0);
        if (l1) AMediaFormat_setBuffer(fmt, "csd-1", c1, l1);
        step("csd-0 %zu bytes, csd-1 %zu bytes", l0, l1);
    }
    step("codec %s, %s %dx%d, %zu AUs", name, mime, sc.w, sc.h, naus);
    AImageReader *reader = NULL; ANativeWindow *win = NULL;
    if (surface) {   // BufferQueue output (C2BufferQueueBlockPool in the HAL), like a SurfaceView/TextureView player
        if (AImageReader_new(sc.w, sc.h, AIMAGE_FORMAT_YUV_420_888, 8, &reader) != AMEDIA_OK ||
            AImageReader_getWindow(reader, &win) != AMEDIA_OK) { out_json("imagereader", name, mime, 0, 0, "", "", 0, "AImageReader failed"); return 2; }
        step("output to an AImageReader surface (YUV_420_888, 8 images)");
    }
    media_status_t ms = AMediaCodec_configure(mc, fmt, win, NULL, 0);
    if (ms != AMEDIA_OK) { char w[64]; snprintf(w, sizeof w, "configure %d", ms); out_json("configure", name, mime, 0, 0, "", "", 0, w); return 2; }
    ms = AMediaCodec_start(mc);
    if (ms != AMEDIA_OK) { char w[64]; snprintf(w, sizeof w, "start %d", ms); out_json("start", name, mime, 0, 0, "", "", 0, w); return 2; }

    md5_t md; md5_init(&md); uint8_t *packed = NULL; size_t packed_sz = 0;
    int rendered = 0, W = sc.w, H = sc.h, stride = 0, slice = 0, color = 0, frames = 0, in_eos = 0, out_eos = 0, errs = 0, have_mi = 0;
    int32_t cl = 0, ct = 0, cr = -1, cb = -1; struct media_image2 mi; memset(&mi, 0, sizeof mi);
    char fmtdesc[256] = "";
    size_t next = 0; double t0 = now_s(), tfirst = 0, tlast = t0, last_progress = t0;
    const char *why = "";
    while (!out_eos) {
        double now = now_s();
        if (now - t0 > timeout_s) { why = "timeout"; break; }
        if (now - last_progress > 5.0) { why = "no progress for 5 s"; break; }
        if (!in_eos) {
            ssize_t ib = AMediaCodec_dequeueInputBuffer(mc, 2000);
            if (ib >= 0) {
                size_t cap = 0; uint8_t *p = AMediaCodec_getInputBuffer(mc, (size_t)ib, &cap);
                if (next < naus && p && aus[next].len <= cap) {
                    memcpy(p, bs + aus[next].off, aus[next].len);
                    ms = AMediaCodec_queueInputBuffer(mc, (size_t)ib, 0, aus[next].len, (uint64_t)next * 33333, 0);
                    next++;
                } else {
                    if (next < naus) { why = "input buffer too small"; errs++; }
                    ms = AMediaCodec_queueInputBuffer(mc, (size_t)ib, 0, 0, (uint64_t)next * 33333, AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
                    in_eos = 1; step("input EOS after %zu AUs", next);
                }
                if (ms != AMEDIA_OK) { why = "queueInputBuffer failed"; errs++; break; }
                last_progress = now_s();
            }
        }
        AMediaCodecBufferInfo info;
        ssize_t ob = AMediaCodec_dequeueOutputBuffer(mc, &info, 2000);
        if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
            AMediaFormat *of = AMediaCodec_getOutputFormat(mc);
            AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_WIDTH, &W); AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_HEIGHT, &H);
            AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_STRIDE, &stride); AMediaFormat_getInt32(of, "slice-height", &slice);
            AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_COLOR_FORMAT, &color);
            if (!AMediaFormat_getRect(of, "crop", &cl, &ct, &cr, &cb)) { cl = ct = 0; cr = W - 1; cb = H - 1; }
            void *d = NULL; size_t dsz = 0;
            have_mi = AMediaFormat_getBuffer(of, "image-data", &d, &dsz) && dsz >= sizeof mi;
            if (have_mi) memcpy(&mi, d, sizeof mi);
            snprintf(fmtdesc, sizeof fmtdesc, "%dx%d stride %d slice %d color %d crop %d,%d-%d,%d image-data %s",
                     W, H, stride, slice, color, cl, ct, cr, cb, have_mi ? "yes" : "no");
            step("output format: %s", AMediaFormat_toString(of));
            AMediaFormat_delete(of);
            last_progress = now_s();
            continue;
        }
        if (ob < 0) continue;   // try again later / buffers changed
        last_progress = now_s();
        if (surface) {
            if (info.size > 0 || !(info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM)) { rendered++; if (!frames && !tfirst) { tfirst = now_s(); step("first frame (rendered)"); } }
            if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) { out_eos = 1; step("output EOS"); }
            AMediaCodec_releaseOutputBuffer(mc, (size_t)ob, info.size > 0);
            AImage *img;
            while (AImageReader_acquireNextImage(reader, &img) == AMEDIA_OK) {
                if (!g_noread && pack_image(img, &md, &packed, &packed_sz, fmtdesc, sizeof fmtdesc)) errs++;
                AImage_delete(img); frames++; tlast = now_s();
            }
            continue;
        }
        if (info.size > 0) {
            size_t osz = 0; uint8_t *o = AMediaCodec_getOutputBuffer(mc, (size_t)ob, &osz);
            int vw = cr - cl + 1, vh = cb - ct + 1;
            if (vw <= 0 || vh <= 0) { vw = W; vh = H; }
            size_t need = (size_t)vw * vh * 3 / 2;
            if (need > packed_sz) { free(packed); packed = malloc(need); packed_sz = need; if (!packed) die("malloc"); }
            if (g_noread) {
                if (!o) errs++;
            } else if (o) {
                o += info.offset;
                struct mi_plane py, pu, pv;
                if (have_mi && mi.planes >= 3) { py = mi.p[0]; pu = mi.p[1]; pv = mi.p[2]; }
                else {   // no image-data: NV12 (21) or I420 (19) with stride / slice-height
                    int s = stride ? stride : W, sh = slice ? slice : H;
                    py = (struct mi_plane){0, 1, s, 1, 1};
                    if (color == 19) { pu = (struct mi_plane){(uint32_t)(s * sh), 1, s / 2, 2, 2};
                                       pv = (struct mi_plane){(uint32_t)(s * sh + (s / 2) * (sh / 2)), 1, s / 2, 2, 2}; }
                    else { pu = (struct mi_plane){(uint32_t)(s * sh), 2, s, 2, 2}; pv = (struct mi_plane){(uint32_t)(s * sh + 1), 2, s, 2, 2}; }
                }
                for (int y = 0; y < vh; y++) {
                    const uint8_t *src = o + py.off + (size_t)(y + ct) * py.row + (size_t)cl * py.col;
                    if (py.col == 1) memcpy(packed + (size_t)y * vw, src, vw);
                    else for (int x = 0; x < vw; x++) packed[(size_t)y * vw + x] = src[(size_t)x * py.col];
                }
                uint8_t *uv = packed + (size_t)vw * vh;
                if (pu.col == 2 && pv.col == 2 && pu.row == pv.row && pv.off == pu.off + 1)   // NV12: copy chroma rows
                    for (int y = 0; y < vh / 2; y++)
                        memcpy(uv + (size_t)y * vw, o + pu.off + (size_t)(y + ct / 2) * pu.row + (size_t)(cl / 2) * 2, vw);
                else
                    for (int y = 0; y < vh / 2; y++)
                        for (int x = 0; x < vw / 2; x++) {
                            uv[(size_t)y * vw + 2 * x] = o[pu.off + (size_t)(y + ct / 2) * pu.row + (size_t)(x + cl / 2) * pu.col];
                            uv[(size_t)y * vw + 2 * x + 1] = o[pv.off + (size_t)(y + ct / 2) * pv.row + (size_t)(x + cl / 2) * pv.col];
                        }
                stream_md5(&md, packed, need);
            } else errs++;
            if (!frames) { tfirst = now_s(); step("first frame"); }
            frames++; tlast = now_s();
        }
        if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) { out_eos = 1; step("output EOS"); }
        AMediaCodec_releaseOutputBuffer(mc, (size_t)ob, false);
    }
    if (surface) {   // collect the images still in flight
        double te = now_s() + 2.0; AImage *img;
        while (frames < rendered && now_s() < te) {
            if (AImageReader_acquireNextImage(reader, &img) == AMEDIA_OK) {
                if (!g_noread && pack_image(img, &md, &packed, &packed_sz, fmtdesc, sizeof fmtdesc)) errs++;
                AImage_delete(img); frames++; tlast = now_s();
            } else usleep(5000);
        }
        step("surface: %d rendered, %d images", rendered, frames);
    }
    AMediaCodec_stop(mc); AMediaCodec_delete(mc); AMediaFormat_delete(fmt);
    if (reader) AImageReader_delete(reader);
    char hex[33]; md5_fin(&md, hex);
    double fps = frames > 1 && tlast > tfirst ? (frames - 1) / (tlast - tfirst) : 0;
    g_wall_s = tlast - t0; g_fps_wall = frames > 0 && tlast > t0 ? frames / (tlast - t0) : 0;
    if (g_noread) snprintf(hex, sizeof hex, "%s", "noread");
    else if (g_ref) snprintf(hex, sizeof hex, "%s", "per-frame");
    if (!expect && g_ref) expect = g_nref;
    int md5_ok = g_noread || (g_ref ? (g_good == frames && g_first_bad < 0) : (!refmd5 || !strcmp(refmd5, hex)));
    int pass = out_eos && !errs && frames > 0 && (!expect || frames == expect) && md5_ok;
    if (!pass && !*why) why = !out_eos ? "no output EOS" : errs ? "errors" : (expect && frames != expect) ? "frame count" : "md5";
    out_json("decode", name, mime, frames, fps, hex, fmtdesc, pass, why);
    (void)g_frames;
    if (g_ff) fclose(g_ff);
    _exit(pass ? 0 : 1);   // b11c: exit() aborted in a binder thread (FORTIFY: mutex destroyed) after a timeout
}
