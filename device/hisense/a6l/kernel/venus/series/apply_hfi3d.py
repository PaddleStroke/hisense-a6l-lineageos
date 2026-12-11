#!/usr/bin/env python3
"""A6L hfi3d, applied ON TOP of apply_hfi3b.py + apply_hfi3c.py (copy of drivers/media/platform/qcom/venus).
Symptom (hfi3c, out4): SESSION_INIT answered; the property sets go out up to H264_DEBLOCK_CONTROL (0x2005003), then
SESSION_END; REQBUFS -EINVAL. Cause (source): venc_set_properties() unconditionally sets
HFI_PROPERTY_PARAM_VENC_H264_TRANSFORM_8X8 (0x2005025), which only the 4xx/6xx packetizer knows; on HFI 3xx
pkt_session_set_property_3xx -> _1x default -> -EINVAL -> venc_init_session deinit. All other unpacketizable
properties in venc/helpers are already version-guarded (WORK_MODE v4/v6, QP_RANGE_V2 v4/v6, plane constraints v6,
HEIC quality CQ only).
Fix: on HFI 3xx skip TRANSFORM_8X8 unless venus-enc param a6l_t8x8=1, in which case it is packed as a plain u32 enable
in the 3xx packetizer (downstream msm-4.4 vidc sends HFI_PROPERTY_PARAM_VENC_H264_8X8_TRANSFORM as hfi_enable).
Diagnostics: every failing set/get property logs ptype+ret; venc_init_session logs the failing step; get_bufreq
logs failures."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

# venc.c: param + guard
sub('venc.c', '#include <media/videobuf2-dma-contig.h>\n',
    '#include <media/videobuf2-dma-contig.h>\n#include <linux/moduleparam.h>\n\n'
    'static bool a6l_t8x8;\nmodule_param(a6l_t8x8, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_t8x8, "A6L: HFI 3xx: also send H264_TRANSFORM_8X8 (packed as u32 enable)");\n')
sub('venc.c', '\t\tret = hfi_session_set_property(inst, ptype, &h264_transform);\n\t\tif (ret)\n\t\t\treturn ret;\n',
    '\t\tif (!IS_V3(inst->core) || a6l_t8x8) {\n'
    '\t\t\tret = hfi_session_set_property(inst, ptype, &h264_transform);\n\t\t\tif (ret)\n\t\t\t\treturn ret;\n'
    '\t\t} else {\n\t\t\tdev_info_once(inst->core->dev, "A6L hfi3d: HFI3 skips H264_TRANSFORM_8X8\\n");\n\t\t}\n')
# venc_init_session failing step
for step in ('venus_helper_set_stride(inst, inst->out_width,\n\t\t\t\t      inst->out_height);',
             'venus_helper_set_input_resolution(inst, inst->width,\n\t\t\t\t\t\tinst->height);',
             'venus_helper_set_output_resolution(inst, inst->width,\n\t\t\t\t\t\t inst->height,\n\t\t\t\t\t\t HFI_BUFFER_OUTPUT);',
             'venus_helper_set_color_format(inst, inst->fmt_out->pixfmt);',
             'venc_set_properties(inst);'):
    name = step.split('(')[0]
    sub('venc.c', '\tret = ' + step + '\n\tif (ret)\n\t\tgoto deinit;\n',
        '\tret = ' + step + '\n\tif (ret) {\n\t\tdev_err(inst->core->dev, "A6L hfi3d: venc_init_session: ' + name + ' %d\\n", ret);\n'
        '\t\tgoto deinit;\n\t}\n')
# hfi_cmds.c: 3xx packing of TRANSFORM_8X8 (only reached with a6l_t8x8=1)
sub('hfi_cmds.c', '\tcase HFI_PROPERTY_PARAM_VDEC_CONTINUE_DATA_TRANSFER:\n\t\t/* for 3xx fw version session_continue is used */\n\t\tbreak;\n',
    '\tcase HFI_PROPERTY_PARAM_VDEC_CONTINUE_DATA_TRANSFER:\n\t\t/* for 3xx fw version session_continue is used */\n\t\tbreak;\n'
    '\tcase HFI_PROPERTY_PARAM_VENC_H264_TRANSFORM_8X8: {\n'
    '\t\t/* A6L: downstream 3xx packs it as struct hfi_enable */\n'
    '\t\tstruct hfi_h264_8x8_transform *in = pdata;\n\t\tu32 *en = prop_data;\n\n'
    '\t\t*en = in->enable_type ? 1 : 0;\n\t\tpkt->shdr.hdr.size += sizeof(u32) + sizeof(u32);\n\t\tbreak;\n\t}\n')
# hfi.c: log failing set/get property
sub('hfi.c', '\tret = ops->session_get_property(inst, ptype);\n\tif (ret)\n\t\treturn ret;\n',
    '\tret = ops->session_get_property(inst, ptype);\n\tif (ret) {\n'
    '\t\tdev_err(inst->core->dev, "A6L hfi3d: get_property %#x pack/send %d\\n", ptype, ret);\n\t\treturn ret;\n\t}\n')
sub('hfi.c', '\treturn ops->session_set_property(inst, ptype, pdata);\n}\n',
    '\t{\n\t\tint ret = ops->session_set_property(inst, ptype, pdata);\n\n\t\tif (ret)\n'
    '\t\t\tdev_err(inst->core->dev, "A6L hfi3d: set_property %#x failed %d\\n", ptype, ret);\n'
    '\t\treturn ret;\n\t}\n}\n')
# helpers.c: get_bufreq failures
sub('helpers.c', '\tret = hfi_session_get_property(inst, ptype, &hprop);\n\tif (ret)\n\t\treturn ret;\n\n\tret = -EINVAL;\n',
    '\tret = hfi_session_get_property(inst, ptype, &hprop);\n\tif (ret) {\n'
    '\t\tdev_err(inst->core->dev, "A6L hfi3d: get_bufreq type %u: get_property %d\\n", type, ret);\n\t\treturn ret;\n\t}\n\n\tret = -EINVAL;\n')
# hfi_parser.c: hfi3b's fill also copied cap_bufs_mode_dynamic=true from the v4 table into the encoder entries, but
# the SDM660 firmware reports static buffer mode for its encoders (dyn 0 in out3). With dyn=1 the driver would skip
# registering output buffers with the firmware (is_dynamic_bufmode) -> keep the firmware's value.
sub('hfi_parser.c', '\t\tif (!cap->cap_bufs_mode_dynamic && dc->cap_bufs_mode_dynamic)\n\t\t\tcap->cap_bufs_mode_dynamic = true;\n',
    '\t\t/* A6L hfi3d: keep the firmware buffer mode (encoders report static mode) */\n')
print('hfi3d applied')
