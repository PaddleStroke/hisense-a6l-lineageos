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


def fake_isp_abf(noise_step=2, second_start=3.0):
	"""An ISP library image with an ABF 3.4 section of known values: region k (0..5), bin i -> noise k * 100 + i * step."""
	body = bytearray(x.OFF_ISP_ABF34 + 56 + x.ABF_SETS * x.ABF_SET_BYTES + 64)
	struct.pack_into('<H', body, 0, 0x0310)
	struct.pack_into('<2i', body, 0x2c, 1, 1)
	body[0x34] = 1
	struct.pack_into('<2f2i', body, 0x38, 6.5, 9.25, 300, 340)
	off = x.OFF_ISP_ABF34
	struct.pack_into('<4i', body, off, 1, 0, 1, 1)
	struct.pack_into('<2f2i', body, off + 16, 0.8, 0.9, 220, 230)
	struct.pack_into('<2f2i', body, off + 32, 8.0, 9.6, 380, 392)
	for k in range(x.ABF_SETS):
		o = off + 56 + k * x.ABF_SET_BYTES
		start = second_start if k == 1 else 1.5 + 4.0 * k
		struct.pack_into('<2f2i', body, o, start, start + 1.0, 250 + 20 * k, 260 + 20 * k)
		struct.pack_into('<5H2B', body, o + 0x10, 8, 8, 4, 4, 64, k, k + 1)
		struct.pack_into('<6H', body, o + 0x1c, 3, 2, 1, 3, 2, 1)
		struct.pack_into('<65I', body, o + 0x28, *[k * 100 + (i * noise_step if noise_step > 0 else 200 - i) for i in range(65)])
		struct.pack_into('<4H', body, o + 0x12c, 1, 2, 3, 4)
		struct.pack_into('<4f', body, o + 0x134, 0.1 * (k + 1), 0.11 * (k + 1), 0.12 * (k + 1), 0.13 * (k + 1))
		struct.pack_into('<2I', body, o + 0x144, 160, 224 + k)
		struct.pack_into('<f', body, o + 0x14c, 1.5 + 0.5 * k)
		struct.pack_into('<10I', body, o + 0x150, *[255 - k - i for i in range(10)])
	o = off + 56 + x.ABF_SETS * x.ABF_SET_BYTES
	struct.pack_into('<i5f2i', body, o, 1, 0.0, 0.25, 0.4444, 0.6944, 1.0, 2004, 1560)
	return fake_elf(b'\0\0\0\0' + bytes(body))


def fake_3a(swap=False):
	"""A 3A library image: structure 8 bytes into .data, 12 reference points from 0x30, limits behind them."""
	body = bytearray(0x200)
	struct.pack_into('<H', body, 0, 0x0310)
	rg = [0.40, 0.35, 0.72, 0.57, 0.52, 0.94, 0.46, 0.57, 0.49, 0.51, 0.72, 0.72]
	bg = [0.69, 0.81, 0.34, 0.42, 0.40, 0.21, 0.54, 0.42, 0.61, 0.47, 0.34, 0.34]
	if swap:
		rg[0], rg[2] = rg[2], rg[0]
	for i in range(12):
		struct.pack_into('<2f', body, x.OFF_3A_AWB_REF + 8 * i, rg[i], bg[i])
	struct.pack_into('<2i6f', body, x.OFF_3A_AWB_REF + 128, 270, 170, 0.5, 0.5, 0.5, 3.99, 3.99, 3.99)
	return fake_elf(b'\0' * 8 + bytes(body))


def expect_error(name, fn):
	try:
		fn()
		check(name, False)
	except (x.TuningError, struct.error):
		check(name, True)


def test_synthetic_abf_awb(tmp):
	a = x.parse_abf34(fake_isp_abf())
	check('synthetic abf flags', (a['enable'], a['sbpc_enable'], a['control_enable'], a['control_gain']) == (1, 0, 1, 1))
	check('synthetic abf hysteresis', close(a['hysteresis']['gain_end'], 0.9, 1e-6) and a['sbpc_hysteresis']['lux_end'] == 392)
	for k in (0, 3, 5):
		t = a['sets'][k]
		check('synthetic abf region %d' % k, close(t['gain_start'], 1.5 + 4.0 * k, 1e-6) and t['lux_end'] == 260 + 20 * k and
		      t['blk_matching'] == [k, k + 1] and t['noise_std'][64] == k * 100 + 128 and t['noise_std'][0] == k * 100 and
		      t['curve_offset'] == [1, 2, 3, 4] and close(t['strength_lo'][1], 0.11 * (k + 1), 1e-6) and
		      close(t['strength_hi'][0], 0.12 * (k + 1), 1e-6) and (t['anchor_lo'], t['anchor_hi']) == (160, 224 + k) and
		      close(t['edge_softness'], 1.5 + 0.5 * k, 1e-6) and t['base_table'][9] == 255 - k - 9)
	check('synthetic abf reserve', a['reserve']['centre'] == [2004, 1560] and close(a['reserve']['radial_anchor'][2], 0.4444, 1e-6))
	expect_error('synthetic falling noise table rejected', lambda: x.parse_abf34(fake_isp_abf(noise_step=-1)))
	expect_error('synthetic overlapping regions rejected', lambda: x.parse_abf34(fake_isp_abf(second_start=2.0)))
	expect_error('synthetic library without the section rejected', lambda: x.parse_abf34(fake_isp()))
	w = x.parse_awb(fake_3a())
	check('synthetic awb points', close(w['reference']['d65'][0], 0.40, 1e-6) and close(w['reference']['h'][1], 0.21, 1e-6) and
	      close(w['reference']['d50'][0], 0.46, 1e-6) and w['indoor_index'] == 270 and close(w['max_gains'][2], 3.99, 1e-6))
	expect_error('synthetic awb points out of order rejected', lambda: x.parse_awb(fake_3a(swap=True)))
	expect_error('synthetic 3A structure at the wrong place rejected', lambda: x.parse_awb(fake_isp()))
	path = os.path.join(tmp, 'synthetic2_stock.yaml')
	x.write_tables(path, 'synthetic2', {'common': ('a.so', '00')}, x.parse_common(fake_common()), x.parse_isp(fake_isp()), a, w)
	y = read_sections(path)
	check('synthetic file abf lists', y['abf']['gain_start'][5] == 21.5 and y['abf']['anchor_hi'] == [224 + k for k in range(6)] and
	      len(y['abf']['noise_std']) == 390 and y['abf']['noise_std'][65 * 4 + 7] == 414 and y['abf']['control_gain'] == 1)
	check('synthetic file awb lists', close(y['awb']['rg'][5], 0.94, 1e-4) and close(y['awb']['bg'][1], 0.81, 1e-4))
	check('synthetic file without the optional sections', 'abf' not in read_sections(os.path.join(tmp, 'synthetic_stock.yaml')))


def read_sections(path):
	"""Independent reader of the abf and awb sections: top-level key, then "  key: [numbers]" or "  key: number"."""
	out = {}
	sec = None
	text = open(path).read()
	text = re.sub(r'\[\n((?:    .*\n)+)  \]', lambda m: '[' + m.group(1).replace('\n', ' ') + ']', text)
	for line in text.split('\n'):
		m = re.match(r'^(\w+):\s*$', line)
		if m:
			sec = out.setdefault(m.group(1), {})
			continue
		if line and not line.startswith(' '):
			sec = None
		m = re.match(r'^  (\w+): \[([-\d., e]*)\]$', line)
		if m and sec is not None:
			sec[m.group(1)] = [float(v) for v in m.group(2).split(',') if v.strip()]
			continue
		m = re.match(r'^  (\w+): (-?[\d.]+)$', line)
		if m and sec is not None:
			sec[m.group(1)] = float(m.group(2))
	return out


def abf_flat(a):
	"""The section's numbers in the order of the reference header."""
	v = [a['enable'], a['sbpc_enable'], a['control_enable'], a['control_gain']]
	for key in ('hysteresis', 'sbpc_hysteresis'):
		v += [a[key]['gain_start'], a[key]['gain_end'], a[key]['lux_start'], a[key]['lux_end']]
	v += a['snapshot_hyst_flags']
	for t in a['sets']:
		v += [t['gain_start'], t['gain_end'], t['lux_start'], t['lux_end']] + t['bpc'] + t['blk_matching'] + t['distance_ker']
		v += t['noise_std'] + t['curve_offset'] + t['strength_lo'] + t['strength_hi'] + [t['anchor_lo'], t['anchor_hi'], t['edge_softness']]
		v += t['base_table']
	return v + [a['reserve']['cross_channel']] + a['reserve']['radial_anchor'] + a['reserve']['centre']


def ref_profile(a, gain):
	"""Stock's arithmetic in floating point (abf48.c): region, blend, table values, noise-preserve words."""
	sets = a['sets']
	idx, ratio = 5, 0.0
	for i in range(6):
		idx, ratio = i, 0.0
		if i == 5:
			break
		s, e = sets[i]['gain_start'], sets[i]['gain_end']
		if s <= gain < e:
			ratio = (gain - s) / (e - s)
		if gain < e:
			break
	p, q = sets[idx], sets[min(idx + 1, 5)]
	mix = lambda u, v: u + ratio * (v - u)
	soft = mix(p['edge_softness'], q['edge_softness'])
	val = []
	for i in range(65):
		prod = mix(p['noise_std'][i], q['noise_std'][i]) * soft
		val.append(min(int(math.floor(8192.0 / prod + 0.5)) if prod > 0 else 8192, 511))
	rnd = lambda f: int(math.floor(f + 0.5))
	lo_a, hi_a = rnd(mix(p['anchor_lo'], q['anchor_lo'])), rnd(mix(p['anchor_hi'], q['anchor_hi']))
	lo_a = min(lo_a, 1023)
	if hi_a == lo_a:
		hi_a += 1
	gap = min(hi_a - lo_a, 1023)
	words = [lo_a | gap << 16]
	for c in (0, 1):
		lo = min(rnd(256 * mix(p['strength_lo'][c], q['strength_lo'][c])), 256)
		hi = min(rnd(256 * mix(p['strength_hi'][c], q['strength_hi'][c])), 256)
		for sh in range(10, -1, -1):
			if ((hi - lo) << sh) // gap <= 256:
				words.append(lo | rnd(((hi - lo) << sh) / gap) << 12 | sh << 24)
				break
	return idx, ratio, val, words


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
	ap.add_argument('--imx362-isp-header')
	ap.add_argument('--abf-test')
	ap.add_argument('--awb-test')
	a = ap.parse_args()

	test_synthetic(a.tmp)
	test_synthetic_abf_awb(a.tmp)
	print('  parser on a synthetic library: %d checks' % checks)

	have_libs = a.vendor_lib and os.path.isdir(a.vendor_lib)
	parsed = {}
	if have_libs:
		for tuning, (stem, isp, aaa) in x.A6L_CAMERAS.items():
			names = ('libchromatix_%s_common.so' % stem, 'libchromatix_%s_%s.so' % (stem, isp), 'libchromatix_%s_%s.so' % (stem, aaa))
			isp_blob = open(os.path.join(a.vendor_lib, names[1]), 'rb').read()
			isp_parsed = x.parse_isp(isp_blob)
			isp_parsed['abf'] = x.parse_abf34(isp_blob)
			isp_parsed['awb'] = x.parse_awb(open(os.path.join(a.vendor_lib, names[2]), 'rb').read())
			parsed[tuning] = (x.parse_common(open(os.path.join(a.vendor_lib, names[0]), 'rb').read()), isp_parsed, names)

	# values read by hand
	if have_libs and a.hand_read and os.path.exists(a.hand_read):
		n = 0
		by_file = {}
		for tuning, (c, i, names) in parsed.items():
			by_file[names[0]] = c
			by_file[names[1]] = i
			by_file[names[2]] = i
		for line in open(a.hand_read):
			if line.startswith('#') or not line.strip():
				continue
			fname, what, _off, val = line.split()
			p = by_file[fname]
			m = re.match(r'(\w+)\.(\w+)\[(\d+)\]', what)
			if m and not what.startswith(('abf.', 'awb.')):
				got = p['mesh'][m.group(1)][m.group(2)][int(m.group(3))]
			elif what.startswith('rolloff.'):
				got = p['rolloff'][what.split('.')[1]]
			elif what.startswith('abf.set'):
				m = re.match(r'abf\.set(\d)\.(\w+)(?:\[(\d+)\])?$', what)
				got = p['abf']['sets'][int(m.group(1)) - 1][m.group(2)]
				got = got[int(m.group(3))] if m.group(3) else got
			elif what.startswith('abf.'):
				got = p['abf'][what.split('.')[1]]
			elif what.startswith('awb.max_gains'):
				got = p['awb']['max_gains'][0]
			elif what.startswith('awb.'):
				got = p['awb']['reference'][what.split('.')[1]][0 if what.endswith('.rg') else 1]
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
			s = read_sections(os.path.join(a.tables, '%s_stock.yaml' % tuning))
			ab, aw = i['abf'], i['awb']
			ok = s.get('abf', {}).get('control_gain') == ab['control_gain'] and len(s['abf'].get('noise_std', [])) == 390
			for key in ('gain_start', 'gain_end', 'edge_softness', 'anchor_lo', 'anchor_hi'):
				ok = ok and all(close(u, t[key], 5.1e-5) for u, t in zip(s['abf'][key], ab['sets']))
			for c4 in (0, 1):
				ok = ok and all(close(u, t['strength_lo'][c4], 5.1e-5) for u, t in zip(s['abf']['strength_lo_%d' % c4], ab['sets']))
				ok = ok and all(close(u, t['strength_hi'][c4], 5.1e-5) for u, t in zip(s['abf']['strength_hi_%d' % c4], ab['sets']))
			ok = ok and s['abf']['noise_std'] == [float(v) for t in ab['sets'] for v in t['noise_std']]
			check('%s file abf section' % tuning, ok)
			ok = all(close(s['awb']['rg'][k], aw['reference'][nm][0], 5.1e-5) and close(s['awb']['bg'][k], aw['reference'][nm][1], 5.1e-5)
				 for k, nm in enumerate(x.AWB_NAMES))
			check('%s file awb section' % tuning, ok)
			n += 390 + 6 * 9 + 24
			tables[tuning]['sections'] = s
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

	# reference header of another sensor: the whole ABF 3.4 section
	lib362i = os.path.join(a.vendor_lib or '', 'libchromatix_imx362_preview.so')
	if a.imx362_isp_header and os.path.exists(a.imx362_isp_header) and os.path.exists(lib362i):
		lines = open(a.imx362_isp_header, errors='replace').read().split('\n')
		first = [k for k, ln in enumerate(lines) if '/* ABF34 */' in ln][0]
		last = [k for k in range(first + 4, len(lines)) if re.match(r'   /\* [A-Z]', lines[k])][0]
		text = re.sub(r'/\*.*?\*/', '', '\n'.join(ln for ln in lines[first:last] if not ln.strip().startswith('//')))
		want = [float(v.rstrip('f')) for v in re.findall(r'-?\d+\.\d+f|-?\d+', text)]
		got = abf_flat(x.parse_abf34(open(lib362i, 'rb').read()))
		bad = [k for k, (u, v) in enumerate(zip(got, want)) if not close(u, v, 2e-6 * max(1.0, abs(v)))]
		check('imx362 ISP library equals its reference header (ABF34)', len(want) == 640 and len(got) == 640 and not bad,
		      '%d numbers in the header, %d parsed, first difference at %s' % (len(want), len(got), bad[:1]))
		print('  reference header cross-check (imx362 ABF34): %d numbers, %d differ' % (len(want), len(bad)))
	else:
		print('  reference header cross-check (ABF34): skipped')

	# the real noise profiles through both arithmetic stages, against stock's arithmetic in floating point
	if have_libs and a.abf_test and a.kernel_test:
		for tuning, (c, i, names) in parsed.items():
			ab = i['abf']
			text = ' '.join('%r %r %r %r %r %r %r %d %d' % (t['gain_start'], t['gain_end'], t['edge_softness'], t['strength_lo'][0],
									 t['strength_lo'][1], t['strength_hi'][0], t['strength_hi'][1], t['anchor_lo'],
									 t['anchor_hi']) for t in ab['sets'])
			text += ' ' + ' '.join(str(v) for t in ab['sets'] for v in t['noise_std'])
			worst, summary = 0, []
			for gain in (1.0, 1.7, 3.2, 5.4, 9.0, 24.0, 64.0):
				r = subprocess.run([a.abf_test, 'control', repr(gain), '100'], input=text, capture_output=True, text=True)
				out = r.stdout.split('\n')
				ctl = [int(v) for v in out[0].split()]
				idx, ratio, val, words = ref_profile(ab, gain)
				check('%s gain %g region' % (tuning, gain), int(out[1].split()[0]) == idx and close(float(out[1].split()[1]), ratio, 1e-5))
				k = subprocess.run([a.kernel_test, 'nplut'], input=' '.join(str(v) for v in ctl), capture_output=True, text=True)
				kl = k.stdout.split('\n')
				lut = [int(v) for v in kl[0].split()]
				d = max(abs((w & 511) - val[j]) for j, w in enumerate(lut))
				worst = max(worst, d)
				check('%s gain %g table within 1 of stock arithmetic' % (tuning, gain), len(lut) == 64 and d <= 1, 'worst %d' % d)
				check('%s gain %g deltas consistent' % (tuning, gain), all((lut[j] >> 9) == abs((lut[j + 1] & 511) - (lut[j] & 511)) for j in range(63)))
				check('%s gain %g noise-preserve words' % (tuning, gain), [int(v) for v in kl[1].split()] == words, '%s vs %s' % (kl[1], words))
				summary.append('%g: region %d+%.2f keep %d/256' % (gain, idx + 1, ratio, words[1] & 511))
			print('  %s noise profiles: worst table difference to stock arithmetic %d; %s' % (tuning, worst, '; '.join(summary)))
	else:
		print('  real noise profiles through the arithmetic: skipped')

	# the real reference points through the hold: every illuminant of the line passes, a green cast is pulled back
	if have_libs and a.awb_test:
		casts = []
		for tuning, (c, i, names) in parsed.items():
			ref = i['awb']['reference']
			line = ['d75', 'd65', 'd50', 'cw', 'tl84', 'a', 'h']
			gains = [(1.0 / ref[nm][0], 1.0 / ref[nm][1]) for nm in line]
			gains.append((gains[1][0] * 1.4, gains[1][1] * 1.4))	# D65 scene with 40 % too little green measured
			text = ' '.join('%r' % ref[nm][0] for nm in x.AWB_NAMES) + ' ' + ' '.join('%r' % ref[nm][1] for nm in x.AWB_NAMES)
			text += ' ' + ' '.join('%r %r' % g for g in gains)
			tol = math.log(1.15)
			r = subprocess.run([a.awb_test, 'hold', repr(tol)], input=text, capture_output=True, text=True)
			out = [ln.split() for ln in r.stdout.strip().split('\n')]
			check('%s reference line accepted' % tuning, out[0] == ['1'])
			for nm, g, o in zip(line, gains, out[1:8]):
				check('%s %s passes' % (tuning, nm), o[3] == '0' and float(o[2]) < 1e-4 and close(float(o[0]), g[0], 1e-4 * g[0]))
			o = out[8]
			# the pulled-back estimate fed in again with a slightly wider tolerance: it sits at the tolerance
			r2 = subprocess.run([a.awb_test, 'hold', repr(tol * 1.002)], input=text.rsplit(' ', 2)[0] + ' %s %s' % (o[0], o[1]),
					    capture_output=True, text=True)
			o2 = r2.stdout.strip().split('\n')[-1].split()
			check('%s cast pulled back to the tolerance' % tuning, o[3] == '1' and float(o[2]) > 0.4 and o2[3] == '0' and
			      close(float(o2[2]), tol, 1e-3), '%s then %s' % (o, o2))
			casts.append('%s %.2f -> %.3f' % (tuning, float(o[2]), float(o2[2])))
		print('  real reference points through the hold: 7 illuminants pass untouched; D65 measured with 40 %% too little green, distance from the line: %s' % '; '.join(casts))
	else:
		print('  real reference points through the hold: skipped')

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
