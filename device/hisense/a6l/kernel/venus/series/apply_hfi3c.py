#!/usr/bin/env python3
"""A6L hfi3c, applied ON TOP of apply_hfi3b.py to a copy of drivers/media/platform/qcom/venus.
Symptom (hfi3b, out3): formats OK, REQBUFS -> -ETIMEDOUT (1 s) on the first session command, no kernel error.
Analysis: probe ends with pm_runtime_put_sync() -> venus_runtime_suspend -> venus_suspend_3xx power collapse
(PC_PREP, TZ set_remote_state(suspend), AXI halt, clocks off). REQBUFS -> venc_pm_get -> runtime resume
(TZ set_remote_state(resume) + venus_run) -> SESSION_INIT gets no answer. HFI 3xx power collapse is the
prime suspect on SDM660 (sys init at probe, before any collapse, works). The core clock also stays at
XO 19.2 MHz until load_scale (v3 core_clks_enable sets no rate).
Changes:
 - venus-core param a6l_keep_on (bool, default 1, 0444): skip the probe's final pm_runtime_put_sync, so the core
   is never power-collapsed while the module is loaded (CX NOM vote and Venus clocks stay on: diagnostic/bring-up);
 - venus-core param a6l_clk_init (bool, default 1, 0644): on HFI 3xx set the "core" clock to the lowest table rate
   (133.33 MHz) when enabling it (as v6/lite do for all their clocks);
 - venus-core param a6l_hfi_trace (int, default 400, 0644): dev_info for every HFI command packet written and
   every message read (type, size, first payload words) until the budget is used; echo N > to re-arm;
 - dev_info/dev_err around runtime suspend/resume, venus_suspend_3xx, venus_power_on/off, and session wait timeouts.
usage: apply_hfi3c.py <venus dir copy (already hfi3b)>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

# ---- hfi_venus.c: trace + power path logs ----
sub('hfi_venus.c', '#include "firmware.h"\n',
    '#include "firmware.h"\n\n#include <linux/moduleparam.h>\n'
    'static int a6l_hfi_trace = 400;\nmodule_param(a6l_hfi_trace, int, 0644);\n'
    'MODULE_PARM_DESC(a6l_hfi_trace, "A6L: log this many HFI packets (TX+RX), then stop");\n')
sub('hfi_venus.c', '\thdev->last_packet_type = cmd_packet->pkt_type;\n',
    '\thdev->last_packet_type = cmd_packet->pkt_type;\n'
    '\tif (a6l_hfi_trace > 0) {\n\t\tconst u32 *w = pkt;\n\n\t\ta6l_hfi_trace--;\n'
    '\t\tdev_info(dev, "A6L hfi3c TX %#x size %u sync %d w2 %#x w3 %#x w4 %#x\\n", cmd_packet->pkt_type,\n'
    '\t\t\t cmd_packet->size, sync, cmd_packet->size >= 12 ? w[2] : 0,\n'
    '\t\t\t cmd_packet->size >= 16 ? w[3] : 0, cmd_packet->size >= 20 ? w[4] : 0);\n\t}\n')
sub('hfi_venus.c', '\twhile (!venus_iface_msgq_read(hdev, pkt)) {\n\t\tmsg_ret = hfi_process_msg_packet(core, pkt);\n',
    '\twhile (!venus_iface_msgq_read(hdev, pkt)) {\n'
    '\t\tif (a6l_hfi_trace > 0) {\n\t\t\tconst u32 *w = pkt;\n\n\t\t\ta6l_hfi_trace--;\n'
    '\t\t\tdev_info(core->dev, "A6L hfi3c RX %#x size %u w2 %#x w3 %#x w4 %#x\\n", w[1], w[0],\n'
    '\t\t\t\t w[0] >= 12 ? w[2] : 0, w[0] >= 16 ? w[3] : 0, w[0] >= 20 ? w[4] : 0);\n\t\t}\n'
    '\t\tmsg_ret = hfi_process_msg_packet(core, pkt);\n')
sub('hfi_venus.c', '\tret = venus_set_hw_state_suspend(hdev->core);\n\tif (ret)\n\t\treturn ret;\n\n\tret = venus_halt_axi(hdev);\n\tif (ret)\n\t\treturn ret;\n\n\thdev->power_enabled = false;\n',
    '\tret = venus_set_hw_state_suspend(hdev->core);\n'
    '\tdev_info(hdev->core->dev, "A6L hfi3c power_off: set_hw_state_suspend ret %d\\n", ret);\n'
    '\tif (ret)\n\t\treturn ret;\n\n\tret = venus_halt_axi(hdev);\n'
    '\tdev_info(hdev->core->dev, "A6L hfi3c power_off: halt_axi ret %d\\n", ret);\n'
    '\tif (ret)\n\t\treturn ret;\n\n\thdev->power_enabled = false;\n')
sub('hfi_venus.c', '\tret = venus_set_hw_state_resume(hdev->core);\n\tif (ret)\n\t\tgoto err;\n\n\tret = venus_run(hdev);\n\tif (ret)\n\t\tgoto err_suspend;\n',
    '\tret = venus_set_hw_state_resume(hdev->core);\n'
    '\tdev_info(hdev->core->dev, "A6L hfi3c power_on: set_hw_state_resume ret %d\\n", ret);\n'
    '\tif (ret)\n\t\tgoto err;\n\n\tret = venus_run(hdev);\n'
    '\tdev_info(hdev->core->dev, "A6L hfi3c power_on: venus_run ret %d\\n", ret);\n'
    '\tif (ret)\n\t\tgoto err_suspend;\n')
sub('hfi_venus.c', '\tif (!hdev->suspended)\n\t\tgoto unlock;\n\n\tret = venus_power_on(hdev);\n',
    '\tdev_info(core->dev, "A6L hfi3c venus_resume: suspended %d power_enabled %d\\n", hdev->suspended,\n'
    '\t\t hdev->power_enabled);\n'
    '\tif (!hdev->suspended)\n\t\tgoto unlock;\n\n\tret = venus_power_on(hdev);\n')
sub('hfi_venus.c', '\tctrl_status = readl(cpu_cs_base + CPU_CS_SCIACMDARG0);\n\tif (ctrl_status & CPU_CS_SCIACMDARG0_PC_READY)\n\t\tgoto power_off;\n',
    '\tctrl_status = readl(cpu_cs_base + CPU_CS_SCIACMDARG0);\n'
    '\tdev_info(dev, "A6L hfi3c suspend_3xx: ctrl_status %#x\\n", ctrl_status);\n'
    '\tif (ctrl_status & CPU_CS_SCIACMDARG0_PC_READY)\n\t\tgoto power_off;\n', count=1)
sub('hfi_venus.c', '\tret = readx_poll_timeout(venus_cpu_idle_and_pc_ready, hdev, val, val,\n\t\t\t\t 1500, 100 * 1500);\n\tif (ret)\n\t\treturn ret;\n\npower_off:\n',
    '\tret = readx_poll_timeout(venus_cpu_idle_and_pc_ready, hdev, val, val,\n\t\t\t\t 1500, 100 * 1500);\n'
    '\tif (ret) {\n\t\tdev_err(dev, "A6L hfi3c suspend_3xx: idle+PC_READY poll %d\\n", ret);\n\t\treturn ret;\n\t}\n\npower_off:\n')

# ---- core.c: keep_on + runtime PM logs ----
sub('core.c', '#include <media/videobuf2-v4l2.h>\n',
    '#include <media/videobuf2-v4l2.h>\n#include <linux/moduleparam.h>\n\n'
    'static bool a6l_keep_on = true;\nmodule_param(a6l_keep_on, bool, 0444);\n'
    'MODULE_PARM_DESC(a6l_keep_on, "A6L: never runtime-suspend (power-collapse) the core after probe");\n', count=1)
sub('core.c', '\tret = pm_runtime_put_sync(dev);\n\tif (ret) {\n\t\tpm_runtime_get_noresume(dev);\n\t\tgoto err_of_depopulate;\n\t}\n',
    '\tif (a6l_keep_on) {\n\t\tdev_info(dev, "A6L hfi3c: a6l_keep_on: core stays powered (no runtime power collapse)\\n");\n'
    '\t} else {\n\t\tret = pm_runtime_put_sync(dev);\n\t\tdev_info(dev, "A6L hfi3c: probe pm_runtime_put_sync %d\\n", ret);\n'
    '\t\tif (ret) {\n\t\t\tpm_runtime_get_noresume(dev);\n\t\t\tgoto err_of_depopulate;\n\t\t}\n\t}\n')
sub('core.c', '\tret = hfi_core_suspend(core);\n\tif (ret)\n\t\treturn ret;\n',
    '\tret = hfi_core_suspend(core);\n\tdev_info(dev, "A6L hfi3c runtime_suspend: hfi_core_suspend %d\\n", ret);\n'
    '\tif (ret)\n\t\treturn ret;\n')
sub('core.c', '\treturn hfi_core_resume(core, false);\n}\n',
    '\tret = hfi_core_resume(core, false);\n\tdev_info(dev, "A6L hfi3c runtime_resume: hfi_core_resume %d\\n", ret);\n'
    '\treturn ret;\n}\n')

# ---- hfi.c: session wait timeouts ----
sub('hfi.c', '\tret = wait_for_completion_timeout(&inst->done, TIMEOUT);\n\tif (!ret)\n\t\treturn -ETIMEDOUT;\n\n\tif (inst->error != HFI_ERR_NONE)\n\t\treturn -EIO;\n',
    '\tret = wait_for_completion_timeout(&inst->done, TIMEOUT);\n\tif (!ret) {\n'
    '\t\tdev_err(inst->core->dev, "A6L hfi3c: session wait TIMEOUT (inst state %d) %pS\\n", inst->state,\n'
    '\t\t\t__builtin_return_address(0));\n\t\treturn -ETIMEDOUT;\n\t}\n\n'
    '\tif (inst->error != HFI_ERR_NONE) {\n'
    '\t\tdev_err(inst->core->dev, "A6L hfi3c: session error %#x (inst state %d)\\n", inst->error, inst->state);\n'
    '\t\treturn -EIO;\n\t}\n')

# ---- pm_helpers.c: core clock rate at enable on HFI 3xx ----
sub('pm_helpers.c', 'static int core_clks_enable(struct venus_core *core)\n',
    '#include <linux/moduleparam.h>\nstatic bool a6l_clk_init = true;\nmodule_param(a6l_clk_init, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_clk_init, "A6L: HFI 3xx: set the core clock to the lowest table rate when enabling it");\n\n'
    'static int core_clks_enable(struct venus_core *core)\n')
sub('pm_helpers.c', '\t\tif (IS_V6(core) || (IS_V4(core) && is_lite(core))) {\n\t\t\tret = clk_set_rate(core->clks[i], freq);\n',
    '\t\tif (IS_V6(core) || (IS_V4(core) && is_lite(core)) ||\n\t\t    (a6l_clk_init && IS_V3(core) && i == 0)) {\n'
    '\t\t\tret = clk_set_rate(core->clks[i], freq);\n'
    '\t\t\tif (IS_V3(core))\n\t\t\t\tdev_info(dev, "A6L hfi3c: core clk set %lu ret %d now %lu\\n", freq, ret,\n'
    '\t\t\t\t\t clk_get_rate(core->clks[i]));\n')
print('hfi3c applied')
