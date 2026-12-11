#!/usr/bin/env python3
"""A6L hfi3f, applied ON TOP of apply_hfi3b/3c/3d/3e (copy of drivers/media/platform/qcom/venus).
Symptom (hfi3e, out6b stage 5): the frame IS encoded (EBD 0x221007 + FBD 0x221008 within 17 ms), but
V4L2_ENC_CMD_STOP sends the EOS ETB with the fake device address 0xdeadb000; the HFI 3xx firmware answers
SESSION_ERROR 0x1001 (bad parameter), the session dies, DQBUF -> EIO.
Fix (HFI 3xx only, a6l_eos_real=1 default, venus_enc param): EOS ETB uses a REAL, SMMU-mapped buffer: a per-instance
DMA buffer of input_buf_size (allocated once on the first STOP via dma_alloc_attrs(core->dev), freed in
venc_release_session), alloc_len = its size, filled_len 0, offset 0, flags EOS - like downstream msm-4.4, where EOS
is an empty input buffer with the EOS flag. clnt_data stays 0 (no vb2 buffer is completed for it).
Note on 'vcodec0 now 0' (out6b): with only venus-enc loaded, core->vcodec0_clks[0] is NULL (it is filled by
vdec_get_v3); the encoder clock is vcodec1_clks[0] ("vcodec0_core" of the video-encoder node), which is the one that
is set ('vcodec1 ret 0'). clk_set_rate(NULL) = 0 and clk_get_rate(NULL) = 0, so nothing is wrong there; the log line
now names the encoder clock and prints its rate."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('core.h', '\tenum venus_enc_state enc_state;\n',
    '\tenum venus_enc_state enc_state;\n'
    '\t/* A6L hfi3f: real buffer for the HFI 3xx encoder EOS ETB */\n'
    '\tvoid *a6l_eos_va;\n\tdma_addr_t a6l_eos_da;\n\tsize_t a6l_eos_size;\n')
sub('venc.c', 'static bool a6l_t8x8;\n',
    'static bool a6l_t8x8;\n'
    'static bool a6l_eos_real = true;\nmodule_param(a6l_eos_real, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_eos_real, "A6L: HFI 3xx: EOS ETB with a real mapped buffer instead of 0xdeadb000");\n')
sub('venc.c', '\t\tfdata.buffer_type = HFI_BUFFER_INPUT;\n\t\tfdata.flags |= HFI_BUFFERFLAG_EOS;\n\t\tfdata.device_addr = 0xdeadb000;\n',
    '\t\tfdata.buffer_type = HFI_BUFFER_INPUT;\n\t\tfdata.flags |= HFI_BUFFERFLAG_EOS;\n\t\tfdata.device_addr = 0xdeadb000;\n'
    '\t\tif (IS_V3(inst->core) && a6l_eos_real) {\n'
    '\t\t\tif (!inst->a6l_eos_va) {\n'
    '\t\t\t\tinst->a6l_eos_size = PAGE_ALIGN(max_t(u32, inst->input_buf_size, SZ_4K));\n'
    '\t\t\t\tinst->a6l_eos_va = dma_alloc_attrs(inst->core->dev, inst->a6l_eos_size,\n'
    '\t\t\t\t\t\t\t    &inst->a6l_eos_da, GFP_KERNEL,\n'
    '\t\t\t\t\t\t\t    DMA_ATTR_WRITE_COMBINE);\n'
    '\t\t\t\tif (inst->a6l_eos_va)\n\t\t\t\t\tmemset(inst->a6l_eos_va, 0, inst->a6l_eos_size);\n'
    '\t\t\t}\n'
    '\t\t\tif (inst->a6l_eos_va) {\n'
    '\t\t\t\tfdata.device_addr = inst->a6l_eos_da;\n'
    '\t\t\t\tfdata.alloc_len = inst->a6l_eos_size;\n'
    '\t\t\t\tfdata.filled_len = 0;\n\t\t\t\tfdata.offset = 0;\n'
    '\t\t\t} else {\n'
    '\t\t\t\tdev_err(inst->core->dev, "A6L hfi3f: EOS buffer alloc failed, using 0xdeadb000\\n");\n'
    '\t\t\t}\n'
    '\t\t\tpr_warn("A6L hfi3f EOS ETB: addr %#x alloc_len %u\\n", fdata.device_addr, fdata.alloc_len);\n'
    '\t\t}\n')
sub('venc.c', '\tret = hfi_session_deinit(inst);\n\tif (ret || inst->session_error)\n\t\thfi_session_abort(inst);\n\n\tmutex_unlock(&inst->lock);\n',
    '\tret = hfi_session_deinit(inst);\n\tif (ret || inst->session_error)\n\t\thfi_session_abort(inst);\n\n'
    '\tif (inst->a6l_eos_va) {\n'
    '\t\tdma_free_attrs(inst->core->dev, inst->a6l_eos_size, inst->a6l_eos_va, inst->a6l_eos_da,\n'
    '\t\t\t       DMA_ATTR_WRITE_COMBINE);\n'
    '\t\tinst->a6l_eos_va = NULL;\n\t}\n\n'
    '\tmutex_unlock(&inst->lock);\n')
# clearer vcodec log
sub('pm_helpers.c', '\tpr_warn("A6L hfi3e core_clks_set_rate: vcodec1 ret %d\\n", ret);\n',
    '\tpr_warn("A6L hfi3e core_clks_set_rate: vcodec1 (encoder subcore) ret %d now %lu (vcodec0 = decoder slot, NULL without venus-dec)\\n",\n'
    '\t\tret, clk_get_rate(core->vcodec1_clks[0]));\n')
print('hfi3f applied')
