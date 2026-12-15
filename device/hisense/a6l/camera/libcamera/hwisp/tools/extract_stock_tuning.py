#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
"""
Reads the tuning tables this port uses out of the stock camera tuning libraries (libchromatix_*.so, Qualcomm
"chromatix" version 0x0310, 32-bit ARM) and writes one data file per camera for libcamera's DebayerHwIsp.

The tables are the device maker's tuning and are NOT part of this repository: the output goes to the git-ignored
folder firmware/extracted/camera-iq-20261211/tables/ (see ../README.md, "Stock tuning tables").

  python3 extract_stock_tuning.py --vendor-lib firmware/extracted/vendor/lib --out firmware/extracted/camera-iq-20261211/tables

What is read, and where (offsets are relative to the chromatix structure, which starts 4 bytes into .data; they
were derived from the field order of the public 0x0310 parameter headers and are checked on every run against
anchors in the file itself: the version word, the table size word 221 in front of each of the 14 meshes, the
enable flags being 0 or 1, the trigger points being ordered):

  common library (chromatix_VFE_common_type)
    0x1604  rolloff CCT trigger points: Horizon, A, D65, each {start, end} (int32)
    0x161c  LED rolloff start, end (float32); 0x1624 three int32 (scale cubic, subgrid offsets)
    0x1630  14 meshes of 3540 bytes: uint16 size (221), pad, then R, Gr, Gb, B gains, 221 float32 each, row-major
            17 columns x 13 rows. Order: normal light TL84, A, D65, Horizon; low light TL84, A, D65, Horizon;
            golden module x 4; LED; strobe.
  ISP library (chromatix_parms_type), VFE block at 0x2c
    0x2c    rolloff enable (int32), 0x30 control enable (int32), 0x34 control method (uint8: 1 = gain, 0 = lux
            index), 0x38 low-light trigger {gain start, gain end (float32), lux index start, end (int32)}
    0x2334  adaptive Bayer filter, version 3.4 (chromatix_ABFV34_type, the one the VFE 4.8 module abf48 uses):
            enable, single-BPC enable, control enable, control method (int32 each); two hysteresis triggers
            {gain start, gain end, lux start, lux end} for the filter and the single BPC; two int32 flags; then
            at 0x236c six regions of 376 bytes:
              +0x000 trigger {gain start, gain end (float32), lux index start, end (int32)}
              +0x010 bpc fmax, fmin, maxshft, minshft, offset (uint16), block matching RB, G (uint8)
              +0x01c distance kernel 2 x 3 (uint16)
              +0x028 noise std per intensity bin, 65 x uint32
              +0x12c curve offset x 4 (uint16)
              +0x134 filter strength lo x 2, hi x 2 (float32)
              +0x144 filter strength anchor lo, hi (uint32)
              +0x14c edge softness (float32)
              +0x150 radial base tables 2 x 5 (uint32)
            then at 0x2c3c cross-channel enable (int32), radial anchor table 5 x float32, centre x, y (int32).
            Layout and field order were read off Qualcomm's reference header of another sensor
            (chromatix_imx362_preview.h, "ABF34") against that sensor's stock library; tests/test_extract.py
            repeats that comparison for all 640 numbers of the section.
  3A library (chromatix 3A header 0x0310; the structure starts 8 bytes into .data)
    0x30    AWB reference points: 12 x {R/G, B/G} (float32) in the order D65, D75, A, TL84, CW, Horizon, D50,
            custom fluorescent, noon, custom daylight, custom A, U30
    0xb0    indoor, outdoor index (int32); 0xb8 minimum R, G, B gains; 0xc4 maximum R, G, B gains (float32)
            No labelled reference file was found for this structure; the offsets come from the field order of
            the public 3A header and are checked on every run by what the numbers must be: twelve ratios in a
            sane range, R/G rising and B/G falling from D75 over D65, D50 and A to Horizon, minimum gains
            not above the maximum gains.

No third-party modules; Python 3.8+.
"""

import argparse
import hashlib
import os
import struct
import sys

CHROMATIX_VERSION = 0x0310
MESH_W, MESH_H = 17, 13
MESH_POINTS = MESH_W * MESH_H
MESH_BYTES = 4 + 4 * 4 * MESH_POINTS		# 3540
OFF_ROLLOFF = 0x1604
OFF_MESHES = 0x1630
MESH_NAMES = ['normal_tl84', 'normal_a', 'normal_d65', 'normal_h', 'lowlight_tl84', 'lowlight_a', 'lowlight_d65',
	      'lowlight_h', 'golden_tl84', 'golden_a', 'golden_d65', 'golden_h', 'led', 'strobe']
CHANNELS = ['r', 'gr', 'gb', 'b']
OFF_ISP_ROLLOFF_CTL = 0x2c
OFF_ISP_ABF34 = 0x2334
ABF_SETS = 6
ABF_SET_BYTES = 376
ABF_BINS = 65
OFF_3A_AWB_REF = 0x30
AWB_NAMES = ['d65', 'd75', 'a', 'tl84', 'cw', 'h', 'd50', 'custom_flo', 'noon', 'custom_day', 'custom_a', 'u30']

# tuning name used by libcamera (<name>_hwisp.yaml) -> stock library stem, ISP library suffix, 3A library suffix
A6L_CAMERAS = {
	'imx576_a6l': ('imx576_hmct_9ak04b', 'snapshot_quarter', 'default_preview'),
	's5k3t1': ('s5k3t1sp_hmct_hxsef02', 'snapshot', 'a3_zsl_preview'),
	'hi846': ('hi846_hmct_d8h02f', 'snapshot', 'a3_zsl_preview'),
}


class TuningError(Exception):
	pass


def chromatix_base(blob, name='library', skip=4):
	"""File offset of the chromatix structure: 4 bytes (3A libraries: 8) into the .data section of a 32-bit
	little-endian ELF."""
	if blob[:4] != b'\x7fELF' or blob[4] != 1 or blob[5] != 1:
		raise TuningError('%s: not a 32-bit little-endian ELF' % name)
	shoff, = struct.unpack_from('<I', blob, 0x20)
	shentsize, shnum, shstrndx = struct.unpack_from('<HHH', blob, 0x2e)
	if not shoff or shentsize != 40 or shstrndx >= shnum:
		raise TuningError('%s: no section table' % name)
	sections = [struct.unpack_from('<10I', blob, shoff + i * 40) for i in range(shnum)]
	stroff = sections[shstrndx][4]
	for s in sections:
		end = blob.index(b'\0', stroff + s[0])
		if blob[stroff + s[0]:end] == b'.data':
			base = s[4] + skip
			version, = struct.unpack_from('<H', blob, base)
			if version != CHROMATIX_VERSION:
				raise TuningError('%s: chromatix version 0x%04x, expected 0x%04x' % (name, version, CHROMATIX_VERSION))
			return base
	raise TuningError('%s: no .data section' % name)


def parse_common(blob, name='common library'):
	base = chromatix_base(blob, name)
	if base + OFF_MESHES + len(MESH_NAMES) * MESH_BYTES > len(blob):
		raise TuningError('%s: too short for the rolloff tables' % name)
	cct = struct.unpack_from('<6i', blob, base + OFF_ROLLOFF)
	for v in cct:
		if not 1500 <= v <= 10000:
			raise TuningError('%s: rolloff CCT trigger %d out of range' % (name, v))
	out = {
		'cct_trigger': {'h': list(cct[0:2]), 'a': list(cct[2:4]), 'd65': list(cct[4:6])},
		'mesh': {},
	}
	for k, mesh_name in enumerate(MESH_NAMES):
		off = base + OFF_MESHES + k * MESH_BYTES
		size, = struct.unpack_from('<H', blob, off)
		if size != MESH_POINTS:
			raise TuningError('%s: mesh %s size word %d, expected %d' % (name, mesh_name, size, MESH_POINTS))
		vals = struct.unpack_from('<%df' % (4 * MESH_POINTS), blob, off + 4)
		mesh = {c: list(vals[i * MESH_POINTS:(i + 1) * MESH_POINTS]) for i, c in enumerate(CHANNELS)}
		if not mesh_name.startswith('golden'):
			for c in CHANNELS:
				if not all(0.5 <= v <= 16.0 for v in mesh[c]):
					raise TuningError('%s: mesh %s channel %s has a gain outside 0.5..16' % (name, mesh_name, c))
		out['mesh'][mesh_name] = mesh
	return out


def parse_isp(blob, name='ISP library'):
	base = chromatix_base(blob, name)
	off = base + OFF_ISP_ROLLOFF_CTL
	enable, control_enable = struct.unpack_from('<2i', blob, off)
	method = blob[off + 8]
	gain_start, gain_end, lux_start, lux_end = struct.unpack_from('<2f2i', blob, off + 12)
	if enable not in (0, 1) or control_enable not in (0, 1) or method not in (0, 1):
		raise TuningError('%s: rolloff control flags %d %d %d are not 0/1' % (name, enable, control_enable, method))
	if not (1.0 <= gain_start <= gain_end <= 1024.0) or not (0 <= lux_start <= lux_end <= 1000):
		raise TuningError('%s: rolloff low-light trigger %g %g %d %d not ordered' % (name, gain_start, gain_end,
											    lux_start, lux_end))
	return {'rolloff': {'enable': enable, 'control_enable': control_enable, 'control_gain': method,
			    'gain_start': gain_start, 'gain_end': gain_end, 'lux_start': lux_start, 'lux_end': lux_end}}


def is_flat(mesh):
	return all(abs(v - 1.0) < 1e-6 for c in CHANNELS for v in mesh[c])


def corner_ratio(vals):
	"""Mean of the four corner gains over the mean of the 3 x 3 centre points."""
	g = lambda x, y: vals[y * MESH_W + x]
	centre = sum(g(x, y) for y in (5, 6, 7) for x in (7, 8, 9)) / 9.0
	return (g(0, 0) + g(MESH_W - 1, 0) + g(0, MESH_H - 1) + g(MESH_W - 1, MESH_H - 1)) / 4.0 / centre


def parse_abf34(blob, name='ISP library'):
	"""The ABF 3.4 section of an ISP library (layout: the module text)."""
	base = chromatix_base(blob, name)
	off = base + OFF_ISP_ABF34
	enable, sbpc, control_enable, method = struct.unpack_from('<4i', blob, off)
	if enable not in (0, 1) or sbpc not in (0, 1) or control_enable not in (0, 1) or method not in (0, 1):
		raise TuningError('%s: ABF34 flags %d %d %d %d are not 0/1' % (name, enable, sbpc, control_enable, method))

	def trigger(o):
		gs, ge, ls, le = struct.unpack_from('<2f2i', blob, o)
		if not (0.0 <= gs <= ge <= 4096.0) or not (0 <= ls <= le <= 2000):
			raise TuningError('%s: ABF34 trigger at 0x%x not ordered: %g %g %d %d' % (name, o - base, gs, ge, ls, le))
		return {'gain_start': gs, 'gain_end': ge, 'lux_start': ls, 'lux_end': le}

	out = {'enable': enable, 'sbpc_enable': sbpc, 'control_enable': control_enable, 'control_gain': method,
	       'hysteresis': trigger(off + 16), 'sbpc_hysteresis': trigger(off + 32),
	       'snapshot_hyst_flags': list(struct.unpack_from('<2i', blob, off + 48)), 'sets': []}
	for k in range(ABF_SETS):
		o = off + 56 + k * ABF_SET_BYTES
		st = trigger(o)
		st['bpc'] = list(struct.unpack_from('<5H', blob, o + 0x10))
		st['blk_matching'] = list(struct.unpack_from('<2B', blob, o + 0x1a))
		st['distance_ker'] = list(struct.unpack_from('<6H', blob, o + 0x1c))
		st['noise_std'] = list(struct.unpack_from('<%dI' % ABF_BINS, blob, o + 0x28))
		st['curve_offset'] = list(struct.unpack_from('<4H', blob, o + 0x12c))
		st['strength_lo'] = list(struct.unpack_from('<2f', blob, o + 0x134))
		st['strength_hi'] = list(struct.unpack_from('<2f', blob, o + 0x13c))
		st['anchor_lo'], st['anchor_hi'] = struct.unpack_from('<2I', blob, o + 0x144)
		st['edge_softness'] = struct.unpack_from('<f', blob, o + 0x14c)[0]
		st['base_table'] = list(struct.unpack_from('<10I', blob, o + 0x150))
		ns = st['noise_std']
		if any(ns[i] > ns[i + 1] for i in range(ABF_BINS - 1)) or ns[-1] > 65535:
			raise TuningError('%s: ABF34 region %d noise table is not rising' % (name, k + 1))
		if not (0.0 <= st['edge_softness'] <= 16.0) or any(not (0.0 <= v <= 1.0) for v in st['strength_lo'] + st['strength_hi']):
			raise TuningError('%s: ABF34 region %d softness or strength out of range' % (name, k + 1))
		if not (st['anchor_lo'] <= st['anchor_hi'] <= 1023) or any(v > 255 for v in st['base_table']):
			raise TuningError('%s: ABF34 region %d anchors or base table out of range' % (name, k + 1))
		if k and (st['gain_start'] < out['sets'][k - 1]['gain_end'] or st['lux_start'] < out['sets'][k - 1]['lux_end']):
			raise TuningError('%s: ABF34 region %d starts before region %d ends' % (name, k + 1, k))
		out['sets'].append(st)
	o = off + 56 + ABF_SETS * ABF_SET_BYTES
	cross = struct.unpack_from('<i', blob, o)[0]
	anchor = list(struct.unpack_from('<5f', blob, o + 4))
	centre = list(struct.unpack_from('<2i', blob, o + 24))
	if cross not in (0, 1) or anchor[0] != 0.0 or any(anchor[i] > anchor[i + 1] for i in range(4)) or anchor[4] > 1.0001:
		raise TuningError('%s: ABF34 reserved block %d %r' % (name, cross, anchor))
	out['reserve'] = {'cross_channel': cross, 'radial_anchor': anchor, 'centre': centre}
	return out


def parse_awb(blob, name='3A library'):
	"""The AWB reference points and gain limits of a 3A library."""
	base = chromatix_base(blob, name, skip=8)
	off = base + OFF_3A_AWB_REF
	v = struct.unpack_from('<24f', blob, off)
	ref = {n: (v[2 * i], v[2 * i + 1]) for i, n in enumerate(AWB_NAMES)}
	if any(not (0.05 < x < 4.0) for x in v):
		raise TuningError('%s: AWB reference ratios out of range' % name)
	order = ['d75', 'd65', 'd50', 'a', 'h']
	for p, q in zip(order, order[1:]):
		if not (ref[p][0] < ref[q][0] and ref[p][1] > ref[q][1]):
			raise TuningError('%s: AWB reference points %s, %s are not in colour-temperature order' % (name, p, q))
	indoor, outdoor = struct.unpack_from('<2i', blob, off + 128)
	gmin = list(struct.unpack_from('<3f', blob, off + 136))
	gmax = list(struct.unpack_from('<3f', blob, off + 148))
	if any(not (0.1 <= a <= b <= 16.0) for a, b in zip(gmin, gmax)):
		raise TuningError('%s: AWB gain limits %r %r' % (name, gmin, gmax))
	return {'reference': ref, 'indoor_index': indoor, 'outdoor_index': outdoor, 'min_gains': gmin, 'max_gains': gmax}


def yaml_list(f, key, vals, fmt, indent='  '):
	f.write('%s%s: [%s]\n' % (indent, key, ', '.join(fmt % v for v in vals)))


def yaml_mesh(f, key, mesh):
	f.write('    %s:\n' % key)
	for c in CHANNELS:
		f.write('      %s: [\n' % c)
		for y in range(MESH_H):
			row = mesh[c][y * MESH_W:(y + 1) * MESH_W]
			f.write('        ' + ', '.join('%.4f' % v for v in row) + (',\n' if y < MESH_H - 1 else '\n'))
		f.write('      ]\n')


def write_tables(path, tuning, sources, common, isp, abf=None, awb=None):
	"""One data file for libcamera. Only populated (not all-1.0) illuminant meshes are written; the abf and awb
	sections are left out when their source could not be read."""
	with open(path, 'w', newline='\n') as f:
		f.write('# Generated by extract_stock_tuning.py. Stock tuning data of the device maker: keep out of the\n')
		f.write('# public repository unless the owner decides otherwise.\n')
		f.write('%%YAML 1.1\n---\nversion: 2\ntuning: %s\nsources:\n' % tuning)
		for label, (fname, digest) in sources.items():
			f.write('  %s: { file: %s, sha256: %s }\n' % (label, fname, digest))
		r = isp['rolloff']
		f.write('lsc:\n  width: %d\n  height: %d\n  enable: %d\n' % (MESH_W, MESH_H, r['enable']))
		f.write('  # stock low-light control: %s (this port uses the gain points: it has no lux index)\n' %
			('sensor gain' if r['control_gain'] else 'lux index'))
		f.write('  lowlight: { control_enable: %d, control_gain: %d, gain_start: %.4f, gain_end: %.4f, lux_start: %d, lux_end: %d }\n' %
			(r['control_enable'], r['control_gain'], r['gain_start'], r['gain_end'], r['lux_start'], r['lux_end']))
		t = common['cct_trigger']
		f.write('  cct_trigger: { h: [%d, %d], a: [%d, %d], d65: [%d, %d] }\n' % (t['h'][0], t['h'][1], t['a'][0], t['a'][1],
										      t['d65'][0], t['d65'][1]))
		f.write('  meshes:\n')
		written = []
		for name in MESH_NAMES[:8]:
			if not is_flat(common['mesh'][name]):
				yaml_mesh(f, name, common['mesh'][name])
				written.append(name)
		if abf:
			sets = abf['sets']
			f.write('# Adaptive Bayer filter (stock ABF 3.4): six regions, chosen and blended by the %s.\n' %
				('sensor gain' if abf['control_gain'] else 'lux index (not available in this port: not used)'))
			f.write('# strength_*_0 goes to the Gr/Gb register field, strength_*_1 to R/B (as the stock code does).\n')
			f.write('abf:\n  enable: %d\n  sbpc_enable: %d\n  control_enable: %d\n  control_gain: %d\n' %
				(abf['enable'], abf['sbpc_enable'], abf['control_enable'], abf['control_gain']))
			for key in ('hysteresis', 'sbpc_hysteresis'):
				h = abf[key]
				f.write('  %s: { gain_start: %.4f, gain_end: %.4f, lux_start: %d, lux_end: %d }\n' %
					(key, h['gain_start'], h['gain_end'], h['lux_start'], h['lux_end']))
			yaml_list(f, 'gain_start', [t['gain_start'] for t in sets], '%.4f')
			yaml_list(f, 'gain_end', [t['gain_end'] for t in sets], '%.4f')
			yaml_list(f, 'lux_start', [t['lux_start'] for t in sets], '%d')
			yaml_list(f, 'lux_end', [t['lux_end'] for t in sets], '%d')
			yaml_list(f, 'edge_softness', [t['edge_softness'] for t in sets], '%.4f')
			for i in (0, 1):
				yaml_list(f, 'strength_lo_%d' % i, [t['strength_lo'][i] for t in sets], '%.4f')
				yaml_list(f, 'strength_hi_%d' % i, [t['strength_hi'][i] for t in sets], '%.4f')
			yaml_list(f, 'anchor_lo', [t['anchor_lo'] for t in sets], '%d')
			yaml_list(f, 'anchor_hi', [t['anchor_hi'] for t in sets], '%d')
			for i in (0, 1):
				yaml_list(f, 'blk_matching_%d' % i, [t['blk_matching'][i] for t in sets], '%d')
				yaml_list(f, 'base_table_%d' % i, [v for t in sets for v in t['base_table'][5 * i:5 * i + 5]], '%d')
			yaml_list(f, 'radial_anchor', abf['reserve']['radial_anchor'], '%.4f')
			f.write('  noise_std: [\n')
			for k, t in enumerate(sets):
				f.write('    ' + ', '.join('%d' % v for v in t['noise_std']) + (',\n' if k < ABF_SETS - 1 else '\n'))
			f.write('  ]\n')
		if awb:
			f.write('# White balance reference points of the stock tuning: sensor R/G and B/G of a grey surface.\n')
			f.write('awb:\n  names: [%s]\n' % ', '.join(AWB_NAMES))
			yaml_list(f, 'rg', [awb['reference'][n][0] for n in AWB_NAMES], '%.4f')
			yaml_list(f, 'bg', [awb['reference'][n][1] for n in AWB_NAMES], '%.4f')
			yaml_list(f, 'min_gains', awb['min_gains'], '%.4f')
			yaml_list(f, 'max_gains', awb['max_gains'], '%.4f')
	return written


def sha256(blob):
	return hashlib.sha256(blob).hexdigest()


def main():
	ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
	ap.add_argument('--vendor-lib', required=True, help='folder with the stock libchromatix_*.so (vendor/lib)')
	ap.add_argument('--out', required=True, help='output folder for <tuning>_stock.yaml')
	ap.add_argument('--camera', action='append', help='only this tuning name (default: all A6L cameras)')
	args = ap.parse_args()

	os.makedirs(args.out, exist_ok=True)
	rc = 0
	for tuning, (stem, isp_suffix, aaa_suffix) in A6L_CAMERAS.items():
		if args.camera and tuning not in args.camera:
			continue
		try:
			names = {'common': 'libchromatix_%s_common.so' % stem, 'isp': 'libchromatix_%s_%s.so' % (stem, isp_suffix)}
			blobs = {k: open(os.path.join(args.vendor_lib, n), 'rb').read() for k, n in names.items()}
			common = parse_common(blobs['common'], names['common'])
			isp = parse_isp(blobs['isp'], names['isp'])
			sources = {k: (names[k], sha256(blobs[k])) for k in names}
			# the two later sections are optional: without them libcamera leaves that correction off
			abf = awb = None
			notes = []
			try:
				abf = parse_abf34(blobs['isp'], names['isp'])
				notes.append('ABF %d regions by %s, gain %.2f to %.2f' % (
					ABF_SETS, 'gain' if abf['control_gain'] else 'lux index', abf['sets'][0]['gain_start'],
					abf['sets'][-2]['gain_end']))
			except (TuningError, struct.error) as e:
				print('%s: warning: no ABF section: %s' % (tuning, e), file=sys.stderr)
			try:
				aaa = 'libchromatix_%s_%s.so' % (stem, aaa_suffix)
				blob = open(os.path.join(args.vendor_lib, aaa), 'rb').read()
				awb = parse_awb(blob, aaa)
				sources['aaa'] = (aaa, sha256(blob))
				notes.append('AWB D65 %.3f/%.3f A %.3f/%.3f' % (awb['reference']['d65'] + awb['reference']['a']))
			except (OSError, TuningError, struct.error) as e:
				print('%s: warning: no AWB section: %s' % (tuning, e), file=sys.stderr)
			path = os.path.join(args.out, '%s_stock.yaml' % tuning)
			written = write_tables(path, tuning, sources, common, isp, abf, awb)
			n = common['mesh']['normal_tl84']
			print('%s: %s (%d bytes): meshes %s; normal TL84 corner/centre R %.3f Gr %.3f Gb %.3f B %.3f; low light from gain %.2f to %.2f' %
			      (tuning, os.path.basename(path), os.path.getsize(path), ' '.join(written),
			       corner_ratio(n['r']), corner_ratio(n['gr']), corner_ratio(n['gb']), corner_ratio(n['b']),
			       isp['rolloff']['gain_start'], isp['rolloff']['gain_end']))
			if notes:
				print('  ' + '; '.join(notes))
		except (OSError, TuningError, struct.error) as e:
			print('%s: FAILED: %s' % (tuning, e), file=sys.stderr)
			rc = 1
	return rc


if __name__ == '__main__':
	sys.exit(main())
