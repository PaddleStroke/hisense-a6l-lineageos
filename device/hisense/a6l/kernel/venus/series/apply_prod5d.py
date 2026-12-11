#!/usr/bin/env python3
"""A6L venus "prod5d" = prod5c + decoder fixes found by the Codec2 path (b11, vdec.c only).
1. Unknown stream size: V4L2Decoder sets the OUTPUT (bitstream) format with ui::Size() = -1 x -1 (u32 0xffffffff).
   vdec_try_fmt_common clamps that to the MAXIMUM (4096x4096): the HFI session was configured for 4K, the load
   check warned "HW is overloaded, needed 1966080" (65536 MBs x 30 fps) on every buffer, and for H.264/HEVC the
   firmware found its 4K resources "sufficient" for the 720p/1080p stream and never sent the sequence-change event
   -> no V4L2_EVENT_SOURCE_CHANGE, Codec2 waited forever ("no progress", 0 frames). With 0x0 (the bench's -C) or the
   real size the firmware reports "insufficient" -> event. Fix: an OUTPUT S_FMT with width/height 0 or above the
   maximum means "unknown": use the minimum (the real size comes from the headers / the source-change event).
2. Crop lost on CAPTURE S_FMT: Codec2 calls S_FMT(CAPTURE, coded size) after the source change; vdec_s_fmt reset the
   crop to the full coded size, so VP8/VP9 720p was shown as 1280x736 (16 garbage lines). Fix: a CAPTURE S_FMT keeps
   the crop reported by the source change when it still fits the new frame size.
usage: apply_prod5d.py <venus dir copy (prod5c applied)>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('vdec.c', '''	if (vb2_is_busy(q))
		return -EBUSY;

	orig_pixmp = *pixmp;
''', '''	if (vb2_is_busy(q))
		return -EBUSY;

	/* A6L prod5d: 0 or above-maximum (e.g. -1 from Codec2's ui::Size()) = unknown stream size -> minimum */
	if (f->type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE &&
	    (!pixmp->width || !pixmp->height || pixmp->width > frame_width_max(inst) ||
	     pixmp->height > frame_height_max(inst))) {
		dev_dbg(inst->core->dev_dec, "A6L: OUTPUT size %ux%u = unknown, using the minimum\\n",
			pixmp->width, pixmp->height);
		pixmp->width = 0;
		pixmp->height = 0;
	}

	orig_pixmp = *pixmp;
''')

sub('vdec.c', '''	inst->width = format.fmt.pix_mp.width;
	inst->height = format.fmt.pix_mp.height;
	inst->crop.top = 0;
	inst->crop.left = 0;
	inst->crop.width = inst->width;
	inst->crop.height = inst->height;

	if (f->type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE)
		inst->fmt_out = fmt;''', '''	inst->width = format.fmt.pix_mp.width;
	inst->height = format.fmt.pix_mp.height;
	/* A6L prod5d: a CAPTURE S_FMT after the source change keeps the crop the event reported */
	if (!(f->type == V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE && inst->crop.width && inst->crop.height &&
	      inst->crop.left + inst->crop.width <= inst->width &&
	      inst->crop.top + inst->crop.height <= inst->height)) {
		inst->crop.top = 0;
		inst->crop.left = 0;
		inst->crop.width = inst->width;
		inst->crop.height = inst->height;
	}

	if (f->type == V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE)
		inst->fmt_out = fmt;''')
print('prod5d applied')
