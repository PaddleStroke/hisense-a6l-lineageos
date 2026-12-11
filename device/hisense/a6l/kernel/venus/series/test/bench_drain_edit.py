#!/usr/bin/env python3
"""venus-enc-bench: drain before EOS + tolerate an EOS failure (in place).
 - STOP is sent only after every queued frame produced its coded buffer (or 2 s without progress);
 - DQBUF errors after STOP (EIO: session error on EOS) end the run instead of dying; reported as eos="error";
 - pass = all frames encoded + SPS/PPS/IDR present (EOS outcome reported separately: eos ok|error|none)."""
import sys
p = sys.argv[1]; s = open(p).read()
def sub(old, new):
    global s
    assert s.count(old) == 1, old[:60]
    s = s.replace(old, new)
sub('    if (xio(VIDIOC_DQBUF, vb)) { if (errno == EAGAIN) return 0; if (errno == EPIPE) return -2; die("DQBUF"); }\n',
    '    if (xio(VIDIOC_DQBUF, vb)) { if (errno == EAGAIN) return 0; if (errno == EPIPE) return -2;\n'
    '        if (errno == EIO) { step("DQBUF %s: EIO", q->type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE ? "capture" : "output"); return -3; }\n'
    '        die("DQBUF"); }\n')
sub('        if ((next >= frames || stop_req) && !stop_sent && streaming_in) {\n',
    '        if ((next >= frames || stop_req) && !stop_sent && streaming_in &&\n'
    '            (done_frames >= next || now_s() - last_progress > 2.0)) {\n'
    '            step("all %d queued frames returned %d coded buffers, sending STOP", next, done_frames);\n')
sub('            if (xio(VIDIOC_ENCODER_CMD, &cmd)) die("ENCODER_CMD STOP");\n',
    '            if (xio(VIDIOC_ENCODER_CMD, &cmd)) { step("ENCODER_CMD STOP failed: %s", strerror(errno)); eos_state = 2; last_seen = 1; }\n')
sub('    int next = 0, inflight = 0, streaming_in = 0, done_frames = 0, stop_sent = 0, last_seen = 0, errors = 0;\n',
    '    int next = 0, inflight = 0, streaming_in = 0, done_frames = 0, stop_sent = 0, last_seen = 0, errors = 0, eos_state = 0;\n')
sub('            if (vb.flags & V4L2_BUF_FLAG_LAST) { last_seen = 1; step("LAST buffer"); break; }\n',
    '            if (vb.flags & V4L2_BUF_FLAG_LAST) { last_seen = 1; eos_state = 1; step("LAST buffer"); break; }\n')
sub('        if (r == -2) last_seen = 1;    // EPIPE: drained\n',
    '        if (r == -2) { last_seen = 1; eos_state = 1; }    // EPIPE: drained\n'
    '        if (r == -3) { last_seen = 1; if (stop_sent) eos_state = 2; else errors++; }\n'
    '        if (stop_sent && !last_seen && now_s() - last_progress > 3.0 && !pace) { step("no LAST within 3 s after STOP"); eos_state = 2; last_seen = 1; }\n')
sub('    int pass = !errors && !stop_req && nal_frames == (unsigned)frames && idr >= 1 && sps >= 1 && pps >= 1;\n',
    '    int pass = !errors && !stop_req && nal_frames == (unsigned)frames && idr >= 1 && sps >= 1 && pps >= 1;\n'
    '    const char *eos_s = eos_state == 1 ? "ok" : eos_state == 2 ? "error" : "none";\n')
sub('"\\"cpu_s\\":%.3f,\\"cpu_pct_of_one_core\\":%.1f,\\"errors\\":%d,\\"output\\":\\"%s\\",\\"pass\\":%s}\\n",',
    '"\\"cpu_s\\":%.3f,\\"cpu_pct_of_one_core\\":%.1f,\\"errors\\":%d,\\"eos\\":\\"%s\\",\\"output\\":\\"%s\\",\\"pass\\":%s}\\n",')
sub('errors, outpath, pass ? "true" : "false");', 'errors, eos_s, outpath, pass ? "true" : "false");')
open(p, 'w').write(s); print('drain edits applied')
# (applied by hand afterwards, see venus-enc-bench.c: poll timeout after STOP -> eos error, not a run error)
