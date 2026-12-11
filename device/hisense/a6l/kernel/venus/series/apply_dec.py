#!/usr/bin/env python3
"""A6L venus "prod4" = prod3 + HFI 3xx DECODER fixes (vdec.c only; venus-core/venus-enc sources unchanged).
Applied ON TOP of apply_hfi3b..3f + prod + cold + prod3. Audit of the decoder against what broke the encoder:
 - caps: the HFI3 fill already covers the 12 decoder codecs (firmware lists FRAME_WIDTH etc. for decoders; 2 types
   added each); decoders keep the firmware's DYNAMIC buffer mode; capture NV12 is listed on HFI_BUFFER_OUTPUT, so venus
   uses linear NV12 directly (no UBWC DPB + OUTPUT2 split) -> what Android/minigbm want;
 - properties: every HFI property vdec.c sets is packetizable on 3xx except WORK_ROUTE, which is IRIS2-guarded;
 - EOS: V4L2_DEC_CMD_STOP sends the EOS ETB with the fake address 0xdeadb000 -> the same session error 0x1001 the
   encoder hit on HFI 3xx (hfi3f) -> use a real mapped per-instance buffer (a6l_eos_real, venus_dec param, default 1);
 - runtime PM: vdec_session_release()/vdec_close() put without a successful get (same underflow as venc) -> balanced.
usage: apply_dec.py <venus dir copy>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('vdec.c', '#include "vdec.h"\n',
    '#include "vdec.h"\n\n#include <linux/dma-mapping.h>\n#include <linux/moduleparam.h>\n'
    'static bool a6l_eos_real = true;\nmodule_param(a6l_eos_real, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_eos_real, "A6L: HFI 3xx: decoder EOS ETB with a real mapped buffer instead of 0xdeadb000");\n')
sub('vdec.c', '''		if (IS_IRIS2(inst->core) && is_fw_rev_or_older(inst->core, 1, 0, 87))
			fdata.device_addr = 0;
		else
			fdata.device_addr = 0xdeadb000;
''', '''		if (IS_IRIS2(inst->core) && is_fw_rev_or_older(inst->core, 1, 0, 87))
			fdata.device_addr = 0;
		else
			fdata.device_addr = 0xdeadb000;

		/* A6L prod4: the HFI 3xx firmware rejects the fake address (session error 0x1001) */
		if (IS_V3(inst->core) && a6l_eos_real) {
			if (!inst->a6l_eos_va) {
				inst->a6l_eos_size = PAGE_ALIGN(max_t(u32, inst->input_buf_size, SZ_4K));
				inst->a6l_eos_va = dma_alloc_attrs(inst->core->dev, inst->a6l_eos_size,
								   &inst->a6l_eos_da, GFP_KERNEL,
								   DMA_ATTR_WRITE_COMBINE);
				if (inst->a6l_eos_va)
					memset(inst->a6l_eos_va, 0, inst->a6l_eos_size);
			}
			if (inst->a6l_eos_va) {
				fdata.device_addr = inst->a6l_eos_da;
				fdata.alloc_len = inst->a6l_eos_size;
				fdata.filled_len = 0;
				fdata.offset = 0;
			} else {
				dev_err(inst->core->dev, "A6L prod4: decoder EOS buffer alloc failed\\n");
			}
		}
''')
sub('vdec.c', '''	struct venus_core *core = inst->core;
	int ret, abort = 0;

	vdec_pm_get(inst);
''', '''	struct venus_core *core = inst->core;
	int ret, abort = 0;
	bool a6l_pm = !vdec_pm_get(inst);
''')
sub('vdec.c', '''	venus_helper_free_dpb_bufs(inst);
	venus_pm_load_scale(inst);
	INIT_LIST_HEAD(&inst->registeredbufs);
	mutex_unlock(&inst->lock);

	venus_pm_release_core(inst);
	vdec_pm_put(inst, false);
}
''', '''	venus_helper_free_dpb_bufs(inst);
	venus_pm_load_scale(inst);
	INIT_LIST_HEAD(&inst->registeredbufs);
	if (inst->a6l_eos_va) {
		dma_free_attrs(inst->core->dev, inst->a6l_eos_size, inst->a6l_eos_va, inst->a6l_eos_da,
			       DMA_ATTR_WRITE_COMBINE);
		inst->a6l_eos_va = NULL;
	}
	mutex_unlock(&inst->lock);

	venus_pm_release_core(inst);
	if (a6l_pm)
		vdec_pm_put(inst, false);
}
''')
sub('vdec.c', '''	vdec_pm_get(inst);
	cancel_work_sync(&inst->delayed_process_work);
	venus_close_common(inst, file);
	ida_destroy(&inst->dpb_ids);
	vdec_pm_put(inst, false);
''', '''	bool a6l_pm = !vdec_pm_get(inst);

	cancel_work_sync(&inst->delayed_process_work);
	venus_close_common(inst, file);
	ida_destroy(&inst->dpb_ids);
	if (a6l_pm)
		vdec_pm_put(inst, false);
''')
print('dec applied')
