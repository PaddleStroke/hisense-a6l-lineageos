#!/usr/bin/env python3
"""A6L venus "prod5e" = prod5d + Codec2-path fixes and tracing (helpers.c in venus-core, vdec.c in venus-dec).
1. HEVC "STREAMON bitstream: -EINVAL" with an unknown OUTPUT size (b11b): prod5d mapped it to the minimum of the
   *default* codec (H.264: 16x16, the session codec is only known at session init); the HEVC firmware minimum is 96x96
   and session start fails. Unknown size now = 320x240 (above every codec minimum, small enough for the firmware to
   report "insufficient" and send the sequence-change event).
2. Bitstream data offset: session_process_buf() passed filled_len = bytesused, but V4L2 bytesused includes
   data_offset, so with a non-zero offset (V4L2Decoder queues C2 blocks with setPlaneDataOffset(block offset))
   the firmware read offset bytes past the data. filled_len = bytesused - data_offset.
3. venus_dec.a6l_dec_trace=N: log the next N decoder events (QBUF from userspace, buffer done with flags/HFI flags,
   firmware events, decoder commands, stream on/off) at KERN_INFO, to debug the Codec2 path from dmesg.
usage: apply_prod5e.py <venus dir copy (prod5d applied)>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('helpers.c', '''		fdata.buffer_type = HFI_BUFFER_INPUT;
		fdata.filled_len = vb2_get_plane_payload(vb, 0);
		fdata.offset = vb->planes[0].data_offset;
''', '''		fdata.buffer_type = HFI_BUFFER_INPUT;
		fdata.filled_len = vb2_get_plane_payload(vb, 0);
		fdata.offset = vb->planes[0].data_offset;
		/* A6L prod5e: V4L2 bytesused includes data_offset, HFI filled_len does not */
		if (fdata.offset <= fdata.filled_len)
			fdata.filled_len -= fdata.offset;
''')

sub('vdec.c', '''		dev_dbg(inst->core->dev_dec, "A6L: OUTPUT size %ux%u = unknown, using the minimum\\n",
			pixmp->width, pixmp->height);
		pixmp->width = 0;
		pixmp->height = 0;''', '''		dev_dbg(inst->core->dev_dec, "A6L: OUTPUT size %ux%u = unknown, using 320x240\\n",
			pixmp->width, pixmp->height);
		/* A6L prod5e: above every codec's minimum (HEVC 96x96), below any real stream -> "insufficient" event */
		pixmp->width = 320;
		pixmp->height = 240;''')

sub('vdec.c', '''module_param(a6l_eos_real, bool, 0644);
''', '''module_param(a6l_eos_real, bool, 0644);
static int a6l_dec_trace;
module_param(a6l_dec_trace, int, 0644);
MODULE_PARM_DESC(a6l_dec_trace, "A6L: log this many decoder buffer/event lines (KERN_INFO), then stop");
#define A6L_DT(inst, fmt, ...) do { \\
	if (READ_ONCE(a6l_dec_trace) > 0) { \\
		WRITE_ONCE(a6l_dec_trace, a6l_dec_trace - 1); \\
		dev_info((inst)->core->dev_dec, "A6L dt %p st%d " fmt "\\n", (inst), (inst)->codec_state, ##__VA_ARGS__); \\
	} } while (0)
''')

sub('vdec.c', '''static void vdec_vb2_buf_queue(struct vb2_buffer *vb)
{
	struct venus_inst *inst = vb2_get_drv_priv(vb->vb2_queue);
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	static const struct v4l2_event eos = { .type = V4L2_EVENT_EOS };
''', '''static void vdec_vb2_buf_queue(struct vb2_buffer *vb)
{
	struct venus_inst *inst = vb2_get_drv_priv(vb->vb2_queue);
	struct vb2_v4l2_buffer *vbuf = to_vb2_v4l2_buffer(vb);
	static const struct v4l2_event eos = { .type = V4L2_EVENT_EOS };

	A6L_DT(inst, "qbuf %s idx %u used %lu off %u len %lu flags %#x ts %llu", V4L2_TYPE_IS_OUTPUT(vb->type) ? "IN" : "CAP",
	       vb->index, vb2_get_plane_payload(vb, 0), vb->planes[0].data_offset, vb2_plane_size(vb, 0), vbuf->flags,
	       vb->timestamp / 1000);
''')

sub('vdec.c', '''	vdec_pm_touch(inst);

	if (buf_type == HFI_BUFFER_INPUT)
		type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;''', '''	vdec_pm_touch(inst);

	A6L_DT(inst, "done %s tag %u used %u off %u flags %#x hfi %#x ts %llu", buf_type == HFI_BUFFER_INPUT ? "IN" : "CAP",
	       tag, bytesused, data_offset, flags, hfi_flags, timestamp_us);

	if (buf_type == HFI_BUFFER_INPUT)
		type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;''')

sub('vdec.c', '''	struct venus_core *core = inst->core;
	struct device *dev = core->dev_dec;

	vdec_pm_touch(inst);

	switch (event) {''', '''	struct venus_core *core = inst->core;
	struct device *dev = core->dev_dec;

	vdec_pm_touch(inst);

	A6L_DT(inst, "event %u type %#x %ux%u bufs %u tag %#x err %#x", event, data ? data->event_type : 0,
	       data ? data->width : 0, data ? data->height : 0, data ? data->buf_count : 0, data ? data->tag : 0, inst->error);

	switch (event) {''')
print('prod5e applied')
