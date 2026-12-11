#!/usr/bin/env python3
"""Check this chip's CPRh voltages from the phone log (dmesg / a6l-cpufreq.log after MODE=load).
usage: check-cpr-log.py LOG
 * recovers the 10 init-voltage fuse values from the "A6L_CPR fuse open-loop <uV> uV (fuse cprN_init_voltageM)" lines,
 * recomputes every corner with the msm-4.4 cprh-kbss formula (a6l_cpr_openloop.corners()),
 * compares with the module's "A6L_CPR tN corner K: ... fused_oloop= applied= floor= ceiling=" lines,
 * checks applied voltage inside the stock per-corner [floor, ceiling], lists CLAMPED corners.
Prints a per-corner table. Exit 0 = A6L_CPR_LOG_MATCH, 1 = mismatch/out of range."""
import importlib.util, re, sys
from pathlib import Path
R = Path(__file__).resolve().parents[4]
spec = importlib.util.spec_from_file_location('ol', R / 'device/hisense/a6l/kernel/cpr-sdm660/a6l_cpr_openloop.py')
ol = importlib.util.module_from_spec(spec); argv = sys.argv; sys.argv = ['x']; spec.loader.exec_module(ol); sys.argv = argv
txt = Path(sys.argv[1]).read_text(errors='replace')
fuse = {}
for m in re.finditer(r'A6L_CPR fuse open-loop (-?\d+) uV (?:outside \[\d+, \d+\] )?\(fuse cpr(\d)_init_voltage(\d)\)', txt):
    fuse[(int(m.group(2)), int(m.group(3)) - 1)] = int(m.group(1))
corners = {}
for m in re.finditer(r'A6L_CPR t(\d) corner (\d+): (\d+) Hz fc(\d) fused_oloop=(\d+) applied=(\d+) floor=(\d+) ceiling=(\d+)(.*)', txt):
    t, k = int(m.group(1)), int(m.group(2))
    corners[(t, k)] = dict(hz=int(m.group(3)), fc=int(m.group(4)), fused=int(m.group(5)), applied=int(m.group(6)),
                           floor=int(m.group(7)), ceil=int(m.group(8)), clamped='CLAMPED' in m.group(9))
sb = re.search(r'A6L_CPR speed_bin=(\d+) fusing_rev=(\d+) closed_loop=(\d) oloop_ceiling=(\d)', txt)
if len(fuse) != 10 or not corners:
    print(f'not enough A6L_CPR lines (fuse {len(fuse)}/10, corners {len(corners)})'); sys.exit(1)
print(f'speed bin {sb.group(1)}, fusing rev {sb.group(2)}, closed loop {sb.group(3)}, ceiling mode {sb.group(4)}' if sb else 'no speed bin line')
init = [[0] * 5 for _ in range(2)]
ok = True
for (ci, fc), uv in sorted(fuse.items()):
    d = uv - ol.REF[ci][fc] - ol.OADJ[ci][fc]
    st = round(d / 10000)
    if abs(d - st * 10000) > 4000 or abs(st) > 31:
        print(f'  fuse cpr{ci} fc{fc+1}: {uv} uV is not ref+adj+n*10mV (+4 mV rounding) -> decode suspect'); ok = False
    if abs(st) > 10:
        print(f'  WARN fuse cpr{ci} fc{fc+1}: {st:+d} steps ({st*10:+d} mV from ref) is unusually large: check the decode before fused mode')
    init[ci][fc] = (32 | -st) if st < 0 else st
    print(f'  {("pwrcl","perfcl")[ci]} fuse corner {fc+1} ({ol.FC_NAMES[ci][fc]}): fused {uv} uV = ref {ol.REF[ci][fc]} '
          f'{ol.OADJ[ci][fc]:+d} adj {st:+d} x 10 mV')
ds = ol.corners(init)
print(f"{'cluster':7} {'corner':>6} {'MHz':>7} {'stock-formula':>13} {'module fused':>12} {'applied':>8} {'floor':>7} {'ceiling':>8}  flags")
for (t, k), c in sorted(corners.items()):
    cl = ('pwrcl', 'perfcl')[t]
    exp = ds[cl][1][k - 1][1] if k - 1 < len(ds[cl][1]) else None
    flags = []
    if exp is None or abs(c['fused'] - exp) > 4000:
        flags.append(f'MISMATCH(stock {exp})'); ok = False
    if not (c['floor'] <= c['applied'] <= c['ceil']):
        flags.append('OUT-OF-RANGE'); ok = False
    if c['clamped']:
        flags.append('CLAMPED-like-stock')
    if c['floor'] != ol.CL[cl]['floor'][k - 1] and c['floor'] < ol.CL[cl]['floor'][k - 1]:
        flags.append('FLOOR<stock'); ok = False
    if c['ceil'] > ol.CL[cl]['ceil'][k - 1]:
        flags.append('CEIL>stock'); ok = False
    print(f"{cl:7} {k:6} {c['hz']/1e6:7.1f} {exp if exp is not None else '-':>13} {c['fused']:12} {c['applied']:8} "
          f"{c['floor']:7} {c['ceil']:8}  {' '.join(flags)}")
print('A6L_CPR_LOG_MATCH' if ok else 'A6L_CPR_LOG_MISMATCH')
sys.exit(0 if ok else 1)
