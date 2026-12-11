#!/usr/bin/env python3
"""A6L cpufreq-20261007: derive kmod/cpr3/{cpr3.c,cpr-common.c} from kmod/orig/ (= /home/a6l/kernel/a6l-rom-r5-cpr-src,
device/hisense/a6l/kernel/cpr-sdm660/r5 patches 0001..0005).

Voltage policy (rev 2, user direction "a normal phone, not crippled, not over-volted"):
  * default = STOCK open-loop: per fuse corner ref + signmag6(fuse) x 10 mV + stock open-loop adjustment, linear
    interpolation by frequency between fuse-corner fmax corners, clamped to the STOCK PER-CORNER floor/ceiling
    (qcom,cpr-voltage-floor/-ceiling of cprh-ctrl@179c8000/@179c4000), rounded up to 4 mV - the msm-4.4 cprh-kbss
    formula. Changes vs the SoMainline code to get there: (1) per-corner stock floors/ceilings instead of per-fuse-corner
    limits (they differ at pwrcl corners 6/7 and perfcl corners 1/5), (2) the max_volt_scale interpolation limit
    (SDM630 placeholder values) is lifted for SDM660, so interpolation is the plain linear one of stock.
  * a6l_oloop_ceiling=1 (optional, first validation load only): every corner at its stock ceiling.
  * a6l_closed_loop=1 (optional): CPRh hardware closed loop, as stock enables it (qcom,cpr-hw-closed-loop). Bounded by
    hardware to [open-loop - stock floor-to-ceiling range (32..66 mV), open-loop] and never below the stock floor.
    Default 0 until validated (mainline closed-loop constants partly unverified for SDM660).
  * every corner logs fused/applied/floor/ceiling; a fused value outside [floor, ceiling] is clamped and flagged
    (A6L_CPR ... CLAMPED) - both at fuse-corner level (cpr-common) and at corner level.
  * interlock: refuses to touch the CPRh while an OSM domain is already enabled by the boot chain."""
import re
from pathlib import Path
A = Path(__file__).resolve().parents[1] / 'kmod'
s = (A / 'orig/cpr3.c').read_text()
c = (A / 'orig/cpr-common.c').read_text()


def rep(old, new, cnt=1, which='s'):
    global s, c
    t = s if which == 's' else c
    assert t.count(old) == cnt, (old[:80], t.count(old))
    t = t.replace(old, new)
    if which == 's':
        s = t
    else:
        c = t


# ---- module params + stock per-corner tables (SDM660 stock DT, speed bins 0/1/4 layout; index = corner - 1)
rep('#include "cpr-common.h"\n', r'''#include "cpr-common.h"

/* A6L voltage policy, see tools/patch-cpr3.py */
static bool a6l_oloop_ceiling;
module_param(a6l_oloop_ceiling, bool, 0444);
MODULE_PARM_DESC(a6l_oloop_ceiling, "1 = every CPRh corner at its stock ceiling (validation only); 0 = stock fused open-loop (default)");
static bool a6l_closed_loop;
module_param(a6l_closed_loop, bool, 0444);
MODULE_PARM_DESC(a6l_closed_loop, "1 = CPRh hardware closed loop like stock (default 0 = open loop)");

static const struct cpr_desc sdm660_cpr_desc;
/* stock qcom,cpr-voltage-floor / -ceiling per corner: [thread 0 = pwrcl (apc0), thread 1 = perfcl (apc1)][corner - 1] */
static const int a6l_sdm660_floor[2][8] = {
	{ 588000, 588000, 596000, 652000, 712000, 744000, 784000, 844000 },
	{ 588000, 596000, 652000, 712000, 744000, 784000, 844000, 844000 },
};
static const int a6l_sdm660_ceil[2][8] = {
	{ 724000, 724000, 724000, 788000, 868000, 1068000, 1068000, 1068000 },
	{ 724000, 724000, 788000, 868000, 988000, 988000, 1068000, 1068000 },
};
''')

# ---- per-corner limits, flagging, ceiling mode (in cpr3_corner_init)
rep(r'''		corner->max_uV = fuse->max_uV;
		corner->min_uV = fuse->min_uV;
		corner->uV = clamp(corner->uV, corner->min_uV, corner->max_uV);''', r'''		corner->max_uV = fuse->max_uV;
		corner->min_uV = fuse->min_uV;
		/* A6L: stock per-corner floor/ceiling (msm-4.4 cprh-kbss clamps per corner, not per fuse corner) */
		if (desc == &sdm660_cpr_desc && thread->id < 2 && i < 8) {
			corner->min_uV = a6l_sdm660_floor[thread->id][i];
			corner->max_uV = a6l_sdm660_ceil[thread->id][i];
		}
		a6l_pre_clamp_uV = corner->uV;
		corner->uV = clamp(corner->uV, corner->min_uV, corner->max_uV);''')
rep(r'''	struct corner *corner, *prev_corner, *end;
	struct corner_data *cdata;''', r'''	struct corner *corner, *prev_corner, *end;
	struct corner_data *cdata;
	int a6l_pre_clamp_uV;''')
rep(r'''		/* Make sure that we scale monotonically here, too. */
		if (corner->uV < prev_corner->uV)
			corner->uV = prev_corner->uV;
''', r'''		/* Make sure that we scale monotonically here, too. */
		if (corner->uV < prev_corner->uV)
			corner->uV = prev_corner->uV;

		if (drv->desc->cpr_type == CTRL_TYPE_CPRH) {
			int fused_uV = corner->uV;
			bool clamped = a6l_pre_clamp_uV < corner->min_uV || a6l_pre_clamp_uV > corner->max_uV;

			if (a6l_oloop_ceiling)
				corner->uV = corner->max_uV;
			dev_info(drv->dev,
				 "A6L_CPR t%u corner %d: %llu Hz fc%u fused_oloop=%d applied=%d floor=%d ceiling=%d%s%s\n",
				 thread->id, i + 1, corner->freq, fnum + 1, fused_uV, corner->uV,
				 corner->min_uV, corner->max_uV,
				 clamped ? " CLAMPED(interpolated " : "", clamped ? "out of range)" : "");
			if (clamped)
				dev_warn(drv->dev, "A6L_CPR t%u corner %d: interpolated %d uV outside stock [%d, %d]: clamped like stock\n",
					 thread->id, i + 1, a6l_pre_clamp_uV, corner->min_uV, corner->max_uV);
		}
''')
rep(r'''		dev_dbg(drv->dev, "fuse corner %d: [%d %d %d] RO%u quot %d\n",
			i, fuse->min_uV, fuse->uV, fuse->max_uV,
			fuse->ring_osc_idx, fuse->quot);''', r'''		dev_info(drv->dev, "A6L_CPR t%u fuse corner %d: [%d %d %d] RO%u quot %d\n",
			 thread->id, i + 1, fuse->min_uV, fuse->uV, fuse->max_uV,
			 fuse->ring_osc_idx, fuse->quot);''')

# ---- closed loop switch
rep(r'''			 desc->hw_closed_loop_en ?
			 CPR4_MARGIN_ADJ_HW_CLOSED_LOOP_EN : 0);''', r'''			 (desc->hw_closed_loop_en || a6l_closed_loop) ?
			 CPR4_MARGIN_ADJ_HW_CLOSED_LOOP_EN : 0);''')

# ---- SDM660 only: lift the SDM630 max_volt_scale placeholder (stock interpolation is plain linear)
i0 = s.index('/* ---- SDM660 (Hisense A6L)'); i1 = s.index('static const struct cpr_desc sdm660_cpr_desc = {')
blk = s[i0:i1]
n = len(re.findall(r'\.max_volt_scale = \d+,', blk)); assert n == 10, n
blk = re.sub(r'\.max_volt_scale = \d+,', '.max_volt_scale = 1000000, /* A6L: no limit (stock linear interpolation) */', blk)
s = s[:i0] + blk + s[i1:]

# ---- interlock: never reconfigure the CPRh while an OSM domain is live
rep(r'''static int cpr_probe(struct platform_device *pdev)
{''', r'''/* A6L: SDM660 OSM domain enable registers (stock clk-cpu-osm ENABLE_REG 0x1004 from 0x179c0000 / 0x179c2000) */
static int a6l_osm_live(struct device *dev)
{
	static const phys_addr_t en[] = { 0x179c1004, 0x179c3004 };
	int i, live = 0;

	for (i = 0; i < ARRAY_SIZE(en); i++) {
		void __iomem *p = ioremap(en[i] & ~0xfffUL, 0x1000);
		u32 v;

		if (!p)
			return -ENOMEM;
		v = readl(p + (en[i] & 0xfff));
		iounmap(p);
		dev_info(dev, "A6L_CPR OSM domain %d enable=0x%x\n", i, v);
		live |= v & 1;
	}
	return live;
}

static int cpr_probe(struct platform_device *pdev)
{''')
rep(r'''	desc = data->cpr_desc;

	/* CPRh disallows MEM-ACC access from the HLOS */''', r'''	desc = data->cpr_desc;

	if (desc->cpr_type == CTRL_TYPE_CPRH) {
		ret = a6l_osm_live(dev);
		if (ret < 0)
			return ret;
		if (ret)
			return dev_err_probe(dev, -EBUSY,
					     "A6L_CPR: an OSM domain is already enabled by the boot chain: not touching the CPRh\n");
	}

	/* CPRh disallows MEM-ACC access from the HLOS */''')
rep(r'''	ret = nvmem_cell_read_variable_le_u32(dev, "cpr_speed_bin", &drv->speed_bin);
	if (ret)
		return dev_err_probe(dev, ret, "Couldn't get speedbin fuse\n");
''', r'''	ret = nvmem_cell_read_variable_le_u32(dev, "cpr_speed_bin", &drv->speed_bin);
	if (ret)
		return dev_err_probe(dev, ret, "Couldn't get speedbin fuse\n");

	dev_info(dev, "A6L_CPR speed_bin=%u fusing_rev=%u closed_loop=%d oloop_ceiling=%d\n",
		 drv->speed_bin, drv->fusing_rev, desc->hw_closed_loop_en || a6l_closed_loop, a6l_oloop_ceiling);
''')
rep('MODULE_DESCRIPTION("Core Power Reduction (CPR) v3/v4 driver");',
    'MODULE_DESCRIPTION("Core Power Reduction (CPR) v3/v4/hardened driver (A6L out-of-tree, cpufreq-20261007)");')

# ---- cpr-common: flag a fuse-corner open-loop voltage outside the fuse-corner limits (it is clamped, as before)
rep(r'''	fuse_corner->min_uV = fdata->min_uV;
	fuse_corner->max_uV = fdata->max_uV;
	fuse_corner->uV = clamp(uV, fuse_corner->min_uV, fuse_corner->max_uV);''', r'''	fuse_corner->min_uV = fdata->min_uV;
	fuse_corner->max_uV = fdata->max_uV;
	if (uV < fuse_corner->min_uV || uV > fuse_corner->max_uV)
		dev_warn(dev, "A6L_CPR fuse open-loop %d uV outside [%d, %d] (fuse %s): CLAMPED\n",
			 uV, fuse_corner->min_uV, fuse_corner->max_uV, cpr_fuse->init_voltage);
	else
		dev_info(dev, "A6L_CPR fuse open-loop %d uV (fuse %s)\n", uV, cpr_fuse->init_voltage);
	fuse_corner->uV = clamp(uV, fuse_corner->min_uV, fuse_corner->max_uV);''', which='c')

rep(r'''	fuse_corner->uV = clamp(uV, fuse_corner->min_uV, fuse_corner->max_uV);''',
    r'''	fuse_corner->raw_uV = uV;
	fuse_corner->uV = clamp(uV, fuse_corner->min_uV, fuse_corner->max_uV);''', which='c')

# ---- SDM660: interpolate from the UNCLAMPED fused fuse-corner voltages and clamp per corner only (stock cprh-kbss).
#      Otherwise a fuse corner fused above its own fmax-corner ceiling would pull the corners after it LOWER than stock.
rep(r'''		/*
		 * Adjust the fuse quot with per-fuse-corner closed-loop
		 * voltage adjustment parameters.
		 */''', r'''		/* A6L: SDM660 keeps the raw fused voltage (clamped per corner later, like stock) */
		if (drv->desc == &sdm660_cpr_desc)
			fuse->uV = fuse->raw_uV;

		/*
		 * Adjust the fuse quot with per-fuse-corner closed-loop
		 * voltage adjustment parameters.
		 */''')
rep(r'''		/* Check if constraints are valid */
		if (fuse->uV < fuse->min_uV || fuse->uV > fuse->max_uV) {''', r'''		/* Check if constraints are valid (A6L: SDM660 clamps per corner instead, see above) */
		if (drv->desc != &sdm660_cpr_desc &&
		    (fuse->uV < fuse->min_uV || fuse->uV > fuse->max_uV)) {''')

# ---- rev 3 instrumentation: steps 100 + 10*thread + k around the CPRh programming done at genpd attach
rep(r'''static const struct cpr_desc sdm660_cpr_desc;
''', r'''static const struct cpr_desc sdm660_cpr_desc;

static int a6l_cpr_stop_at = -1;
module_param(a6l_cpr_stop_at, int, 0444);
MODULE_PARM_DESC(a6l_cpr_stop_at, "print CPRh step N (100+10*thread+k) and stop before it (-1 = run all)");
static unsigned int a6l_step_delay_ms;
module_param(a6l_step_delay_ms, uint, 0444);
MODULE_PARM_DESC(a6l_step_delay_ms, "sleep after every step marker");

''')
rep('static int cpr3_corner_init(struct cpr_thread *thread)\n{', r'''static int a6l_cpr_step(struct cpr_thread *t, int k, const char *what)
{
	int n = 100 + 10 * t->id + k;
	bool stop = a6l_cpr_stop_at >= 0 && n >= a6l_cpr_stop_at;

	pr_emerg("A6L_CPR_STEP %d: thread %d %s%s | ctl=%x sts=%x hctl=%x hsts=%x\n", n, t->id, what,
		 stop ? "  -> STOP (a6l_cpr_stop_at)" : "",
		 readl(t->base + 0x4), readl(t->base + 0x8), readl(t->base + 0x3aa0), readl(t->base + 0x3aa4));
	if (a6l_step_delay_ms)
		msleep(a6l_step_delay_ms);
	return stop ? -EAGAIN : 0;
}

static int cpr3_corner_init(struct cpr_thread *thread)
{''')
rep(r'''	/* Disable the interface between OSM and CPRh */
	cpr_masked_write(thread, drv->reg_ctl,
			 CPRH_CTL_OSM_ENABLED, 0);''', r'''	if (a6l_cpr_step(thread, 1, "write CPRh corner table (OSM interface off)"))
		return -EAGAIN;
	/* Disable the interface between OSM and CPRh */
	cpr_masked_write(thread, drv->reg_ctl,
			 CPRH_CTL_OSM_ENABLED, 0);''')
rep(r'''	/* YAY! Setup is done! Enable the internal loop to start CPR. */''', r'''	if (a6l_cpr_step(thread, 2, "CPR LOOP_EN"))
		return -EAGAIN;
	/* YAY! Setup is done! Enable the internal loop to start CPR. */''')
rep(r'''	/* Enable the interface between OSM and CPRh */''', r'''	if (a6l_cpr_step(thread, 3, "CPRh OSM_ENABLED (OSM <-> CPRh interface on)"))
		return -EAGAIN;
	/* Enable the interface between OSM and CPRh */''')
rep(r'''	/* On success, free cdata manually */
	devm_kfree(drv->dev, cdata);''', r'''	a6l_cpr_step(thread, 4, "CPRh programming done");
	/* On success, free cdata manually */
	devm_kfree(drv->dev, cdata);''')

# ---- rev 7: log every genpd callback that reaches a CPRh thread, with one stack trace per callback type.
#      For CPRh these callbacks touch NO hardware (dummy perf state; cpr_switch() returns early for CPRh), so a
#      performance request before the OSM is up cannot program anything; the log proves who calls them and when.
rep(r'''static int cprh_dummy_set_performance_state(struct generic_pm_domain *domain,
					    unsigned int state)
{
	return 0;
}''', r'''static int cprh_dummy_set_performance_state(struct generic_pm_domain *domain,
					    unsigned int state)
{
	static bool once;

	pr_info("A6L_CPR genpd set_performance_state(%s, %u): ignored (CPRh: the OSM owns the corners)\n",
		domain->name, state);
	if (!once) {
		once = true;
		dump_stack();
	}
	return 0;
}''')
rep(r'''static int cpr_power_off(struct generic_pm_domain *domain)
{
	struct cpr_thread *thread = container_of(domain, struct cpr_thread, pd);
''', r'''static int cpr_power_off(struct generic_pm_domain *domain)
{
	struct cpr_thread *thread = container_of(domain, struct cpr_thread, pd);
	static bool once;

	pr_info("A6L_CPR genpd power_off(%s)\n", domain->name);
	if (!once) {
		once = true;
		dump_stack();
	}
''')
rep(r'''static int cpr_power_on(struct generic_pm_domain *domain)
{
	struct cpr_thread *thread = container_of(domain, struct cpr_thread, pd);
''', r'''static int cpr_power_on(struct generic_pm_domain *domain)
{
	struct cpr_thread *thread = container_of(domain, struct cpr_thread, pd);
	static bool once;

	pr_info("A6L_CPR genpd power_on(%s)\n", domain->name);
	if (!once) {
		once = true;
		dump_stack();
	}
''')
rep(r'''	guard(mutex)(&drv->lock);

	dev_dbg(drv->dev, "attach callback for: %s\n", dev_name(dev));''', r'''	guard(mutex)(&drv->lock);

	pr_info("A6L_CPR genpd attach_dev(%s, %s)\n", domain->name, dev_name(dev));
	dump_stack();''')

# ---- rev 9: in ceiling mode the monotonic rule compared with the previous corner's APPLIED (ceiling) voltage, which
#      inflated the logged fused value of every later corner (e.g. gold corner 6 logged 988 mV instead of 928 mV).
#      Compare fused with fused; the applied (ceiling) value is unchanged.
rep(r'''		/* Make sure that we scale monotonically here, too. */
		if (corner->uV < prev_corner->uV)
			corner->uV = prev_corner->uV;
''', r'''		/* Make sure that we scale monotonically here, too (A6L: fused vs fused in ceiling mode) */
		if (corner->uV < (a6l_oloop_ceiling ? a6l_prev_fused : prev_corner->uV))
			corner->uV = a6l_oloop_ceiling ? a6l_prev_fused : prev_corner->uV;
''')
rep(r'''			if (a6l_oloop_ceiling)
				corner->uV = corner->max_uV;''', r'''			a6l_prev_fused = fused_uV;
			if (a6l_oloop_ceiling)
				corner->uV = corner->max_uV;''')
rep(r'''	int a6l_pre_clamp_uV;''', r'''	int a6l_pre_clamp_uV, a6l_prev_fused = 0;''')

# ---- rev 11: defer the CPRh corner programming out of genpd attach. The 7.2 genpd core
#      (__genpd_dev_pm_attach -> genpd_set_required_opp_dev, single PM domain) calls
#      dev_pm_opp_set_config(cpu, {.required_dev}) right AFTER genpd_add_device() ran our attach_dev callback; that
#      call WARNs and returns -EBUSY if the CPU OPP table already has OPPs - and attach_dev used to add them
#      (dev_pm_opp_of_add_table + corner init). Now attach_dev only records the device (CPRh); the OPP table + corner
#      programming (old steps 1x1..1x4) run from the exported a6l_cpr3_cprh_setup(), which the OSM driver calls right
#      after devm_pm_domain_attach_list() returns, i.e. after the genpd core has linked the required dev on an empty table.
rep(r'''	struct device		*attached_cpu_dev;
	struct work_struct	restart_work;''', r'''	struct device		*attached_cpu_dev;
	bool			a6l_setup_pending;	/* rev 11: attached, corners not programmed yet */
	bool			a6l_table_added;	/* rev 11: CPU OPP table added by a6l_cpr3_cprh_setup() */
	struct work_struct	restart_work;''')
rep(r'''	/*
	 * If we are on CPR-Hardened we have to make sure that the attached
	 * device has a OPP table installed, as we're going to modify it here
	 * with our calculations based on qfprom values.
	 */
	if (drv->desc->cpr_type == CTRL_TYPE_CPRH) {
		ret = dev_pm_opp_of_add_table(dev);''', r'''	/* A6L rev 11: CPRh corner programming is deferred to a6l_cpr3_cprh_setup() (see patch-cpr3.py) */
	if (drv->desc->cpr_type == CTRL_TYPE_CPRH) {
		thread->a6l_setup_pending = true;
		thread->a6l_table_added = false;
		pr_info("A6L_CPR thread %d: attached %s; corner programming deferred to a6l_cpr3_cprh_setup()\n",
			thread->id, dev_name(dev));
		return 0;
	}

	/*
	 * If we are on CPR-Hardened we have to make sure that the attached
	 * device has a OPP table installed, as we're going to modify it here
	 * with our calculations based on qfprom values.
	 */
	if (drv->desc->cpr_type == CTRL_TYPE_CPRH) {
		ret = dev_pm_opp_of_add_table(dev);''')
rep(r'''static int cpr_pd_attach_dev(struct generic_pm_domain *domain,
			     struct device *dev)
{''', r'''static struct cpr_drv *a6l_cpr_drv;
int a6l_cpr3_cprh_setup(struct device *dev);	/* also declared in a6l_cpufreq_osm */

/**
 * a6l_cpr3_cprh_setup() - A6L rev 11: program the CPRh thread a CPU genpd virtual device is attached to
 * @dev: the genpd virtual device returned by dev_pm_domain_attach_list() for the "perf" domain
 *
 * Adds the CPU OPP table (shared, supported-hw filtered), computes the corners and programs the CPRh (corner table,
 * LOOP_EN, OSM_ENABLED). Must be called after the attach returned (the genpd core links the required dev first).
 * Idempotent per thread. Return: 0 on success, negative errno otherwise.
 */
int a6l_cpr3_cprh_setup(struct device *dev)
{
	struct cpr_drv *drv = a6l_cpr_drv;
	struct cpr_thread *thread = NULL;
	unsigned int i;
	int ret;

	if (!drv)
		return -ENODEV;

	guard(mutex)(&drv->lock);

	for (i = 0; i < drv->desc->num_threads; i++)
		if (drv->threads[i].attached_cpu_dev == dev)
			thread = &drv->threads[i];
	if (!thread) {
		pr_err("A6L_CPR setup: %s is not the attached device of any thread\n", dev_name(dev));
		return -ENODEV;
	}
	if (!thread->a6l_setup_pending)
		return 0;

	ret = dev_pm_opp_of_add_table(dev);
	if (ret && ret != -EEXIST) {
		dev_err(drv->dev, "A6L_CPR setup: cannot add OPP table: %d\n", ret);
		return ret;
	}
	thread->a6l_table_added = true;

	ret = cpr3_corner_init(thread);
	if (ret) {
		dev_pm_opp_of_remove_table(dev);
		thread->a6l_table_added = false;
		return dev_err_probe(drv->dev, ret, "A6L_CPR setup: couldn't initialize corners\n");
	}
	thread->a6l_setup_pending = false;
	dev_info(drv->dev, "thread %d initialized with %u OPPs (post-attach setup)\n",
		 thread->id, thread->num_corners);
	return 0;
}
EXPORT_SYMBOL_GPL(a6l_cpr3_cprh_setup);

static int cpr_pd_attach_dev(struct generic_pm_domain *domain,
			     struct device *dev)
{''')
rep(r'''	platform_set_drvdata(pdev, drv);''', r'''	platform_set_drvdata(pdev, drv);
	a6l_cpr_drv = drv;''')

# ---- rev 10: detach after a failed OSM setup restores the CPRh thread (OSM interface off, loop off) and drops the
#      CPU OPP table that the attach added - only when this thread's OSM domain is NOT enabled (never touch a CPRh
#      that a live OSM is using) and only for the device that did the corner programming.
rep(r'''	dev_dbg(drv->dev, "detach callback for: %s\n", dev_name(dev));
	thread->attached_cpu_dev = NULL;
}''', r'''	dev_dbg(drv->dev, "detach callback for: %s\n", dev_name(dev));
	pr_info("A6L_CPR genpd detach_dev(%s, %s)\n", domain->name, dev_name(dev));
	if (drv->desc->cpr_type == CTRL_TYPE_CPRH && thread->attached_cpu_dev == dev && thread->id < 2) {
		static const phys_addr_t osm_en[2] = { 0x179c1004, 0x179c3004 };
		void __iomem *p = ioremap(osm_en[thread->id] & ~0xfffUL, 0x1000);
		u32 en = p ? readl(p + (osm_en[thread->id] & 0xfff)) : 1;

		if (p)
			iounmap(p);
		if (!(en & 1)) {
			if (!thread->a6l_setup_pending) {	/* corners were programmed: undo LOOP_EN/OSM_ENABLED */
				cpr_masked_write(thread, drv->reg_ctl, CPRH_CTL_OSM_ENABLED, 0);
				cpr_ctl_disable(thread);
			}
			if (thread->a6l_table_added)
				dev_pm_opp_of_remove_table(dev);
			thread->a6l_table_added = false;
			thread->a6l_setup_pending = false;
			pr_info("A6L_CPR thread %d: OSM domain not enabled -> CPRh OSM interface and loop disabled, OPP table dropped (ctl=%x hctl=%x)\n",
				thread->id, cpr_read(thread, CPR3_REG_CPR_CTL), cpr_read(thread, drv->reg_ctl));
		} else {
			pr_info("A6L_CPR thread %d: OSM domain enabled: CPRh left as is\n", thread->id);
		}
	}
	thread->attached_cpu_dev = NULL;
}''')

# ---- rev 9: cpr_get_opp_hz_for_req() walked the CPU OPP DT children and ignored opp-supported-hw, so on a speed-bin 1
#      chip CPRh level 7 of the gold thread was mapped to the bin-0 node 2457.6 MHz instead of the bin-1 2208 MHz one;
#      dev_pm_opp_adjust_voltage(cpu, 2457.6 MHz) then failed (not in the filtered table) -> "Cannot adjust CPU OPP
#      voltages: -22". Now the frequency comes from the CPU's own (supported-hw filtered) OPP table; the DT walk is kept
#      only as a fallback when that table is empty.
rep(r'''	desc_np = dev_pm_opp_of_get_opp_desc_node(cpu_dev);
	if (!desc_np)
		return 0;

	ref_np = dev_pm_opp_get_of_node(ref);
	if (!ref_np)
		goto out_ref;
''', r'''	/* A6L rev 9: honour opp-supported-hw: look in the CPU's populated OPP table first */
	if (dev_pm_opp_get_opp_count(cpu_dev) > 0) {
		struct device_node *want = dev_pm_opp_get_of_node(ref);
		unsigned long f = 0;

		if (!want)
			return 0;
		for (;;) {
			struct dev_pm_opp *opp = dev_pm_opp_find_freq_ceil(cpu_dev, &f);
			struct device_node *np, *req = NULL;

			if (IS_ERR(opp))
				break;
			np = dev_pm_opp_get_of_node(opp);
			dev_pm_opp_put(opp);
			if (np) {
				req = of_parse_phandle(np, "required-opps", 0);
				of_node_put(np);
				of_node_put(req);
			}
			if (req && req == want) {
				rate = f;
				break;
			}
			f++;
		}
		of_node_put(want);
		return rate;
	}

	desc_np = dev_pm_opp_of_get_opp_desc_node(cpu_dev);
	if (!desc_np)
		return 0;

	ref_np = dev_pm_opp_get_of_node(ref);
	if (!ref_np)
		goto out_ref;
''', which='c')

h = (A / 'orig/cpr-common.h').read_text()
assert h.count('	int uV;\n	int quot;\n	int step_quot;') == 1
h = h.replace('	int uV;\n	int quot;\n	int step_quot;', '	int uV;\n	int raw_uV;	/* A6L: fused open-loop before the fuse-corner clamp */\n	int quot;\n	int step_quot;')
(A / 'cpr3/cpr-common.h').write_text(h)
(A / 'cpr3/cpr3.c').write_text(s)
(A / 'cpr3/cpr-common.c').write_text(c)
print('A6L_PATCH_CPR3 OK')
