#!/usr/bin/env python3
"""A6L venus "prod5b" = prod5 + clean re-probe after rmmod (core.c only; venus-enc/venus-dec unchanged).
b10 live module swap: rmmod of a used prod3 core went fine, re-insmod failed "probe ... -110"; removing prod2 from its
error state gave -22 (WARNING at venus_remove). Cause:
 - probe's pm_runtime_get_sync() ran the WARM resume (hfi_core_resume(core, false): set_hw_state_resume + venus_run)
   BEFORE venus_boot(). venus_run waits for a non-zero CPU_CS_SCIACMDARG0; at the first boot after a phone reboot some
   leftover value passed it by luck, after a cold suspend (ARG0 cleared) or a previous instance it times out (-110) or
   passes on a stale value;
 - remove() resumed the core first (a cold-suspended core = a full firmware boot just to shut it down; a failing boot
   = WARN), then shut the firmware down without clearing ARG0/CTRL_INIT.
Fix (HFI 3xx):
 - probe: the runtime resume inside probe only powers up (clocks, buses, GDSC); ARG0/CTRL_INIT are cleared; then the
   cold sequence that cold resume uses: venus_boot -> firmware_cfg -> hfi_core_resume(force: TZ resume + venus_run
   waiting for the freshly booted firmware) -> hfi_core_init. Never the warm path.
 - remove: no firmware boot. Cold-suspended core: firmware already off (pas_shutdown done), ARG0 cleared again. Running
   core: same as cold suspend: IRQ off, hfi_core_deinit, venus_shutdown (pas_shutdown), clear ARG0/CTRL_INIT.
   Failures are logged, not WARNed.
usage: apply_prod5b.py <venus dir copy (prod5 applied)>"""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('core.c', 'static DEFINE_MUTEX(a6l_keep_lock);\n',
    'static DEFINE_MUTEX(a6l_keep_lock);\n'
    '/* A6L prod5b: runtime resume inside probe/remove = power only (no warm HFI resume, no firmware boot) */\n'
    'static bool a6l_power_only;\n')

# probe: power-only runtime resume, clear stale boot status before the (cold) boot
sub('core.c', '''	pm_runtime_enable(dev);

	ret = pm_runtime_get_sync(dev);
	if (ret < 0)
		goto err_runtime_disable;

	ret = venus_firmware_init(core);
	if (ret)
		goto err_runtime_disable;

	ret = venus_boot(core);
''', '''	pm_runtime_enable(dev);

	a6l_power_only = IS_V3(core);
	ret = pm_runtime_get_sync(dev);
	a6l_power_only = false;
	if (ret < 0)
		goto err_runtime_disable;

	ret = venus_firmware_init(core);
	if (ret)
		goto err_runtime_disable;

	/* A6L prod5b: a previous instance (rmmod) or a cold suspend may have left ARG0/CTRL_INIT behind */
	if (IS_V3(core))
		venus_a6l_clear_boot_status(core, "probe (pre-boot)");

	ret = venus_boot(core);
''')

# runtime resume: power-only mode
sub('core.c', '''	if (pm_ops->core_power) {
		ret = pm_ops->core_power(core, POWER_ON);
		if (ret)
			return ret;
	}

	if (core->a6l_cold) {''', '''	if (pm_ops->core_power) {
		ret = pm_ops->core_power(core, POWER_ON);
		if (ret)
			return ret;
	}

	if (a6l_power_only) {
		dev_info(dev, "A6L venus runtime_resume: power only (probe/remove; firmware %s)\\n",
			 core->a6l_cold ? "off" : core->state == CORE_UNINIT ? "not booted" : "running");
		return 0;
	}

	if (core->a6l_cold) {''')

# remove: cold shutdown, no boot
sub('core.c', '''	cancel_delayed_work_sync(&core->work);
	ret = pm_runtime_get_sync(dev);
	WARN_ON(ret < 0);

	ret = hfi_core_deinit(core, true);
	WARN_ON(ret);

	venus_shutdown(core);
	of_platform_depopulate(dev);
''', '''	cancel_delayed_work_sync(&core->work);
	if (IS_V3(core)) {
		/* A6L prod5b: same cold shutdown as cold suspend, never a firmware boot */
		a6l_power_only = true;
		ret = pm_runtime_get_sync(dev);
		a6l_power_only = false;
		if (ret < 0)
			dev_warn(dev, "A6L venus remove: power on %d\\n", ret);
		if (core->a6l_cold) {
			venus_a6l_clear_boot_status(core, "remove (firmware already off)");
		} else {
			disable_irq(core->irq);
			ret = hfi_core_deinit(core, true);
			if (ret)
				dev_warn(dev, "A6L venus remove: hfi_core_deinit %d\\n", ret);
			ret = venus_shutdown(core);
			venus_a6l_clear_boot_status(core, "remove (after shutdown)");
			core->a6l_cold = true;
			dev_info(dev, "A6L venus remove: firmware shut down (pas_shutdown %d)\\n", ret);
		}
	} else {
		ret = pm_runtime_get_sync(dev);
		WARN_ON(ret < 0);

		ret = hfi_core_deinit(core, true);
		WARN_ON(ret);

		venus_shutdown(core);
	}
	of_platform_depopulate(dev);
''')

# runtime suspend after remove's shutdown: nothing to suspend in HFI (state UNINIT, hdev off) -> power off only
sub('core.c', '''	if (IS_V3(core) && a6l_cold_pc && core->state != CORE_UNINIT) {''',
    '''	if (IS_V3(core) && core->a6l_cold && core->state == CORE_UNINIT) {
		/* A6L prod5b: firmware already off (remove, or probe failure) -> power off only */
		ret = 0;
	} else if (IS_V3(core) && a6l_cold_pc && core->state != CORE_UNINIT) {''')
print('prod5b applied')

# remove with the keep_on reference held (core powered, firmware running): drop it so the final put really powers off
sub('core.c', '''	mutex_lock(&a6l_keep_lock);
	a6l_core_dev = NULL;
	mutex_unlock(&a6l_keep_lock);
	int ret;
''', '''	mutex_lock(&a6l_keep_lock);
	a6l_core_dev = NULL;
	if (a6l_keep_ref) {
		/* A6L prod5b: drop keep_on's PM reference; remove's own get/put below keeps the core up meanwhile */
		pm_runtime_put_noidle(dev);
		a6l_keep_ref = false;
	}
	mutex_unlock(&a6l_keep_lock);
	int ret;
''')
print('prod5b keep_on reference handled')
