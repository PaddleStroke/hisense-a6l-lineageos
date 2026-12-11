#!/usr/bin/env python3
"""A6L venus "prod2": COLD power cycle for HFI 3xx, applied ON TOP of apply_hfi3b..3f + apply_prod.py.
Measured (out8, stage-b8-pc): the HFI 3xx WARM power collapse suspends cleanly (PC_READY, TZ suspend ok) but the warm
resume (TZ set_remote_state(resume) + venus_run) leaves the firmware deaf: SESSION_INIT times out. The cold path
(PAS auth_and_reset + HFI SYS_INIT) works every time (probe, and the driver's own sys-error recovery uses it).
Change (venus_core param a6l_cold_pc, default 1, 0644; HFI 3xx only):
 runtime suspend: if a session is open -> -EBUSY (core stays on; runtime PM retries at the next idle; a system suspend
                  with an open session is refused cleanly). Otherwise: disable_irq, hfi_core_deinit, venus_shutdown
                  (qcom_scm_pas_shutdown, as remove() does), hfi_reinit (fresh queues), mark cold, then the usual
                  clock/GDSC/interconnect power-off (no warm PC_PREP).
 runtime resume:  usual power-on, then if cold: venus_boot (mdt load + PAS auth_and_reset), hfi_core_resume(force),
                  enable_irq, hfi_core_init (SYS_INIT) - exactly probe's sequence.
 During the driver's sys-error recovery (core->state == CORE_UNINIT) the original path is kept (it boots itself).
 System suspend = pm_runtime_force_suspend -> the same callbacks, so sleep is a cold cycle too.
 hfi_session_destroy: pm_request_idle(core) after the last instance, so the core powers off after the last close.
 a6l_keep_on now defaults to 0: the core is powered only while a session is open (cold boot ~ firmware load at open).
 venus_core.a6l_keep_on=1 restores "always on" (no cold cycles except at system suspend)."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('core.h', '\tatomic_t insts_count;\n', '\tatomic_t insts_count;\n\tbool a6l_cold;\t/* A6L prod2: firmware shut down at runtime suspend */\n')
sub('core.c', 'static bool a6l_keep_on = true;\n',
    'static bool a6l_keep_on;\n'
    'static bool a6l_cold_pc = true;\nmodule_param(a6l_cold_pc, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_cold_pc, "A6L: HFI 3xx runtime/system suspend = firmware shutdown, resume = full reboot");\n')
sub('core.c', '''	ret = hfi_core_suspend(core);
	dev_info(dev, "A6L hfi3c runtime_suspend: hfi_core_suspend %d\\n", ret);
	if (ret)
		return ret;

''', '''	if (IS_V3(core) && a6l_cold_pc && core->state != CORE_UNINIT) {
		if (atomic_read(&core->insts_count)) {
			dev_info_ratelimited(dev, "A6L venus: %d session(s) open, staying powered\\n",
					     atomic_read(&core->insts_count));
			return -EBUSY;
		}
		disable_irq(core->irq);
		ret = hfi_core_deinit(core, false);
		if (ret) {
			enable_irq(core->irq);
			dev_info(dev, "A6L venus cold suspend: hfi_core_deinit %d, staying powered\\n", ret);
			return ret;
		}
		ret = venus_shutdown(core);
		hfi_reinit(core);
		core->a6l_cold = true;
		dev_info(dev, "A6L venus cold suspend: firmware shut down (pas_shutdown %d)\\n", ret);
		ret = 0;
	} else {
		ret = hfi_core_suspend(core);
		dev_info(dev, "A6L hfi3c runtime_suspend: hfi_core_suspend %d\\n", ret);
		if (ret)
			return ret;
	}

''')
sub('core.c', '''	ret = hfi_core_resume(core, false);
	dev_info(dev, "A6L hfi3c runtime_resume: hfi_core_resume %d\\n", ret);
	return ret;
}
''', '''	if (core->a6l_cold) {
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

	ret = hfi_core_resume(core, false);
	dev_info(dev, "A6L hfi3c runtime_resume: hfi_core_resume %d\\n", ret);
	return ret;
}
''')
sub('hfi.c', '''	list_del_init(&inst->list);
	if (atomic_dec_and_test(&core->insts_count))
		wake_up_var(&core->insts_count);
	mutex_unlock(&core->lock);
}
''', '''	list_del_init(&inst->list);
	if (atomic_dec_and_test(&core->insts_count)) {
		wake_up_var(&core->insts_count);
		/* A6L prod2: last session gone -> let runtime PM power the core off (cold) */
		pm_request_idle(core->dev);
	}
	mutex_unlock(&core->lock);
}
''')
p = d / 'hfi.c'; s = p.read_text()
if '#include <linux/pm_runtime.h>' not in s:
    s = s.replace('#include <linux/slab.h>\n', '#include <linux/slab.h>\n#include <linux/pm_runtime.h>\n', 1)
    assert '#include <linux/pm_runtime.h>' in s
    p.write_text(s)
print('cold applied')
