#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""
Tests of tools/extract_stock_tuning.py and of the lens shading chain on real tables.

Part 1 needs nothing but Python: the parser reads a library image this test builds itself (known values at the
documented offsets). The other parts run when their inputs are there (the stock libraries and the generated tables
are not in the repository) and say "skipped" otherwise:
  --vendor-lib DIR --hand-read FILE   values read by hand (od) from the stock libraries vs the parser
  --tables DIR                        the generated <tuning>_stock.yaml files vs the parser
  --imx362-header FILE                Qualcomm's reference parameter header of another sensor (labelled fields)
                                      vs the parser on that sensor's stock library: proves offsets and field order
  --kernel-test BIN --lsc-test BIN    the real meshes through the libcamera arithmetic (a6l_lsc.h) and the kernel
                                      resampling (camss-vfe-4-8-isp-lsc.h), against a floating-point reference
"""

import argparse
import math
import os
import re
import struct
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import extract_stock_tuning as x  # noqa: E402

failures = 0
checks = 0


def check(name, ok, detail=''):
	global failures, checks
	checks += 1
	if not ok:
		failures += 1
		print('FAIL %s %s' % (name, detail))


def close(a, b, tol):
	return abs(a - b) <= tol


# ---- part 1: a library image made here ----

def fake_elf(data):
	"""32-bit little-endian ELF with .data at file offset 0x100 and a section table behind it."""
	strtab = b'\0.data\0.shstrtab\0'
	data_off = 0x100
	str_off = data_off + len(data)
	sh_off = (str_off + len(strtab) + 3) & ~3
	hdr = b'\x7fELF\x01\x01\x01' + b'\0' * 9
	hdr += struct.pack('<HHIIIIIHHHHHH', 3, 40, 1, 0, 0, sh_off, 0, 52, 0, 0, 40, 3, 2)
	sections = struct.pack('<10I', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0)
	sections += struct.pack('<10I', 1, 1, 3, 0x5000, data_off, len(data), 0, 0, 4, 0)
	sections += struct.pack('<10I', 7, 3, 0, 0, str_off, len(strtab), 0, 0, 1, 0)
	blob = hdr.ljust(data_off, b'\0') + data + strtab
	return blob.ljust(sh_off, b'\0') + sections


def fake_value(k, c, i):
	return 1.0 + k * 0.5 + c * 0.1 + i * 0.0005


def fake_common(version=0x0310, size_word=221):
	body = bytearray(x.OFF_MESHES + 14 * x.MESH_BYTES + 64)
	struct.pack_into('<H', body, 0, version)
	struct.pack_into('<6i', body, x.OFF_ROLLOFF, 2550, 2400, 3300, 2950, 4500, 6500)
	for k in range(14):
		off = x.OFF_MESHES + k * x.MESH_BYTES
		struct.pack_into('<H', body, off, size_word)
		for c in range(4):
			vals = [1.0 if k in (1, 5) else fake_value(k, c, i) for i in range(221)]
			struct.pack_into('<221f', body, off + 4 + c * 884, *vals)
	return fake_elf(b'\x11\x22\x33\x44' + bytes(body))


def fake_isp(method=1, gain=(6.5, 9.25), lux=(300, 340)):
	body = bytearray(0x100)
	struct.pack_into('<H', body, 0, 0x0310)
	struct.pack_into('<2i', body, 0x2c, 1, 1)
	body[0x34] = method
	struct.pack_into('<2f2i', body, 0x38, gain[0], gain[1], lux[0], lux[1])
	return fake_elf(b'\0\0\0\0' + bytes(body))


def test_synthetic(tmp):
	c = x.parse_common(fake_common())
	check('synthetic CCT trigger', c['cct_trigger'] == {'h': [2550, 2400], 'a': [3300, 2950], 'd65': [4500, 6500]})
	for k, name in enumerate(x.MESH_NAMES):
		for ci, ch in enumerate(x.CHANNELS):
			for i in (0, 16, 110, 220):
				want = 1.0 if k in (1, 5) else fake_value(k, ci, i)
				check('synthetic %s.%s[%d]' % (name, ch, i), close(c['mesh'][name][ch][i], want, 1e-6))
	check('synthetic flat mesh detected', x.is_flat(c['mesh']['normal_a']) and not x.is_flat(c['mesh']['normal_tl84']))
	i = x.parse_isp(fake_isp())['rolloff']
	check('synthetic rolloff control', (i['enable'], i['control_enable'], i['control_gain'], i['lux_start'], i['lux_end']) ==
	      (1, 1, 1, 300, 340) and close(i['gain_start'], 6.5, 1e-6) and close(i['gain_end'], 9.25, 1e-6))
	for name, blob in (('wrong version', fake_common(version=0x0309)), ('wrong size word', fake_common(size_word=130)),
			   ('not an ELF', b'MZ' + bytes(4000))):
		try:
			x.parse_common(blob)
			check('synthetic %s rejected' % name, False)
		except x.TuningError:
			check('synthetic %s rejected' % name, True)
	try:
		x.parse_isp(fake_isp(gain=(9.0, 2.0)))
		check('synthetic unordered trigger rejected', False)
	except x.TuningError:
		check('synthetic unordered trigger rejected', True)
	# corner over centre of a mesh that is 1.0 with 3.0 in the four corners
	vals = [1.0] * 221
	for p in (0, 16, 204, 220):
		vals[p] = 3.0
	check('corner ratio', close(x.corner_ratio(vals), 3.0, 1e-9))
	# the written file read back
	path = os.path.join(tmp, 'synthetic_stock.yaml')
	written = x.write_tables(path, 'synthetic', {'common': ('a.so', '00'), 'isp': ('b.so', '11')}, c,
				 x.parse_isp(fake_isp()))
	check('synthetic meshes written', written == [n for k, n in enumerate(x.MESH_NAMES[:8]) if k not in (1, 5)])
	y = read_tables(path)
	check('synthetic file mesh', close(y['meshes']['lowlight_d65']['gb'][110], fake_value(6, 2, 110), 5.1e-5))
	check('synthetic file control', y['control_gain'] == 1 and close(y['gain_start'], 6.5, 1e-4))


# ---- an independent reader of the generated files (not libcamera's, not the writer's) ----

def read_tables(path):
	text = open(path).read()
	out = {'meshes': {}}
	m = re.search(r'lowlight: \{ control_enable: (\d+), control_gain: (\d+), gain_start: ([\d.]+), gain_end: ([\d.]+)', text)
	out['control_enable'], out['control_gain'] = int(m.group(1)), int(m.group(2))
	out['gain_start'], out['gain_end'] = float(m.group(3)), float(m.group(4))
	for name, body in re.findall(r'^    (\w+):\n((?:      .*\n|        .*\n)+)', text, re.M):
		out['meshes'][name] = {}
		for ch, vals in re.findall(r'^      (\w+): \[\n((?:        .*\n)+)      \]', body, re.M):
			out['meshes'][name][ch] = [float(v) for v in vals.replace('\n', ' ').split(',')]
	return out


# ---- floating-point reference of the hardware-grid resampling (the method, written again in Python) ----

def ref_grid(cw, ch):
	w, h, level, nx, ny = cw // 2, ch // 2, 4, 16, 12
	while True:
		if level > 0:
			level -= 1
		elif nx > 8:
			nx, ny, level = nx - 4, ny - 3, 3
		else:
			return None
		sgh = -(-(-(-w // nx)) // (1 << level))
		sgv = -(-(-(-h // ny)) // (1 << level))
		gh, gv = sgh << level, sgv << level
		dh, dv = gh * nx - w, gv * ny - h
		if not (sgh < 9 or sgv < 9 or dh >= gh or dv >= gv or gh - (dh + 1) // 2 < 18 or gv - (dv + 1) // 2 < 9 or
			sgh - (((dh + 1) // 2) % sgh) < 9):
			return level, sgh, sgv, (dh + 1) // 2, (dv + 1) // 2, nx, ny


def ref_resample(mesh, cw, ch):
	level, sgh, sgv, dh, dv, nx, ny = ref_grid(cw, ch)
	W, H = 17, 13

	def e(xx, yy):
		if 1 <= xx <= W and 1 <= yy <= H:
			return mesh[(yy - 1) * W + xx - 1]
		if 1 <= yy <= H:
			return 2 * e(1, yy) - e(2, yy) if xx == 0 else 2 * e(W, yy) - e(W - 1, yy)
		if 1 <= xx <= W:
			return 2 * e(xx, 1) - e(xx, 2) if yy == 0 else 2 * e(xx, H) - e(xx, H - 1)
		return 2 * e(W if xx else 1, H if yy else 1) - e(W - 1 if xx else 2, H - 1 if yy else 2)

	def spline(p, t):
		return 0.5 * (2 * p[1] + (p[2] - p[0]) * t + (2 * p[0] - 5 * p[1] + 4 * p[2] - p[3]) * t * t +
			      (3 * p[1] - p[0] - 3 * p[2] + p[3]) * t ** 3)

	out = []
	for i in range(ny + 1):
		for j in range(nx + 1):
			tx = (j * (sgh << level) - dh) / ((cw // 2 - 1) / 16.0) + 1
			ty = (i * (sgv << level) - dv) / ((ch // 2 - 1) / 12.0) + 1
			ix, iy = int(math.floor(tx)), int(math.floor(ty))
			fx, fy = tx - ix, ty - iy
			if i in (0, ny) or j in (0, nx):
				v = (1 - fy) * ((1 - fx) * e(ix, iy) + fx * e(ix + 1, iy)) + fy * ((1 - fx) * e(ix, iy + 1) + fx * e(ix + 1, iy + 1))
			else:
				v = spline([spline([e(ix - 1 + a, iy - 1 + b) for a in range(4)], fx) for b in range(4)], fy)
			out.append(int(math.floor(min(max(v, 1.0), 7.9) * 1024 + 0.5)))
	return (level, sgh, sgv, dh, dv, nx, ny), out


def main():
	ap = argparse.ArgumentParser()
	ap.add_argument('--tmp', required=True)
	ap.add_argument('--vendor-lib')
	ap.add_argument('--hand-read')
	ap.add_argument('--tables')
	ap.add_argument('--imx362-header')
	ap.add_argument('--kernel-test')
	ap.add_argument('--lsc-test')
	a = ap.parse_args()

	test_synthetic(a.tmp)
	print('  parser on a synthetic library: %d checks' % checks)

	have_libs = a.vendor_lib and os.path.isdir(a.vendor_lib)
	parsed = {}
	if have_libs:
		for tuning, (stem, isp) in x.A6L_CAMERAS.items():
			names = ('libchromatix_%s_common.so' % stem, 'libchromatix_%s_%s.so' % (stem, isp))
			parsed[tuning] = (x.parse_common(open(os.path.join(a.vendor_lib, names[0]), 'rb').read()),
					  x.parse_isp(open(os.path.join(a.vendor_lib, names[1]), 'rb').read()), names)

	# values read by hand
	if have_libs and a.hand_read and os.path.exists(a.hand_read):
		n = 0
		by_file = {}
		for tuning, (c, i, names) in parsed.items():
			by_file[names[0]] = c
			by_file[names[1]] = i
		for line in open(a.hand_read):
			if line.startswith('#') or not line.strip():
				continue
			fname, what, _off, val = line.split()
			p = by_file[fname]
			m = re.match(r'(\w+)\.(\w+)\[(\d+)\]', what)
			if m:
				got = p['mesh'][m.group(1)][m.group(2)][int(m.group(3))]
			elif what.startswith('rolloff.'):
				got = p['rolloff'][what.split('.')[1]]
			else:
				continue	# version and size word: the parser refuses the file when they differ
			check('hand-read %s %s' % (fname, what), close(got, float(val), 2e-6 * max(1.0, abs(got))), '%r vs %s' % (got, val))
			n += 1
		print('  values read by hand with od: %d compared' % n)
	else:
		print('  values read by hand: skipped (no stock libraries or no hand-read file)')

	# generated files
	tables = {}
	if have_libs and a.tables and os.path.isdir(a.tables):
		n = 0
		for tuning, (c, i, names) in parsed.items():
			y = read_tables(os.path.join(a.tables, '%s_stock.yaml' % tuning))
			tables[tuning] = y
			check('%s file control' % tuning, y['control_gain'] == i['rolloff']['control_gain'] and
			      close(y['gain_start'], i['rolloff']['gain_start'], 1e-4))
			want = [nm for nm in x.MESH_NAMES[:8] if not x.is_flat(c['mesh'][nm])]
			check('%s file meshes %s' % (tuning, want), sorted(y['meshes']) == sorted(want))
			for nm in want:
				for ch in x.CHANNELS:
					ok = len(y['meshes'][nm][ch]) == 221 and all(close(u, v, 5.1e-5) for u, v in zip(y['meshes'][nm][ch], c['mesh'][nm][ch]))
					check('%s file %s.%s' % (tuning, nm, ch), ok)
					n += 221
		print('  generated table files: %d values equal to the parser within 0.00005' % n)
	else:
		print('  generated table files: skipped')

	# reference header of another sensor
	lib362 = os.path.join(a.vendor_lib or '', 'libchromatix_imx362_common.so')
	if a.imx362_header and os.path.exists(a.imx362_header) and os.path.exists(lib362):
		text = open(a.imx362_header, errors='replace').read()
		text = text[text.index('/* Lens Rolloff */'):]
		ints = [int(v) for v in re.findall(r'(\d+), /\* (?:Start|End) \*/', text)[:6]]
		groups = re.findall(r'/\* (R|GR|GB|B) Gain \*/\s*\{([^}]*)\}', text)[:56]
		c = x.parse_common(open(lib362, 'rb').read())
		t = c['cct_trigger']
		check('imx362 CCT trigger order H, A, D65', ints == t['h'] + t['a'] + t['d65'], '%s' % ints)
		check('imx362 header has 14 x 4 gain tables', len(groups) == 56 and [g[0] for g in groups[:4]] == ['R', 'GR', 'GB', 'B'])
		worst, n = 0.0, 0
		for gi, (label, body) in enumerate(groups):
			vals = [float(v.rstrip('f')) for v in re.findall(r'[-\d.]+f?', body) if re.search(r'\d', v)]
			got = c['mesh'][x.MESH_NAMES[gi // 4]][x.CHANNELS[gi % 4]]
			if len(vals) != 221:
				check('imx362 table %d length' % gi, False, str(len(vals)))
				continue
			worst = max(worst, max(abs(u - v) / max(abs(v), 1.0) for u, v in zip(got, vals)))
			n += 221
		check('imx362 library equals its reference header', n == 56 * 221 and worst < 2e-6, 'worst %g over %d' % (worst, n))
		print('  reference header cross-check (imx362): %d gains in 56 tables, worst relative difference %.1e' % (n, worst))
	else:
		print('  reference header cross-check: skipped')

	# the real meshes through both arithmetic stages
	if tables and a.kernel_test and a.lsc_test:
		for tuning, y in tables.items():
			order = lambda nm: [v for ch in x.CHANNELS for v in y['meshes'][nm][ch]]
			normal, low = order('normal_tl84'), order('lowlight_tl84')
			text = ' '.join('%.4f' % v for v in normal + low)
			for level, strength in ((8, 100), (3, 100), (8, 60)):
				r = subprocess.run([a.lsc_test, 'mesh', str(level), str(strength)], input=text, capture_output=True, text=True)
				lines = r.stdout.split('\n')
				ctl = [int(v) for v in lines[0].split()]
				wn = level / 8.0
				want = [min(max(int(math.floor((1 + (max(n * wn + l * (1 - wn), 1.0) - 1) * strength / 100.0) * 4096 + 0.5)), 4096), 32767)
					for n, l in zip(normal, low)]
				check('%s control mesh level %d strength %d' % (tuning, level, strength),
				      len(ctl) == 884 and max(abs(u - v) for u, v in zip(ctl, want)) <= 1)
				before = sum(1.0 / max(n, 1.0) for n in normal[221:663])
				after = sum(c / 4096.0 / max(n, 1.0) for c, n in zip(ctl[221:663], normal[221:663]))
				fg = float(lines[1])
				check('%s frame gain level %d strength %d' % (tuning, level, strength), close(fg, after / before, 2e-4), '%g' % fg)
				if (level, strength) != (8, 100):
					continue
				centre_g = sum(normal[221 + yy * 17 + xx] + normal[442 + yy * 17 + xx] for yy in (5, 6, 7) for xx in (7, 8, 9)) / 18.0
				for (cw, ch) in ((2880, 2156), (3264, 2448), (1920, 1080)):
					r = subprocess.run([a.kernel_test, 'resample', str(cw), str(ch)], input=' '.join(str(v) for v in ctl),
							   capture_output=True, text=True)
					kl = r.stdout.strip().split('\n')
					worst = 0
					for c4 in range(4):
						grid, ref = ref_resample([v / 4096.0 for v in ctl[c4 * 221:(c4 + 1) * 221]], cw, ch)
						got = [int(v) for v in kl[1 + c4].split()]
						check('%s %dx%d grid' % (tuning, cw, ch), tuple(int(v) for v in kl[0].split()) == grid)
						worst = max(worst, max(abs(u - v) for u, v in zip(got, ref)))
					check('%s %dx%d kernel tables within 1/1024 of the reference' % (tuning, cw, ch), worst <= 1, 'worst %d' % worst)
					if (cw, ch) == (2880, 2156):
						hw_r = [int(v) for v in kl[1].split()]
						hw_g = [int(v) for v in kl[2].split()]
						corner = lambda t: (t[0] + t[16] + t[204] + t[220]) / 4.0
						mid = lambda t: sum(t[yy * 17 + xx] for yy in (5, 6, 7) for xx in (7, 8, 9)) / 9.0
						print('  %s: frame gain %.3f (= %.3f x centre gain %.3f); hardware tables at 2880x2156: corner/centre R %.3f Gr %.3f, corner R %.3f, max difference to the reference %d/1024' %
						      (tuning, fg, fg / centre_g, centre_g, corner(hw_r) / mid(hw_r), corner(hw_g) / mid(hw_g), corner(hw_r) / 1024.0, worst))
	else:
		print('  real meshes through the arithmetic: skipped')

	print('%s: extract %d checks, %d failed' % ('FAILED' if failures else 'PASS', checks, failures))
	return 1 if failures else 0


if __name__ == '__main__':
	sys.exit(main())
