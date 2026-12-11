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

# tuning name used by libcamera (<name>_hwisp.yaml) -> stock library stem, ISP library suffix
A6L_CAMERAS = {
	'imx576_a6l': ('imx576_hmct_9ak04b', 'snapshot_quarter'),
	's5k3t1': ('s5k3t1sp_hmct_hxsef02', 'snapshot'),
	'hi846': ('hi846_hmct_d8h02f', 'snapshot'),
}


class TuningError(Exception):
	pass


def chromatix_base(blob, name='library'):
	"""File offset of the chromatix structure: 4 bytes into the .data section of a 32-bit little-endian ELF."""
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
			base = s[4] + 4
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


def yaml_mesh(f, key, mesh):
	f.write('    %s:\n' % key)
	for c in CHANNELS:
		f.write('      %s: [\n' % c)
		for y in range(MESH_H):
			row = mesh[c][y * MESH_W:(y + 1) * MESH_W]
			f.write('        ' + ', '.join('%.4f' % v for v in row) + (',\n' if y < MESH_H - 1 else '\n'))
		f.write('      ]\n')


def write_tables(path, tuning, sources, common, isp):
	"""One data file for libcamera. Only populated (not all-1.0) illuminant meshes are written."""
	with open(path, 'w', newline='\n') as f:
		f.write('# Generated by extract_stock_tuning.py. Stock tuning data of the device maker: keep out of the\n')
		f.write('# public repository unless the owner decides otherwise.\n')
		f.write('%%YAML 1.1\n---\nversion: 1\ntuning: %s\nsources:\n' % tuning)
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
	for tuning, (stem, isp_suffix) in A6L_CAMERAS.items():
		if args.camera and tuning not in args.camera:
			continue
		try:
			names = {'common': 'libchromatix_%s_common.so' % stem, 'isp': 'libchromatix_%s_%s.so' % (stem, isp_suffix)}
			blobs = {k: open(os.path.join(args.vendor_lib, n), 'rb').read() for k, n in names.items()}
			common = parse_common(blobs['common'], names['common'])
			isp = parse_isp(blobs['isp'], names['isp'])
			sources = {k: (names[k], sha256(blobs[k])) for k in names}
			path = os.path.join(args.out, '%s_stock.yaml' % tuning)
			written = write_tables(path, tuning, sources, common, isp)
			n = common['mesh']['normal_tl84']
			print('%s: %s (%d bytes): meshes %s; normal TL84 corner/centre R %.3f Gr %.3f Gb %.3f B %.3f; low light from gain %.2f to %.2f' %
			      (tuning, os.path.basename(path), os.path.getsize(path), ' '.join(written),
			       corner_ratio(n['r']), corner_ratio(n['gr']), corner_ratio(n['gb']), corner_ratio(n['b']),
			       isp['rolloff']['gain_start'], isp['rolloff']['gain_end']))
		except (OSError, TuningError, struct.error) as e:
			print('%s: FAILED: %s' % (tuning, e), file=sys.stderr)
			rc = 1
	return rc


if __name__ == '__main__':
	sys.exit(main())
