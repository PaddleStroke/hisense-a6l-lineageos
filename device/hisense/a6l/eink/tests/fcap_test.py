#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Fenced capture (review of 11 Dec 2026, docs/review-20261211/eink.md 5.2 step B): a6l_eink_mirror (host build, --dry)
against a stand-in for the system side (the protocol of eink_logic.h section 12 over a unix socket, copy transport:
pixels in a memfd whose descriptor travels with the FRAME header). What the phone adds and this cannot show: the real
compositor buffer, its fence, the hardware-buffer transport, SELinux.

usage: fcap_test.py MIRROR FRAMES_DIR WORKDIR      (FRAMES_DIR: gen_frames.py output, f0.raw = the front screen)"""
import os, socket, struct, subprocess, sys, threading, time
import numpy as np

MIRROR, FRAMES, WORK = sys.argv[1], sys.argv[2], sys.argv[3]
OW, OH = 720, 1440
MAGIC, VERSION, SIZE = 0x43463641, 1, 64
HELLO, READY, WANT, SAME, FRAME, DONE, ERROR = range(1, 8)
F_SECURE, F_COPY = 1, 2
FMT = struct.Struct("<IHH8I3Q")
checks = fails = 0
def check(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1; print("FAIL", what)
def enc(t, seq=0, flags=0, w=0, h=0, stride=0, fmt=0, rot=0, size=0, tq=0, tf=0, ts=0):
    return FMT.pack(MAGIC, VERSION, t, seq, flags, w, h, stride, fmt, rot, size, tq, tf, ts)
def dec(b):
    f = FMT.unpack(b); assert f[0] == MAGIC and f[1] == VERSION, f
    return dict(type=f[2], seq=f[3], flags=f[4], w=f[5], h=f[6])
def luma(rgba, bgr=False):
    p = rgba.astype(np.uint32); r, g, b = (p[..., 2], p[..., 1], p[..., 0]) if bgr else (p[..., 0], p[..., 1], p[..., 2])
    return ((r * 77 + g * 150 + b * 29) >> 8).astype(np.uint8)
def picture(seed):
    """a page of thin strokes and coloured blocks, 720x1440 RGBA, random alpha (ignored by the mirror)"""
    rng = np.random.default_rng(seed); img = np.full((OH, OW, 4), 250, np.uint8)
    for _ in range(300):
        y, x = int(rng.integers(0, OH - 2)), int(rng.integers(0, OW - 40))
        img[y, x:x + int(rng.integers(1, 40)), :3] = rng.integers(0, 256, 3)
    for _ in range(40):
        y, x = int(rng.integers(0, OH - 60)), int(rng.integers(0, OW - 60))
        img[y:y + 50, x:x + 50, :3] = rng.integers(0, 256, 3)
    img[..., 3] = rng.integers(0, 256, (OH, OW)); return img

class Server(threading.Thread):
    """behaviour: ok | silent (accepts, never answers) | garbage (answers WANT with noise) | wrongsize | hb (FRAME
    without the copy flag) | die (closes after the first FRAME was released) | nohello (refuses HELLO with ERROR)"""
    def __init__(self, path, behaviour="ok", stride_pad=0, bgr=False):
        super().__init__(daemon=True)
        self.path, self.behaviour, self.pad, self.bgr = path, behaviour, stride_pad, bgr
        self.lock = threading.Lock(); self.seq = 0; self.pix = None; self.log = []; self.hellos = []; self.connections = 0
        self.violations = []; self.frames_sent = 0; self.same_sent = 0; self.died = 0; self.closed = False
        if os.path.exists(path): os.unlink(path)
        self.ls = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM); self.ls.bind(path); self.ls.listen(4)
        self.ls.settimeout(0.1)	# the accept loop must end before the socket is closed: a thread left in accept() would
        self.start()		# go on accepting on the descriptor number, which the next Server's socket reuses
    def show(self, rgba):
        with self.lock: self.pix = rgba; self.seq += 1
    def run(self):
        while not self.closed:
            try: c, _ = self.ls.accept()
            except socket.timeout: continue
            except OSError: return
            self.connections += 1; c.settimeout(None)
            try: self.serve(c)
            except (OSError, AssertionError, struct.error) as e: self.log.append("drop %r" % (e,))
            finally: c.close()
    def rd(self, c):
        b = b""
        while len(b) < SIZE:
            d = c.recv(SIZE - len(b))
            if not d: return None
            b += d
        return dec(b)
    def serve(self, c):
        m = self.rd(c)
        if m is None: return
        self.hellos.append(m)
        if m["type"] != HELLO: self.violations.append("first message %d" % m["type"]); return
        if self.behaviour == "nohello": c.sendall(enc(ERROR, flags=3)); return
        c.sendall(enc(READY, flags=m["flags"] & (F_COPY | F_SECURE), w=OW, h=OH, fmt=1))
        lent = None
        while True:
            m = self.rd(c)
            if m is None: return
            self.log.append((m["type"], m["seq"]))
            if m["type"] == WANT:
                if lent is not None: self.violations.append("WANT before DONE of %d" % lent)
                if self.behaviour == "silent":
                    while not self.closed: time.sleep(0.05)
                    return
                if self.behaviour == "garbage": c.sendall(os.urandom(SIZE)); continue
                with self.lock: seq, pix = self.seq, self.pix
                if pix is None or seq == m["seq"]:
                    c.sendall(enc(SAME, seq=seq if pix is not None else 0)); self.same_sent += 1; continue
                stride = OW * 4 + self.pad
                rows = np.zeros((OH, stride), np.uint8); rows[:, :OW * 4] = (pix[..., [2, 1, 0, 3]] if self.bgr else pix).reshape(OH, OW * 4)
                rows[:, OW * 4:] = 0xA5	# padding the mirror must not read as pixels
                data = rows.tobytes()
                w, h, flags = OW, OH, F_COPY
                if self.behaviour == "wrongsize": w, h = OH, OW
                if self.behaviour == "hb": flags = 0
                fd = os.memfd_create("fcap-test"); os.write(fd, data)
                now = time.monotonic_ns()
                hdr = enc(FRAME, seq=seq, flags=flags, w=w, h=h, stride=stride, fmt=2 if self.bgr else 1, rot=0, size=len(data), tq=now - 9000000, tf=now - 4000000, ts=now)
                socket.send_fds(c, [hdr], [fd]); os.close(fd); lent = seq; self.frames_sent += 1
            elif m["type"] == DONE:
                if lent != m["seq"]: self.violations.append("DONE %d while %r is lent" % (m["seq"], lent))
                lent = None
                if self.behaviour == "die": self.died += 1; return
            else:
                self.violations.append("unexpected type %d" % m["type"]); return
    def close(self):
        self.closed = True; self.join(3)
        try: self.ls.close()
        except OSError: pass

def run_mirror(name, args, seconds, until=None, env=None):
    out = os.path.join(WORK, "fcap-" + name); os.system("rm -rf '%s'" % out)
    log = open(out + ".log", "w")
    e = dict(os.environ); e.update(env or {})
    p = subprocess.Popen([MIRROR, "--dry", "--out", out, "--mode", "mirror", "--key-dev", "none", "--touch-dev", "none",
                          "--source", "file:" + os.path.join(FRAMES, "f0.raw"), "--tone", "0,255,100", "--interval", "50", "--fit", "stretch"] + args,	# the rc line gives --fit stretch too
                         stdout=log, stderr=subprocess.STDOUT, env=e)
    t0 = time.time()
    while time.time() - t0 < seconds and p.poll() is None:
        if until and until(out): break
        time.sleep(0.05)
    took = time.time() - t0
    p.terminate()
    try: p.wait(5)
    except subprocess.TimeoutExpired: p.kill()
    log.close()
    return out, open(out + ".log").read(), took
def pgms(out):
    r = []
    for i in range(1000):
        p = os.path.join(out, "f%d.pgm" % i)
        if not os.path.exists(p): break
        b = open(p, "rb").read()
        if len(b) < OW * OH + 15: break		# still being written
        r.append(np.frombuffer(b[-OW * OH:], np.uint8).reshape(OH, OW))
    return r
def has(out, want):
    return any(np.array_equal(g, want) for g in pgms(out))

sock = os.path.join(WORK, "fcap.sock")
A, B = picture(1), picture(2)
# 0. the reference: the existing path on the same source (what every fallback must show)
ref_out, ref_log, _ = run_mirror("ref", ["--no-props"], 4, lambda o: len(pgms(o)) >= 1)
ref = pgms(ref_out)
check(len(ref) >= 1, "reference run produced a picture")
check("fcap" not in ref_log, "default: no fenced-capture activity at all in the log")

# 1. default path with a server present: it is never contacted
s = Server(sock); s.show(A)
out, log, _ = run_mirror("default", ["--no-props", "--fcap-socket", sock], 3, lambda o: len(pgms(o)) >= 1)
check(s.connections == 0, "default (no --capture): the system side is never contacted (%d connections)" % s.connections)
check(len(pgms(out)) >= 1 and np.array_equal(pgms(out)[0], ref[0]), "default: the picture is the existing path's")

# 2. fenced: picture A, then B; padded stride; protocol in step
s.close(); s = Server(sock, stride_pad=64); s.show(A)
def step2(o):
    if has(o, luma(A)) and s.seq == 1: s.show(B)
    return has(o, luma(B))
out, log, _ = run_mirror("fenced", ["--no-props", "--capture", "fenced", "--fcap-socket", sock], 12, step2)
g = pgms(out)
check(len(g) >= 2 and np.array_equal(g[0], luma(A)), "fenced: the first picture sent to the panel is frame A, luma exact (%d pictures)" % len(g))
check(len(g) >= 2 and np.array_equal(g[-1], luma(B)), "fenced: the last picture sent is frame B, luma exact")
check(all(np.array_equal(x, luma(A)) or np.array_equal(x, luma(B)) for x in g), "fenced: nothing but A and B was ever sent (no fallback picture, no padding bytes)")
check(len(s.hellos) == 1 and s.hellos[0]["w"] == OW and s.hellos[0]["h"] == OH and s.hellos[0]["flags"] == F_COPY, "hello: 720x1440, copy transport, secure off (%r)" % s.hellos)
check(not s.violations, "protocol in step: %r" % s.violations)
check(s.frames_sent == 2 and s.same_sent >= 1, "two frames fetched, unchanged captures answered SAME (%d frames, %d same)" % (s.frames_sent, s.same_sent))
wants = [q for t, q in s.log if t == WANT]
check(wants[0] == 0 and set(wants) <= {0, 1, 2} and wants == sorted(wants), "WANT carries the last frame the mirror has (%r...)" % wants[:6])
check("fcap stages" in log and "existing capture is used" not in log, "stage times logged, no fallback")
check("request " in log and "fence " in log and "read " in log and "conversion " in log, "request, fence, read and conversion times are in the log")

# 3. BGRA byte order
s.close(); s = Server(sock, bgr=True); s.show(A)
out, log, _ = run_mirror("bgra", ["--no-props", "--capture", "fenced", "--fcap-socket", sock], 6, lambda o: len(pgms(o)) >= 1)
check(len(pgms(out)) >= 1 and np.array_equal(pgms(out)[0], luma(A)), "BGRA frame: same luma as the RGBA one")

# 4. tone curve and inversion apply to the fenced picture as to the existing one (same table: every luma maps to one value)
s.close(); s = Server(sock); ramp = np.zeros((OH, OW, 4), np.uint8); ramp[..., 0] = ramp[..., 1] = ramp[..., 2] = (np.arange(OW) * 255 // (OW - 1)).astype(np.uint8); s.show(ramp)
out, log, _ = run_mirror("tone", ["--no-props", "--capture", "fenced", "--fcap-socket", sock, "--tone", "24,232,150"], 6, lambda o: len(pgms(o)) >= 1)
g = pgms(out)
if g:
    row = g[0][0].astype(int); lum = luma(ramp)[0]
    lut = {}
    single = all(lut.setdefault(int(l), int(v)) == int(v) for l, v in zip(lum, row))
    check(single and np.all(g[0] == g[0][0]) and np.all(np.diff(row) >= 0) and row[0] == 0 and row[-1] == 255 and not np.array_equal(row, lum),
          "default tone curve applied to the fenced picture (monotonic, clipped ends, not the identity)")
else: check(False, "tone run produced a picture")

# 5. no server: the existing capture is used, the picture is the reference
s.close(); os.unlink(sock)
out, log, took = run_mirror("noserver", ["--no-props", "--capture", "fenced", "--fcap-socket", sock], 4, lambda o: len(pgms(o)) >= 1)
check(len(pgms(out)) >= 1 and np.array_equal(pgms(out)[0], ref[0]), "no system side: the existing capture's picture is shown")
check("no connection to the system side" in log and "next try in 1 s" in log, "no system side: said once in the log, with the retry delay")

# 6. bad peers: each must leave the mirror on the existing picture, and quickly
for beh, text in (("silent", "no reply"), ("garbage", "reply not understood"), ("wrongsize", "not the size asked for"), ("hb", "not the transport asked for"), ("nohello", "no connection to the system side")):
    s = Server(sock, behaviour=beh); s.show(A)
    out, log, took = run_mirror(beh, ["--no-props", "--capture", "fenced", "--fcap-socket", sock], 6, lambda o: len(pgms(o)) >= 1)
    g = pgms(out)
    check(len(g) >= 1 and np.array_equal(g[0], ref[0]), "%s peer: the existing capture's picture is shown" % beh)
    check(text in log, "%s peer: reason in the log (%s)" % (beh, text))
    check(took < 3.0, "%s peer: first picture within 3 s (%.1f s)" % (beh, took))
    check(not has(out, luma(A)), "%s peer: its picture never reached the panel" % beh)
    s.close(); os.unlink(sock)

# 7. the peer goes away after one frame, comes back: fallback in between, fenced again after the retry delay
s = Server(sock, behaviour="die"); s.show(A)
state = {"t": None}
def step7(o):
    if s.died and state["t"] is None: state["t"] = time.time(); s.behaviour = "ok"	# it closed the connection once
    if state["t"] and s.connections >= 2 and s.seq == 1: s.show(B)
    return has(o, luma(B))
out, log, _ = run_mirror("reconnect", ["--no-props", "--capture", "fenced", "--fcap-socket", sock], 15, step7)
g = pgms(out)
# (frame A itself may never be sent: the policy wants a second look at a new page, and by then the peer is gone)
check(len(g) >= 2 and np.array_equal(g[-1], luma(B)) and s.frames_sent >= 2, "peer lost and back: the fenced frame B is what the panel shows at the end (%d pictures)" % len(g))
check(all(np.array_equal(x, luma(A)) or np.array_equal(x, luma(B)) or np.array_equal(x, ref[0]) for x in g), "peer lost and back: only whole pictures (A, B or the existing capture's) were ever sent")
check(any(np.array_equal(x, ref[0]) for x in g), "peer lost: the existing capture's picture in between")
check(s.connections >= 2 and "next try in" in log, "the mirror reconnected by itself (%d connections)" % s.connections)
s.close(); os.unlink(sock)

# 8. compare: the panel is driven by the existing path only; the fenced frame is measured and written beside it
s = Server(sock); s.show(A)
out, log, _ = run_mirror("compare", ["--no-props", "--capture", "compare", "--fcap-socket", sock], 6, lambda o: os.path.exists(os.path.join(o, "fcap-compare-000.pgm")) and len(pgms(o)) >= 1)
time.sleep(0.2); g = pgms(out)
check(len(g) >= 1 and all(np.array_equal(x, ref[0]) for x in g), "compare: every picture sent to the panel is the existing path's")
line = [l for l in log.splitlines() if "fcap compare 0:" in l]
check(len(line) == 1 and "pixels differing" in line[0] and "existing" in line[0] and "fenced" in line[0], "compare: one line of numbers per fenced frame")
cp = os.path.join(out, "fcap-compare-000.pgm")
if os.path.exists(cp) and line:
    f = np.frombuffer(open(cp, "rb").read()[-OW * OH:], np.uint8).reshape(OH, OW)
    check(np.array_equal(f, luma(A)), "compare: the fenced picture written beside it is frame A")
    d = np.abs(f.astype(int) - ref[0].astype(int)); want = "pixels differing %d of %d" % (int((d > 0).sum()), OW * OH)
    check(want in line[0] and ("max %d," % d.max()) in line[0], "compare: the logged numbers are the real distance (%s)" % want)
else: check(False, "compare: picture and line present")
check(not s.violations and s.frames_sent == 1, "compare: protocol in step, the still frame fetched once (%r, %d)" % (s.violations, s.frames_sent))
s.close(); os.unlink(sock)

# 9. --fit letterbox: not rendered by the system side, so it is not asked
s = Server(sock); s.show(A)
out, log, _ = run_mirror("letterbox", ["--no-props", "--capture", "fenced", "--fcap-socket", sock, "--fit", "letterbox"], 3, lambda o: len(pgms(o)) >= 1)
check(s.connections == 0 and "only --fit stretch" in log and len(pgms(out)) >= 1, "letterbox fit: system side not contacted, said in the log, picture from the existing path")

# 10. live selection by property (as on the phone: debug.a6l.eink.capture), off -> fenced -> off
props = os.path.join(WORK, "fcap-props"); os.makedirs(props, exist_ok=True)
for k, v in (("persist.vendor.eink.mode", "mirror"), ("debug.a6l.eink.capture", "")):
    open(os.path.join(props, k), "w").write(v + "\n")
st = {"phase": 0}
def step10(o):
    n = len(pgms(o))
    if st["phase"] == 0 and n >= 1: open(os.path.join(props, "debug.a6l.eink.capture"), "w").write("fenced\n"); st["phase"] = 1
    if st["phase"] == 1 and has(o, luma(A)): open(os.path.join(props, "debug.a6l.eink.capture"), "w").write("drm\n"); st["phase"] = 2; st["n"] = n
    return st["phase"] == 2 and n > st["n"] and np.array_equal(pgms(o)[-1], ref[0])
out, log, _ = run_mirror("live", ["--fcap-socket", sock], 15, step10, env={"A6L_PROP_DIR": props})
g = pgms(out)
check(len(g) >= 3 and np.array_equal(g[0], ref[0]) and has(out, luma(A)) and np.array_equal(g[-1], ref[0]), "live property: existing -> fenced -> existing (%d pictures)" % len(g))
check("capture path: fenced (was drm)" in log and "capture path: drm (was fenced)" in log and "disconnected (capture path drm)" in log, "live property: each change logged, connection closed when switched off")
s.close()
print("FCAP_E2E_TEST %s checks=%d failures=%d" % ("FAIL" if fails else "PASS", checks, fails))
sys.exit(1 if fails else 0)
