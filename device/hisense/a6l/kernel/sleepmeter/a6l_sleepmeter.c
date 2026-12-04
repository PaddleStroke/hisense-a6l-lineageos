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
 *   /sys/class/power_supply/qcom-battery/a6l_sleep/rpm       the RPM's sleep counters, read live
 *
 * Sleep current: the PMI8998 fuel gauge keeps converting while the SoC sleeps, so the battery current read in the
 * early resume phase is its last conversion, taken during the suspend (a few tens of ms of resume activity can leak
 * into it: read several suspends, not one). In uA as current_now: with this gauge driver NEGATIVE = discharging.
 *
 * Report (taken at most every snap_s seconds, in the suspend-prepare notifier): devices on the platform, i2c and spi
 * buses that are runtime-active or pinned on; regulators that read back enabled, with how many enables were requested
 * (0 = no consumer: for the qcom_spmi regulators this is the PMIC hardware state); every GPIO line with its direction
 * and level; wakeup sources that fired.
 *
 * A/B test (25 Nov 2026), off unless the module is loaded with ab_sets: the floor did not move with radios, the e-ink
 * clock, the *_ignore_unused boot arguments or the focus actuator, and adb has no root to switch a rail by hand. With
 * ab_sets="56,42;79" the suspends rotate plain, set 1, set 2, plain, ...: in a set's suspend its pins of ab_chip that
 * are driven high are driven low in late suspend and high again in early resume (then ab_settle_ms of settling).
 * Pin 1000 stands for the LCD bias (PM660L LAB + IBB): "1000,74" = bias off, then the LCD supply enable, as stock.
 * history shows the phase of each suspend and summary the average per phase. This is the only part of the module that
 * changes anything: load it with ab_sets for a measurement session only.
 * ab_always (29 Nov 2026): run t60 on v21 gave 1.6 mA for gpio74 (LCD supply enable) and 1.9 mA for gpio56 + gpio42
 * (e-ink level shifter and power) and nothing for the other sets. ab_always="74,56,42" drives these low in every
 * suspend (and high again, in reverse order, in early resume), whatever the rotating set: the saving on every night,
 * and the check that the LCD, its touch controller and the e-ink come back after every wake-up, until the panel and
 * e-ink drivers switch their own supplies (device tree change, next boot image).
 *
 * RPM statistics (25 Nov 2026): with every peripheral group switched off in turn about 90 mA remained, so the report
 * and the live file `rpm` also print the RPM's own counters: how often the whole SoC entered its low-power modes
 * (vmin / xosd) and, per master (APSS = this kernel, MPSS = modem, ADSP, CDSP, TZ), how often it told the RPM it was
 * shut down. A master whose count never moves is the one keeping the SoC up.
 *
 * Restart recorder (26 Nov 2026): the spare restarted by itself and nothing said why. ramoops is configured, but the
 * reset this kernel does (PS_HOLD hard reset) loses the DDR content, so no crash log ever survived. Added:
 *   a6l_sleep/pon         the PM660 / PM660L PON blocks as read at module load (power-on, power-off and reset reason
 *                         registers of the previous stop), raw
 *   a6l_sleep/restart     did memory survive the last restart (a marker in the unused tail of the last ramoops record
 *                         zone, refreshed every minute: also the time the previous boot was last alive), and which
 *                         ramoops crash records hold data
 *   a6l_sleep/pstore_raw  those record zones, raw (compressed dumps: decode on the PC)
 *   a6l_sleep/kmsg        the tail of the kernel log, only when loaded with klog=1 (diagnostic images)
 *   a6l_sleep/stalls      the kernel log's tail, kept each time a suspend/resume phase takes stall_ms or more (v27)
 *   a6l_sleep/profile     (2 Dec 2026) time spent in each suspend/resume phase and in the slow device callbacks
 * LCD backlight (3 Dec 2026): on 2 Dec the LCD stayed lit and black through four suspends (65 mA instead of 20) and
 * only the current showed it. The level of the backlight when a suspend is entered is now the last column of
 * `history` (0 = off, 65535 = not read), `summary` counts the suspends entered with it on, the report prints the
 * device's raw state and the kernel log gets a line each time. Read only: the dual-screen daemon is what blanks it.
 * On a kernel panic the PMICs are switched to a warm reset (panic_warm, default on; both of them since 29 Nov,
 * warm_both) so that the dump ramoops writes survives; `adb reboot a6lwarm` does the same warm reset on purpose, to
 * test it attended. The marker also holds where in a suspend the boot was (step) and its suspend count.
 *
 * Usage: toggle one thing (airplane mode, Wi-Fi, the e-ink clock, a boot image without pd_ignore_unused, ...), let
 * the phone sleep for a minute, wake it and read `history`.
 */
#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/gpio/consumer.h>
#include <linux/gpio/driver.h>
#include <linux/i2c.h>
#include <linux/io.h>
#include <linux/kmsg_dump.h>
#include <linux/ktime.h>
#include <linux/math64.h>
#include <linux/panic_notifier.h>
#include <linux/reboot.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/platform_device.h>
#include <linux/pm_runtime.h>
#include <linux/power_supply.h>
#include <linux/regulator/driver.h>
#include <linux/regmap.h>
#include <linux/regulator/machine.h>
#include <linux/seq_buf.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/tracepoint.h>
#include <linux/soc/qcom/smd-rpm.h>
#include <linux/spi/spi.h>
#include <linux/suspend.h>
#include <linux/sysfs.h>
#include <linux/timekeeping.h>
#include <linux/workqueue.h>

#define SM_HISTORY	2048	/* a day of one-minute suspends and more; "history" shows the newest SM_HISTORY_PAGE */
#define SM_HISTORY_PAGE	32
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

static char *ab_chip = "3100000.pinctrl";
module_param(ab_chip, charp, 0444);
MODULE_PARM_DESC(ab_chip, "label of the GPIO chip the ab_sets pins belong to (TLMM)");

static char *ab_sets = "";
module_param(ab_sets, charp, 0444);
MODULE_PARM_DESC(ab_sets, "A/B test, empty = off: pin sets 'a,b;c;...' of ab_chip, one set driven low per suspend in rotation with plain suspends");

static char *ab_always = "";
module_param(ab_always, charp, 0444);
MODULE_PARM_DESC(ab_always, "pins 'a,b,...' of ab_chip driven low in every suspend, high again in reverse order in early resume; empty = none");

static char *lcd_pmic = "800f000.spmi:pmic@3:";
module_param(lcd_pmic, charp, 0444);
MODULE_PARM_DESC(lcd_pmic, "name prefix of a platform device under the PMIC SID that carries the LCD bias (LAB/IBB)");

static unsigned int ab_settle_ms = 25;
module_param(ab_settle_ms, uint, 0644);
MODULE_PARM_DESC(ab_settle_ms, "wait after driving a set high again in early resume");

static unsigned long rpm_stats_phys = 0x290000;
module_param(rpm_stats_phys, ulong, 0444);
MODULE_PARM_DESC(rpm_stats_phys, "RPM statistics area (the qcom,rpm-stats node of sdm630.dtsi), 0 = not read");

static unsigned long rpm_master_phys = 0x778150;
module_param(rpm_master_phys, ulong, 0444);
MODULE_PARM_DESC(rpm_master_phys, "first RPM master statistics record (stock qcom,rpm-master-stats), 0 = not read");

static unsigned long rpm_master_step = 0x1000;
module_param(rpm_master_step, ulong, 0444);
MODULE_PARM_DESC(rpm_master_step, "distance between two master records (APSS, MPSS, ADSP, CDSP, TZ)");

static char *pon_pmic = "800f000.spmi:pmic@0:";
module_param(pon_pmic, charp, 0444);
MODULE_PARM_DESC(pon_pmic, "name prefix of a platform device under the PMIC that owns PS_HOLD (pm660)");

static char *pon2_pmic = "800f000.spmi:pmic@2:";
module_param(pon2_pmic, charp, 0444);
MODULE_PARM_DESC(pon2_pmic, "the same for the second PMIC (pm660l); its PON block is only read");

static bool warm_both = true;
module_param(warm_both, bool, 0644);
MODULE_PARM_DESC(warm_both, "set the second PMIC (pon2_pmic) to the same warm reset as the first, as downstream does");

static bool panic_warm = true;
module_param(panic_warm, bool, 0644);
MODULE_PARM_DESC(panic_warm, "on a kernel panic ask the PMIC for a warm reset, so memory (ramoops) survives");

static bool klog;
module_param(klog, bool, 0444);
MODULE_PARM_DESC(klog, "publish the tail of the kernel log in a6l_sleep/kmsg (diagnostic images only)");

static unsigned long oops_phys = 0xb0180000;
module_param(oops_phys, ulong, 0444);
MODULE_PARM_DESC(oops_phys, "start of the ramoops area (recorder_mem), 0 = not mapped");

static unsigned long oops_records = 0x1c0000;
module_param(oops_records, ulong, 0444);
MODULE_PARM_DESC(oops_records, "bytes of ramoops dump record zones at the start of the area");

static unsigned long oops_record = 0x20000;
module_param(oops_record, ulong, 0444);
MODULE_PARM_DESC(oops_record, "size of one ramoops dump record zone");

#define SM_AB_SETS	6
#define SM_AB_PINS	6

struct sm_ab_set {
	unsigned int n;
	unsigned int pin[SM_AB_PINS];
	struct gpio_desc *desc[SM_AB_PINS];
	bool cut[SM_AB_PINS];
};

struct sm_sample {
	time64_t wall;		/* UTC seconds at resume */
	u32 dur_ms;
	int ua;			/* battery current read in early resume */
	int uv;
	int ua_before;		/* battery current just before the suspend (system still awake) */
	u8 phase;		/* 0 = plain suspend, k = set k of ab_sets was driven low */
	u8 cut;			/* pins actually driven low for this suspend */
	u8 cap;			/* battery percentage as the gauge reports it at resume (255 = not read) */
	u16 mah;		/* the gauge's charge counter at resume, mAh (65535 = not read) */
	u16 bl;			/* LCD backlight level when the suspend was entered (0 = off, 65535 = not read) */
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
static struct sm_ab_set sm_ab[SM_AB_SETS];
static struct sm_ab_set sm_al;		/* ab_always */
static unsigned int sm_ab_n, sm_ab_turn, sm_ab_phase, sm_ab_cut, sm_al_cut;

/* where the boot is in a suspend; kept in the restart marker (only of use if memory survives the restart) */
#define SM_STEP_AWAKE		0
#define SM_STEP_CUTTING		1	/* late suspend: switching supplies off */
#define SM_STEP_ASLEEP		2	/* supplies off: going down, suspended, or coming up */
#define SM_STEP_RESTORING	3	/* early resume: switching supplies on again */
static void sm_mark_step(u32 step);
static u32 sm_al_suspends;
static bool sm_ab_resolved;
static u32 sm_ph_n[SM_AB_SETS + 1];
static u64 sm_ph_ms[SM_AB_SETS + 1];
static s64 sm_ph_sum[SM_AB_SETS + 1];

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
	seq_buf_printf(c->s, "  %-30s %8d uV enables=%u consumers=%u%s%s", rdev_get_name(rdev), uv, rdev->use_count,
		       rdev->open_count, rdev->constraints && rdev->constraints->always_on ? " always-on" : "",
		       rdev->constraints && rdev->constraints->boot_on ? " boot-on" : "");
	if (ops && ops->get_mode) {	/* 29 Nov 2026: 1 = fast (forced PWM / high power), 2 = normal, 4 = idle, 8 = standby */
		unsigned int mode = ops->get_mode(rdev);

		seq_buf_printf(c->s, " mode=%s", mode == REGULATOR_MODE_FAST ? "fast" : mode == REGULATOR_MODE_NORMAL ? "normal" :
			       mode == REGULATOR_MODE_IDLE ? "idle" : mode == REGULATOR_MODE_STANDBY ? "standby" : "?");
	}
	seq_buf_printf(c->s, " @%s\n", dev->parent ? dev_name(dev->parent) : "-");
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

/* GPIO lines of every chip: O = driven as an output, i = input, then the level read back; '-' = not readable. */
static int sm_one_gpiochip(struct gpio_chip *gc, const void *data)
{
	struct seq_buf *s = (struct seq_buf *)data;
	unsigned int i, col = 0;

	/*
	 * Only the TLMM and the PMIC GPIO blocks: they are readable at any time (the recovery's debugfs dump reads all
	 * of their lines). The LPASS LPI block needs its clocks, an i2c expander its bus: not worth a fault here.
	 */
	if (!gc->label || (strcmp(gc->label, ab_chip) && !strstr(gc->label, "spmi"))) {
		seq_buf_printf(s, " %s (%u lines): not read\n", gc->label ?: "?", gc->ngpio);
		return 0;
	}
	seq_buf_printf(s, " %s (%u lines)\n ", gc->label, gc->ngpio);
	for (i = 0; i < gc->ngpio; i++) {
		struct gpio_desc *d;
		int dir, val;

		if (!gpiochip_line_is_valid(gc, i))
			continue;
		d = gpio_device_get_desc(gc->gpiodev, i);
		if (IS_ERR_OR_NULL(d))
			continue;
		dir = gpiod_get_direction(d);
		val = gpiod_get_raw_value_cansleep(d);
		seq_buf_printf(s, " %3u:%c%c", i, dir < 0 ? '?' : dir ? 'i' : 'O', val < 0 ? '-' : val ? '1' : '0');
		if (++col % 16 == 0)
			seq_buf_puts(s, "\n ");
	}
	seq_buf_putc(s, '\n');
	return 0;		/* never "found": visit every chip */
}

static void sm_report_gpios(struct seq_buf *s)
{
	seq_buf_puts(s, "[gpio lines: O = output, i = input, then the level]\n");
	gpio_device_find(s, sm_one_gpiochip);
}

/*
 * LCD bias (PM660L LAB at 0xde00 = VSP, IBB at 0xdc00 = VSN, second SID of the PMIC). No driver owns them on this port:
 * the bootloader switches them on and the panel driver has no rail control (panel-ft8719-tianma-1080x2340.c), so they
 * stay on with the screen off; stock cuts them with the panel. The regmap is the one of the PMIC's own MFD device,
 * found through one of its platform children.
 */
#define SM_PIN_LCD_BIAS		1000	/* pseudo pin of ab_sets: LAB + IBB */
#define SM_LAB_EN		0xde46
#define SM_IBB_EN		0xdc46
#define SM_BIAS_ON		BIT(7)

static struct regmap *sm_pmic;
static bool sm_pmic_looked;
static unsigned int sm_lab_saved, sm_ibb_saved;

static int sm_pmic_child(struct device *dev, void *data)
{
	if (!dev->parent || strncmp(dev_name(dev), lcd_pmic, strlen(lcd_pmic)))
		return 0;
	sm_pmic = dev_get_regmap(dev->parent, NULL);
	return sm_pmic != NULL;
}

static struct regmap *sm_pmic_map(void)
{
	if (!sm_pmic_looked) {
		bus_for_each_dev(&platform_bus_type, NULL, NULL, sm_pmic_child);
		sm_pmic_looked = true;
	}
	return sm_pmic;
}

static void sm_report_lcd_bias(struct seq_buf *s)
{
	static const struct { const char *name; unsigned int base; } blk[] = {
		{ "lab (VSP)", 0xde00 }, { "ibb (VSN)", 0xdc00 }, { "wled", 0xd800 },
		{ "bob", 0xa000 },	/* 3.3 V buck-boost: an RPM resource on stock, not described on this port */
	};
	struct regmap *map = sm_pmic_map();
	unsigned int i, en, st;

	seq_buf_puts(s, "[PM660L display blocks: enable register 0x46 (bit 7 = on) and status 0x08]\n");
	if (!map) {
		seq_buf_printf(s, "  (no regmap behind %s*)\n", lcd_pmic);
		return;
	}
	for (i = 0; i < ARRAY_SIZE(blk); i++) {
		int e1 = regmap_read(map, blk[i].base + 0x46, &en), e2 = regmap_read(map, blk[i].base + 0x08, &st);

		if (e1 || e2)
			seq_buf_printf(s, "  %-10s read error %d/%d\n", blk[i].name, e1, e2);
		else
			seq_buf_printf(s, "  %-10s enable=0x%02x status=0x%02x %s\n", blk[i].name, en, st,
				       en & SM_BIAS_ON ? "ON" : "off");
	}
	/* the BOB's control registers raw: 0x45 is its mode (stock asks the RPM for mode 2, auto) */
	seq_buf_puts(s, "  bob 0xa040-0xa04f:");
	for (i = 0; i < 16; i++) {
		if (regmap_read(map, 0xa040 + i, &en))
			seq_buf_puts(s, " ee");
		else
			seq_buf_printf(s, " %02x", en);
	}
	seq_buf_puts(s, "\n");
}

/* Stock order: VSN off, then VSP. Returns true when something was switched off (and must be switched on again). */
static bool sm_lcd_bias_off(void)
{
	struct regmap *map = sm_pmic_map();

	if (!map || regmap_read(map, SM_LAB_EN, &sm_lab_saved) || regmap_read(map, SM_IBB_EN, &sm_ibb_saved))
		return false;
	if (!((sm_lab_saved | sm_ibb_saved) & SM_BIAS_ON))
		return false;
	regmap_write(map, SM_IBB_EN, sm_ibb_saved & ~SM_BIAS_ON);
	msleep(10);
	regmap_write(map, SM_LAB_EN, sm_lab_saved & ~SM_BIAS_ON);
	msleep(10);
	return true;
}

static void sm_lcd_bias_on(void)
{
	regmap_write(sm_pmic, SM_LAB_EN, sm_lab_saved);
	msleep(10);
	regmap_write(sm_pmic, SM_IBB_EN, sm_ibb_saved);
	msleep(10);
}

/*
 * PMIC rails in the A/B test (29 Nov 2026). Run t61 on v21: with every radio off the phone still draws 26.7 mA asleep,
 * and the pins explain 3.5 mA. Rails that the bootloader switched on and no driver of this port describes stay on for
 * good; the first of them is PM660L L6 at 2.8 V, the LCD panel's analog supply on stock (mdss_dsi vdda-3p3).
 * ab_rails="pmic@3/l6" names such rails, and pseudo pin 2000 + n in ab_sets switches rail n off for the length of a
 * suspend through the qcom_spmi regulator device that reads it back. Only a rail nobody holds (no consumer, no enable
 * request) and only an SPMI regulator is touched; it is switched on again in early resume.
 *
 * Result, v22 on the spare (29 Nov 2026): with ab_rails=pmic@3/l6 ab_sets=2000 the phone goes down at its SECOND
 * suspend, the one that switches L6 off (the first, plain one passes): 11 restarts in 23 minutes on battery, one more
 * attended on USB. Stock never switches this rail either (no supply entry names vdda-3p3). Whatever hangs on L6 must
 * stay powered: do not list it again. v23 loads the meter without ab_rails.
 */
#define SM_PIN_RAIL0		2000
#define SM_RAILS		4

static char *ab_rails = "";
module_param(ab_rails, charp, 0444);
MODULE_PARM_DESC(ab_rails, "PMIC rails 'pmic@3/l6,...' for the A/B test: pseudo pin 2000 + n in ab_sets switches rail n off for a suspend");

struct sm_rail {
	char pmic[16], name[16];
	struct regulator_dev *rdev;
};

static struct sm_rail sm_rails[SM_RAILS];
static unsigned int sm_rail_n;
static bool sm_rails_resolved;

static bool sm_is_rail(unsigned int pin)
{
	return pin >= SM_PIN_RAIL0 && pin < SM_PIN_RAIL0 + SM_RAILS;
}

static int sm_rail_match(struct device *dev, void *data)
{
	struct regulator_dev *rdev = container_of(dev, struct regulator_dev, dev);
	struct device *par = dev->parent;
	unsigned int i;

	if (!par || !par->driver || !par->driver->name || !strstr(par->driver->name, "spmi-regulator"))
		return 0;
	for (i = 0; i < sm_rail_n; i++)
		if (!sm_rails[i].rdev && strstr(dev_name(par), sm_rails[i].pmic) && !strcmp(rdev_get_name(rdev), sm_rails[i].name))
			sm_rails[i].rdev = rdev;
	return 0;
}

static void sm_rails_resolve(void)
{
	const struct class *cls = NULL;

	if (sm_rails_resolved || !sm_rail_n)
		return;
	sm_rails_resolved = true;
	if (!bus_for_each_dev(&platform_bus_type, NULL, &cls, sm_find_regulator_class))
		bus_for_each_dev(&i2c_bus_type, NULL, &cls, sm_find_regulator_class);
	if (cls)
		class_for_each_device(cls, NULL, NULL, sm_rail_match);
}

/* true when the rail was on, unheld, and is now off (the caller switches it on again) */
static bool sm_rail_off(unsigned int n)
{
	struct regulator_dev *r = n < sm_rail_n ? sm_rails[n].rdev : NULL;
	const struct regulator_ops *ops = r && r->desc ? r->desc->ops : NULL;

	if (!ops || !ops->is_enabled || !ops->enable || !ops->disable || r->use_count || r->open_count)
		return false;
	if (ops->is_enabled(r) <= 0)
		return false;
	return !ops->disable(r);
}

static void sm_rail_on(unsigned int n)
{
	struct regulator_dev *r = sm_rails[n].rdev;

	if (r->desc->ops->enable(r))
		pr_warn("a6l_sleepmeter: rail %s/%s did not switch on again\n", sm_rails[n].pmic, sm_rails[n].name);
}

static void sm_rails_parse(void)
{
	char *copy, *rest, *one;

	if (!ab_rails || !*ab_rails)
		return;
	copy = kstrdup(ab_rails, GFP_KERNEL);
	rest = copy;
	while (rest && (one = strsep(&rest, ",")) && sm_rail_n < SM_RAILS) {
		char *slash = strchr(one, '/');

		if (!slash || slash == one || !slash[1])
			continue;
		*slash = 0;
		strscpy(sm_rails[sm_rail_n].pmic, one, sizeof(sm_rails[0].pmic));
		strscpy(sm_rails[sm_rail_n].name, slash + 1, sizeof(sm_rails[0].name));
		sm_rail_n++;
	}
	kfree(copy);
	if (sm_rail_n)
		pr_info("a6l_sleepmeter: %u PMIC rail(s) in the A/B test (ab_rails=%s)\n", sm_rail_n, ab_rails);
}

/*
 * RPM sleep-set requests in the A/B test (1 Dec 2026, v24). The L6 test of v22 wrote a PMIC register behind the RPM's
 * back and took the phone down. This one only talks to the RPM, as stock's rpm-smd-regulator does: it changes what the
 * application processor ASKS FOR while it sleeps, and the RPM stays the arbiter (a rail another master or the RPM
 * itself needs stays on, and then the current does not move).
 * ab_rpm="ldoa:19:swen=0/swen=1+uv=3200000/swen=1+uv=3200000,..." = resource:id:test/plain/active, each a list of
 * key=value joined by '+'. "active" (optional) is sent once to the active set, "plain" to the sleep set at the same
 * time and again after each test suspend, "test" to the sleep set for the one suspend of the item's turn. Pseudo pin
 * 3000 + n in ab_sets selects item n. Resource and key names are the RPM's own 4-character codes (ldoa, ldob, smpa,
 * bobb; swen, uv, ma, bobm).
 */
#define SM_PIN_RPM0		3000
#define SM_RPMS			6
#define SM_RPM_KVPS		3

static char *ab_rpm = "";
module_param(ab_rpm, charp, 0444);
MODULE_PARM_DESC(ab_rpm, "RPM sleep-set A/B items 'res:id:test/plain/active,...' (key=value+key=value); pseudo pin 3000 + n in ab_sets");

static char *rpm_dev = "rpm-requests:regulators";
module_param(rpm_dev, charp, 0444);
MODULE_PARM_DESC(rpm_dev, "name fragment of a platform device whose parent holds the RPM handle");

struct sm_rpm_kvp {
	__le32 key;
	__le32 nbytes;
	__le32 value;
};

struct sm_rpm_req {
	unsigned int n;
	struct sm_rpm_kvp kvp[SM_RPM_KVPS];
};

struct sm_rpm_item {
	char res[8];
	u32 type, id;
	struct sm_rpm_req test, plain, active;
	u32 sent_test, sent_plain, errors;
	int last_err;
};

static struct sm_rpm_item sm_rpms[SM_RPMS];
static unsigned int sm_rpm_n;
static struct qcom_smd_rpm *sm_rpm_handle;
static bool sm_rpm_looked, sm_rpm_primed;

static bool sm_is_rpm(unsigned int pin)
{
	return pin >= SM_PIN_RPM0 && pin < SM_PIN_RPM0 + SM_RPMS;
}

/* "swen" -> 0x6e657773: the name's bytes in memory order, as the RPM reads them */
static u32 sm_rpm_code(const char *s)
{
	u32 v = 0;
	unsigned int i;

	for (i = 0; i < 4 && s[i]; i++)
		v |= (u32)(u8)s[i] << (8 * i);
	return v;
}

static void sm_rpm_parse_req(char *text, struct sm_rpm_req *r)
{
	char *kv;

	while (text && (kv = strsep(&text, "+")) && r->n < SM_RPM_KVPS) {
		char *eq = strchr(kv, '=');
		u32 val;

		if (!eq || eq == kv || eq - kv > 4)
			continue;
		*eq = 0;
		if (kstrtou32(eq + 1, 0, &val))
			continue;
		r->kvp[r->n].key = cpu_to_le32(sm_rpm_code(kv));
		r->kvp[r->n].nbytes = cpu_to_le32(sizeof(u32));
		r->kvp[r->n].value = cpu_to_le32(val);
		r->n++;
	}
}

static void sm_rpm_parse(void)
{
	char *copy, *rest, *one;

	if (!ab_rpm || !*ab_rpm)
		return;
	copy = kstrdup(ab_rpm, GFP_KERNEL);
	rest = copy;
	while (rest && (one = strsep(&rest, ",")) && sm_rpm_n < SM_RPMS) {
		struct sm_rpm_item *it = &sm_rpms[sm_rpm_n];
		char *res = strsep(&one, ":"), *id = strsep(&one, ":"), *test = strsep(&one, "/"), *plain = strsep(&one, "/");

		u32 idv;

		if (!res || !*res || strlen(res) > 4 || !id || kstrtou32(id, 0, &idv) || !test || !plain)
			continue;
		memset(it, 0, sizeof(*it));
		strscpy(it->res, res, sizeof(it->res));
		it->type = sm_rpm_code(res);
		it->id = idv;
		sm_rpm_parse_req(test, &it->test);
		sm_rpm_parse_req(plain, &it->plain);
		sm_rpm_parse_req(one, &it->active);
		if (it->test.n && it->plain.n)	/* never a test request without the request that undoes it */
			sm_rpm_n++;
	}
	kfree(copy);
	if (sm_rpm_n)
		pr_info("a6l_sleepmeter: %u RPM sleep-set item(s) in the A/B test (ab_rpm=%s)\n", sm_rpm_n, ab_rpm);
}

static int sm_rpm_child(struct device *dev, void *data)
{
	if (!dev->parent || !strstr(dev_name(dev), rpm_dev))
		return 0;
	sm_rpm_handle = dev_get_drvdata(dev->parent);
	return sm_rpm_handle != NULL;
}

static int sm_rpm_send(struct sm_rpm_item *it, int state, struct sm_rpm_req *r)
{
	int ret;

	if (!r->n)
		return 0;
	if (!sm_rpm_looked) {
		bus_for_each_dev(&platform_bus_type, NULL, NULL, sm_rpm_child);
		sm_rpm_looked = true;
	}
	if (!sm_rpm_handle)
		return -ENODEV;
	ret = qcom_rpm_smd_write(sm_rpm_handle, state, it->type, it->id, r->kvp, r->n * sizeof(r->kvp[0]));
	if (ret) {
		it->errors++;
		it->last_err = ret;
	}
	return ret;
}

/* Once, before the first test: say "on" in both sets, so that a later "off while asleep" is the only change. */
static void sm_rpm_prime(void)
{
	unsigned int i;

	if (sm_rpm_primed)
		return;
	sm_rpm_primed = true;
	for (i = 0; i < sm_rpm_n; i++) {
		struct sm_rpm_item *it = &sm_rpms[i];
		int e1 = sm_rpm_send(it, QCOM_SMD_RPM_ACTIVE_STATE, &it->active);
		int e2 = sm_rpm_send(it, QCOM_SMD_RPM_SLEEP_STATE, &it->plain);

		pr_info("a6l_sleepmeter: RPM item %u %s:%u primed: active %d (%u keys), sleep %d (%u keys)\n", SM_PIN_RPM0 + i,
			it->res, it->id, e1, it->active.n, e2, it->plain.n);
	}
}

/* true when the test request went out (the caller sends the plain one again at resume) */
static bool sm_rpm_test(unsigned int n)
{
	struct sm_rpm_item *it = n < sm_rpm_n ? &sm_rpms[n] : NULL;

	if (!it || sm_rpm_send(it, QCOM_SMD_RPM_SLEEP_STATE, &it->test))
		return false;
	it->sent_test++;
	return true;
}

static void sm_rpm_plain(unsigned int n)
{
	struct sm_rpm_item *it = &sm_rpms[n];

	if (sm_rpm_send(it, QCOM_SMD_RPM_SLEEP_STATE, &it->plain))
		pr_warn("a6l_sleepmeter: RPM item %s:%u: the plain sleep-set request failed (%d)\n", it->res, it->id, it->last_err);
	else
		it->sent_plain++;
}

/* ---------------- A/B test: one pin set driven low for the length of a suspend ---------------- */

static int sm_ab_match(struct gpio_chip *gc, const void *data)
{
	unsigned int k, i;

	if (!gc->label || strcmp(gc->label, ab_chip))
		return 0;
	for (k = 0; k < sm_ab_n; k++)
		for (i = 0; i < sm_ab[k].n; i++) {
			struct gpio_desc *d = NULL;

			if (sm_ab[k].pin[i] < gc->ngpio && gpiochip_line_is_valid(gc, sm_ab[k].pin[i]))
				d = gpio_device_get_desc(gc->gpiodev, sm_ab[k].pin[i]);
			sm_ab[k].desc[i] = IS_ERR_OR_NULL(d) ? NULL : d;
		}
	for (i = 0; i < sm_al.n; i++) {
		struct gpio_desc *d = NULL;

		if (sm_al.pin[i] < gc->ngpio && gpiochip_line_is_valid(gc, sm_al.pin[i]))
			d = gpio_device_get_desc(gc->gpiodev, sm_al.pin[i]);
		sm_al.desc[i] = IS_ERR_OR_NULL(d) ? NULL : d;
	}
	return 0;
}

static void sm_ab_parse(void)
{
	char *copy, *rest, *set;

	if (ab_always && *ab_always) {
		copy = kstrdup(ab_always, GFP_KERNEL);
		rest = copy;
		while (rest && (set = strsep(&rest, ",")) && sm_al.n < SM_AB_PINS)
			if (*set && !kstrtouint(set, 10, &sm_al.pin[sm_al.n]) && sm_al.pin[sm_al.n] != SM_PIN_LCD_BIAS)
				sm_al.n++;
		kfree(copy);
		if (sm_al.n)
			pr_info("a6l_sleepmeter: %u pin(s) of %s low in every suspend (ab_always=%s)\n", sm_al.n, ab_chip, ab_always);
	}
	if (!ab_sets || !*ab_sets)
		return;
	copy = kstrdup(ab_sets, GFP_KERNEL);
	if (!copy)
		return;
	rest = copy;
	while ((set = strsep(&rest, ";")) && sm_ab_n < SM_AB_SETS) {
		struct sm_ab_set *a = &sm_ab[sm_ab_n];
		char *pin;

		while ((pin = strsep(&set, ",")) && a->n < SM_AB_PINS)
			if (*pin && !kstrtouint(pin, 10, &a->pin[a->n]))
				a->n++;
		if (a->n)
			sm_ab_n++;
	}
	kfree(copy);
	if (sm_ab_n)
		pr_info("a6l_sleepmeter: A/B test with %u pin set(s) of %s\n", sm_ab_n, ab_chip);
}

/* Late suspend, sm_lock held. Only a pin that is an output and high is touched, and only that one is restored. */
static void sm_ab_enter(void)
{
	struct sm_ab_set *a;
	unsigned int i;

	sm_ab_phase = 0;
	sm_ab_cut = 0;
	sm_al_cut = 0;
	if (!sm_ab_n && !sm_al.n)
		return;
	if (!sm_ab_resolved) {
		gpio_device_find(NULL, sm_ab_match);
		sm_ab_resolved = true;
	}
	for (i = 0; i < sm_al.n; i++) {		/* ab_always: before the rotating set, restored after it */
		sm_al.cut[i] = sm_al.desc[i] && gpiod_get_direction(sm_al.desc[i]) == 0 &&
			       gpiod_get_raw_value_cansleep(sm_al.desc[i]) == 1;
		if (sm_al.cut[i]) {
			gpiod_set_raw_value_cansleep(sm_al.desc[i], 0);
			sm_al_cut++;
		}
	}
	if (sm_al_cut)
		sm_al_suspends++;
	if (!sm_ab_n)
		return;
	if (sm_rpm_n)
		sm_rpm_prime();
	sm_ab_phase = sm_ab_turn++ % (sm_ab_n + 1);
	if (!sm_ab_phase)
		return;
	a = &sm_ab[sm_ab_phase - 1];
	for (i = 0; i < a->n; i++) {
		if (a->pin[i] == SM_PIN_LCD_BIAS) {
			a->cut[i] = sm_lcd_bias_off();
			sm_ab_cut += a->cut[i];
			continue;
		}
		if (sm_is_rpm(a->pin[i])) {
			a->cut[i] = sm_rpm_test(a->pin[i] - SM_PIN_RPM0);
			sm_ab_cut += a->cut[i];
			continue;
		}
		if (sm_is_rail(a->pin[i])) {
			sm_rails_resolve();
			a->cut[i] = sm_rail_off(a->pin[i] - SM_PIN_RAIL0);
			sm_ab_cut += a->cut[i];
			continue;
		}
		a->cut[i] = a->desc[i] && gpiod_get_direction(a->desc[i]) == 0 &&
			    gpiod_get_raw_value_cansleep(a->desc[i]) == 1;
		if (a->cut[i]) {
			gpiod_set_raw_value_cansleep(a->desc[i], 0);
			sm_ab_cut++;
		}
	}
}

/* Early resume, sm_lock held, after the current was read. */
static void sm_ab_leave(void)
{
	struct sm_ab_set *a;
	unsigned int i;

	if (sm_ab_phase && sm_ab_cut) {
		a = &sm_ab[sm_ab_phase - 1];
		for (i = a->n; i-- > 0; )
			if (a->cut[i]) {
				if (a->pin[i] == SM_PIN_LCD_BIAS) {
					usleep_range(5000, 6000);	/* the supply enabled just before (listed after it) settles first */
					sm_lcd_bias_on();
				} else if (sm_is_rpm(a->pin[i])) {
					sm_rpm_plain(a->pin[i] - SM_PIN_RPM0);
				} else if (sm_is_rail(a->pin[i])) {
					sm_rail_on(a->pin[i] - SM_PIN_RAIL0);
				} else {
					gpiod_set_raw_value_cansleep(a->desc[i], 1);
				}
				a->cut[i] = false;
			}
	}
	for (i = sm_al.n; i-- > 0; )
		if (sm_al.cut[i]) {
			gpiod_set_raw_value_cansleep(sm_al.desc[i], 1);
			sm_al.cut[i] = false;
		}
	if (!(sm_ab_phase && sm_ab_cut) && !sm_al_cut)
		return;
	if (ab_settle_ms) {	/* the wait asked for, not that plus a timer tick or two (msleep(25): 28 to 32 ms at HZ=250) */
		unsigned int us = min(ab_settle_ms, 200U) * 1000;

		usleep_range(us, us + 500);
	}
}

/* ---------------- RPM sleep statistics: does the SoC itself ever reach its low-power states? ---------------- */

struct sm_rpm_mode {		/* "RPM stats v2" record, as drivers/soc/qcom/qcom_stats.c reads it */
	u32 type;		/* four characters, e.g. "vmin", "xosd" */
	u32 count;
	u64 last_in;
	u64 last_out;
	u64 total;
	u32 client_votes;
	u32 reserved[3];
} __packed;

struct sm_rpm_master {		/* "master stats v2", as drivers/soc/qcom/rpm_master_stats.c */
	u32 active_cores;
	u32 num_shutdowns;
	u64 shutdown_req;
	u64 wakeup_idx;
	u64 bringup_req;
	u64 bringup_ack;
	u32 wakeup_reason;
	u32 last_sleep_trans_dur;
	u32 last_wake_trans_dur;
	u32 xo_count;
	u64 xo_last_enter;
	u64 xo_last_exit;
	u64 xo_total_dur;
} __packed;

#define SM_RPM_STATS_SIZE	0x10000
#define SM_RPM_DYNAMIC_ADDR	0x14
#define SM_RPM_TICKS_PER_S	19200000ULL

static void sm_report_rpm(struct seq_buf *s)
{
	static const char *const master[] = { "APSS", "MPSS", "ADSP", "CDSP", "TZ" };
	struct sm_rpm_master ms;
	struct sm_rpm_mode m;
	void __iomem *p;
	unsigned int i, j;
	char name[5];
	u32 off;

	seq_buf_puts(s, "[RPM sleep statistics since boot: count = times the state was entered]\n");
	p = rpm_stats_phys ? ioremap(rpm_stats_phys, SM_RPM_STATS_SIZE) : NULL;
	if (!p) {
		seq_buf_puts(s, "  (system modes: not mapped)\n");
	} else {
		off = readl(p + SM_RPM_DYNAMIC_ADDR) & 0xffff;
		for (i = 0; i < 2 && off + (i + 1) * sizeof(m) <= SM_RPM_STATS_SIZE; i++) {
			memcpy_fromio(&m, p + off + i * sizeof(m), sizeof(m));
			for (j = 0; j < 4; j++) {
				char c = (m.type >> (8 * j)) & 0xff;

				name[j] = c >= 0x20 && c < 0x7f ? c : c ? '?' : ' ';
			}
			name[4] = 0;
			seq_buf_printf(s, "  system %-4s count=%u total_s=%llu last_in=%llu last_out=%llu client_votes=0x%x\n",
				       name, m.count, div64_u64(m.total, SM_RPM_TICKS_PER_S), m.last_in, m.last_out,
				       m.client_votes);
		}
		iounmap(p);
	}
	for (i = 0; rpm_master_phys && i < ARRAY_SIZE(master); i++) {
		p = ioremap(rpm_master_phys + i * rpm_master_step, sizeof(ms));
		if (!p) {
			seq_buf_printf(s, "  master %-4s not mapped\n", master[i]);
			continue;
		}
		memcpy_fromio(&ms, p, sizeof(ms));
		iounmap(p);
		seq_buf_printf(s,
			       "  master %-4s shutdowns=%u xo_count=%u xo_total=%llu active_cores=0x%x wakeup_reason=%u last_shutdown=%llu last_bringup=%llu\n",
			       master[i], ms.num_shutdowns, ms.xo_count, ms.xo_total_dur, ms.active_cores, ms.wakeup_reason,
			       ms.shutdown_req, ms.bringup_req);
	}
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

/* ---------------- LCD backlight: is it on when a suspend is entered? (read only) ---------------- */

static char *lcd_backlight = "backlight";
module_param(lcd_backlight, charp, 0444);
MODULE_PARM_DESC(lcd_backlight, "name of the LCD backlight device whose level is recorded at each suspend, empty = none");

static struct backlight_device *sm_bl;
static u32 sm_lit_suspends;
static int sm_bl_suspend = -1;

/* The level a suspend is entered with: 0 when off or blanked, -1 when there is no such device (yet). */
static int sm_bl_level(void)
{
	if (!lcd_backlight[0])
		return -1;
	if (!sm_bl)
		sm_bl = backlight_device_get_by_name(lcd_backlight);
	return sm_bl ? backlight_get_brightness(sm_bl) : -1;
}

static void sm_report_backlight(struct seq_buf *s)
{
	int level = sm_bl_level();

	seq_buf_printf(s, "[LCD backlight %s]\n", lcd_backlight);
	if (level < 0) {
		seq_buf_puts(s, "  (no such backlight device)\n");
		return;
	}
	seq_buf_printf(s, "  level=%d (brightness=%d of %d, power=%d, state=0x%x) %s; suspends entered with it on: %u\n", level,
		       sm_bl->props.brightness, sm_bl->props.max_brightness, sm_bl->props.power, sm_bl->props.state,
		       level ? "ON" : "off", sm_lit_suspends);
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
	sm_report_gpios(&s);
	sm_report_lcd_bias(&s);
	sm_report_backlight(&s);
	sm_report_rpm(&s);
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

/* ---------------- where the time of a suspend and of a resume goes (2 Dec 2026) ---------------- */

/*
 * Run t76: the phone wakes once a minute for the e-ink clock and stays out of suspend 1.75 s each time, 0.4 s of it
 * in the kernel's resume with one silent gap of 0.35 s; that is 7 mA on average. A user build has no pm_print_times
 * and no tracefs, so the power tracepoints are hooked from here: "suspend_resume" marks the phases (dpm_resume,
 * thaw_processes, ...) and "device_pm_callback_start/end" every device callback. `a6l_sleep/profile` lists the phases
 * and the device callbacks that took prof_min_us or more: total, longest and count since boot, largest total first.
 * The clock used stops with the timekeeping, so "machine_suspend" is the time around the sleep, not the sleep.
 */
#define SM_PROF_OPEN	24
#define SM_PROF_ROWS	64
#define SM_PROF_NAME	44
#define SM_PROF_OPS	24

static bool prof = true;
module_param(prof, bool, 0444);
MODULE_PARM_DESC(prof, "time the suspend/resume phases and device callbacks (a6l_sleep/profile)");
static unsigned int prof_min_us = 3000;
module_param(prof_min_us, uint, 0644);
MODULE_PARM_DESC(prof_min_us, "device callbacks shorter than this are not listed");

struct sm_prof_open {
	bool used;
	const struct device *dev;	/* NULL: a phase */
	const char *label;		/* the callback kind, or the phase */
	int event;
	u64 t0;
};

struct sm_prof_row {
	char name[SM_PROF_NAME];
	char ops[SM_PROF_OPS];
	int event;
	u32 calls;
	u64 total_ns, max_ns;
};

static DEFINE_RAW_SPINLOCK(sm_prof_lock);
static struct sm_prof_open sm_prof_open[SM_PROF_OPEN];
static struct sm_prof_row sm_prof_rows[SM_PROF_ROWS];
static u32 sm_prof_nrows, sm_prof_lost_open, sm_prof_lost_rows, sm_prof_cycles, sm_prof_restarted;
static struct tracepoint *sm_tp_dev_start, *sm_tp_dev_end, *sm_tp_phase;
static bool sm_prof_on;
/* Which entries were restarted (a start that never got its end): the first SM_PROF_RS different names, with counts. */
#define SM_PROF_RS	6
struct sm_prof_rs {
	char name[SM_PROF_NAME];
	u32 n;
};
static struct sm_prof_rs sm_prof_rs[SM_PROF_RS];

/* sm_prof_lock held */
static void sm_prof_restart_note(const char *name)
{
	unsigned int i;

	for (i = 0; i < SM_PROF_RS; i++) {
		if (!sm_prof_rs[i].n)
			strscpy(sm_prof_rs[i].name, name, sizeof(sm_prof_rs[i].name));
		else if (strncmp(sm_prof_rs[i].name, name, SM_PROF_NAME - 1))
			continue;
		sm_prof_rs[i].n++;
		return;
	}
}

/*
 * Night t84 (v26): two entries into suspend spent 20 s in "freeze_processes", the freezer's limit, and by the morning
 * the kernel log that names the tasks refusing to freeze was overwritten (the log keeps about three hours of minute
 * cycles). A phase that takes stall_ms or more is a stall: at the end of that suspend cycle the newest SM_STALL_LOG
 * bytes of the kernel log are copied and kept, for the SM_STALL_SLOTS latest stalls, in `a6l_sleep/stalls`.
 */
#define SM_STALL_SLOTS	4
#define SM_STALL_LOG	(48 * 1024)

static unsigned int stall_ms = 2000;
module_param(stall_ms, uint, 0644);
MODULE_PARM_DESC(stall_ms, "a suspend/resume phase this long gets the kernel log's tail kept in a6l_sleep/stalls (0: off)");
static bool stall_test;
module_param(stall_test, bool, 0444);
MODULE_PARM_DESC(stall_test, "also keep the log's tail at the first suspend after boot, as stall 1 (phase \"self-test\")");
static bool sm_stall_tested;

struct sm_stall {
	s64 wall;
	u64 boot_ms, ns;
	char phase[SM_PROF_OPS];
	size_t len;
	char *log;
};
static struct sm_stall sm_stalls[SM_STALL_SLOTS];	/* sm_lock */
static u32 sm_stall_n;					/* sm_lock: stalls since boot */
static char sm_stall_phase[SM_PROF_OPS];		/* sm_prof_lock: the longest slow phase of the cycle under way */
static u64 sm_stall_ns;

/* sm_prof_lock held. Not the sleep itself, and not "suspend_enter", which only wraps the sync and the freezing. */
static void sm_stall_note(const char *phase, u64 ns)
{
	if (!stall_ms || ns < (u64)stall_ms * NSEC_PER_MSEC || ns <= sm_stall_ns)
		return;
	if (!strcmp(phase, "machine_suspend") || !strcmp(phase, "suspend_enter") || !strcmp(phase, "timekeeping_freeze"))
		return;
	sm_stall_ns = ns;
	strscpy(sm_stall_phase, phase, sizeof(sm_stall_phase));
}

/* End of a suspend cycle, tasks running again: keep the log's tail if a phase of this cycle was a stall. */
static void sm_stall_keep(void)
{
	struct kmsg_dump_iter iter;
	char phase[SM_PROF_OPS];
	struct sm_stall *s;
	unsigned long flags;
	u32 nth;
	u64 ns;

	raw_spin_lock_irqsave(&sm_prof_lock, flags);
	ns = sm_stall_ns;
	sm_stall_ns = 0;
	strscpy(phase, sm_stall_phase, sizeof(phase));
	raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
	if (stall_test && !sm_stall_tested) {
		sm_stall_tested = true;
		if (!ns) {
			strscpy(phase, "self-test", sizeof(phase));
			ns = 1;
		}
	}
	if (!ns)
		return;
	mutex_lock(&sm_lock);
	s = &sm_stalls[sm_stall_n % SM_STALL_SLOTS];
	nth = ++sm_stall_n;
	s->wall = ktime_get_real_seconds();
	s->boot_ms = ktime_to_ms(ktime_get_boottime());
	s->ns = ns;
	strscpy(s->phase, phase, sizeof(s->phase));
	s->len = 0;
	if (!s->log)
		s->log = kvmalloc(SM_STALL_LOG, GFP_KERNEL);
	if (s->log) {
		kmsg_dump_rewind(&iter);
		kmsg_dump_get_buffer(&iter, true, s->log, SM_STALL_LOG, &s->len);
	}
	mutex_unlock(&sm_lock);
	pr_warn("a6l_sleepmeter: %s took %llu ms (stall #%u): the kernel log's tail is kept in a6l_sleep/stalls\n", phase,
		div_u64(ns, NSEC_PER_MSEC), nth);
}

static void sm_prof_begin(const struct device *dev, const char *label, int event)
{
	u64 now = ktime_get_mono_fast_ns();
	unsigned long flags;
	unsigned int i;

	raw_spin_lock_irqsave(&sm_prof_lock, flags);
	/*
	 * A start without its end: run t80 gave one "sync_filesystems" of 5,101 s. A suspend given up while syncing
	 * leaves the phase open and, as it never reached the notifiers, nothing dropped it; the end of the next sync
	 * 85 minutes later was paired with it. The same thing started again restarts its entry instead.
	 */
	for (i = 0; i < SM_PROF_OPEN; i++) {
		if (!sm_prof_open[i].used || sm_prof_open[i].dev != dev || (!dev && strcmp(sm_prof_open[i].label, label)))
			continue;
		sm_prof_open[i].label = label;
		sm_prof_open[i].event = event;
		sm_prof_open[i].t0 = now;
		sm_prof_restarted++;
		sm_prof_restart_note(dev ? dev_name(dev) : label);
		raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
		return;
	}
	for (i = 0; i < SM_PROF_OPEN; i++) {
		if (sm_prof_open[i].used)
			continue;
		sm_prof_open[i].used = true;
		sm_prof_open[i].dev = dev;
		sm_prof_open[i].label = label;
		sm_prof_open[i].event = event;
		sm_prof_open[i].t0 = now;
		break;
	}
	if (i == SM_PROF_OPEN)
		sm_prof_lost_open++;
	raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
}

/* sm_prof_lock held */
static void sm_prof_account(const char *name, const char *ops, int event, u64 ns)
{
	struct sm_prof_row *r;
	unsigned int i;

	for (i = 0; i < sm_prof_nrows; i++) {
		r = &sm_prof_rows[i];
		if (r->event == event && !strncmp(r->name, name, SM_PROF_NAME - 1) &&
		    !strncmp(r->ops, ops, SM_PROF_OPS - 1))
			break;
	}
	if (i == sm_prof_nrows) {
		if (sm_prof_nrows == SM_PROF_ROWS) {
			sm_prof_lost_rows++;
			return;
		}
		r = &sm_prof_rows[sm_prof_nrows++];
		strscpy(r->name, name, sizeof(r->name));
		strscpy(r->ops, ops, sizeof(r->ops));
		r->event = event;
	}
	r->calls++;
	r->total_ns += ns;
	if (ns > r->max_ns)
		r->max_ns = ns;
}

static void sm_prof_finish(const struct device *dev, const char *phase)
{
	u64 now = ktime_get_mono_fast_ns(), ns;
	struct sm_prof_open *o;
	unsigned long flags;
	unsigned int i;

	raw_spin_lock_irqsave(&sm_prof_lock, flags);
	for (i = 0; i < SM_PROF_OPEN; i++) {
		o = &sm_prof_open[i];
		if (!o->used || o->dev != dev)
			continue;
		if (!dev && strcmp(o->label, phase))
			continue;
		o->used = false;
		ns = now - o->t0;
		if (!dev) {
			sm_prof_account(o->label, "phase", o->event, ns);
			sm_stall_note(o->label, ns);
		} else if (ns >= (u64)prof_min_us * 1000) {
			sm_prof_account(dev_name(dev), o->label[0] ? o->label : "complete/prepare", o->event, ns);
		}
		break;
	}
	raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
}

/* End of a suspend cycle: nothing can still be running, so an entry left open (an aborted phase) is dropped. */
static void sm_prof_cycle_done(void)
{
	unsigned long flags;

	raw_spin_lock_irqsave(&sm_prof_lock, flags);
	memset(sm_prof_open, 0, sizeof(sm_prof_open));
	sm_prof_cycles++;
	raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
}

static void sm_probe_dev_start(void *data, struct device *dev, const char *pm_ops, int event)
{
	sm_prof_begin(dev, pm_ops, event);
}

static void sm_probe_dev_end(void *data, struct device *dev, int error)
{
	sm_prof_finish(dev, NULL);
}

static void sm_probe_phase(void *data, const char *action, int val, bool start)
{
	if (start)
		sm_prof_begin(NULL, action, val);
	else
		sm_prof_finish(NULL, action);
}

static void sm_prof_find(struct tracepoint *tp, void *priv)
{
	if (!strcmp(tp->name, "device_pm_callback_start"))
		sm_tp_dev_start = tp;
	else if (!strcmp(tp->name, "device_pm_callback_end"))
		sm_tp_dev_end = tp;
	else if (!strcmp(tp->name, "suspend_resume"))
		sm_tp_phase = tp;
}

static void sm_prof_init(void)
{
	if (!prof)
		return;
	for_each_kernel_tracepoint(sm_prof_find, NULL);
	if (!sm_tp_dev_start || !sm_tp_dev_end || !sm_tp_phase) {
		pr_warn("a6l_sleepmeter: power tracepoints not found, no profile\n");
		return;
	}
	if (tracepoint_probe_register(sm_tp_dev_start, sm_probe_dev_start, NULL))
		return;
	if (tracepoint_probe_register(sm_tp_dev_end, sm_probe_dev_end, NULL)) {
		tracepoint_probe_unregister(sm_tp_dev_start, sm_probe_dev_start, NULL);
		return;
	}
	if (tracepoint_probe_register(sm_tp_phase, sm_probe_phase, NULL)) {
		tracepoint_probe_unregister(sm_tp_dev_end, sm_probe_dev_end, NULL);
		tracepoint_probe_unregister(sm_tp_dev_start, sm_probe_dev_start, NULL);
		return;
	}
	sm_prof_on = true;
	pr_info("a6l_sleepmeter: timing the suspend/resume phases and device callbacks (a6l_sleep/profile)\n");
}

static void sm_prof_exit(void)
{
	if (!sm_prof_on)
		return;
	tracepoint_probe_unregister(sm_tp_phase, sm_probe_phase, NULL);
	tracepoint_probe_unregister(sm_tp_dev_end, sm_probe_dev_end, NULL);
	tracepoint_probe_unregister(sm_tp_dev_start, sm_probe_dev_start, NULL);
	tracepoint_synchronize_unregister();
	sm_prof_on = false;
}

static int sm_prof_cmp(const void *a, const void *b)
{
	const struct sm_prof_row *x = a, *y = b;

	return x->total_ns < y->total_ns ? 1 : x->total_ns > y->total_ns ? -1 : 0;
}

static ssize_t profile_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct sm_prof_row *rows;
	u32 n, cycles, lost_open, lost_rows, restarted;
	struct sm_prof_rs rs[SM_PROF_RS];
	unsigned long flags;
	unsigned int i;
	ssize_t len;

	if (!sm_prof_on)
		return sysfs_emit(buf, "off (prof=0, or the power tracepoints were not found)\n");
	rows = kmalloc_array(SM_PROF_ROWS, sizeof(*rows), GFP_KERNEL);
	if (!rows)
		return -ENOMEM;
	raw_spin_lock_irqsave(&sm_prof_lock, flags);
	n = sm_prof_nrows;
	memcpy(rows, sm_prof_rows, n * sizeof(*rows));
	cycles = sm_prof_cycles;
	lost_open = sm_prof_lost_open;
	lost_rows = sm_prof_lost_rows;
	restarted = sm_prof_restarted;
	memcpy(rs, sm_prof_rs, sizeof(rs));
	raw_spin_unlock_irqrestore(&sm_prof_lock, flags);
	sort(rows, n, sizeof(*rows), sm_prof_cmp, NULL);
	len = sysfs_emit(buf, "suspend cycles=%u rows=%u lost_open=%u lost_rows=%u restarted=%u prof_min_us=%u\n"
			 "total_ms mean_us max_us calls event kind name (event 0x2 suspend, 0x10 resume; largest total first)\n",
			 cycles, n, lost_open, lost_rows, restarted, prof_min_us);
	if (rs[0].n) {
		len += sysfs_emit_at(buf, len, "restarted, by name:");
		for (i = 0; i < SM_PROF_RS && rs[i].n; i++)
			len += sysfs_emit_at(buf, len, " %s=%u", rs[i].name, rs[i].n);
		len += sysfs_emit_at(buf, len, "\n");
	}
	for (i = 0; i < n && len < PAGE_SIZE - 120; i++)
		len += sysfs_emit_at(buf, len, "%llu %llu %llu %u 0x%x %s | %s\n", div_u64(rows[i].total_ns, 1000000),
				     div_u64(div_u64(rows[i].total_ns, rows[i].calls), 1000),
				     div_u64(rows[i].max_ns, 1000), rows[i].calls, rows[i].event, rows[i].ops,
				     rows[i].name);
	kfree(rows);
	return len;
}
static DEVICE_ATTR_RO(profile);

static int sm_pm_notify(struct notifier_block *nb, unsigned long event, void *unused)
{
	if (event == PM_SUSPEND_PREPARE) {
		sm_take_report();
	} else if (event == PM_POST_SUSPEND) {
		sm_stall_keep();
		sm_prof_cycle_done();
	}
	return NOTIFY_DONE;
}

static struct notifier_block sm_pm_nb = { .notifier_call = sm_pm_notify };

/* ---------------- the measurement: late suspend / early resume of our own platform device ---------------- */

static int sm_suspend_late(struct device *dev)
{
	int ua = 0;

	mutex_lock(&sm_lock);
	sm_ua_before = sm_read(POWER_SUPPLY_PROP_CURRENT_NOW, &ua) ? 0 : ua;
	sm_bl_suspend = sm_bl_level();
	if (sm_bl_suspend > 0) {
		sm_lit_suspends++;
		pr_warn("a6l_sleepmeter: suspending with the LCD backlight on (level %d, power %d, #%u)\n", sm_bl_suspend,
			sm_bl->props.power, sm_lit_suspends);
	}
	sm_mark_step(SM_STEP_CUTTING);
	sm_ab_enter();
	sm_mark_step(SM_STEP_ASLEEP);
	sm_suspend_boot = ktime_get_boottime();
	sm_suspend_seen = true;
	mutex_unlock(&sm_lock);
	return 0;		/* never refuse a suspend */
}

static int sm_resume_early(struct device *dev)
{
	struct sm_sample *e;
	int ua = 0, uv = 0, cap = 255, uah = -1, err;
	s64 ms;

	mutex_lock(&sm_lock);
	if (!sm_suspend_seen)
		goto out;
	sm_suspend_seen = false;
	err = sm_read(POWER_SUPPLY_PROP_CURRENT_NOW, &ua);	/* first: this is the reading that matters */
	sm_mark_step(SM_STEP_RESTORING);
	sm_ab_leave();						/* always, whatever the reading */
	sm_mark_step(SM_STEP_AWAKE);
	if (err) {
		sm_read_errors++;
		goto out;
	}
	sm_read(POWER_SUPPLY_PROP_VOLTAGE_NOW, &uv);
	if (sm_read(POWER_SUPPLY_PROP_CAPACITY, &cap))
		cap = 255;
	if (sm_read(POWER_SUPPLY_PROP_CHARGE_COUNTER, &uah))
		uah = -1;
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
	e->phase = sm_ab_phase;
	e->cut = sm_ab_cut;
	e->cap = clamp(cap, 0, 255);
	e->mah = uah < 0 ? 65535 : min(uah / 1000, 65534);
	e->bl = sm_bl_suspend < 0 ? 65535 : min(sm_bl_suspend, 65534);

	if (ms >= READ_ONCE(min_ms)) {
		sm_ph_n[sm_ab_phase]++;
		sm_ph_ms[sm_ab_phase] += ms;
		sm_ph_sum[sm_ab_phase] += (s64)ua * ms;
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

/* ---------------- restart recorder: why did the phone restart, and what did the kernel say? ---------------- */

#define SM_PON_BASE		0x800
#define SM_PON_PS_HOLD_RST_CTL	(SM_PON_BASE + 0x5a)
#define SM_PON_PS_HOLD_RST_CTL2	(SM_PON_BASE + 0x5b)
#define SM_PON_PS_HOLD_ENABLE	BIT(7)
#define SM_PON_TYPE_MASK	0x0f
#define SM_PON_TYPE_WARM_RESET	1
#define SM_MARK_MAGIC		0x364c3641	/* "A6L6" */
#define SM_MARK_PERIOD		(60 * HZ)
#define SM_KLOG_SIZE		(1024 * 1024)	/* the whole log buffer: probe errors and the PSCI lines are at its start */

struct sm_mark {		/* kept in the unused tail of the last ramoops record zone */
	u32 magic;
	u32 boots;		/* consecutive boots that found the previous marker */
	s64 wall;		/* UTC seconds, refreshed every minute and at every suspend */
	u32 warm_requested;	/* 1 = this kernel asked the PMIC for a warm reset (panic or "a6lwarm") */
	u32 step;		/* SM_STEP_*: where in a suspend this boot is */
	u32 turn;		/* suspends started by this boot (the A/B phase follows from it) */
	u32 check;		/* magic ^ boots ^ low and high halves of wall ^ warm_requested ^ step ^ turn */
};

struct sm_pmic_find {
	const char *prefix;
	struct regmap *map;
};

static struct regmap *sm_pon, *sm_pon2;
static u8 sm_pon_boot[2][256];
static bool sm_pon_have[2];
static void __iomem *sm_oops;
static struct sm_mark sm_mark_prev, sm_mark_now;
static bool sm_mark_prev_ok;
static char *sm_klog;
static size_t sm_klog_len;

static int sm_pmic_named(struct device *dev, void *data)
{
	struct sm_pmic_find *f = data;

	if (!dev->parent || strncmp(dev_name(dev), f->prefix, strlen(f->prefix)))
		return 0;
	f->map = dev_get_regmap(dev->parent, NULL);
	return f->map != NULL;
}

static struct regmap *sm_find_pmic(const char *prefix)
{
	struct sm_pmic_find f = { .prefix = prefix };

	if (prefix && *prefix)
		bus_for_each_dev(&platform_bus_type, NULL, &f, sm_pmic_named);
	return f.map;
}

static u32 sm_mark_check(const struct sm_mark *m)
{
	return m->magic ^ m->boots ^ (u32)m->wall ^ (u32)((u64)m->wall >> 32) ^ m->warm_requested ^ m->step ^ m->turn;
}

static void sm_mark_write(void)
{
	if (!sm_oops)
		return;
	sm_mark_now.wall = ktime_get_real_seconds();
	sm_mark_now.check = sm_mark_check(&sm_mark_now);
	memcpy_toio(sm_oops + oops_records - sizeof(sm_mark_now), &sm_mark_now, sizeof(sm_mark_now));
}

static void sm_mark_step(u32 step)
{
	sm_mark_now.step = step;
	if (step == SM_STEP_CUTTING)
		sm_mark_now.turn++;
	sm_mark_write();
}

static void sm_mark_tick(struct work_struct *work);
static DECLARE_DEFERRABLE_WORK(sm_mark_work, sm_mark_tick);

static void sm_mark_tick(struct work_struct *work)
{
	sm_mark_write();
	schedule_delayed_work(&sm_mark_work, SM_MARK_PERIOD);
}

static void sm_pon_warm_one(struct regmap *map)
{
	if (!map)
		return;
	regmap_update_bits(map, SM_PON_PS_HOLD_RST_CTL2, SM_PON_PS_HOLD_ENABLE, 0);
	udelay(500);	/* three sleep-clock cycles between the writes */
	regmap_update_bits(map, SM_PON_PS_HOLD_RST_CTL, SM_PON_TYPE_MASK, SM_PON_TYPE_WARM_RESET);
	regmap_update_bits(map, SM_PON_PS_HOLD_RST_CTL2, SM_PON_PS_HOLD_ENABLE, SM_PON_PS_HOLD_ENABLE);
}

/*
 * Ask the PMICs for a warm reset at the next PS_HOLD drop, the pm8941-pwrkey sequence. The regmap is fast_io (a
 * spinlock) and the SPMI arbiter polls, so this also runs from the panic notifier.
 * Both PMICs (29 Nov 2026): with the PM660 alone set to warm reset the PS_HOLD drop ends in a fault sequence
 * (GP_FAULT0 on the PM660, FAULT_N on the PM660L) and a power cycle, so memory is lost. Stock gives its PM660L PON
 * node qcom,secondary-pon-reset: the downstream driver writes the same reset type to it, after the primary.
 */
static void sm_pon_warm(void)
{
	if (!sm_pon)
		return;
	sm_pon_warm_one(sm_pon);
	if (READ_ONCE(warm_both))
		sm_pon_warm_one(sm_pon2);
	sm_mark_now.warm_requested = 1;
	sm_mark_write();
}

static int sm_panic(struct notifier_block *nb, unsigned long event, void *unused)
{
	if (READ_ONCE(panic_warm))
		sm_pon_warm();
	return NOTIFY_DONE;
}

static struct notifier_block sm_panic_nb = { .notifier_call = sm_panic };

/* `adb reboot a6lwarm`: an attended test of the same warm reset. Runs after pm8941-pwrkey has set a hard reset. */
static int sm_reboot(struct notifier_block *nb, unsigned long code, void *cmd)
{
	if (code == SYS_RESTART && cmd && !strcmp(cmd, "a6lwarm"))
		sm_pon_warm();
	else
		sm_mark_write();
	return NOTIFY_DONE;
}

static struct notifier_block sm_reboot_nb = { .notifier_call = sm_reboot, .priority = -100 };

static void sm_pon_snapshot(struct regmap *map, unsigned int k)
{
	unsigned int row, v, i;

	if (!map)
		return;
	for (row = 0; row < 16; row++)
		for (i = 0; i < 16; i++)
			sm_pon_boot[k][row * 16 + i] = regmap_read(map, SM_PON_BASE + row * 16 + i, &v) ? 0xee : v;
	sm_pon_have[k] = true;
}

static void sm_rec_init(void)
{
	sm_pon = sm_find_pmic(pon_pmic);
	sm_pon2 = sm_find_pmic(pon2_pmic);
	sm_pon_snapshot(sm_pon, 0);
	sm_pon_snapshot(sm_pon2, 1);
	if (oops_phys && oops_records >= 0x1000)
		sm_oops = ioremap_wc(oops_phys, oops_records);
	if (sm_oops) {
		memcpy_fromio(&sm_mark_prev, sm_oops + oops_records - sizeof(sm_mark_prev), sizeof(sm_mark_prev));
		sm_mark_prev_ok = sm_mark_prev.magic == SM_MARK_MAGIC && sm_mark_prev.check == sm_mark_check(&sm_mark_prev);
		sm_mark_now.magic = SM_MARK_MAGIC;
		sm_mark_now.boots = sm_mark_prev_ok ? sm_mark_prev.boots + 1 : 0;
		sm_mark_write();
		schedule_delayed_work(&sm_mark_work, SM_MARK_PERIOD);
	}
	atomic_notifier_chain_register(&panic_notifier_list, &sm_panic_nb);
	register_reboot_notifier(&sm_reboot_nb);
}

static void sm_rec_exit(void)
{
	unregister_reboot_notifier(&sm_reboot_nb);
	atomic_notifier_chain_unregister(&panic_notifier_list, &sm_panic_nb);
	cancel_delayed_work_sync(&sm_mark_work);
	if (sm_oops)
		iounmap(sm_oops);
	sm_oops = NULL;
	kvfree(sm_klog);
	sm_klog = NULL;
}

static ssize_t sm_pon_rows(char *buf, ssize_t n, const char *name, unsigned int k, struct regmap *map)
{
	unsigned int row, i, a = 0, b = 0;

	if (!sm_pon_have[k])
		return n + sysfs_emit_at(buf, n, "%s: no regmap\n", name);
	regmap_read(map, SM_PON_PS_HOLD_RST_CTL, &a);
	regmap_read(map, SM_PON_PS_HOLD_RST_CTL2, &b);
	n += sysfs_emit_at(buf, n, "%s PON block 0x800-0x8ff as read at module load (ee = read error); now ps_hold_rst_ctl=0x%02x ctl2=0x%02x\n",
			   name, a, b);
	for (row = 0; row < 16; row++) {
		n += sysfs_emit_at(buf, n, " %03x:", SM_PON_BASE + row * 16);
		for (i = 0; i < 16; i++)
			n += sysfs_emit_at(buf, n, " %02x", sm_pon_boot[k][row * 16 + i]);
		n += sysfs_emit_at(buf, n, "\n");
	}
	return n;
}

static ssize_t pon_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	ssize_t n = 0;

	n = sm_pon_rows(buf, n, "pm660", 0, sm_pon);
	n = sm_pon_rows(buf, n, "pm660l", 1, sm_pon2);
	return n;
}
static DEVICE_ATTR_RO(pon);

static ssize_t restart_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	unsigned int z, used = 0;
	ssize_t n;
	u32 h[3];

	if (!sm_oops)
		return sysfs_emit(buf, "no ramoops area mapped\n");
	if (sm_mark_prev_ok)
		n = sysfs_emit(buf, "memory kept across the last restart: yes (previous boot last alive at utc %lld, %u boots chained, warm reset requested: %u)\n"
			       "previous boot ended in suspend step %u of its suspend number %u (0 awake, 1 switching supplies off, 2 asleep, 3 switching them on)\n",
			       sm_mark_prev.wall, sm_mark_prev.boots, sm_mark_prev.warm_requested, sm_mark_prev.step, sm_mark_prev.turn);
	else
		n = sysfs_emit(buf, "memory kept across the last restart: no (marker 0x%08x)\n", sm_mark_prev.magic);
	n += sysfs_emit_at(buf, n, "this boot: marker boots=%u panic_warm=%d warm_both=%d pon regmap=%s pon2 regmap=%s\n", sm_mark_now.boots,
			   panic_warm, warm_both, sm_pon ? "yes" : "no", sm_pon2 ? "yes" : "no");
	for (z = 0; (z + 1) * oops_record <= oops_records && oops_record >= 0x1000; z++) {
		memcpy_fromio(h, sm_oops + z * oops_record, sizeof(h));
		if (h[0] != 0x43474244) {
			n += sysfs_emit_at(buf, n, "record %u: no ramoops header (0x%08x)\n", z, h[0]);
		} else if (h[2]) {
			n += sysfs_emit_at(buf, n, "record %u: %u bytes (start %u)\n", z, h[2], h[1]);
			used++;
		}
	}
	n += sysfs_emit_at(buf, n, "%u crash record(s) of %u in memory; read them with pstore_raw\n", used, z);
	return n;
}
static DEVICE_ATTR_RO(restart);

static ssize_t pstore_raw_read(struct file *file, struct kobject *kobj, const struct bin_attribute *attr, char *buf,
			       loff_t off, size_t count)
{
	if (!sm_oops || off < 0 || off >= oops_records)
		return 0;
	count = min_t(size_t, count, oops_records - off);
	memcpy_fromio(buf, sm_oops + off, count);
	return count;
}
static const BIN_ATTR_RO(pstore_raw, 0);

/* The tail of the kernel log, snapshot taken when the file is read from its start. Only with klog=1. */
static ssize_t kmsg_read(struct file *file, struct kobject *kobj, const struct bin_attribute *attr, char *buf,
			 loff_t off, size_t count)
{
	static const char offmsg[] = "kernel log not published: load a6l_sleepmeter with klog=1\n";
	struct kmsg_dump_iter iter;
	ssize_t n;

	if (!klog)
		return memory_read_from_buffer(buf, count, &off, offmsg, sizeof(offmsg) - 1);
	mutex_lock(&sm_lock);
	if (!sm_klog)
		sm_klog = kvmalloc(SM_KLOG_SIZE, GFP_KERNEL);
	if (!sm_klog) {
		mutex_unlock(&sm_lock);
		return -ENOMEM;
	}
	if (!off) {
		sm_klog_len = 0;
		kmsg_dump_rewind(&iter);
		kmsg_dump_get_buffer(&iter, true, sm_klog, SM_KLOG_SIZE, &sm_klog_len);
	}
	n = memory_read_from_buffer(buf, count, &off, sm_klog, sm_klog_len);
	mutex_unlock(&sm_lock);
	return n;
}
static const BIN_ATTR_RO(kmsg, 0);

/* The kept stalls as text, newest first; rebuilt at each read from offset 0. */
#define SM_STALL_OUT	(SM_STALL_SLOTS * (SM_STALL_LOG + 160) + 200)
static char *sm_stall_out;
static size_t sm_stall_out_len;

static ssize_t stalls_read(struct file *file, struct kobject *kobj, const struct bin_attribute *attr, char *buf,
			   loff_t off, size_t count)
{
	unsigned int i, kept;
	ssize_t n;

	mutex_lock(&sm_lock);
	if (!sm_stall_out)
		sm_stall_out = kvmalloc(SM_STALL_OUT, GFP_KERNEL);
	if (!sm_stall_out) {
		mutex_unlock(&sm_lock);
		return -ENOMEM;
	}
	if (!off) {
		kept = min_t(u32, sm_stall_n, SM_STALL_SLOTS);
		sm_stall_out_len = scnprintf(sm_stall_out, SM_STALL_OUT,
					     "stalls=%u (a suspend/resume phase of %u ms or more; the newest %u are kept, newest first)\n",
					     sm_stall_n, stall_ms, kept);
		for (i = 0; i < kept; i++) {
			const struct sm_stall *s = &sm_stalls[(sm_stall_n - 1 - i) % SM_STALL_SLOTS];

			sm_stall_out_len += scnprintf(sm_stall_out + sm_stall_out_len, SM_STALL_OUT - sm_stall_out_len,
							      "=== stall #%u utc_s=%lld boot_ms=%llu phase=%s took_ms=%llu log_bytes=%zu\n",
							      sm_stall_n - i, s->wall, s->boot_ms, s->phase, div_u64(s->ns, NSEC_PER_MSEC),
							      s->log ? s->len : 0);
			if (s->log && s->len && sm_stall_out_len + s->len <= SM_STALL_OUT) {
				memcpy(sm_stall_out + sm_stall_out_len, s->log, s->len);
				sm_stall_out_len += s->len;
			}
		}
	}
	n = memory_read_from_buffer(buf, count, &off, sm_stall_out, sm_stall_out_len);
	mutex_unlock(&sm_lock);
	return n;
}
static const BIN_ATTR_RO(stalls, 0);

/* sm_lock held */
static void sm_stall_free(void)
{
	unsigned int i;

	for (i = 0; i < SM_STALL_SLOTS; i++) {
		kvfree(sm_stalls[i].log);
		sm_stalls[i].log = NULL;
		sm_stalls[i].len = 0;
	}
	kvfree(sm_stall_out);
	sm_stall_out = NULL;
}
/* ---------------- files ---------------- */

static ssize_t summary_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	unsigned int k, i;
	ssize_t n;

	mutex_lock(&sm_lock);
	n = sysfs_emit(buf,
		       "suspends_counted=%u (>= %u ms) suspended_s=%llu avg_ua=%lld min_ua=%d max_ua=%d short_suspends=%u read_errors=%u\n",
		       sm_sleeps, min_ms, sm_total_ms / 1000,
		       sm_total_ms ? div64_s64(sm_sum_ua_ms, (s64)sm_total_ms) : 0,
		       sm_sleeps ? sm_min_ua : 0, sm_sleeps ? sm_max_ua : 0, sm_short, sm_read_errors);
	for (k = 0; sm_ab_n && k <= sm_ab_n; k++) {
		n += sysfs_emit_at(buf, n, "phase%u suspends=%u suspended_s=%llu avg_ua=%lld pins=", k, sm_ph_n[k],
				   sm_ph_ms[k] / 1000, sm_ph_ms[k] ? div64_s64(sm_ph_sum[k], (s64)sm_ph_ms[k]) : 0);
		for (i = 0; k && i < sm_ab[k - 1].n; i++)
			n += sysfs_emit_at(buf, n, "%s%u%s", i ? "," : "", sm_ab[k - 1].pin[i],
					   sm_ab[k - 1].desc[i] || sm_ab[k - 1].pin[i] == SM_PIN_LCD_BIAS ||
					   (sm_is_rpm(sm_ab[k - 1].pin[i]) && sm_ab[k - 1].pin[i] - SM_PIN_RPM0 < sm_rpm_n) ||
					   (sm_is_rail(sm_ab[k - 1].pin[i]) && sm_ab[k - 1].pin[i] - SM_PIN_RAIL0 < sm_rail_n &&
					    sm_rails[sm_ab[k - 1].pin[i] - SM_PIN_RAIL0].rdev) ? "" : "(none)");
		n += sysfs_emit_at(buf, n, "%s\n", k ? "" : "none (plain suspend)");
	}
	for (i = 0; i < sm_rail_n; i++)
		n += sysfs_emit_at(buf, n, "rail %u = %s/%s%s\n", SM_PIN_RAIL0 + i, sm_rails[i].pmic, sm_rails[i].name,
				   sm_rails[i].rdev ? "" : sm_rails_resolved ? " (not found)" : " (not looked up yet)");
	for (i = 0; i < sm_rpm_n; i++)
		n += sysfs_emit_at(buf, n, "rpm %u = %s:%u handle=%s primed=%d test_sent=%u plain_sent=%u errors=%u last_err=%d\n",
				   SM_PIN_RPM0 + i, sm_rpms[i].res, sm_rpms[i].id, sm_rpm_handle ? "yes" : "no", sm_rpm_primed,
				   sm_rpms[i].sent_test, sm_rpms[i].sent_plain, sm_rpms[i].errors, sm_rpms[i].last_err);
	if (sm_al.n) {
		n += sysfs_emit_at(buf, n, "always_low suspends=%u last_cut=%u pins=", sm_al_suspends, sm_al_cut);
		for (i = 0; i < sm_al.n; i++)
			n += sysfs_emit_at(buf, n, "%s%u%s", i ? "," : "", sm_al.pin[i], sm_al.desc[i] ? "" : "(none)");
		n += sysfs_emit_at(buf, n, "\n");
	}
	n += sysfs_emit_at(buf, n, "backlight %s suspends_entered_lit=%u last=%d\n", sm_bl ? lcd_backlight : "(none)",
			   sm_lit_suspends, sm_bl_suspend);
	n += sysfs_emit_at(buf, n, "stalls=%u (a suspend/resume phase of %u ms or more%s, see a6l_sleep/stalls)", sm_stall_n, stall_ms,
			   stall_test ? "; the first suspend after boot is kept as a self-test" : "");
	if (sm_stall_n) {
		const struct sm_stall *s = &sm_stalls[(sm_stall_n - 1) % SM_STALL_SLOTS];

		n += sysfs_emit_at(buf, n, " last: %s %llu ms utc_s=%lld", s->phase, div_u64(s->ns, NSEC_PER_MSEC), s->wall);
	}
	n += sysfs_emit_at(buf, n, "\n");
	mutex_unlock(&sm_lock);
	return n;
}
static DEVICE_ATTR_RO(summary);

static ssize_t history_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	unsigned int i;
	ssize_t n;

	mutex_lock(&sm_lock);
	n = sysfs_emit(buf, "utc_s suspended_ms ua_in_suspend uv ua_before_suspend phase pins_cut capacity charge_mah backlight (newest first; newest %u of %u, all in history_all)\n",
		       min(sm_count, (unsigned int)SM_HISTORY_PAGE), sm_count);
	for (i = 0; i < sm_count && i < SM_HISTORY_PAGE; i++) {
		const struct sm_sample *e = &sm_hist[(sm_head + SM_HISTORY - 1 - i) % SM_HISTORY];

		n += sysfs_emit_at(buf, n, "%lld %u %d %d %d %u %u %u %u %u\n", e->wall, e->dur_ms, e->ua, e->uv, e->ua_before,
				   e->phase, e->cut, e->cap, e->mah, e->bl);
	}
	mutex_unlock(&sm_lock);
	return n;
}
static DEVICE_ATTR_RO(history);

/* The whole ring as text; rebuilt at each read from offset 0. */
#define SM_HALL_SIZE	(SM_HISTORY * 80 + 160)
static char *sm_hall;
static size_t sm_hall_len;

static ssize_t history_all_read(struct file *file, struct kobject *kobj, const struct bin_attribute *attr, char *buf,
				loff_t off, size_t count)
{
	unsigned int i;
	ssize_t n;

	mutex_lock(&sm_lock);
	if (!sm_hall)
		sm_hall = kvmalloc(SM_HALL_SIZE, GFP_KERNEL);
	if (!sm_hall) {
		mutex_unlock(&sm_lock);
		return -ENOMEM;
	}
	if (!off) {
		sm_hall_len = scnprintf(sm_hall, SM_HALL_SIZE,
					"utc_s suspended_ms ua_in_suspend uv ua_before_suspend phase pins_cut capacity charge_mah backlight (newest first, %u entries)\n",
					sm_count);
		for (i = 0; i < sm_count; i++) {
			const struct sm_sample *e = &sm_hist[(sm_head + SM_HISTORY - 1 - i) % SM_HISTORY];

			sm_hall_len += scnprintf(sm_hall + sm_hall_len, SM_HALL_SIZE - sm_hall_len, "%lld %u %d %d %d %u %u %u %u %u\n",
						 e->wall, e->dur_ms, e->ua, e->uv, e->ua_before, e->phase, e->cut, e->cap, e->mah, e->bl);
		}
	}
	n = memory_read_from_buffer(buf, count, &off, sm_hall, sm_hall_len);
	mutex_unlock(&sm_lock);
	return n;
}
static const BIN_ATTR_RO(history_all, 0);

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

/* Read live, so two reads a few minutes apart show which counters move. */
static ssize_t rpm_show(struct device *dev, struct device_attribute *attr, char *buf)
{
	struct seq_buf s;

	seq_buf_init(&s, buf, PAGE_SIZE - 1);
	seq_buf_printf(&s, "%lld s after boot\n", ktime_to_ms(ktime_get_boottime()) / 1000);
	sm_report_rpm(&s);
	return seq_buf_used(&s);
}
static DEVICE_ATTR_RO(rpm);

static struct attribute *sm_attrs[] = { &dev_attr_summary.attr, &dev_attr_history.attr, &dev_attr_rpm.attr,
					&dev_attr_pon.attr, &dev_attr_restart.attr, &dev_attr_profile.attr, NULL };
static const struct bin_attribute *const sm_bin_attrs[] = { &bin_attr_report, &bin_attr_pstore_raw, &bin_attr_kmsg,
							    &bin_attr_history_all, &bin_attr_stalls, NULL };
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
	sm_ab_parse();
	sm_rails_parse();
	sm_rpm_parse();
	sm_rec_init();
	sm_prof_init();
	register_pm_notifier(&sm_pm_nb);
	schedule_delayed_work(&sm_attach_work, HZ);
	return 0;
}
module_init(sm_init);

static void __exit sm_exit(void)
{
	cancel_delayed_work_sync(&sm_attach_work);
	unregister_pm_notifier(&sm_pm_nb);
	sm_prof_exit();
	sm_rec_exit();
	platform_device_unregister(sm_pdev);
	platform_driver_unregister(&sm_driver);
	mutex_lock(&sm_lock);
	if (sm_files)
		sysfs_remove_group(&sm_psy->dev.kobj, &sm_group);
	if (sm_psy)
		power_supply_put(sm_psy);
	sm_psy = NULL;
	if (sm_bl)
		put_device(&sm_bl->dev);
	sm_bl = NULL;
	kvfree(sm_report);
	sm_report = NULL;
	kvfree(sm_hall);
	sm_hall = NULL;
	sm_stall_free();
	mutex_unlock(&sm_lock);
}
module_exit(sm_exit);

MODULE_DESCRIPTION("Hisense A6L: battery current during suspend and what stays powered (diagnostic)");
MODULE_LICENSE("GPL");
