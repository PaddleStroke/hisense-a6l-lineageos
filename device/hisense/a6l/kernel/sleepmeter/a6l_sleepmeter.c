// SPDX-License-Identifier: GPL-2.0-only
/*
 * a6l_sleepmeter - what does the phone draw while suspended, and what is still powered? (24 Nov 2026)
 *
 * Measured on the spare (captures/battery-20261124): about 134 mA average with the system suspended 94 % of the time.
 * A user build has no root, no debugfs and no kernel log for adb, so the cause could not be read from the phone.
 * This module only observes. It publishes three read-only files next to the fuel gauge's own attributes, a directory
 * adb shell may read on a user build (sysfs_batteryinfo):
 *
 *   /sys/class/power_supply/qcom-battery/a6l_sleep/summary   totals since boot
 *   /sys/class/power_supply/qcom-battery/a6l_sleep/history   the last suspends, newest first
 *   /sys/class/power_supply/qcom-battery/a6l_sleep/report    what was powered just before a suspend
 *
 * Sleep current: the PMI8998 fuel gauge keeps converting while the SoC sleeps, so the battery current read in the
 * early resume phase is its last conversion, taken during the suspend (a few tens of ms of resume activity can leak
 * into it: read several suspends, not one). Positive = discharging, in uA, as current_now.
 *
 * Report (taken at most every snap_s seconds, in the suspend-prepare notifier): devices on the platform, i2c and spi
 * buses that are runtime-active or pinned on; regulators that read back enabled, with how many enables were requested
 * (0 = left on from boot, see regulator_ignore_unused); wakeup sources that fired.
 *
 * Usage: toggle one thing (airplane mode, Wi-Fi, the e-ink clock, a boot image without pd_ignore_unused, ...), let
 * the phone sleep for a minute, wake it and read `history`.
 */
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/i2c.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/power_supply.h>
#include <linux/regulator/driver.h>
#include <linux/regulator/machine.h>
#include <linux/seq_buf.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>
#include <linux/timekeeping.h>
#include <linux/workqueue.h>

#define SM_HISTORY	32
#define SM_REPORT_SIZE	(48 * 1024)

static char *battery = "qcom-battery";
module_param(battery, charp, 0444);
MODULE_PARM_DESC(battery, "power supply to read (current_now, voltage_now) and to attach the a6l_sleep files to");

static unsigned int min_ms = 5000;
module_param(min_ms, uint, 0644);
MODULE_PARM_DESC(min_ms, "suspends shorter than this are listed in history but left out of the average");

static unsigned int snap_s = 300;
module_param(snap_s, uint, 0644);
MODULE_PARM_DESC(snap_s, "minimum seconds between two reports (0 = no report)");

struct sm_sample {
	time64_t wall;		/* UTC seconds at resume */
	u32 dur_ms;
	int ua;			/* battery current read in early resume */
	int uv;
	int ua_before;		/* battery current just before the suspend (system still awake) */
};

static DEFINE_MUTEX(sm_lock);
static struct power_supply *sm_psy;
static bool sm_files;
static struct sm_sample sm_hist[SM_HISTORY];
static unsigned int sm_head, sm_count;
static u64 sm_total_ms;
static s64 sm_sum_ua_ms;
static u32 sm_sleeps, sm_short, sm_read_errors;
static int sm_min_ua = INT_MAX, sm_max_ua = INT_MIN;
static ktime_t sm_suspend_boot;
static int sm_ua_before;
static bool sm_suspend_seen;
static char *sm_report;
static size_t sm_report_len;
static ktime_t sm_report_boot;
static bool sm_report_taken;

static int sm_read(enum power_supply_property prop, int *out)
{
	union power_supply_propval val = { 0 };
	int ret;

	if (!sm_psy)
		return -ENODEV;
	ret = power_supply_get_property(sm_psy, prop, &val);
	if (!ret)
		*out = val.intval;
	return ret;
}

/* ---------------- report: what is powered right before the suspend ---------------- */

struct sm_bus_ctx {
	struct seq_buf *s;
	unsigned int active, pinned, total;
};

static int sm_one_device(struct device *dev, void *data)
{
	struct sm_bus_ctx *c = data;
	bool enabled = pm_runtime_enabled(dev);
	bool active = enabled && pm_runtime_active(dev);
	bool pinned = !dev->power.runtime_auto;		/* power/control = on */

	c->total++;
	if (!active && !pinned)
		return 0;
	if (active)
		c->active++;
	if (pinned)
		c->pinned++;
	seq_buf_printf(c->s, "  %-44s %s%s usage=%d driver=%s\n", dev_name(dev),
		       active ? "active" : enabled ? "suspended" : "rpm-disabled", pinned ? " control=on" : "",
		       atomic_read(&dev->power.usage_count), dev->driver ? dev->driver->name : "-");
	return 0;
}

static void sm_report_bus(struct seq_buf *s, const char *name, const struct bus_type *bus)
{
	struct sm_bus_ctx c = { .s = s };

	seq_buf_printf(s, "[%s devices: runtime-active or pinned on]\n", name);
	bus_for_each_dev(bus, NULL, &c, sm_one_device);
	seq_buf_printf(s, "  (%u active, %u pinned, %u devices on the bus)\n", c.active, c.pinned, c.total);
}

/*
 * Regulators. The regulator class is not exported: take it from the first regulator device found under a platform
 * or i2c device, then walk the class. is_enabled()/get_voltage() are the drivers' own read-back (PMIC register or
 * RPM request state); use_count = enables requested by consumers, open_count = consumers that hold the regulator.
 */
static int sm_find_regulator_child(struct device *dev, void *data)
{
	const struct class **cls = data;

	if (dev->class && !strcmp(dev->class->name, "regulator")) {
		*cls = dev->class;
		return 1;
	}
	return 0;
}

static int sm_find_regulator_class(struct device *dev, void *data)
{
	return device_for_each_child(dev, data, sm_find_regulator_child);
}

struct sm_reg_ctx {
	struct seq_buf *s;
	unsigned int on, total;
};

static int sm_one_regulator(struct device *dev, void *data)
{
	struct regulator_dev *rdev = container_of(dev, struct regulator_dev, dev);
	const struct regulator_ops *ops = rdev->desc ? rdev->desc->ops : NULL;
	struct sm_reg_ctx *c = data;
	int enabled = -1, uv = -1;

	c->total++;
	if (ops && ops->is_enabled)
		enabled = ops->is_enabled(rdev);
	else if (rdev->constraints && rdev->constraints->always_on)
		enabled = 1;		/* no switch: a fixed supply */
	if (enabled <= 0)
		return 0;
	if (ops && ops->get_voltage)
		uv = ops->get_voltage(rdev);
	else if (ops && ops->get_voltage_sel && ops->list_voltage)
		uv = ops->list_voltage(rdev, ops->get_voltage_sel(rdev));
	else if (rdev->desc && rdev->desc->fixed_uV)
		uv = rdev->desc->fixed_uV;
	seq_buf_printf(c->s, "  %-30s %8d uV enables=%u consumers=%u%s%s\n", rdev_get_name(rdev), uv, rdev->use_count,
		       rdev->open_count, rdev->constraints && rdev->constraints->always_on ? " always-on" : "",
		       rdev->constraints && rdev->constraints->boot_on ? " boot-on" : "");
	c->on++;
	return 0;
}

static void sm_report_regulators(struct seq_buf *s)
{
	const struct class *cls = NULL;
	struct sm_reg_ctx c = { .s = s };

	seq_buf_puts(s, "[regulators that read back enabled; enables=0 means no driver asked for it (left on from boot)]\n");
	if (!bus_for_each_dev(&platform_bus_type, NULL, &cls, sm_find_regulator_class))
		bus_for_each_dev(&i2c_bus_type, NULL, &cls, sm_find_regulator_class);
	if (!cls) {
		seq_buf_puts(s, "  (no regulator device found)\n");
		return;
	}
	class_for_each_device(cls, NULL, &c, sm_one_regulator);
	seq_buf_printf(s, "  (%u enabled of %u regulators)\n", c.on, c.total);
}

static void sm_report_wakeups(struct seq_buf *s)
{
	struct wakeup_source *ws;
	int idx;

	seq_buf_puts(s, "[wakeup sources that fired: name, events, wakeups, total ms held]\n");
	idx = wakeup_sources_read_lock();
	for (ws = wakeup_sources_walk_start(); ws; ws = wakeup_sources_walk_next(ws)) {
		if (!ws->event_count)
			continue;
		seq_buf_printf(s, "  %-32s events=%lu wakeups=%lu held_ms=%lld\n", ws->name, ws->event_count,
			       ws->wakeup_count, ktime_to_ms(ws->total_time));
	}
	wakeup_sources_read_unlock(idx);
}

static void sm_take_report(void)
{
	struct seq_buf s;
	char *buf;
	ktime_t now = ktime_get_boottime();
	unsigned int every = READ_ONCE(snap_s);

	if (!every)
		return;
	if (sm_report_taken && ktime_to_ms(ktime_sub(now, sm_report_boot)) < (s64)every * 1000)
		return;
	buf = kvmalloc(SM_REPORT_SIZE, GFP_KERNEL);
	if (!buf)
		return;
	seq_buf_init(&s, buf, SM_REPORT_SIZE);
	seq_buf_printf(&s, "a6l_sleepmeter report, %lld s after boot, taken while entering suspend\n",
		       ktime_to_ms(now) / 1000);
	sm_report_bus(&s, "platform", &platform_bus_type);
	sm_report_bus(&s, "i2c", &i2c_bus_type);
	sm_report_bus(&s, "spi", &spi_bus_type);
	sm_report_regulators(&s);
	sm_report_wakeups(&s);
	if (seq_buf_has_overflowed(&s))
		memcpy(buf + SM_REPORT_SIZE - 12, "\n[cut off]\n", 11);

	mutex_lock(&sm_lock);
	kvfree(sm_report);
	sm_report = buf;
	sm_report_len = min_t(size_t, seq_buf_used(&s), SM_REPORT_SIZE - 1);
	sm_report_boot = now;
	sm_report_taken = true;
	mutex_unlock(&sm_lock);
}

static int sm_pm_notify(struct notifier_block *nb, unsigned long event, void *unused)
{
	if (event == PM_SUSPEND_PREPARE)
		sm_take_report();
	return NOTIFY_DONE;
}

static struct notifier_block sm_pm_nb = { .notifier_call = sm_pm_notify };

/* ---------------- the measurement: late suspend / early resume of our own platform device ---------------- */

static int sm_suspend_late(struct device *dev)
{
	int ua = 0;

	mutex_lock(&sm_lock);
	sm_ua_before = sm_read(POWER_SUPPLY_PROP_CURRENT_NOW, &ua) ? 0 : ua;
	sm_suspend_boot = ktime_get_boottime();
	sm_suspend_seen = true;
	mutex_unlock(&sm_lock);
	return 0;		/* never refuse a suspend */
}

static int sm_resume_early(struct device *dev)
{
	struct sm_sample *e;
	int ua = 0, uv = 0;
	s64 ms;

	mutex_lock(&sm_lock);
	if (!sm_suspend_seen)
		goto out;
	sm_suspend_seen = false;
	if (sm_read(POWER_SUPPLY_PROP_CURRENT_NOW, &ua)) {	/* first: this is the reading that matters */
		sm_read_errors++;
		goto out;
	}
	sm_read(POWER_SUPPLY_PROP_VOLTAGE_NOW, &uv);
	ms = ktime_to_ms(ktime_sub(ktime_get_boottime(), sm_suspend_boot));
	if (ms < 0)
		ms = 0;

	e = &sm_hist[sm_head];
	sm_head = (sm_head + 1) % SM_HISTORY;
	if (sm_count < SM_HISTORY)
		sm_count++;
	e->wall = ktime_get_real_seconds();
	e->dur_ms = min_t(s64, ms, U32_MAX);
	e->ua = ua;
	e->uv = uv;
	e->ua_before = sm_ua_before;

	if (ms >= READ_ONCE(min_ms)) {
		sm_sleeps++;
		sm_total_ms += ms;
		sm_sum_ua_ms += (s64)ua * ms;
		sm_min_ua = min(sm_min_ua, ua);
		sm_max_ua = max(sm_max_ua, ua);
	} else {
		sm_short++;
	}
out:
	mutex_unlock(&sm_lock);
	return 0;
}

static const struct dev_pm_ops sm_pm_ops = {
	LATE_SYSTEM_SLEEP_PM_OPS(sm_suspend_late, sm_resume_early)
};

static struct platform_driver sm_driver = {
	.driver = {
		.name = "a6l_sleepmeter",
		.pm = pm_sleep_ptr(&sm_pm_ops),
	},
};

static struct platform_device *sm_pdev;

/* ---------------- files ---------------- */

static ssize_t summary_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	ssize_t n;

	mutex_lock(&sm_lock);
	n = sysfs_emit(buf,
		       "suspends_counted=%u (>= %u ms) suspended_s=%llu avg_ua=%lld min_ua=%d max_ua=%d short_suspends=%u read_errors=%u\n",
		       sm_sleeps, min_ms, sm_total_ms / 1000,
		       sm_total_ms ? div64_s64(sm_sum_ua_ms, (s64)sm_total_ms) : 0,
		       sm_sleeps ? sm_min_ua : 0, sm_sleeps ? sm_max_ua : 0, sm_short, sm_read_errors);
	mutex_unlock(&sm_lock);
	return n;
}
static DEVICE_ATTR_RO(summary);

static ssize_t history_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	unsigned int i;
	ssize_t n;

	mutex_lock(&sm_lock);
	n = sysfs_emit(buf, "utc_s suspended_ms ua_in_suspend uv ua_before_suspend (newest first)\n");
	for (i = 0; i < sm_count; i++) {
		const struct sm_sample *e = &sm_hist[(sm_head + SM_HISTORY - 1 - i) % SM_HISTORY];

		n += sysfs_emit_at(buf, n, "%lld %u %d %d %d\n", e->wall, e->dur_ms, e->ua, e->uv, e->ua_before);
	}
	mutex_unlock(&sm_lock);
	return n;
}
static DEVICE_ATTR_RO(history);

static ssize_t report_read(struct file *file, struct kobject *kobj, const struct bin_attribute *attr, char *buf,
			   loff_t off, size_t count)
{
	static const char none[] = "no report yet: it is taken when the phone goes to sleep\n";
	ssize_t n;

	mutex_lock(&sm_lock);
	if (sm_report)
		n = memory_read_from_buffer(buf, count, &off, sm_report, sm_report_len);
	else
		n = memory_read_from_buffer(buf, count, &off, none, sizeof(none) - 1);
	mutex_unlock(&sm_lock);
	return n;
}
static const BIN_ATTR_RO(report, 0);

static struct attribute *sm_attrs[] = { &dev_attr_summary.attr, &dev_attr_history.attr, NULL };
static const struct bin_attribute *const sm_bin_attrs[] = { &bin_attr_report, NULL };
static const struct attribute_group sm_group = {
	.name = "a6l_sleep",
	.attrs = sm_attrs,
	.bin_attrs = sm_bin_attrs,
};

/* The fuel gauge is another module and may bind after us: look for it for a while. */
static unsigned int sm_tries;
static void sm_attach(struct work_struct *work);
static DECLARE_DELAYED_WORK(sm_attach_work, sm_attach);

static void sm_attach(struct work_struct *work)
{
	struct power_supply *psy = power_supply_get_by_name(battery);

	if (!psy) {
		if (++sm_tries < 120)
			schedule_delayed_work(&sm_attach_work, 5 * HZ);
		else
			pr_warn("a6l_sleepmeter: power supply %s not found, nothing measured\n", battery);
		return;
	}
	if (sysfs_create_group(&psy->dev.kobj, &sm_group)) {
		pr_warn("a6l_sleepmeter: cannot create the a6l_sleep files\n");
		power_supply_put(psy);
		return;
	}
	mutex_lock(&sm_lock);
	sm_psy = psy;
	sm_files = true;
	mutex_unlock(&sm_lock);
	pr_info("a6l_sleepmeter: attached to %s\n", battery);
}

static int __init sm_init(void)
{
	int ret;

	ret = platform_driver_register(&sm_driver);
	if (ret)
		return ret;
	sm_pdev = platform_device_register_simple("a6l_sleepmeter", PLATFORM_DEVID_NONE, NULL, 0);
	if (IS_ERR(sm_pdev)) {
		platform_driver_unregister(&sm_driver);
		return PTR_ERR(sm_pdev);
	}
	register_pm_notifier(&sm_pm_nb);
	schedule_delayed_work(&sm_attach_work, HZ);
	return 0;
}
module_init(sm_init);

static void __exit sm_exit(void)
{
	cancel_delayed_work_sync(&sm_attach_work);
	unregister_pm_notifier(&sm_pm_nb);
	platform_device_unregister(sm_pdev);
	platform_driver_unregister(&sm_driver);
	mutex_lock(&sm_lock);
	if (sm_files)
		sysfs_remove_group(&sm_psy->dev.kobj, &sm_group);
	if (sm_psy)
		power_supply_put(sm_psy);
	sm_psy = NULL;
	kvfree(sm_report);
	sm_report = NULL;
	mutex_unlock(&sm_lock);
}
module_exit(sm_exit);

MODULE_DESCRIPTION("Hisense A6L: battery current during suspend and what stays powered (diagnostic)");
MODULE_LICENSE("GPL");
