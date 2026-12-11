#!/usr/bin/env python3
"""A6L venus PRODUCTION settings ("hfi3g"), applied ON TOP of apply_hfi3b..3f (copy of drivers/media/platform/qcom/venus).
Keeps every functional fix of the proven hfi3f (caps fill, a6l_keep_on, a6l_clk_init, TRANSFORM_8X8 skip on HFI3,
firmware buffer mode, real EOS buffer) and silences the bring-up diagnostics by default:
 - venus_core.a6l_hfi_trace default 0, venus_core.a6l_marks default 0 (both still writable to re-enable);
 - caps dump / SYS_INIT hex dump only with venus_core.a6l_caps_dump=1 (insmod param; one summary line otherwise);
 - per-codec fill lines and the venc try_fmt line -> dev_dbg.
Power experiment knob: venus_core.a6l_keep_on becomes runtime-writable (0644):
   echo 0 > /sys/module/venus_core/parameters/a6l_keep_on  -> drop the probe-time PM reference (core may power-collapse
                                                             when no session is open: the path that timed out in hfi3c)
   echo 1 > ...                                              -> take it again (core resumed and kept on)
 so collapse/resume can be tested at runtime without a reboot; default stays 1 (proven)."""
import sys, pathlib
d = pathlib.Path(sys.argv[1])

def sub(path, old, new, count=1):
    p = d / path; s = p.read_text()
    assert s.count(old) == count, (path, old[:70], s.count(old))
    p.write_text(s.replace(old, new))

sub('hfi_venus.c', 'static int a6l_hfi_trace = 400;\n', 'static int a6l_hfi_trace;\n')
sub('core.c', 'int venus_a6l_marks = 600;\n', 'int venus_a6l_marks;\n')
# caps dump gating
sub('hfi_parser.c', '\tdev_info(core->dev, "A6L hfi3b: hfi_parser inst=%p hfi_version=%d size=%u\\n", inst,\n\t\t core->res->hfi_version, size);\n\tif (!inst)\n',
    '\tif (a6l_caps_dump)\n\t\tdev_info(core->dev, "A6L hfi3b: hfi_parser inst=%p hfi_version=%d size=%u\\n", inst,\n'
    '\t\t\t core->res->hfi_version, size);\n\tif (!inst && a6l_caps_dump)\n')
sub('hfi_parser.c', '\t\thfi3_dump_caps(core, "before");\n\t\thfi3_fill_missing_caps(core);\n\t\thfi3_dump_caps(core, "after");\n',
    '\t\tif (a6l_caps_dump)\n\t\t\thfi3_dump_caps(core, "before");\n\t\thfi3_fill_missing_caps(core);\n'
    '\t\tif (a6l_caps_dump)\n\t\t\thfi3_dump_caps(core, "after");\n'
    '\t\tdev_info(core->dev, "A6L venus HFI3: %u codecs (enc %#lx dec %#lx), missing capabilities filled\\n",\n'
    '\t\t\t core->codecs_count, core->enc_codecs, core->dec_codecs);\n')
sub('hfi_parser.c', '/* A6L hfi3b: SDM660 VIDEO.VE.4.4',
    '#include <linux/moduleparam.h>\nstatic bool a6l_caps_dump;\nmodule_param(a6l_caps_dump, bool, 0644);\n'
    'MODULE_PARM_DESC(a6l_caps_dump, "A6L: dump the firmware SYS_INIT reply and the capability table");\n\n'
    '/* A6L hfi3b: SDM660 VIDEO.VE.4.4')
sub('hfi_parser.c', '\t\tdev_info(core->dev, "A6L hfi3b: codec %#x %s: %u caps added',
    '\t\tdev_dbg(core->dev, "A6L hfi3b: codec %#x %s: %u caps added')
sub('venc.c', '\tdev_info_ratelimited(inst->core->dev,\n\t\t"A6L hfi3b venc try_fmt', '\tdev_dbg(inst->core->dev,\n\t\t"A6L hfi3b venc try_fmt')
# runtime-writable keep_on
sub('core.c', 'static bool a6l_keep_on = true;\nmodule_param(a6l_keep_on, bool, 0444);\n',
    '''static bool a6l_keep_on = true;
static struct device *a6l_core_dev;	/* set at probe; the PM reference below belongs to it */
static bool a6l_keep_ref;		/* true while the keep_on PM reference is held */
static DEFINE_MUTEX(a6l_keep_lock);

static int a6l_keep_on_set(const char *val, const struct kernel_param *kp)
{
	bool on;
	int ret = kstrtobool(val, &on);

	if (ret)
		return ret;
	mutex_lock(&a6l_keep_lock);
	a6l_keep_on = on;
	if (a6l_core_dev && on && !a6l_keep_ref) {
		ret = pm_runtime_resume_and_get(a6l_core_dev);
		dev_info(a6l_core_dev, "A6L venus keep_on=1: pm_runtime_resume_and_get %d\\n", ret);
		if (!ret)
			a6l_keep_ref = true;
	} else if (a6l_core_dev && !on && a6l_keep_ref) {
		ret = pm_runtime_put_sync(a6l_core_dev);
		dev_info(a6l_core_dev, "A6L venus keep_on=0: pm_runtime_put_sync %d (core may now power-collapse when idle)\\n", ret);
		a6l_keep_ref = false;
		ret = 0;
	}
	mutex_unlock(&a6l_keep_lock);
	return ret < 0 ? ret : 0;
}

static const struct kernel_param_ops a6l_keep_on_ops = {
	.set = a6l_keep_on_set,
	.get = param_get_bool,
};
module_param_cb(a6l_keep_on, &a6l_keep_on_ops, &a6l_keep_on, 0644);
''')
sub('core.c', '\tif (a6l_keep_on) {\n\t\tdev_info(dev, "A6L hfi3c: a6l_keep_on: core stays powered (no runtime power collapse)\\n");\n\t} else {\n',
    '\ta6l_core_dev = dev;\n'
    '\tif (a6l_keep_on) {\n\t\ta6l_keep_ref = true;\n'
    '\t\tdev_info(dev, "A6L venus: a6l_keep_on: core stays powered (no runtime power collapse)\\n");\n\t} else {\n')
sub('core.c', '\tconst struct venus_pm_ops *pm_ops = core->pm_ops;\n\tstruct device *dev = core->dev;\n',
    '\tconst struct venus_pm_ops *pm_ops = core->pm_ops;\n\tstruct device *dev = core->dev;\n\n'
    '\tmutex_lock(&a6l_keep_lock);\n\ta6l_core_dev = NULL;\n\tmutex_unlock(&a6l_keep_lock);\n')
print('prod applied')
