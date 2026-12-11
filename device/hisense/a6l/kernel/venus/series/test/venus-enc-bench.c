// SPDX-License-Identifier: MIT
// venus-enc-bench: static ARM64 tool for the A6L (SDM660) upstream Venus V4L2 stateful H.264 encoder.
// Encodes synthetic (or file) NV12 frames, writes an Annex-B .h264 file and prints one JSON summary line.
//
// Safety: only ever opens a /dev/videoN whose sysfs name is "qcom-venus-encoder" AND whose of_node is
// /soc@0/video-codec@cc00000 on a "hisense,hlte730t" board; never touches camera (CAMSS/ISP) nodes.
// Bounded: max 3600 frames, max 1920x1088, every wait has a timeout; Ctrl-C stops cleanly (ENC_CMD_STOP).
//
// usage: venus-enc-bench [-w 1280] [-h 720] [-n 300] [-r 30] [-b 12000000] [-g 30] [-p] [-d] [-i in.nv12]
//                        [-o out.h264] [-D /dev/videoN] [-q]
//   -r fps   frame rate signalled to the encoder (S_PARM) and used for pacing with -p
//   -p       pace input at -r fps like a camera (default: as fast as possible = throughput test)
//   -d       DMABUF mode: input+output buffers from /dev/dma_heap/system (the Codec2 HAL path), else MMAP
//   -i file  tightly packed NV12 frames (w*h*3/2 each, looped); default: synthetic moving pattern
//   -c       CBR (default VBR)
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/dma-buf.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef DMA_HEAP_IOCTL_ALLOC
struct dma_heap_allocation_data { uint64_t len; uint32_t fd; uint32_t fd_flags; uint64_t heap_flags; };
#define DMA_HEAP_IOC_MAGIC 'H'
#define DMA_HEAP_IOCTL_ALLOC _IOWR(DMA_HEAP_IOC_MAGIC, 0x0, struct dma_heap_allocation_data)
#endif
#ifndef V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR
#define V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR (V4L2_CID_CODEC_BASE + 644)
#endif

#define MAXBUF 16
#define ALIGN(x, a) (((x) + (a) - 1) / (a) * (a))

struct buf { void *p; size_t len; int dmafd; int queued; };
struct q { enum v4l2_buf_type type; unsigned n; struct buf b[MAXBUF]; };

// static bionic on ARM64 requires a TLS segment aligned to >= 64 bytes (else libc aborts at start)
static _Thread_local volatile unsigned char tls_anchor __attribute__((aligned(64)));
static int fd = -1, dmabuf_mode, quiet;
static volatile sig_atomic_t stop_req;
static struct q in = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE}, out = {.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};

static double now_s(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec + t.tv_nsec / 1e9; }
static int xio(unsigned long c, void *a) { int r; do r = ioctl(fd, c, a); while (r < 0 && errno == EINTR); return r; }
static void die(const char *what) { fprintf(stderr, "venus-enc-bench: %s: %s\n", what, strerror(errno)); exit(2); }
static void on_sig(int s) { (void)s; stop_req = 1; }

// ---- hang bisect: fsync'ed step log + /dev/kmsg markers ----
static int stage_stop, pause_ms, steplog = -1, kmsgw = -1;
static void step(const char *fmt, ...) {
    char msg[256], line[320]; va_list ap; va_start(ap, fmt); vsnprintf(msg, sizeof msg, fmt, ap); va_end(ap);
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    int n = snprintf(line, sizeof line, "[%5ld.%06ld] STEP %s\n", (long)t.tv_sec, t.tv_nsec / 1000, msg);
    if (!quiet) fputs(line, stderr);
    if (steplog >= 0) { if (write(steplog, line, (size_t)n) < 0) {} fsync(steplog); }
    if (kmsgw >= 0) { n = snprintf(line, sizeof line, "<4>venus-enc-bench: STEP %s\n", msg); if (write(kmsgw, line, (size_t)n) < 0) {} }
    if (pause_ms) usleep((useconds_t)pause_ms * 1000);
}
static int kmsg_logger(const char *path) {
    int k = open("/dev/kmsg", O_RDONLY | O_CLOEXEC), o = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (k < 0 || o < 0) { perror("kmsg logger"); return 2; }
    lseek(k, 0, SEEK_END);
    char rec[8192];
    for (;;) {
        ssize_t r = read(k, rec, sizeof rec - 1);
        if (r < 0) { if (errno == EPIPE || errno == EINTR) continue; perror("read /dev/kmsg"); return 2; }
        rec[r] = 0;
        char *msg = strchr(rec, ';'); msg = msg ? msg + 1 : rec;   // "prio,seq,ts_us,flags;text\n"
        long long ts = 0; { char *c1 = strchr(rec, ','); char *c2 = c1 ? strchr(c1 + 1, ',') : NULL; if (c2) ts = atoll(c2 + 1); }
        char head[48]; int hn = snprintf(head, sizeof head, "[%5lld.%06lld] ", ts / 1000000, ts % 1000000);
        char *nl = strchr(msg, '\n'); size_t ml = nl ? (size_t)(nl - msg) + 1 : strlen(msg);
        if (write(o, head, (size_t)hn) < 0 || write(o, msg, ml) < 0) return 2;
        fdatasync(o);
    }
}
static void stop_early(int stage, int streaming_cap, int streaming_out) {
    int t;
    if (streaming_out) { step("stage %d: STREAMOFF output", stage); t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE; xio(VIDIOC_STREAMOFF, &t); }
    if (streaming_cap) { step("stage %d: STREAMOFF capture", stage); t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE; xio(VIDIOC_STREAMOFF, &t); }
    step("stage %d: close", stage);
    close(fd);
    step("stage %d: done", stage);
    printf("{\"tool\":\"venus-enc-bench\",\"stage\":%d,\"pass\":true}\n", stage);
    exit(0);
}

static int read_small(const char *path, char *buf, size_t n) {
    int f = open(path, O_RDONLY | O_CLOEXEC); if (f < 0) return -1;
    ssize_t r = read(f, buf, n - 1); close(f); if (r < 0) return -1; buf[r] = 0; return (int)r;
}

static int board_ok(void) {
    char c[512]; int n = read_small("/sys/firmware/devicetree/base/compatible", c, sizeof c);
    for (int i = 0; i < n; i += (int)strlen(c + i) + 1) if (!strcmp(c + i, "hisense,hlte730t")) return 1;
    return 0;
}

// returns 1 if /sys/class/video4linux/<node> is the Venus encoder
static int is_venus_encoder(const char *node) {
    char p[PATH_MAX], v[256], real[PATH_MAX];
    snprintf(p, sizeof p, "/sys/class/video4linux/%s/name", node);
    if (read_small(p, v, sizeof v) <= 0) return 0;
    v[strcspn(v, "\n")] = 0;
    if (strcmp(v, "qcom-venus-encoder")) return 0;
    snprintf(p, sizeof p, "/sys/class/video4linux/%s/device/of_node", node);
    if (!realpath(p, real)) return 0;
    const char *sfx = "/soc@0/video-codec@cc00000"; size_t a = strlen(real), b = strlen(sfx);
    return a >= b && !strcmp(real + a - b, sfx);
}

static int find_encoder(char *path, size_t n) {
    DIR *d = opendir("/sys/class/video4linux"); struct dirent *e; int found = 0;
    if (!d) return 0;
    while ((e = readdir(d))) {
        if (strncmp(e->d_name, "video", 5)) continue;
        if (is_venus_encoder(e->d_name)) { snprintf(path, n, "/dev/%s", e->d_name); found = 1; break; }
    }
    closedir(d); return found;
}

// diagnostics: formats and frame-size range the driver reports (0x0 = no HFI capabilities from the firmware)
static void dump_caps(void) {
    for (int t = 0; t < 2; t++) {
        enum v4l2_buf_type ty = t ? V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE : V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
        for (unsigned i = 0; i < 16; i++) {
            struct v4l2_fmtdesc d = {.index = i, .type = ty};
            if (xio(VIDIOC_ENUM_FMT, &d)) break;
            struct v4l2_frmsizeenum fs = {.index = 0, .pixel_format = d.pixelformat};
            int r = xio(VIDIOC_ENUM_FRAMESIZES, &fs);
            fprintf(stderr, "caps: %s fmt %.4s", t ? "CAPTURE" : "OUTPUT", (char *)&d.pixelformat);
            if (!r && fs.type != V4L2_FRMSIZE_TYPE_DISCRETE)
                fprintf(stderr, " size %u..%u x %u..%u step %u/%u\n", fs.stepwise.min_width, fs.stepwise.max_width,
                        fs.stepwise.min_height, fs.stepwise.max_height, fs.stepwise.step_width, fs.stepwise.step_height);
            else if (!r)
                fprintf(stderr, " size %ux%u\n", fs.discrete.width, fs.discrete.height);
            else
                fprintf(stderr, " ENUM_FRAMESIZES: %s\n", strerror(errno));
        }
    }
}

static int set_ctrl(uint32_t id, int32_t val, const char *name) {
    struct v4l2_ext_control c = {.id = id, .value = val};
    struct v4l2_ext_controls cs = {.ctrl_class = V4L2_CTRL_ID2WHICH(id), .count = 1, .controls = &c};
    int r = xio(VIDIOC_S_EXT_CTRLS, &cs);
    if (r && !quiet) fprintf(stderr, "note: control %s=%d not applied (%s)\n", name, val, strerror(errno));
    return r;
}

static int dmaheap = -1;
static int heap_alloc(size_t len) {
    if (dmaheap < 0 && (dmaheap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC)) < 0) die("open /dev/dma_heap/system");
    struct dma_heap_allocation_data a = {.len = len, .fd_flags = O_RDWR | O_CLOEXEC};
    if (ioctl(dmaheap, DMA_HEAP_IOCTL_ALLOC, &a)) die("DMA_HEAP_IOCTL_ALLOC");
    return (int)a.fd;
}
static void dmabuf_sync(int f, uint64_t flags) { struct dma_buf_sync s = {.flags = flags}; ioctl(f, DMA_BUF_IOCTL_SYNC, &s); }

static void setup_queue(struct q *q, unsigned want, size_t min_len) {
    struct v4l2_requestbuffers rb = {.count = want, .type = q->type,
                                     .memory = dmabuf_mode ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP};
    if (xio(VIDIOC_REQBUFS, &rb)) die("REQBUFS");
    if (rb.count < 2 || rb.count > MAXBUF) { errno = ERANGE; die("REQBUFS count"); }
    q->n = rb.count;
    for (unsigned i = 0; i < q->n; i++) {
        struct buf *b = &q->b[i];
        if (dmabuf_mode) {
            b->len = ALIGN(min_len, 4096);
            b->dmafd = heap_alloc(b->len);
            b->p = mmap(NULL, b->len, PROT_READ | PROT_WRITE, MAP_SHARED, b->dmafd, 0);
        } else {
            struct v4l2_plane pl[VIDEO_MAX_PLANES] = {0};
            struct v4l2_buffer vb = {.index = i, .type = q->type, .memory = V4L2_MEMORY_MMAP, .m.planes = pl, .length = VIDEO_MAX_PLANES};
            if (xio(VIDIOC_QUERYBUF, &vb)) die("QUERYBUF");
            if (vb.length != 1) { errno = EINVAL; die("expected single-plane buffers"); }
            b->len = pl[0].length; b->dmafd = -1;
            b->p = mmap(NULL, b->len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, pl[0].m.mem_offset);
        }
        if (b->p == MAP_FAILED) die("mmap");
    }
}

static void qbuf(struct q *q, unsigned i, size_t used, uint64_t ts_us) {
    struct v4l2_plane pl = {.bytesused = (uint32_t)used, .length = (uint32_t)q->b[i].len};
    if (dmabuf_mode) pl.m.fd = q->b[i].dmafd;
    struct v4l2_buffer vb = {.index = i, .type = q->type, .memory = dmabuf_mode ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP,
                             .m.planes = &pl, .length = 1};
    vb.timestamp.tv_sec = ts_us / 1000000; vb.timestamp.tv_usec = ts_us % 1000000;
    if (xio(VIDIOC_QBUF, &vb)) die(q->type == in.type ? "QBUF input" : "QBUF output");
    q->b[i].queued = 1;
}

static int dqbuf(struct q *q, struct v4l2_buffer *vb, struct v4l2_plane *pl) {
    memset(vb, 0, sizeof *vb); memset(pl, 0, sizeof *pl);
    vb->type = q->type; vb->memory = dmabuf_mode ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP; vb->m.planes = pl; vb->length = 1;
    if (xio(VIDIOC_DQBUF, vb)) { if (errno == EAGAIN) return 0; if (errno == EPIPE) return -2;
        if (errno == EIO) { step("DQBUF %s: EIO", q->type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE ? "capture" : "output"); return -3; }
        die("DQBUF"); }
    q->b[vb->index].queued = 0; return 1;
}

// synthetic moving pattern: diagonal luma gradient + moving box + frame counter bars; chroma sweep
static void fill_frame(uint8_t *p, int w, int h, int stride, size_t uvoff, int k, const uint8_t *file, size_t fsz) {
    if (file) {
        size_t fr = (size_t)w * h * 3 / 2, nfr = fsz / fr, o = (size_t)(k % (int)nfr) * fr;
        for (int y = 0; y < h; y++) memcpy(p + (size_t)y * stride, file + o + (size_t)y * w, w);
        for (int y = 0; y < h / 2; y++) memcpy(p + uvoff + (size_t)y * stride, file + o + (size_t)w * h + (size_t)y * w, w);
        return;
    }
    int bx = (k * 7) % (w - 128), by = (k * 3) % (h - 128);
    for (int y = 0; y < h; y++) {
        uint8_t *row = p + (size_t)y * stride;
        for (int x = 0; x < w; x++) row[x] = (uint8_t)((x + y + k * 4) & 0xff);
        if (y >= by && y < by + 128) memset(row + bx, 235, 128);
        if (y < 24) for (int bit = 0; bit < 16; bit++) memset(row + bit * 40, (k >> bit) & 1 ? 235 : 16, 36);
    }
    for (int y = 0; y < h / 2; y++) {
        uint8_t *row = p + uvoff + (size_t)y * stride;
        for (int x = 0; x < w; x += 2) { row[x] = (uint8_t)(128 + ((x + k) & 63) - 32); row[x + 1] = (uint8_t)(128 + ((y - k) & 63) - 32); }
    }
}

// count frames in Annex-B H.264: slice NAL (1/5) with first_mb_in_slice == 0 (ue(v) "1" bit)
static void count_h264(const uint8_t *b, size_t n, unsigned *frames, unsigned *idr, unsigned *sps, unsigned *pps) {
    for (size_t i = 0; i + 4 < n; i++) {
        if (b[i] || b[i + 1] || b[i + 2] != 1) continue;
        uint8_t t = b[i + 3] & 0x1f;
        if ((t == 1 || t == 5) && (b[i + 4] & 0x80)) { (*frames)++; if (t == 5) (*idr)++; }
        if (t == 7) (*sps)++;
        if (t == 8) (*pps)++;
        i += 2;
    }
}

int main(int argc, char **argv) {
    int w = 1280, h = 720, frames = 300, fps = 30, gop = 30, pace = 0, cbr = 0, opt;
    int bitrate = 12000000;
    const char *inpath = NULL, *outpath = "/data/local/tmp/venus-bench.h264";
    char dev[PATH_MAX] = "";
    tls_anchor = 0;
    while ((opt = getopt(argc, argv, "w:h:n:r:b:g:pdi:o:D:qcS:P:L:K:")) != -1) switch (opt) {
        case 'S': stage_stop = atoi(optarg); break; case 'P': pause_ms = atoi(optarg); break;
        case 'L': steplog = open(optarg, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644); break;
        case 'K': return kmsg_logger(optarg);
        case 'w': w = atoi(optarg); break; case 'h': h = atoi(optarg); break;
        case 'n': frames = atoi(optarg); break; case 'r': fps = atoi(optarg); break;
        case 'b': bitrate = atoi(optarg); break; case 'g': gop = atoi(optarg); break;
        case 'p': pace = 1; break; case 'd': dmabuf_mode = 1; break; case 'c': cbr = 1; break;
        case 'i': inpath = optarg; break; case 'o': outpath = optarg; break;
        case 'D': snprintf(dev, sizeof dev, "%s", optarg); break; case 'q': quiet = 1; break;
        default: fprintf(stderr, "bad option\n"); return 64;
    }
    if (w < 128 || h < 128 || w > 1920 || h > 1088 || (w & 1) || (h & 1) || frames < 1 || frames > 3600 || fps < 1 || fps > 60) {
        fprintf(stderr, "limits: 128..1920 x 128..1088 even, 1..3600 frames, 1..60 fps\n"); return 64;
    }
    if (stage_stop == 5) frames = 1;
    if (!board_ok()) { fprintf(stderr, "not a hisense,hlte730t board\n"); return 3; }
    kmsgw = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (dev[0]) {
        const char *node = strrchr(dev, '/'); node = node ? node + 1 : dev;
        if (!is_venus_encoder(node)) { fprintf(stderr, "%s is not the Venus encoder\n", dev); return 3; }
    } else if (!find_encoder(dev, sizeof dev)) { fprintf(stderr, "no qcom-venus-encoder node (modules loaded? DT okay?)\n"); return 4; }
    signal(SIGINT, on_sig); signal(SIGTERM, on_sig);

    uint8_t *file = NULL; size_t fsz = 0;
    if (inpath) {
        int f = open(inpath, O_RDONLY | O_CLOEXEC); struct stat st;
        if (f < 0 || fstat(f, &st)) die("input file");
        fsz = (size_t)st.st_size; if (fsz < (size_t)w * h * 3 / 2) { errno = EINVAL; die("input smaller than one frame"); }
        file = mmap(NULL, fsz, PROT_READ, MAP_PRIVATE, f, 0); if (file == MAP_FAILED) die("mmap input"); close(f);
    }
    step("open %s (stage_stop %d, %dx%d, %s)", dev, stage_stop, w, h, dmabuf_mode ? "dmabuf" : "mmap");
    fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) die(dev);
    struct v4l2_capability cap = {0};
    if (xio(VIDIOC_QUERYCAP, &cap)) die("QUERYCAP");
    uint32_t caps = cap.capabilities & V4L2_CAP_DEVICE_CAPS ? cap.device_caps : cap.capabilities;
    if (!(caps & V4L2_CAP_VIDEO_M2M_MPLANE) || !(caps & V4L2_CAP_STREAMING)) { errno = ENODEV; die("not an M2M MPLANE device"); }
    if (!quiet) fprintf(stderr, "device %s driver=%s card=%s bus=%s\n", dev, cap.driver, cap.card, cap.bus_info);

    step("S_FMT/G_FMT");
    // formats: raw OUTPUT first (sets the frame size), then coded CAPTURE
    struct v4l2_format fo = {.type = in.type};
    fo.fmt.pix_mp.width = w; fo.fmt.pix_mp.height = h; fo.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12; fo.fmt.pix_mp.num_planes = 1;
    if (xio(VIDIOC_S_FMT, &fo)) die("S_FMT OUTPUT NV12");
    struct v4l2_format fc = {.type = out.type};
    fc.fmt.pix_mp.width = w; fc.fmt.pix_mp.height = h; fc.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264; fc.fmt.pix_mp.num_planes = 1;
    fc.fmt.pix_mp.plane_fmt[0].sizeimage = 0;
    if (xio(VIDIOC_S_FMT, &fc)) die("S_FMT CAPTURE H264");
    if (xio(VIDIOC_G_FMT, &fo) || xio(VIDIOC_G_FMT, &fc)) die("G_FMT");
    int stride = fo.fmt.pix_mp.plane_fmt[0].bytesperline;
    size_t insize = fo.fmt.pix_mp.plane_fmt[0].sizeimage, outsize = fc.fmt.pix_mp.plane_fmt[0].sizeimage;
    size_t uvoff = (size_t)stride * ALIGN(h, 32);      // venus NV12: Y scanlines aligned to 32
    if (fo.fmt.pix_mp.num_planes != 1 || stride < w || uvoff + (size_t)stride * (h / 2) > insize) {
        fprintf(stderr, "unexpected raw layout: planes=%u %ux%u stride=%d sizeimage=%zu\n", fo.fmt.pix_mp.num_planes,
                fo.fmt.pix_mp.width, fo.fmt.pix_mp.height, stride, insize);
        dump_caps();
        if (!stride) fprintf(stderr, "hint: driver clamps sizes to 0x0 = firmware gave no HFI capabilities; load the "
                                     "patched venus-core (kmod/0001-venus-hfi3-fill-missing-capabilities.patch)\n");
        return 5;
    }
    // crop (coded size may be aligned, e.g. 1920x1088 for 1080p)
    struct v4l2_selection sel = {.type = V4L2_BUF_TYPE_VIDEO_OUTPUT, .target = V4L2_SEL_TGT_CROP, .r = {0, 0, (uint32_t)w, (uint32_t)h}};
    if (xio(VIDIOC_S_SELECTION, &sel) && !quiet) fprintf(stderr, "note: S_SELECTION crop: %s\n", strerror(errno));
    struct v4l2_streamparm parm = {.type = in.type};
    parm.parm.output.timeperframe.numerator = 1; parm.parm.output.timeperframe.denominator = fps;
    if (xio(VIDIOC_S_PARM, &parm)) die("S_PARM");
    step("S_SELECTION/S_PARM/controls done, layout stride %d insize %zu outsize %zu", stride, insize, outsize);
    set_ctrl(V4L2_CID_MPEG_VIDEO_BITRATE_MODE, cbr ? V4L2_MPEG_VIDEO_BITRATE_MODE_CBR : V4L2_MPEG_VIDEO_BITRATE_MODE_VBR, "bitrate_mode");
    set_ctrl(V4L2_CID_MPEG_VIDEO_BITRATE, bitrate, "bitrate");
    set_ctrl(V4L2_CID_MPEG_VIDEO_GOP_SIZE, gop, "gop");
    set_ctrl(V4L2_CID_MPEG_VIDEO_B_FRAMES, 0, "b_frames");
    set_ctrl(V4L2_CID_MPEG_VIDEO_H264_PROFILE, V4L2_MPEG_VIDEO_H264_PROFILE_HIGH, "h264_profile");
    set_ctrl(V4L2_CID_MPEG_VIDEO_H264_LEVEL, h > 720 ? V4L2_MPEG_VIDEO_H264_LEVEL_4_0 : V4L2_MPEG_VIDEO_H264_LEVEL_3_1, "h264_level");
    set_ctrl(V4L2_CID_MPEG_VIDEO_HEADER_MODE, V4L2_MPEG_VIDEO_HEADER_MODE_JOINED_WITH_1ST_FRAME, "header_mode");
    set_ctrl(V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR, 1, "prepend_spspps");

    if (stage_stop == 1) stop_early(1, 0, 0);
    step("REQBUFS OUTPUT (raw) -> session init + properties + buffer requirements");
    setup_queue(&in, 6, insize);
    step("REQBUFS OUTPUT ok: %u buffers", in.n);
    step("REQBUFS CAPTURE (coded)");
    setup_queue(&out, 6, outsize);
    step("REQBUFS CAPTURE ok: %u buffers", out.n);
    if (stage_stop == 2) stop_early(2, 0, 0);
    int of = open(outpath, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (of < 0) die(outpath);

    step("QBUF %u capture buffers", out.n);
    for (unsigned i = 0; i < out.n; i++) qbuf(&out, i, 0, 0);
    step("STREAMON capture");
    int t = out.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON capture");
    step("STREAMON capture ok");
    if (stage_stop == 3) stop_early(3, 1, 0);
    if (stage_stop == 4) {
        step("STREAMON output with no frame queued (venc start_streaming: load_scale, internal buffers, load_res, start)");
        t = in.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON output");
        step("STREAMON output ok, idle 1 s");
        sleep(1);
        stop_early(4, 1, 1);
    }
    double *qtime = calloc((size_t)frames, sizeof(double)); double lat_sum = 0, lat_max = 0;
    struct rusage ru0, ru1; getrusage(RUSAGE_SELF, &ru0);
    double t0 = now_s(), tfirst_out = 0, tlast_out = 0, last_progress = t0;
    int next = 0, inflight = 0, streaming_in = 0, done_frames = 0, stop_sent = 0, last_seen = 0, errors = 0, eos_state = 0;
    size_t total_bytes = 0; uint8_t *bits = NULL; size_t bits_cap = 0, bits_len = 0;
    unsigned keyframes = 0;
    while (!last_seen) {
        // queue raw frames while buffers are free (and, with -p, when their capture time has come)
        while (next < frames && !stop_req) {
            int free_i = -1;
            for (unsigned i = 0; i < in.n; i++) if (!in.b[i].queued) { free_i = (int)i; break; }
            if (free_i < 0) break;
            if (pace && now_s() < t0 + (double)next / fps) break;
            struct buf *b = &in.b[free_i];
            if (dmabuf_mode) dmabuf_sync(b->dmafd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE);
            fill_frame(b->p, w, h, stride, uvoff, next, file, fsz);
            if (dmabuf_mode) dmabuf_sync(b->dmafd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);
            qtime[next] = now_s();
            if (next < 2) step("QBUF raw frame %d (buffer %d)", next, free_i);
            qbuf(&in, (unsigned)free_i, insize, (uint64_t)next * 1000000ull / fps);
            next++; inflight++;
            if (!streaming_in) { step("STREAMON output (first frame queued)"); t = in.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON output"); streaming_in = 1; step("STREAMON output ok"); }
        }
        if ((next >= frames || stop_req) && !stop_sent && streaming_in &&
            (done_frames >= next || now_s() - last_progress > 2.0)) {
            step("all %d queued frames returned %d coded buffers, sending STOP", next, done_frames);
            struct v4l2_encoder_cmd cmd = {.cmd = V4L2_ENC_CMD_STOP};
            if (xio(VIDIOC_ENCODER_CMD, &cmd)) { step("ENCODER_CMD STOP failed: %s", strerror(errno)); eos_state = 2; last_seen = 1; }
            stop_sent = 1;
            step("ENCODER_CMD STOP sent");
        }
        struct pollfd pf = {.fd = fd, .events = POLLIN | POLLOUT | POLLPRI};
        int timeout = pace ? 5 : 2000;
        int pr = poll(&pf, 1, timeout);
        if (pr < 0 && errno != EINTR) die("poll");
        if (pr == 0 && !pace && stop_sent) { step("no LAST within 2 s after STOP"); eos_state = 2; break; }
        if (pr == 0 && !pace && next >= frames && done_frames >= next) continue;   // all coded, STOP pending
        if (pr == 0 && !pace) { fprintf(stderr, "timeout: no encoder progress for 2 s (frames out %d)\n", done_frames); errors++; break; }
        if (pace && streaming_in && now_s() - last_progress > 3.0) {
            fprintf(stderr, "timeout: no encoder output for 3 s (paced, frames out %d)\n", done_frames); errors++; break;
        }
        struct v4l2_buffer vb; struct v4l2_plane pl; int r;
        while ((r = dqbuf(&out, &vb, &pl)) == 1) {
            const uint8_t *data = (const uint8_t *)out.b[vb.index].p + pl.data_offset;
            size_t n = pl.bytesused > pl.data_offset ? pl.bytesused - pl.data_offset : 0;
            if (dmabuf_mode && n) dmabuf_sync(out.b[vb.index].dmafd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);
            if (n) {
                if (write(of, data, n) != (ssize_t)n) die("write output");
                if (bits_len + n > bits_cap) { bits_cap = (bits_len + n) * 2; bits = realloc(bits, bits_cap); if (!bits) die("realloc"); }
                memcpy(bits + bits_len, data, n); bits_len += n; total_bytes += n;
                double tn = now_s(); if (!tfirst_out) { tfirst_out = tn; step("first coded buffer: %u bytes", pl.bytesused); } tlast_out = tn;
                uint64_t ts = (uint64_t)vb.timestamp.tv_sec * 1000000ull + vb.timestamp.tv_usec;
                int k = (int)((ts * fps + 500000) / 1000000);
                if (k >= 0 && k < frames && qtime[k] > 0) { double l = tn - qtime[k]; lat_sum += l; if (l > lat_max) lat_max = l; }
                if (vb.flags & V4L2_BUF_FLAG_KEYFRAME) keyframes++;
                if (vb.flags & V4L2_BUF_FLAG_ERROR) errors++;
                done_frames++;
                last_progress = tn;
            }
            if (dmabuf_mode && n) dmabuf_sync(out.b[vb.index].dmafd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_READ);
            if (vb.flags & V4L2_BUF_FLAG_LAST) { last_seen = 1; eos_state = 1; step("LAST buffer"); break; }
            qbuf(&out, vb.index, 0, 0);
        }
        if (r == -2) { last_seen = 1; eos_state = 1; }    // EPIPE: drained
        if (r == -3) { last_seen = 1; if (stop_sent) eos_state = 2; else errors++; }
        if (stop_sent && !last_seen && now_s() - last_progress > 3.0 && !pace) { step("no LAST within 3 s after STOP"); eos_state = 2; last_seen = 1; }
        while (dqbuf(&in, &vb, &pl) == 1) inflight--;
    }
    double t1 = now_s(); getrusage(RUSAGE_SELF, &ru1);
    t = in.type; xio(VIDIOC_STREAMOFF, &t); t = out.type; xio(VIDIOC_STREAMOFF, &t);
    close(of);
    unsigned nal_frames = 0, idr = 0, sps = 0, pps = 0;
    if (bits) count_h264(bits, bits_len, &nal_frames, &idr, &sps, &pps);
    double span = tlast_out > t0 ? tlast_out - t0 : 0;
    double cpu = (ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec) + (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec) / 1e6 +
                 (ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec) + (ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;
    int pass = !errors && !stop_req && nal_frames == (unsigned)frames && idr >= 1 && sps >= 1 && pps >= 1;
    const char *eos_s = eos_state == 1 ? "ok" : eos_state == 2 ? "error" : "none";
    printf("{\"tool\":\"venus-enc-bench\",\"device\":\"%s\",\"mode\":\"%s\",\"paced\":%d,\"width\":%d,\"height\":%d,"
           "\"stride\":%d,\"in_sizeimage\":%zu,\"out_sizeimage\":%zu,\"bufs_in\":%u,\"bufs_out\":%u,"
           "\"frames_in\":%d,\"frames_out\":%d,\"h264_frames\":%u,\"idr\":%u,\"sps\":%u,\"pps\":%u,\"keyframe_flags\":%u,"
           "\"bytes\":%zu,\"kbps\":%.0f,\"wall_s\":%.3f,\"fps\":%.2f,\"lat_avg_ms\":%.1f,\"lat_max_ms\":%.1f,"
           "\"cpu_s\":%.3f,\"cpu_pct_of_one_core\":%.1f,\"errors\":%d,\"eos\":\"%s\",\"output\":\"%s\",\"pass\":%s}\n",
           dev, dmabuf_mode ? "dmabuf" : "mmap", pace, w, h, stride, insize, outsize, in.n, out.n, next, done_frames,
           nal_frames, idr, sps, pps, keyframes, total_bytes, span > 0 ? total_bytes * 8.0 / 1000 / ((double)frames / fps) : 0,
           t1 - t0, span > 0 ? done_frames / span : 0, done_frames ? lat_sum * 1000 / done_frames : 0, lat_max * 1000,
           cpu, (t1 - t0) > 0 ? cpu * 100 / (t1 - t0) : 0, errors, eos_s, outpath, pass ? "true" : "false");
    (void)tfirst_out; (void)inflight;
    return pass ? 0 : 1;
}
