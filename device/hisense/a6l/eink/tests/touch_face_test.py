#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""20 Nov 2026: the rear panel is forwarded only while the e-ink is the active face (vendor.dualux.state = eink*).
With "mirror on the e-ink while using the LCD" a6l_dualux keeps persist.vendor.eink.mode = mirror in LCD mode: the
picture is mirrored, but the fingers holding the phone must not reach the app shown on the LCD.
  run 1 (--touch-guard-ms 0, state lcd + mode mirror): a tap is not forwarded; after state = eink a contact already down
        stays ignored, a new one is forwarded; back to state = lcd a forwarded contact is lifted and nothing follows.
  run 2 (default guard, static page): after state = eink a new contact is held back until the guard ends (timeout).
  run 3 (no vendor.dualux.state at all = no a6l_dualux): forwarded as before.
a6l_eink_mirror --dry, host properties from a directory (A6L_PROP_DIR), rear touch through a FIFO.
usage: touch_face_test.py MIRROR_BINARY FRAMES_PATTERN STATIC_FRAME WORKDIR"""
import os, struct, subprocess, sys, time
EV_SYN, EV_ABS = 0, 3
ABS_MT_SLOT, ABS_MT_POSITION_X, ABS_MT_POSITION_Y, ABS_MT_TRACKING_ID = 0x2f, 0x35, 0x36, 0x39
def ev(t, c, v): return struct.pack("llHHi", 0, 0, t, c, v)
mirror, frames, static, w = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
fails = 0
def check(c, what):
    global fails
    print(("ok   " if c else "FAIL ") + what, flush=True); fails += 0 if c else 1
class Run:
    def __init__(self, tag, source, props, extra):
        self.P = os.path.join(w, "tf_%s_props" % tag); self.log = os.path.join(w, "tf_%s.log" % tag)
        tf_p = os.path.join(w, "tf_%s.touch" % tag)
        subprocess.run(["rm", "-rf", self.P, tf_p]); os.makedirs(self.P); os.mkfifo(tf_p)
        for k, v in props.items(): self.prop(k, v)
        self.p = subprocess.Popen([mirror, "--dry", "--source", "files:" + source, "--key-dev", "none", "--touch-dev", tf_p,
                                   "--touch-debug", *extra], stdout=open(self.log, "w"), stderr=subprocess.STDOUT,
                                  env=dict(os.environ, A6L_PROP_DIR=self.P))
        self.tf = os.open(tf_p, os.O_WRONLY); time.sleep(0.3)
    def prop(self, k, v):
        with open(os.path.join(self.P, k + ".tmp"), "w") as f: f.write(v + "\n")
        os.rename(os.path.join(self.P, k + ".tmp"), os.path.join(self.P, k))
    def text(self): return open(self.log).read()
    def mark(self): return len(self.text())
    def wait_for(self, s, timeout, start=0):
        end = time.time() + timeout
        while time.time() < end:
            if s in self.text()[start:]: return True
            time.sleep(0.02)
        return False
    def touch(self, slot, tid, x=None, y=None):
        b = ev(EV_ABS, ABS_MT_SLOT, slot) + (ev(EV_ABS, ABS_MT_TRACKING_ID, tid) if tid is not None else b"")
        if x is not None: b += ev(EV_ABS, ABS_MT_POSITION_X, x) + ev(EV_ABS, ABS_MT_POSITION_Y, y)
        os.write(self.tf, b + ev(EV_SYN, 0, 0))
    def tap(self, slot, tid):
        self.touch(slot, tid, 360, 720); time.sleep(0.1); self.touch(slot, -1); time.sleep(0.15)
    def downs(self, start):  # forwarded contacts (new tracking ids) after byte offset start
        return sum(1 for l in self.text()[start:].splitlines() if l.startswith("A6L_MIRROR TOUCH_OUT 3 57 ") and not l.endswith(" -1"))
    def lifts(self, start):
        return sum(1 for l in self.text()[start:].splitlines() if l == "A6L_MIRROR TOUCH_OUT 3 57 -1")
    def stop(self):
        self.p.terminate()
        try: self.p.wait(5)
        except subprocess.TimeoutExpired: self.p.kill(); self.p.wait(5)
        os.close(self.tf)
LCD = {"persist.vendor.eink.mode": "mirror", "vendor.dualux.state": "lcd", "sys.a6l.dualux.theme_sync": "1"}

r = Run("lcd", frames, LCD, ["--touch-guard-ms", "0"])
check(r.wait_for("mirror ON", 3) and r.wait_for("done (simulated)", 4), "run 1: LCD mode with the mirror on: the page is mirrored")
check("rear touch: not forwarded (mirror ON while the LCD is the active screen)" in r.text(), "run 1: mirror ON in LCD mode logged without forwarding")
m = r.mark(); r.tap(0, 1)
check(r.downs(m) == 0, "run 1: tap on the rear panel while the LCD is the active screen: not forwarded (%d)" % r.downs(m))
m = r.mark(); r.touch(0, 2, 500, 700); time.sleep(0.1)   # finger resting on the rear panel while the screen is switched
r.prop("vendor.dualux.state", "eink")
on = r.wait_for("rear touch: forwarded again (the e-ink is the active screen)", 2, m)
for k in range(6): r.touch(0, None, 500 - 30 * k, 700); time.sleep(0.02)
r.touch(0, -1); time.sleep(0.15)
check(on and r.downs(m) == 0, "run 1: state eink: forwarding starts, the contact already down stays ignored (%d)" % r.downs(m))
m = r.mark(); r.tap(0, 3)
check(r.downs(m) == 1, "run 1: new contact on the e-ink face: forwarded (%d)" % r.downs(m))
m = r.mark(); r.touch(0, 4, 360, 720); time.sleep(0.15)
r.prop("vendor.dualux.state", "lcd")
off = r.wait_for("rear touch: not forwarded (the LCD is the active screen)", 2, m); time.sleep(0.1)
check(off and r.downs(m) == 1 and r.lifts(m) == 1, "run 1: back to the LCD with a finger down: the forwarded contact is lifted (%d down, %d lift)" % (r.downs(m), r.lifts(m)))
m = r.mark(); r.touch(0, None, 300, 720); time.sleep(0.05); r.touch(0, -1); time.sleep(0.1); r.tap(1, 5)
check(r.downs(m) == 0, "run 1: LCD again: the held finger and a new tap are not forwarded (%d)" % r.downs(m))
m = r.mark(); r.prop("vendor.dualux.state", "eink-asleep"); r.wait_for("forwarded again", 2, m); r.prop("vendor.dualux.state", "eink"); time.sleep(0.3); r.tap(0, 6)
check(r.downs(m) == 1 and r.text()[m:].count("forwarded again") == 1, "run 1: eink-asleep -> eink is one face: forwarding started once, tap forwarded (%d)" % r.downs(m))
r.stop()

r = Run("guard", static, LCD, [])
check(r.wait_for("done (simulated)", 5), "run 2: static page shown in LCD mode")
time.sleep(1.2); m = r.mark(); r.prop("vendor.dualux.state", "eink")
on = r.wait_for("new contacts held until the e-ink shows its first page", 2, m); r.tap(0, 1)
check(on and r.downs(m) == 0, "run 2: contact right after the switch to the e-ink: held back by the round-10 guard (%d)" % r.downs(m))
time.sleep(2.2); r.tap(0, 2)
check(r.downs(m) == 1 and "rear touch: guard ended (timeout)" in r.text()[m:], "run 2: after the guard time: forwarded (%d)" % r.downs(m))
r.stop()

r = Run("nostate", frames, {"persist.vendor.eink.mode": "mirror", "sys.a6l.dualux.theme_sync": "1"}, ["--touch-guard-ms", "0"])
check(r.wait_for("done (simulated)", 5), "run 3: mirror on, no vendor.dualux.state (no a6l_dualux)")
m = r.mark(); r.tap(0, 1)
check(r.downs(m) == 1, "run 3: forwarded as before (%d)" % r.downs(m))
r.stop()
print("TOUCH_FACE_TEST %s" % ("FAIL" if fails else "PASS")); sys.exit(1 if fails else 0)
