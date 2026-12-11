#!/usr/bin/env python3
"""Regenerate 0001-venus-hfi3-fill-missing-capabilities.patch with exact hunks: insert the fallback into a copy of
hfi_parser.c (from the r5 source) and diff. usage: mkpatch.py <orig hfi_parser.c> <out dir>"""
import sys, subprocess, pathlib
orig, out = sys.argv[1], pathlib.Path(sys.argv[2])
here = pathlib.Path(__file__).resolve().parent
p = here / '0001-venus-hfi3-fill-missing-capabilities.patch'
s = p.read_text()
hdr, rest = s.split('--- a/hfi_parser.c', 1)
fn, call, mode = [], [], None
for l in rest.split('\n'):
    if l.startswith('@@'):
        mode = 'fn' if mode is None else 'call'; continue
    if l.startswith('+') and not l.startswith('+++'):
        (fn if mode == 'fn' else call).append(l[1:])
src = open(orig).read()
anchor = 'u32 hfi_parser(struct venus_core *core, struct venus_inst *inst, void *buf,\n'
assert src.count(anchor) == 1
src2 = src.replace(anchor, '\n'.join(fn) + '\n' + anchor)
tail = '\tparser_fini(inst, codecs, domain);\n\n'
assert src2.count(tail) == 1
src2 = src2.replace(tail, tail + '\n'.join(call) + '\n')
out.mkdir(parents=True, exist_ok=True)
(out / 'a').mkdir(exist_ok=True); (out / 'b').mkdir(exist_ok=True)
(out / 'a/hfi_parser.c').write_text(src); (out / 'b/hfi_parser.c').write_text(src2)
d = subprocess.run(['diff', '-u', 'a/hfi_parser.c', 'b/hfi_parser.c'], cwd=out, capture_output=True, text=True).stdout
d = '\n'.join(l if not l.startswith(('--- ', '+++ ')) else l.split('\t')[0] for l in d.split('\n'))
p.write_text(hdr + d)
print('patch regenerated', len(d.splitlines()), 'lines')
