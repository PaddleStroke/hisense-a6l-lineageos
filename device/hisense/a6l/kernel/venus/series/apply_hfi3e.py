#!/usr/bin/env python3
"""A6L hfi3e, applied ON TOP of apply_hfi3b/3c/3d (copy of drivers/media/platform/qcom/venus).
Symptom (hfi3d, out5-freeze): the first encode froze the whole phone; the log ring lost the last seconds.
Adds:
 - step markers: pr_warn("A6L hfi3e > func:line") at the entry of every function on the encoder REQBUFS/STREAMON/
   buffer/clock/power path (budget venus_core.a6l_marks, default 600, writable; re-arm with echo N >), plus explicit
   before/after markers around every clock rate change, interconnect vote and vcodec power-control register write;
   pr_warn so they reach the consoles (incl. the ramoops console) with kernel.printk >= 5;
 - hard-IRQ storm detector: venus_isr logs every 20000th interrupt with the wrapper status;
 - bisect knobs (venus_core, all writable):
     a6l_skip_scale=1  never change clock rates in load_scale_v1 (core stays at the a6l_clk_init 133.33 MHz,
                       vcodec0 stays where it is);
     a6l_fixed_freq=N  use N Hz instead of the load table in load_scale_v1;
     a6l_skip_bw=1     skip the video-mem interconnect vote changes in load_scale_bw.
usage: apply_hfi3e.py <venus dir copy>"""
import re, sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

MARK = '\tint a6l_m_ __maybe_unused = a6l_mark(__func__, __LINE__);\n'

def mark_functions(path, names):
    p = d / path; s = p.read_text(); done = []
    for n in names:
        # definition: name( at line start or after a return type on the same line, params, then "\n{\n"
        m = re.search(r'(?m)^(?:[A-Za-z_][\w \*]*?\b)?' + re.escape(n) + r'\([^;{]*?\)\n\{\n', s)
        assert m, (path, n)
        i = m.end()
        s = s[:i] + MARK + s[i:]
        done.append(n)
    p.write_text(s)
    return done

# core.h: marker helper + knobs shared by venus-core and venus-enc
sub('core.h', 'void venus_close_common(struct venus_inst *inst, struct file *filp);\n#endif\n', '''void venus_close_common(struct venus_inst *inst, struct file *filp);

/* A6L hfi3e: synchronous step markers (budget: venus_core.a6l_marks) */
extern int venus_a6l_marks;
static inline int a6l_mark(const char *f, int l)
{
	if (READ_ONCE(venus_a6l_marks) > 0) {
		WRITE_ONCE(venus_a6l_marks, venus_a6l_marks - 1);
		pr_warn("A6L hfi3e > %s:%d\\n", f, l);
	}
	return 0;
}
#endif
''')
s = (d / 'core.h').read_text()
assert 'venus_a6l_marks' in s, 'core.h tail not patched'
sub('core.c', 'static bool a6l_keep_on = true;\n',
    'int venus_a6l_marks = 600;\nEXPORT_SYMBOL_GPL(venus_a6l_marks);\nmodule_param_named(a6l_marks, venus_a6l_marks, int, 0644);\n'
    'MODULE_PARM_DESC(a6l_marks, "A6L: remaining step-marker budget");\n\nstatic bool a6l_keep_on = true;\n')

venc = ['venc_queue_setup', 'venc_start_streaming', 'venc_vb2_buf_queue', 'venc_buf_done', 'venc_event_notify',
        'venc_release_session', 'venc_buf_cleanup', 'venc_verify_conf', 'venc_pm_get', 'venc_pm_put',
        'venc_encoder_cmd', 'venc_close', 'venc_buf_init', 'venc_init_session', 'venc_set_properties',
        'venc_runtime_suspend', 'venc_runtime_resume']
helpers = ['venus_helper_intbufs_alloc', 'intbufs_set_buffer', 'session_register_bufs', 'venus_helper_get_bufreq',
           'venus_helper_set_num_bufs', 'venus_helper_set_bufsize', 'venus_helper_vb2_buf_init',
           'venus_helper_vb2_buf_prepare', 'venus_helper_vb2_buf_queue', 'venus_helper_vb2_stop_streaming',
           'venus_helper_process_initial_cap_bufs', 'venus_helper_process_initial_out_bufs',
           'venus_helper_vb2_start_streaming', 'venus_helper_m2m_device_run', 'venus_helper_session_init',
           'venus_helper_buffers_done', 'venus_helper_unregister_bufs', 'venus_helper_intbufs_free',
           'intbufs_unset_buffers', 'venus_helper_set_raw_format', 'venus_helper_set_color_format']
pm = ['core_clks_set_rate', 'load_scale_bw', 'load_scale_v1', 'vcodec_clks_enable', 'vcodec_clks_disable',
      'venc_power_v3', 'venc_get_v3', 'core_power_v1', 'core_clks_enable', 'core_clks_disable']
hfi = ['hfi_session_start', 'hfi_session_stop', 'hfi_session_load_res', 'hfi_session_unload_res',
       'hfi_session_set_buffers', 'hfi_session_unset_buffers', 'hfi_session_process_buf', 'hfi_session_flush',
       'hfi_session_deinit', 'hfi_session_abort', 'hfi_session_continue', 'hfi_session_init',
       'hfi_session_get_property']
marked = mark_functions('venc.c', venc) + mark_functions('helpers.c', helpers) + mark_functions('pm_helpers.c', pm) \
    + mark_functions('hfi.c', hfi)

# explicit markers around the risky operations
sub('pm_helpers.c', '\tret = dev_pm_opp_set_rate(core->dev, freq);\n\tif (ret)\n\t\treturn ret;\n\n\tif (!res->vcodec_clks_num)\n',
    '\tpr_warn("A6L hfi3e core_clks_set_rate %lu: core (opp) ...\\n", freq);\n'
    '\tret = dev_pm_opp_set_rate(core->dev, freq);\n'
    '\tpr_warn("A6L hfi3e core_clks_set_rate: core ret %d now %lu\\n", ret, clk_get_rate(core->clks[0]));\n'
    '\tif (ret)\n\t\treturn ret;\n\n\tif (!res->vcodec_clks_num)\n')
sub('pm_helpers.c', 'set_rates:\n\tret = clk_set_rate(core->vcodec0_clks[0], freq);\n\tif (ret)\n\t\treturn ret;\n\n\tret = clk_set_rate(core->vcodec1_clks[0], freq);\n',
    'set_rates:\n\tpr_warn("A6L hfi3e core_clks_set_rate: vcodec0 ...\\n");\n'
    '\tret = clk_set_rate(core->vcodec0_clks[0], freq);\n'
    '\tpr_warn("A6L hfi3e core_clks_set_rate: vcodec0 ret %d now %lu\\n", ret, clk_get_rate(core->vcodec0_clks[0]));\n'
    '\tif (ret)\n\t\treturn ret;\n\n\tret = clk_set_rate(core->vcodec1_clks[0], freq);\n'
    '\tpr_warn("A6L hfi3e core_clks_set_rate: vcodec1 ret %d\\n", ret);\n')
sub('pm_helpers.c', '\treturn icc_set_bw(core->video_path, total_avg, total_peak);\n}\n',
    '\tif (a6l_skip_bw) {\n\t\tpr_warn("A6L hfi3e load_scale_bw: SKIPPED (a6l_skip_bw) avg %u peak %u\\n", total_avg, total_peak);\n'
    '\t\treturn 0;\n\t}\n'
    '\tpr_warn("A6L hfi3e load_scale_bw: icc video-mem avg %u peak %u ...\\n", total_avg, total_peak);\n'
    '\t{\n\t\tint r = icc_set_bw(core->video_path, total_avg, total_peak);\n\n'
    '\t\tpr_warn("A6L hfi3e load_scale_bw: ret %d\\n", r);\n\t\treturn r;\n\t}\n}\n')
sub('pm_helpers.c', '\t\tfreq = table[i].freq;\n\t}\n\nset_freq:\n\n\tret = core_clks_set_rate(core, freq);\n',
    '\t\tfreq = table[i].freq;\n\t}\n\nset_freq:\n\n\tpr_warn("A6L hfi3e load_scale_v1: mbs/s %u -> freq %lu (skip_scale %d fixed %lu)\\n", mbs_per_sec, freq,\n'
    '\t\ta6l_skip_scale, a6l_fixed_freq);\n'
    '\tif (a6l_fixed_freq)\n\t\tfreq = a6l_fixed_freq;\n'
    '\tif (a6l_skip_scale)\n\t\tret = 0;\n\telse\n\t\tret = core_clks_set_rate(core, freq);\n')
sub('pm_helpers.c', '\tif (enable)\n\t\twritel(0, ctrl);\n\telse\n\t\twritel(1, ctrl);\n}\n',
    '\tpr_warn("A6L hfi3e vcodec_control_v3: %s ctrl +%#lx <- %d ...\\n", session_type == VIDC_SESSION_TYPE_DEC ? "dec" : "enc",\n'
    '\t\t(unsigned long)(ctrl - core->wrapper_base), enable ? 0 : 1);\n'
    '\tif (enable)\n\t\twritel(0, ctrl);\n\telse\n\t\twritel(1, ctrl);\n'
    '\tpr_warn("A6L hfi3e vcodec_control_v3: written\\n");\n}\n')
sub('pm_helpers.c', 'static bool a6l_clk_init = true;\n',
    'static bool a6l_clk_init = true;\n'
    'static bool a6l_skip_scale;\nmodule_param(a6l_skip_scale, bool, 0644);\n'
    'static unsigned long a6l_fixed_freq;\nmodule_param(a6l_fixed_freq, ulong, 0644);\n'
    'static bool a6l_skip_bw;\nmodule_param(a6l_skip_bw, bool, 0644);\n')
# the knobs are used in functions defined before core_clks_enable? check order: load_scale_* come after -> fine
# IRQ storm detector
sub('hfi_venus.c', '\tstatus = readl(wrapper_base + WRAPPER_INTR_STATUS);\n',
    '\tstatus = readl(wrapper_base + WRAPPER_INTR_STATUS);\n'
    '\t{\n\t\tstatic unsigned int a6l_irqs;\n\n\t\tif (++a6l_irqs % 20000 == 0)\n'
    '\t\t\tpr_warn("A6L hfi3e venus_isr: %u interrupts, status %#x\\n", a6l_irqs, status);\n\t}\n')
print('hfi3e applied:', len(marked), 'functions marked')
