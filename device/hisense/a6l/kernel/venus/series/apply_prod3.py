#!/usr/bin/env python3
"""A6L venus "prod3", applied ON TOP of apply_hfi3b..3f + apply_prod.py + apply_cold.py.
Round 12 (cold resume): "boot 0 resume 0 init -110" - the re-authenticated firmware never answered SYS_INIT.
Diagnosis (source): venus_boot_core() waits for CPU_CS_SCIACMDARG0 != 0 after writing VIDC_CTRL_INIT. On probe that
register is 0 (fresh); after the cold suspend it still holds the OLD firmware's status (e.g. 0x40000001/0x101 seen in
out8), so the wait ends at once, the host posts SYS_INIT + soft interrupt before the new image has initialised its
queues, the doorbell is lost and SYS_INIT is never processed. (The driver's sys-error recovery has the same blind spot.)
Fix:
 - cold suspend: after pas_shutdown (clocks still on) clear CPU_CS_SCIACMDARG0 and VIDC_CTRL_INIT;
 - cold resume: after power-on, before venus_boot: log and clear them again (stale if the GDSC kept its state);
 - venus_boot_core (HFI 3xx): wait for the INIT_STATUS bit with no error bits, not just "non-zero";
 - cold resume retries the full shutdown+boot once if SYS_INIT still times out; logs ARG0/INTR_STATUS on failure;
 - knob a6l_cold_tz_resume (default 1 = same as probe): 0 skips TZ set_remote_state(RESUME) after a fresh boot.
Runtime-PM balance: venc_release_session()/venc_close() called venc_pm_put() even when venc_pm_get() had failed
(round 12: "video-encoder: Runtime PM usage count underflow!" twice) -> put only after a successful get."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

# ---- hfi_venus.c: stricter boot wait on HFI 3xx + exported helpers ----
sub('hfi_venus.c', '\twhile (!ctrl_status && count < max_tries) {\n', '\twhile (count < max_tries) {\n')
sub('hfi_venus.c', '\t\tusleep_range(500, 1000);\n\t\tcount++;\n\t}\n\n\tif (count >= max_tries)',
    '\t\t/* A6L prod3: on HFI 3xx non-zero is only "ready" with INIT_STATUS set and no error bits */\n'
    '\t\tif (ctrl_status && (!IS_V3(hdev->core) ||\n'
    '\t\t    ((ctrl_status & CPU_CS_SCIACMDARG0_INIT_STATUS_MASK) &&\n'
    '\t\t     !(ctrl_status & CPU_CS_SCIACMDARG0_ERROR_STATUS_MASK))))\n\t\t\tbreak;\n'
    '\t\tusleep_range(500, 1000);\n\t\tcount++;\n\t}\n\n\tif (count >= max_tries)')
p = d / 'hfi_venus.c'; s = p.read_text()
s += '''
/* A6L prod3: cold-cycle helpers (HFI 3xx) */
void venus_a6l_clear_boot_status(struct venus_core *core, const char *when)
{
	u32 arg0 = readl(core->cpu_cs_base + CPU_CS_SCIACMDARG0);
	u32 intr = readl(core->wrapper_base + WRAPPER_INTR_STATUS);

	dev_info(core->dev, "A6L venus %s: ARG0 %#x INTR_STATUS %#x -> clearing ARG0/CTRL_INIT\\n", when, arg0, intr);
	writel(0, core->cpu_cs_base + CPU_CS_SCIACMDARG0);
	writel(0, core->cpu_cs_base + VIDC_CTRL_INIT);
	wmb();
}
EXPORT_SYMBOL_GPL(venus_a6l_clear_boot_status);

void venus_a6l_report(struct venus_core *core, const char *when)
{
	dev_info(core->dev, "A6L venus %s: ARG0 %#x INTR_STATUS %#x\\n", when,
		 readl(core->cpu_cs_base + CPU_CS_SCIACMDARG0), readl(core->wrapper_base + WRAPPER_INTR_STATUS));
}
EXPORT_SYMBOL_GPL(venus_a6l_report);

/* power-on after a fresh PAS boot without TZ set_remote_state(RESUME) (a6l_cold_tz_resume=0) */
int venus_a6l_power_on_fresh(struct venus_core *core)
{
	struct venus_hfi_device *hdev = to_hfi_priv(core);
	int ret;

	mutex_lock(&hdev->lock);
	ret = venus_run(hdev);
	if (!ret) {
		hdev->power_enabled = true;
		hdev->suspended = false;
	}
	mutex_unlock(&hdev->lock);
	return ret;
}
EXPORT_SYMBOL_GPL(venus_a6l_power_on_fresh);
'''
p.write_text(s)
sub('hfi_venus.h', 'void venus_hfi_queues_reinit(struct venus_core *core);\n',
    'void venus_hfi_queues_reinit(struct venus_core *core);\n'
    'void venus_a6l_clear_boot_status(struct venus_core *core, const char *when);\n'
    'void venus_a6l_report(struct venus_core *core, const char *when);\n'
    'int venus_a6l_power_on_fresh(struct venus_core *core);\n')
# ---- core.c ----
p = d / 'core.c'; s = p.read_text()
if '#include "hfi_venus.h"' not in s:
    s = s.replace('#include "firmware.h"\n', '#include "firmware.h"\n#include "hfi_venus.h"\n', 1)
p.write_text(s)
sub('core.c', 'static bool a6l_cold_pc = true;\n',
    'static bool a6l_cold_pc = true;\n'
    'static bool a6l_cold_tz_resume = true;\nmodule_param(a6l_cold_tz_resume, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_cold_tz_resume, "A6L: cold resume calls TZ set_remote_state(RESUME) like probe (0 = skip)");\n')
sub('core.c', '''		ret = venus_shutdown(core);
		hfi_reinit(core);
		core->a6l_cold = true;
''', '''		ret = venus_shutdown(core);
		venus_a6l_clear_boot_status(core, "cold suspend");
		hfi_reinit(core);
		core->a6l_cold = true;
''')
sub('core.c', '''	if (core->a6l_cold) {
		ktime_t t0 = ktime_get();
		int r1, r2 = -EINVAL, r3 = -EINVAL;

		core->a6l_cold = false;
		r1 = venus_boot(core);
		if (!r1)
			r2 = hfi_core_resume(core, true);
		enable_irq(core->irq);
		if (!r1 && !r2)
			r3 = hfi_core_init(core);
		ret = r1 ? r1 : r2 ? r2 : r3;
		dev_info(dev, "A6L venus cold resume: boot %d resume %d init %d in %lld ms\\n", r1, r2, r3,
			 ktime_ms_delta(ktime_get(), t0));
		if (ret) {
			/* leave it cold so the next resume retries the full boot */
			disable_irq(core->irq);
			if (!r1)
				venus_shutdown(core);
			hfi_reinit(core);
			core->a6l_cold = true;
		}
		return ret;
	}
''', '''	if (core->a6l_cold) {
		ktime_t t0 = ktime_get();
		int r1, r2, r3, attempt;

		for (attempt = 1; attempt <= 2; attempt++) {
			r2 = r3 = -EINVAL;
			core->a6l_cold = false;
			venus_a6l_clear_boot_status(core, "cold resume (pre-boot)");
			r1 = venus_boot(core);
			if (!r1)
				r2 = a6l_cold_tz_resume ? hfi_core_resume(core, true) : venus_a6l_power_on_fresh(core);
			venus_a6l_report(core, "cold resume (booted)");
			enable_irq(core->irq);
			if (!r1 && !r2)
				r3 = hfi_core_init(core);
			ret = r1 ? r1 : r2 ? r2 : r3;
			dev_info(dev, "A6L venus cold resume #%d: boot %d resume %d init %d in %lld ms (tz_resume %d)\\n",
				 attempt, r1, r2, r3, ktime_ms_delta(ktime_get(), t0), a6l_cold_tz_resume);
			if (!ret)
				return 0;
			venus_a6l_report(core, "cold resume FAILED");
			/* back to a clean cold state; second attempt = full shutdown + boot again */
			disable_irq(core->irq);
			core->ops->core_deinit(core);	/* hdev: suspended, power off, DEINIT */
			core->state = CORE_UNINIT;
			if (!r1)
				venus_shutdown(core);
			venus_a6l_clear_boot_status(core, "cold resume (retry)");
			hfi_reinit(core);
			core->a6l_cold = true;
		}
		return ret;
	}
''')
# ---- venc.c: balanced runtime PM ----
sub('venc.c', '\tint ret;\n\n\tvenc_pm_get(inst);\n\n\tmutex_lock(&inst->lock);\n\n\tret = hfi_session_deinit(inst);\n',
    '\tint ret;\n\tbool a6l_pm = !venc_pm_get(inst);\n\n\tmutex_lock(&inst->lock);\n\n\tret = hfi_session_deinit(inst);\n')
sub('venc.c', '\tvenus_pm_release_core(inst);\n\n\tvenc_pm_put(inst, false);\n}\n',
    '\tvenus_pm_release_core(inst);\n\n\tif (a6l_pm)\n\t\tvenc_pm_put(inst, false);\n}\n')
sub('venc.c', '\tvenc_pm_get(inst);\n\tvenus_close_common(inst, file);\n\tinst->enc_state = VENUS_ENC_STATE_DEINIT;\n\tvenc_pm_put(inst, false);\n',
    '\tbool a6l_pm = !venc_pm_get(inst);\n\n\tvenus_close_common(inst, file);\n\tinst->enc_state = VENUS_ENC_STATE_DEINIT;\n'
    '\tif (a6l_pm)\n\t\tvenc_pm_put(inst, false);\n')
print('prod3 applied')
