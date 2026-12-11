#!/usr/bin/env python3
"""Offline equivalence check: the a6l_cpr3.ko open-loop math (rev 2: cpr_read_fuse_uV + fuse-corner clamp,
cpr_interpolate with the max_volt_scale limit lifted, stock per-corner clamp, monotonic, 4 mV) versus the msm-4.4
cprh-kbss formula implemented in device/hisense/a6l/kernel/cpr-sdm660/a6l_cpr_openloop.py (corners()).
Random and edge-case fuse sets, both clusters, speed-bin 0/1 frequencies. Prints the worst difference per corner."""
import importlib.util, itertools, random, sys
from pathlib import Path
R = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location('ol', R / 'device/hisense/a6l/kernel/cpr-sdm660/a6l_cpr_openloop.py')
ol = importlib.util.module_from_spec(spec); sys.argv = ['x']; spec.loader.exec_module(ol)
STEP = 4000
# a6l_cpr3.ko per-fuse-corner limits (sdm660_thread_* fuse_corner_data min/max) and per-corner stock tables
FC_MIN = [[588000, 596000, 652000, 712000, 844000], [596000, 652000, 712000, 784000, 844000]]
FC_MAX = [[724000, 724000, 788000, 868000, 1068000], [724000, 788000, 868000, 988000, 1068000]]


def rup(v): return -(-v // STEP) * STEP


def module(init_raw, cl):
    ci = 0 if cl == 'pwrcl' else 1
    c = ol.CL[cl]
    fuse_uv, fuse_maxf = [], []
    for fc in range(5):
        uv = rup(ol.REF[ci][fc] + ol.signmag(init_raw[ci][fc], 6) * 10000 + ol.OADJ[ci][fc])
        # rev 2b: SDM660 keeps the raw fused fuse-corner voltage (no fuse-corner clamp)
        if fc and uv < fuse_uv[-1]:
            uv = fuse_uv[-1]                          # cpr_fuse_corner_init: monotonic fuse corners
        fuse_uv.append(uv); fuse_maxf.append(c['freq'][c['fmax'][fc] - 1])
    out, prev = [], None
    for k, f in enumerate(c['freq']):
        fc = next(i for i, fm in enumerate(c['fmax']) if k + 1 <= fm)
        uv = fuse_uv[fc]
        if fc:
            fh, fl, uh, ul = fuse_maxf[fc], fuse_maxf[fc - 1], fuse_uv[fc], fuse_uv[fc - 1]
            if not (fh <= fl or uh <= ul or fh <= f):
                uv = rup(uh - (fh - f) * (uh - ul) // (fh - fl))
        uv = min(max(uv, c['floor'][k]), c['ceil'][k])
        if prev is not None and uv < prev:
            uv = prev
        out.append(uv); prev = uv
    return out


worst = {}
random.seed(1)
cases = [[[random.randrange(64) for _ in range(5)] for _ in range(2)] for _ in range(20000)]
cases += [[[v] * 5, [v] * 5] for v in (0, 31, 32, 63, 0x1f, 0x3f)]
def plausible(init):
    """fuse sets a real part can carry: every fused fuse-corner voltage inside its stock limits and non-decreasing
    (the stock kernel itself rejects/clamps other sets; the module flags them as CLAMPED)"""
    for ci in range(2):
        prev = 0
        for fc in range(5):
            v = ol.REF[ci][fc] + ol.signmag(init[ci][fc], 6) * 10000 + ol.OADJ[ci][fc]
            if not (FC_MIN[ci][fc] <= v <= FC_MAX[ci][fc]) or v < prev:
                return False
            prev = v
    return True


def enc(steps): return (32 | -steps) if steps < 0 else steps


def gen_cluster(ci):
    while True:
        out, prev = [], 0
        for fc in range(5):
            base = ol.REF[ci][fc] + ol.OADJ[ci][fc]
            lo = -(-(max(FC_MIN[ci][fc], prev) - base) // 10000); hi = (FC_MAX[ci][fc] - base) // 10000
            if lo > hi:
                break
            st = random.randint(lo, hi); out.append(enc(st)); prev = base + st * 10000
        else:
            return out


cases = [x for x in cases if plausible(x)]
random.seed(2)
while len(cases) < 20000:
    cases.append([gen_cluster(0), gen_cluster(1)])
assert all(plausible(x) for x in cases)
def mono(x):
    return all(ol.REF[ci][fc] + ol.signmag(x[ci][fc], 6) * 10000 + ol.OADJ[ci][fc] >=
               ol.REF[ci][fc - 1] + ol.signmag(x[ci][fc - 1], 6) * 10000 + ol.OADJ[ci][fc - 1]
               for ci in range(2) for fc in range(1, 5))
random.seed(3)
extra = 0
while extra < 20000:
    x = [[random.randrange(64) for _ in range(5)] for _ in range(2)]
    if mono(x):
        cases.append(x); extra += 1
print('fuse sets (20000 plausible + 20000 any monotonic incl. out-of-range):', len(cases))
bad = 0
for init in cases:
    ds = ol.corners(init)
    for ci, cl in enumerate(('pwrcl', 'perfcl')):
        mod = module(init, cl)
        for k, (f, v, flo, ceil, raw) in enumerate(ds[cl][1]):
            d = mod[k] - v
            key = (cl, k + 1)
            worst[key] = max(worst.get(key, 0), abs(d))
            if abs(d) > STEP:
                bad += 1
for (cl, k), d in sorted(worst.items()):
    print(f'{cl} corner {k}: max |module - stock| = {d} uV')
print('A6L_CPR_SIM ' + ('PASS (<= 4 mV everywhere)' if not bad else f'DIFF {bad} corner values differ by > 4 mV'))
