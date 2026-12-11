#!/usr/bin/env python3
"""Add hang-bisect support to venus-enc-bench.c (in place):
  -S n   stop after stage n: 1 = formats+controls, 2 = +REQBUFS, 3 = +QBUF capture + STREAMON capture,
         4 = +STREAMON output with no frame queued (1 s), 5 = exactly one frame then STOP/drain; 0 = full run
  -P ms  pause after every step (lets log rings flush between steps)
  -L f   step log, written + fsync()ed before every step; every step is also written to /dev/kmsg
  -K f   kmsg logger mode: copy /dev/kmsg records (from now on) to f with fdatasync per record, until killed"""
import sys
p = sys.argv[1]
s = open(p).read()
def sub(old, new, count=1):
    global s
    assert s.count(old) == count, (old[:60], s.count(old))
    s = s.replace(old, new)

sub('#include <stdio.h>\n', '#include <stdarg.h>\n#include <stdio.h>\n')
sub('static void on_sig(int s) { (void)s; stop_req = 1; }\n',
r'''static void on_sig(int s) { (void)s; stop_req = 1; }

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
''')
sub('while ((opt = getopt(argc, argv, "w:h:n:r:b:g:pdi:o:D:qc")) != -1) switch (opt) {',
    'while ((opt = getopt(argc, argv, "w:h:n:r:b:g:pdi:o:D:qcS:P:L:K:")) != -1) switch (opt) {\n'
    '        case \'S\': stage_stop = atoi(optarg); break; case \'P\': pause_ms = atoi(optarg); break;\n'
    '        case \'L\': steplog = open(optarg, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644); break;\n'
    '        case \'K\': return kmsg_logger(optarg);')
sub('    if (!board_ok()) { fprintf(stderr, "not a hisense,hlte730t board\\n"); return 3; }\n',
    '    if (stage_stop == 5) frames = 1;\n'
    '    if (!board_ok()) { fprintf(stderr, "not a hisense,hlte730t board\\n"); return 3; }\n'
    '    kmsgw = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);\n')
sub('    fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);\n',
    '    step("open %s (stage_stop %d, %dx%d, %s)", dev, stage_stop, w, h, dmabuf_mode ? "dmabuf" : "mmap");\n'
    '    fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);\n')
sub('    // formats: raw OUTPUT first (sets the frame size), then coded CAPTURE\n',
    '    step("S_FMT/G_FMT");\n    // formats: raw OUTPUT first (sets the frame size), then coded CAPTURE\n')
sub('    set_ctrl(V4L2_CID_MPEG_VIDEO_BITRATE_MODE,', '    step("S_SELECTION/S_PARM/controls done, layout stride %d insize %zu outsize %zu", stride, insize, outsize);\n'
    '    set_ctrl(V4L2_CID_MPEG_VIDEO_BITRATE_MODE,')
sub('    setup_queue(&in, 6, insize);\n    setup_queue(&out, 6, outsize);\n',
    '    if (stage_stop == 1) stop_early(1, 0, 0);\n'
    '    step("REQBUFS OUTPUT (raw) -> session init + properties + buffer requirements");\n'
    '    setup_queue(&in, 6, insize);\n'
    '    step("REQBUFS OUTPUT ok: %u buffers", in.n);\n'
    '    step("REQBUFS CAPTURE (coded)");\n'
    '    setup_queue(&out, 6, outsize);\n'
    '    step("REQBUFS CAPTURE ok: %u buffers", out.n);\n'
    '    if (stage_stop == 2) stop_early(2, 0, 0);\n')
sub('    for (unsigned i = 0; i < out.n; i++) qbuf(&out, i, 0, 0);\n    int t = out.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON capture");\n',
    '    step("QBUF %u capture buffers", out.n);\n'
    '    for (unsigned i = 0; i < out.n; i++) qbuf(&out, i, 0, 0);\n'
    '    step("STREAMON capture");\n'
    '    int t = out.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON capture");\n'
    '    step("STREAMON capture ok");\n'
    '    if (stage_stop == 3) stop_early(3, 1, 0);\n'
    '    if (stage_stop == 4) {\n'
    '        step("STREAMON output with no frame queued (venc start_streaming: load_scale, internal buffers, load_res, start)");\n'
    '        t = in.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON output");\n'
    '        step("STREAMON output ok, idle 1 s");\n'
    '        sleep(1);\n'
    '        stop_early(4, 1, 1);\n'
    '    }\n')
sub('            qbuf(&in, (unsigned)free_i, insize, (uint64_t)next * 1000000ull / fps);\n',
    '            if (next < 2) step("QBUF raw frame %d (buffer %d)", next, free_i);\n'
    '            qbuf(&in, (unsigned)free_i, insize, (uint64_t)next * 1000000ull / fps);\n')
sub('            if (!streaming_in) { t = in.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON output"); streaming_in = 1; }\n',
    '            if (!streaming_in) { step("STREAMON output (first frame queued)"); t = in.type; if (xio(VIDIOC_STREAMON, &t)) die("STREAMON output"); streaming_in = 1; step("STREAMON output ok"); }\n')
sub('            stop_sent = 1;\n', '            stop_sent = 1;\n            step("ENCODER_CMD STOP sent");\n')
sub('                double tn = now_s(); if (!tfirst_out) tfirst_out = tn; tlast_out = tn;\n',
    '                double tn = now_s(); if (!tfirst_out) { tfirst_out = tn; step("first coded buffer: %u bytes", pl.bytesused); } tlast_out = tn;\n')
sub('            if (vb.flags & V4L2_BUF_FLAG_LAST) { last_seen = 1; break; }\n',
    '            if (vb.flags & V4L2_BUF_FLAG_LAST) { last_seen = 1; step("LAST buffer"); break; }\n')
open(p, 'w').write(s)
print('bisect edits applied')
