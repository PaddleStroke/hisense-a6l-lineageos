// SPDX-License-Identifier: GPL-2.0-only
/*
 * a6l_bcl - A6L software Battery Current Limit (incident-20261012-1203). PROPOSAL, live-testable with insmod.
 *
 * Stock (Hisense msm-4.4) protects the battery/VPH rail with two pieces that the mainline port does not have:
 *   - bcl@4200 "qcom,msm-bcl-lmh" (bcl_peripheral.c): the PM660 FG BCL block (FG_ADC_USR 0x4200 + FG_LMH 0x4300)
 *     measures VBAT and IBAT continuously and latches the MINIMUM VBAT and MAXIMUM IBAT since the last clear;
 *     the driver polls those latches every 100 ms (qcom,vbat/ibat-polling-delay-ms = 100) and clears them;
 *   - "qcom,bcl" (battery_current_limit.c, ibat-monitor mode): IBAT >= 4.2 A or VBAT <= 3.3 V -> mitigate
 *     (stock hotplugs the gold cores cpu6/cpu7), clear at IBAT <= 3.4 A and VBAT >= 3.5 V.
 * This module does the same with mainline interfaces: it polls the PM660 BCL latches (min VBAT / max IBAT of each
 * poll window, register layout and scaling from bcl_peripheral.c), logs the trend to the kernel log (so the last
 * values before a sudden reset are in the bootlog/krec rings), and on a stock threshold caps the GOLD cpufreq policy
 * with a freq_qos MAX request (cap_khz, default 1747.2 MHz = the stock skin-throttle gold step, -40 % dynamic power
 * versus 2208 MHz at 940 mV) instead of hotplugging two gold cores (CPU hotplug is untested on this port).
 * It does NOT enable the PMIC->LMh hardware interrupt lines (FG_LMH INT_EN): the SoC LMh is not armed on the port.
 *
 * Writes (only when stock_cfg=1 and the BCL monitor is found disabled): BCL_CFG = 0x81, BCL_LMH_CFG = 0x03, then
 * BCL_MONITOR_EN bit 7 - exactly the stock probe order (bcl_configure_lmh_peripheral + monitor enable, minus the
 * FG_LMH interrupt enables). The latches are cleared after every read (BCL_MAX_MIN_CLR, as stock). rmmod restores the
 * three registers if this module changed them and drops the frequency cap.
 *
 * mitigate=0: log only. mitigate=1 (default): cap the gold policy while a threshold is crossed (+ hold_ms).
 * Read-only results: /sys/module/a6l_bcl/parameters/{lowest_vbat_mv,highest_ibat_ma,trips,active,read_errors}.
 */
#include <linux/cpufreq.h>
#include <linux/jiffies.h>
#include <linux/limits.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_qos.h>
#include <linux/regmap.h>
#include <linux/workqueue.h>

#define FG_BCL_BASE		0x4200	/* PM660 SID0, stock bcl@4200 reg-names "fg_user_adc" */
#define BCL_MONITOR_EN		0x46
#define BCL_MONITOR_EN_BIT	BIT(7)
#define BCL_MAX_MIN_CLR		0x48
#define BCL_VBAT_MIN_CLR	BIT(2)
#define BCL_IBAT_MAX_CLR	BIT(3)
#define BCL_VBAT_MIN		0x5c	/* copy at 0x5e */
#define BCL_IBAT_MAX		0x5d	/* copy at 0x5f */
#define BCL_CFG			0x6a
#define BCL_CFG_VAL		0x81
#define BCL_LMH_CFG		0xa3
#define BCL_LMH_CFG_VAL		0x03
#define BCL_VBAT_NO_READING	127
#define BCL_VBAT_MV_X1000	39000	/* bcl_peripheral.c BCL_VBAT_SCALING: mV = raw * 39000 / 1000 */
#define BCL_IBAT_MA		80	/* bcl_peripheral.c BCL_IBAT_SCALING: mA = (s8)raw * 80 */

static bool stock_cfg = true;
module_param(stock_cfg, bool, 0444);
MODULE_PARM_DESC(stock_cfg, "enable the PM660 BCL monitor like the stock probe if it is off (default 1)");
static int mitigate = 1;
module_param(mitigate, int, 0644);
MODULE_PARM_DESC(mitigate, "0 = log only, 1 = cap the gold policy at cap_khz while a stock BCL threshold is crossed");
static unsigned int poll_ms = 100;
module_param(poll_ms, uint, 0644);
MODULE_PARM_DESC(poll_ms, "latch poll period, ms (stock 100)");
static int ibat_high_ma = 4200, ibat_clear_ma = 3400, vbat_low_mv = 3300, vbat_clear_mv = 3500;
module_param(ibat_high_ma, int, 0644);
module_param(ibat_clear_ma, int, 0644);
module_param(vbat_low_mv, int, 0644);
module_param(vbat_clear_mv, int, 0644);
MODULE_PARM_DESC(ibat_high_ma, "trigger: max IBAT in a poll window >= this (stock qcom,high-threshold-uamp 4200000)");
MODULE_PARM_DESC(ibat_clear_ma, "clear: max IBAT <= this (stock qcom,low-threshold-uamp 3400000)");
MODULE_PARM_DESC(vbat_low_mv, "trigger: min VBAT in a poll window <= this (stock qcom,vph-low-threshold-uv 3300000)");
MODULE_PARM_DESC(vbat_clear_mv, "clear: min VBAT >= this (stock qcom,vph-high-threshold-uv 3500000)");
static unsigned int cap_khz = 1747200;
module_param(cap_khz, uint, 0644);
MODULE_PARM_DESC(cap_khz, "gold max frequency while mitigating, kHz (default 1747200)");
static unsigned int hold_ms = 2000;
module_param(hold_ms, uint, 0644);
MODULE_PARM_DESC(hold_ms, "keep the cap at least this long after the last trigger, ms");
static unsigned int report_s = 60;
module_param(report_s, uint, 0644);
MODULE_PARM_DESC(report_s, "periodic A6L_BCL summary line in the kernel log, s (0 = off)");
static int log_vbat_mv = 3500, log_ibat_ma = 3000;
module_param(log_vbat_mv, int, 0644);
module_param(log_ibat_ma, int, 0644);
MODULE_PARM_DESC(log_vbat_mv, "log every poll window whose min VBAT is <= this (rate limited)");
MODULE_PARM_DESC(log_ibat_ma, "log every poll window whose max IBAT is >= this (rate limited)");

/* results (read-only) */
static int lowest_vbat_mv = INT_MAX, highest_ibat_ma = INT_MIN;
static unsigned int trips, read_errors;
static bool active;
module_param(lowest_vbat_mv, int, 0444);
module_param(highest_ibat_ma, int, 0444);
module_param(trips, uint, 0444);
module_param(read_errors, uint, 0444);
module_param(active, bool, 0444);

static struct regmap *map;
static struct delayed_work work;
static struct freq_qos_request qos;
static unsigned int orig_mon, orig_cfg, orig_lmh;
static bool wrote_cfg;
static unsigned long last_trig, last_report;
static int win_vmin = INT_MAX, win_imax = INT_MIN;	/* since the last periodic report */
static unsigned int gold_cpu;

static int rd(unsigned int off, unsigned int *v)
{
	return regmap_read(map, FG_BCL_BASE + off, v);
}

static int wr(unsigned int off, unsigned int v)
{
	return regmap_write(map, FG_BCL_BASE + off, v);
}

/* the gold policy = the policy with the highest cpuinfo max (on the A6L policy1 = cpu1-4) */
static void attach_gold(void)
{
	struct cpufreq_policy *best = NULL, *p;
	unsigned int cpu;

	if (freq_qos_request_active(&qos))
		return;
	for_each_possible_cpu(cpu) {
		p = cpufreq_cpu_get(cpu);
		if (!p)
			continue;
		if (!best || p->cpuinfo.max_freq > best->cpuinfo.max_freq) {
			if (best)
				cpufreq_cpu_put(best);
			best = p;
		} else {
			cpufreq_cpu_put(p);
		}
	}
	if (!best)
		return;
	if (freq_qos_add_request(&best->constraints, &qos, FREQ_QOS_MAX, FREQ_QOS_MAX_DEFAULT_VALUE) >= 0) {
		gold_cpu = best->cpu;
		pr_info("a6l_bcl: gold policy%u (cpuinfo max %u kHz) attached, cap %u kHz when mitigating\n",
			best->cpu, best->cpuinfo.max_freq, cap_khz);
	}
	cpufreq_cpu_put(best);
}

static void set_cap(bool on)
{
	if (freq_qos_request_active(&qos))
		freq_qos_update_request(&qos, on && mitigate ? cap_khz : FREQ_QOS_MAX_DEFAULT_VALUE);
}

static void a6l_bcl_work(struct work_struct *w)
{
	u8 b[4];
	int vmv = INT_MAX, ima = INT_MIN;
	bool trig, clear;

	attach_gold();
	if (regmap_bulk_read(map, FG_BCL_BASE + BCL_VBAT_MIN, b, sizeof(b))) {
		read_errors++;
		goto out;
	}
	/* as bcl_peripheral.c: a value counts only when it equals its copy register */
	if (b[0] == b[2] && b[0] && b[0] < BCL_VBAT_NO_READING)
		vmv = b[0] * BCL_VBAT_MV_X1000 / 1000;
	if (b[1] == b[3] && b[1])
		ima = (s8)b[1] * BCL_IBAT_MA;
	wr(BCL_MAX_MIN_CLR, BCL_VBAT_MIN_CLR | BCL_IBAT_MAX_CLR);

	if (vmv < lowest_vbat_mv)
		lowest_vbat_mv = vmv;
	if (ima > highest_ibat_ma)
		highest_ibat_ma = ima;
	if (vmv < win_vmin)
		win_vmin = vmv;
	if (ima > win_imax)
		win_imax = ima;
	if ((vmv != INT_MAX && vmv <= log_vbat_mv) || (ima != INT_MIN && ima >= log_ibat_ma))
		pr_warn_ratelimited("A6L_BCL window vbat_min=%d mV ibat_max=%d mA active=%d\n",
				    vmv == INT_MAX ? -1 : vmv, ima == INT_MIN ? 0 : ima, active);

	trig = (vmv != INT_MAX && vmv <= vbat_low_mv) || (ima != INT_MIN && ima >= ibat_high_ma);
	clear = (vmv == INT_MAX || vmv >= vbat_clear_mv) && (ima == INT_MIN || ima <= ibat_clear_ma);
	if (trig) {
		last_trig = jiffies;
		if (!active) {
			active = true;
			trips++;
			set_cap(true);
			pr_warn("A6L_BCL TRIP %u: vbat_min=%d mV ibat_max=%d mA -> %s\n", trips,
				vmv == INT_MAX ? -1 : vmv, ima == INT_MIN ? 0 : ima,
				mitigate ? "gold capped" : "log only (mitigate=0)");
		}
	} else if (active && clear && time_after(jiffies, last_trig + msecs_to_jiffies(hold_ms))) {
		active = false;
		set_cap(false);
		pr_info("A6L_BCL clear: vbat_min=%d mV ibat_max=%d mA -> gold cap released\n",
			vmv == INT_MAX ? -1 : vmv, ima == INT_MIN ? 0 : ima);
	}

	if (report_s && time_after(jiffies, last_report + report_s * HZ)) {
		last_report = jiffies;
		pr_info("A6L_BCL %us: vbat_min=%d mV ibat_max=%d mA | since load %d / %d | trips=%u active=%d errs=%u\n",
			report_s, win_vmin == INT_MAX ? -1 : win_vmin, win_imax == INT_MIN ? 0 : win_imax,
			lowest_vbat_mv == INT_MAX ? -1 : lowest_vbat_mv,
			highest_ibat_ma == INT_MIN ? 0 : highest_ibat_ma, trips, active, read_errors);
		win_vmin = INT_MAX;
		win_imax = INT_MIN;
	}
out:
	queue_delayed_work(system_freezable_power_efficient_wq, &work,
			   msecs_to_jiffies(max(poll_ms, 20U)));
}

static struct regmap *pm660_regmap(void)
{
	struct device_node *np;
	struct platform_device *pdev;
	struct regmap *m = NULL;

	/* any platform child of the PM660 SID0 node: its parent is the SPMI device that owns the SID0 regmap */
	for_each_compatible_node(np, NULL, "qcom,pm8998-pon") {
		if (!np->parent || !of_device_is_compatible(np->parent, "qcom,pm660"))
			continue;
		pdev = of_find_device_by_node(np);
		if (pdev && pdev->dev.parent)
			m = dev_get_regmap(pdev->dev.parent, NULL);
		if (pdev)
			put_device(&pdev->dev);
		of_node_put(np);
		break;
	}
	return m;
}

static int __init a6l_bcl_init(void)
{
	unsigned int mon;

	map = pm660_regmap();
	if (!map) {
		pr_err("a6l_bcl: PM660 SID0 regmap not found\n");
		return -ENODEV;
	}
	if (rd(BCL_MONITOR_EN, &orig_mon) || rd(BCL_CFG, &orig_cfg) || rd(BCL_LMH_CFG, &orig_lmh)) {
		pr_err("a6l_bcl: PM660 BCL (0x4200) not readable\n");
		return -EIO;
	}
	pr_info("a6l_bcl: PM660 BCL at load: MONITOR_EN=0x%02x BCL_CFG=0x%02x BCL_LMH_CFG=0x%02x\n",
		orig_mon, orig_cfg, orig_lmh);
	if (stock_cfg && !(orig_mon & BCL_MONITOR_EN_BIT)) {
		if (wr(BCL_LMH_CFG, BCL_LMH_CFG_VAL) || wr(BCL_CFG, BCL_CFG_VAL) ||
		    wr(BCL_MONITOR_EN, orig_mon | BCL_MONITOR_EN_BIT)) {
			pr_err("a6l_bcl: BCL config write failed\n");
			return -EIO;
		}
		wrote_cfg = true;
		rd(BCL_MONITOR_EN, &mon);
		pr_info("a6l_bcl: BCL monitor enabled like stock (MONITOR_EN now 0x%02x)\n", mon);
	}
	wr(BCL_MAX_MIN_CLR, BCL_VBAT_MIN_CLR | BCL_IBAT_MAX_CLR);
	last_report = jiffies;
	INIT_DEFERRABLE_WORK(&work, a6l_bcl_work);
	queue_delayed_work(system_freezable_power_efficient_wq, &work, msecs_to_jiffies(poll_ms));
	pr_info("a6l_bcl: poll %u ms, trigger IBAT>=%d mA or VBAT<=%d mV, clear IBAT<=%d mA and VBAT>=%d mV, mitigate=%d cap=%u kHz\n",
		poll_ms, ibat_high_ma, vbat_low_mv, ibat_clear_ma, vbat_clear_mv, mitigate, cap_khz);
	return 0;
}

static void __exit a6l_bcl_exit(void)
{
	cancel_delayed_work_sync(&work);
	if (freq_qos_request_active(&qos))
		freq_qos_remove_request(&qos);
	if (wrote_cfg) {
		wr(BCL_MONITOR_EN, orig_mon);
		wr(BCL_CFG, orig_cfg);
		wr(BCL_LMH_CFG, orig_lmh);
	}
	pr_info("a6l_bcl: unloaded: lowest vbat %d mV, highest ibat %d mA, trips %u, read errors %u%s\n",
		lowest_vbat_mv == INT_MAX ? -1 : lowest_vbat_mv, highest_ibat_ma == INT_MIN ? 0 : highest_ibat_ma,
		trips, read_errors, wrote_cfg ? ", BCL registers restored" : "");
}

module_init(a6l_bcl_init);
module_exit(a6l_bcl_exit);
MODULE_DESCRIPTION("A6L software BCL: PM660 VBAT-min/IBAT-max latches -> stock-threshold gold frequency cap");
MODULE_LICENSE("GPL");
