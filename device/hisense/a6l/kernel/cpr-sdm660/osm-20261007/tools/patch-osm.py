#!/usr/bin/env python3
"""A6L cpufreq-20261007: derive kmod/osm/a6l-cpufreq-osm.c from kmod/orig/qcom-cpufreq-hw.c
(= /home/a6l/kernel/a6l-rom-r5-cpr-src, SoMainline topic/cpr3hh "CPRh aware OSM programming" forward-ported to 7.2
+ A6L sdm660_soc_data). Out-of-tree module that binds ONLY "qcom,sdm660-cpufreq-hw" (the running kernel has the
unpatched upstream qcom-cpufreq-hw built in, which does not match that compatible).

Changes, each checked against the stock SDM660 driver (msm-4.4 drivers/clk/qcom/clk-cpu-osm.c, TZ path, no
qcom,osm-no-tz in the stock DT):
  S1 platform driver "a6l-cpufreq-osm", cpufreq driver "a6l-cpufreq-osm", clocks "a6l_osm%d"; only the sdm660 match;
     no module_exit (the module cannot be unloaded: the OSM stays enabled once programmed).
  S2 speed bin from the "speedbin" nvmem cell -> OPP supported-hw (BIT(bin)); only bins 0 and 1 are accepted
     (bins 3/4 have a single MEM-ACC crossover on perfcl, which the stock driver encodes differently).
  S3 refuses to program an OSM domain that is already enabled (bootloader/TZ-owned state).
  S4 (rev 2: OFF by default; the boot chain leaves silver at ~1382 MHz, above the 724 mV corners, exactly as the
     stock kernel finds it) boot-clock guard: before any write, reads the cluster RCG mux and PLL L-value; refuses unless the current clock
     is at or below the highest frequency served by the lowest-voltage (724 mV) corners (pwr 902.4 / perf 1113.6 MHz).
  S5 OSM core clock: APCS_COMMON_LMH_CMD_RCGR -> 200 MHz (GPLL0-aux 300 MHz / 1.5) like the stock probe; the cycle
     counter and all OSM timer counts in this driver assume 200 MHz.
  S6 MEM-ACC crossovers derived and validated BEFORE any hardware write (exactly two crossovers, spare 1->2->3).
  S7 SEQ_REG(32) (MEM-ACC L-val) = L_VAL of the LUT row whose virtual corner is threshold_vc[3] (first VC of MEM-ACC
     level 3), written through TZ right after SEQ 55..58. Review 20 Nov 2026: stock clk_osm_program_mem_acc_regs()
     (evidence/reference-msm-4.4-sdm660-clk-cpu-osm.c ~2082-2089) does this UNCONDITIONALLY, after the secure-init /
     TZ if-else, not only with a MEM-ACC threshold voltage; the earlier "not written" reading was wrong.
  S8 SEQ_REG1 (domain base + 0x48) = APM threshold VC (stock), not the APM crossover VC; APM VC not found -> 39,
     pre-VC = VC-1 (0xff if VC is 0), as stock.
  S9 CC_ZERO_BEHAV_CTRL = 0 (stock: no qcom,pc-override-index).
  S10 DCVS desired perf-state = 0 (300 MHz GPLL0 index) before enabling each OSM domain (stock: "make sure index
     zero is selected" before enable).
  S11 software cap: module params max_pwr_khz / max_perf_khz (rev 2 default: no cap = full stock table). LUT entries above the
     cap are CPUFREQ_ENTRY_INVALID and their OPPs disabled, so no governor, userspace write or thermal path can
     request them. The OSM never selects an index above the requested one.
  S12 bug fixes: kfree() of the devm per-domain data in ->exit, NULL check of *hw_tbl.
  S13 A6L_OSM info logging of every LUT row, crossovers, APM, guard readings, enable read-back.
"""
from pathlib import Path
A = Path(__file__).resolve().parents[1] / 'kmod'
s = (A / 'orig/qcom-cpufreq-hw.c').read_text()


def rep(old, new, cnt=1):
    global s
    assert s.count(old) == cnt, (old[:90], s.count(old))
    s = s.replace(old, new)


def cut(start, end):
    """return (before, middle, after) splitting at the unique markers start (included in middle) and end (excluded)"""
    i = s.index(start); assert s.count(start) == 1
    j = s.index(end, i)
    return s[:i], s[i:j], s[j:]


# ---- S1 / S11 / S4 / S5 module parameters + extra state
rep('static const char * const cprh_genpd_names[] = { "perf", NULL };\n',
    r'''static const char * const cprh_genpd_names[] = { "perf", NULL };

/* A6L module parameters (read-only after load: change = reboot + reload) */
static unsigned int max_pwr_khz = UINT_MAX;
module_param(max_pwr_khz, uint, 0444);
MODULE_PARM_DESC(max_pwr_khz, "highest pwrcl (silver = OSM domain 0; on the A6L logical cpu0,5,6,7) frequency the governor may use, kHz (default: no cap = full stock table)");
static unsigned int max_perf_khz = UINT_MAX;
module_param(max_perf_khz, uint, 0444);
MODULE_PARM_DESC(max_perf_khz, "highest perfcl (gold = OSM domain 1; on the A6L logical cpu1-4) frequency the governor may use, kHz (default: no cap = full stock table)");
static bool boot_freq_guard;
module_param(boot_freq_guard, bool, 0444);
MODULE_PARM_DESC(boot_freq_guard, "refuse to program the OSM unless the boot CPU clock is <= the 724 mV corners (default 0; reads APCS RCG/PLL only when 1)");
static bool osm_clk_setup;	/* rev 4: default OFF (Run A froze the SoC on this write) */
module_param(osm_clk_setup, bool, 0444);
MODULE_PARM_DESC(osm_clk_setup, "WRITE the APCS LMH/OSM core-clock RCG to 200 MHz like stock (default 0 since rev 4: froze the SoC in Run A; read-only otherwise)");

#define A6L_OSM_SEQ_MINUS_ONE		0xff
#define A6L_APCS_RCG_CMD		0x50
#define A6L_APCS_RCG_CFG		0x54
#define A6L_PLL_MODE			0x0
#define A6L_PLL_L_VAL			0x4
#define A6L_PLL_USER_CTL		0xc
#define A6L_LMH_RCG_CMD			0x12c
#define A6L_LMH_RCG_CFG			0x130
#define A6L_LMH_RCG_CFG_200MHZ		((1 << 8) | 2)	/* src 1 = hmss_gpll0 (300 MHz), hid 2 = div 1.5 */
/* highest frequency served by the 724 mV (lowest ceiling) corners: pwrcl corners 1-3, perfcl corners 1-2 */
static const unsigned int a6l_guard_khz[2] = { 902400, 1113600 };
static unsigned int a6l_speed_bin = ~0U;
''')

# ---- S12 *hw_tbl NULL check
rep('''	*hw_tbl = devm_kmalloc_array(&pdev->dev, gpd_opp_cnt,
				     sizeof(**hw_tbl), GFP_KERNEL);
	if (!hw_tbl)
		return -ENOMEM;''', '''	*hw_tbl = devm_kmalloc_array(&pdev->dev, gpd_opp_cnt,
				     sizeof(**hw_tbl), GFP_KERNEL);
	if (!*hw_tbl)
		return -ENOMEM;''')

# ---- S6/S7/S8/S13: rewrite qcom_cpufreq_hw_write_lut()
before, old, after = cut('static int qcom_cpufreq_hw_write_lut(struct device *cpu_dev,',
                         '/**\n * qcom_cpufreq_hw_read_lut()')
new = r'''static int qcom_cpufreq_hw_write_lut(struct device *cpu_dev,
				     struct cpufreq_policy *policy,
				     int cpu_count, int index)
{
	struct platform_device *pdev = cpufreq_get_driver_data();
	struct qcom_cpufreq_data *ddata = policy->driver_data;
	const struct qcom_cpufreq_soc_data *sdata = qcom_cpufreq.soc_data;
	const struct qcom_cpufreq_soc_setup_data *sregs = &sdata->setup_regs;
	struct qcom_cpufreq_hw_params *hw_tbl;
	struct resource *osm_rsrc;
	char osm_resname[] = "osm-domainX";
	u32 seq_addr, last_spare, apm_pre_vc;
	u8 num_entries = 0;
	int apm_vc = INT_MAX, acc_vc = U8_MAX, acc_idx = 0;
	int acc_val[SEQ_MEM_ACC_MAX_LEVELS], i, ret;

	snprintf(osm_resname, sizeof(osm_resname), "osm-domain%d", index);

	/* Physical address of the OSM sequencer: only used for SCM calls, never mapped */
	osm_rsrc = platform_get_resource_byname(pdev, IORESOURCE_MEM, osm_resname);
	if (!osm_rsrc)
		return -ENODEV;

	seq_addr = osm_rsrc->start + sregs->reg_osm_sequencer;

	ret = qcom_cpufreq_gen_params(cpu_dev, ddata, &hw_tbl, &apm_vc,
				      &acc_vc, cpu_count, &num_entries);
	if (ret)
		return dev_err_probe(cpu_dev, ret, "Couldn't generate OSM parameters\n");

	/* If we get less than 2 entries, scaling doesn't make sense */
	if (num_entries < 2) {
		dev_err(&pdev->dev, "Not enough LUT entries found (%u)\n", num_entries);
		return -EINVAL;
	}

	/*
	 * A6L: validate everything BEFORE the first hardware write.
	 * MEM-ACC: the stock tables (speed bins 0/1) start at spare 1 and step to
	 * 2 and then 3; each step gives a pair (last VC of the old level, first VC
	 * of the new level), exactly like the stock clk-cpu-osm (virtual_corner - 1).
	 */
	if (acc_vc != U8_MAX) {
		dev_err(&pdev->dev, "A6L_OSM: MEM-ACC threshold voltage path not supported on SDM660\n");
		return -EINVAL;
	}
	last_spare = hw_tbl[0].spare_val;
	if (last_spare != 1) {
		dev_err(&pdev->dev, "A6L_OSM: first LUT entry spare=%u, expected 1\n", last_spare);
		return -EINVAL;
	}
	for (i = 1; i < num_entries; i++) {
		if (hw_tbl[i].spare_val == last_spare)
			continue;
		if (hw_tbl[i].spare_val != last_spare + 1 || acc_idx >= SEQ_MEM_ACC_MAX_LEVELS) {
			dev_err(&pdev->dev, "A6L_OSM: bad MEM-ACC step at row %d (spare %u after %u)\n",
				i, hw_tbl[i].spare_val, last_spare);
			return -EINVAL;
		}
		last_spare = hw_tbl[i].spare_val;
		acc_val[acc_idx++] = i - 1;
		acc_val[acc_idx++] = i;
	}
	if (acc_idx != SEQ_MEM_ACC_MAX_LEVELS) {
		dev_err(&pdev->dev,
			"A6L_OSM: domain %d has %d/4 MEM-ACC crossover values: the full stock LUT of speed bin 0/1 is required\n",
			index, acc_idx);
		return -EINVAL;
	}

	/* APM threshold VC: first corner at/above the APM threshold; none -> 39 (stock MAX_VIRTUAL_CORNER) */
	if (apm_vc < 0 || apm_vc == INT_MAX)
		apm_vc = LUT_MAX_ENTRIES - 1;
	apm_pre_vc = apm_vc ? apm_vc - 1 : A6L_OSM_SEQ_MINUS_ONE;

	dev_info(&pdev->dev,
		 "A6L_OSM domain %d: %u entries, MEM-ACC pairs [%d-%d] [%d-%d], APM threshold VC %d (pre %u), APM crossover VC %u\n",
		 index, num_entries, acc_val[0], acc_val[1], acc_val[2], acc_val[3],
		 apm_vc, apm_pre_vc, num_entries);

	for (i = 0; i < LUT_MAX_ENTRIES; i++) {
		struct qcom_cpufreq_hw_params *entry;
		int pos = i * sdata->lut_row_size;

		/* Past the end of the table, repeat the last valid entry (end-of-table marker) */
		if (i < num_entries)
			entry = &hw_tbl[i];
		else
			entry = &hw_tbl[num_entries - 1];

		if (i < num_entries)
			dev_info(cpu_dev, "A6L_OSM d%d row %d: freq=0x%08x volt=0x%06x (VC %lu, %lu mV) override=0x%08x spare=%u\n",
				 index, i, entry->freq_lut_val, entry->volt_lut_val,
				 FIELD_GET(LUT_VOLT_VC, entry->volt_lut_val),
				 FIELD_GET(LUT_VOLT, entry->volt_lut_val),
				 entry->override_val, entry->spare_val);

		writel(i, ddata->base + sdata->reg_index + pos);
		writel(entry->volt_lut_val, ddata->base + sdata->reg_volt_lut + pos);
		writel(entry->freq_lut_val, ddata->base + sdata->reg_freq_lut + pos);
		writel(entry->override_val, ddata->base + sregs->reg_override + pos);
		writel(entry->spare_val, ddata->base + sregs->reg_spare + pos);
	}

	/* MEM-ACC crossover pairs: SEQ_REG(55..58) through TZ (stock TZ path) */
	for (i = 0; i < SEQ_MEM_ACC_MAX_LEVELS; i++) {
		ret = qcom_scm_io_writel(SEQ_MEMACC_REG(seq_addr, i), acc_val[i]);
		if (ret) {
			dev_err(cpu_dev, "A6L_OSM: SCM write of MEM-ACC reg %d refused: %d\n", i, ret);
			return ret;
		}
	}
	/*
	 * SEQ_REG(32) = L_VAL of the LUT row whose virtual corner is the first one of MEM-ACC level 3 (acc_val[3]),
	 * written unconditionally after SEQ 55..58 like stock clk_osm_program_mem_acc_regs() (see S7 in
	 * tools/patch-osm.py). Same loop as stock: every row with that VC (VC = row index here, so exactly one).
	 */
	for (i = 0; i < num_entries; i++) {
		if ((int)FIELD_GET(LUT_VOLT_VC, hw_tbl[i].volt_lut_val) != acc_val[3])
			continue;
		ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_MEM_ACC_LVAL),
					 FIELD_GET(LUT_L_VAL, hw_tbl[i].freq_lut_val));
		if (ret) {
			dev_err(cpu_dev, "A6L_OSM: SCM write of MEM-ACC L_VAL (SEQ 32) refused: %d\n", ret);
			return ret;
		}
		dev_info(&pdev->dev, "A6L_OSM domain %d: SEQ 32 (MEM-ACC level 3 L_VAL) = %lu (row %d)\n",
			 index, FIELD_GET(LUT_L_VAL, hw_tbl[i].freq_lut_val), i);
	}

	/* APM: SEQ_REG1 (domain base + 0x48) = threshold VC, then SEQ 72/15/31/76 through TZ (stock order) */
	if (apm_vc)
		writel(apm_vc, ddata->base + sregs->reg_seq1);
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_CROSSOVER_VC), num_entries);
	if (ret)
		goto scm_err;
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_THRESH_VC), apm_vc);
	if (ret)
		goto scm_err;
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_THRESH_PREVC), apm_pre_vc);
	if (ret)
		goto scm_err;
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_PARAM), (0x39 | apm_vc << 6));
	if (ret)
		goto scm_err;

	devm_kfree(&pdev->dev, hw_tbl);
	return 0;

scm_err:
	dev_err(cpu_dev, "A6L_OSM: SCM write of an APM sequencer register refused: %d\n", ret);
	return ret;
}

'''
s = before + new + after

# ---- S11 cap in read_lut: after table end
rep('''	table[i].frequency = CPUFREQ_TABLE_END;
	policy->freq_table = table;
	dev_pm_opp_set_sharing_cpus(cpu_dev, policy->cpus);

	return 0;
}''', r'''	table[i].frequency = CPUFREQ_TABLE_END;

	/* A6L: software cap (S11). Index 0 (300 MHz, GPLL0) is always kept. */
	{
		int dom = drv_data - qcom_cpufreq.data;
		unsigned int cap = dom == 0 ? max_pwr_khz : max_perf_khz;
		unsigned int j, nvalid = 0;

		for (j = 0; table[j].frequency != CPUFREQ_TABLE_END; j++) {
			if (table[j].frequency == CPUFREQ_ENTRY_INVALID)
				continue;
			if (j > 0 && table[j].frequency > cap) {
				dev_info(cpu_dev, "A6L_OSM d%d: %u kHz above cap %u kHz -> disabled\n",
					 dom, table[j].frequency, cap);
				dev_pm_opp_disable(cpu_dev, (unsigned long)table[j].frequency * 1000);
				table[j].frequency = CPUFREQ_ENTRY_INVALID;
				table[j].flags = 0;
				continue;
			}
			nvalid++;
			dev_info(cpu_dev, "A6L_OSM d%d: index %u = %u kHz enabled\n", dom, j, table[j].frequency);
		}
		if (!nvalid) {
			kfree(table);
			return -EINVAL;
		}
	}

	policy->freq_table = table;
	dev_pm_opp_set_sharing_cpus(cpu_dev, policy->cpus);

	return 0;
}''')

# ---- S9 CC_ZERO_BEHAV = 0
rep('''	/* Set the frequency index 0 and override for cluster power collapse */
	writel(BIT(0), drv_data->base + setup_regs->reg_cc_zero_behav);''',
    '''	/* A6L: stock SDM660 has no qcom,pc-override-index -> no override on cluster power collapse */
	writel(0, drv_data->base + setup_regs->reg_cc_zero_behav);''')

# ---- S10 perf state 0 before enable + read-back
rep('''	/* We're ready: enable the OSM and give it time to boot (5uS) */
	writel(1, drv_data->base + qcom_cpufreq.soc_data->reg_enable);
	udelay(OSM_BOOT_TIME_US);

	return 0;
}''', r'''	/* A6L: select LUT index 0 (300 MHz from GPLL0, lowest corner) before enabling (stock) */
	writel(0, drv_data->base + qcom_cpufreq.soc_data->reg_perf_state);
	udelay(OSM_BOOT_TIME_US);

	/* We're ready: enable the OSM and give it time to boot (5uS) */
	dev_info(cpu_dev, "A6L_OSM d%d: enabling OSM\n", index);
	writel(1, drv_data->base + qcom_cpufreq.soc_data->reg_enable);
	udelay(OSM_BOOT_TIME_US);
	dev_info(cpu_dev, "A6L_OSM d%d: enabled, enable=0x%x perf_state=%u current_vote=0x%x\n", index,
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_enable),
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_perf_state),
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_current_vote));

	return 0;
}''')

# ---- S3 / S4 checks at the start of qcom_cpufreq_hw_osm_setup()
rep('''	struct qcom_cpufreq_data *drv_data = policy->driver_data;
	const struct qcom_cpufreq_soc_setup_data *setup_regs;
	u32 val;
	int ret;

	ret = qcom_cpufreq_hw_write_lut(cpu_dev, policy, cpu_count, index);''', r'''	struct qcom_cpufreq_data *drv_data = policy->driver_data;
	const struct qcom_cpufreq_soc_setup_data *setup_regs;
	u32 val;
	int ret;

	/* S3: never reprogram a live OSM */
	val = readl(drv_data->base + qcom_cpufreq.soc_data->reg_enable);
	if (val & 0x1) {
		dev_err(cpu_dev, "A6L_OSM d%d: OSM already enabled (0x%x) by the boot chain: refusing to reprogram\n",
			index, val);
		return -EBUSY;
	}

	/* S4: boot clock guard */
	ret = a6l_boot_clock_check(cpu_dev, index);
	if (ret)
		return ret;

	ret = qcom_cpufreq_hw_write_lut(cpu_dev, policy, cpu_count, index);''')

# helper functions (guard, OSM clock) inserted before qcom_cpufreq_hw_osm_setup's kerneldoc
rep('''/**
 * qcom_cpufreq_hw_osm_setup() - Setup and enable the OSM''', r'''static void __iomem *a6l_map_byname(const char *name)
{
	struct platform_device *pdev = cpufreq_get_driver_data();
	struct resource *r = platform_get_resource_byname(pdev, IORESOURCE_MEM, name);

	/* plain ioremap, no request: these blocks are shared with other (read-mostly) users */
	return r ? devm_ioremap(&pdev->dev, r->start, resource_size(r)) : NULL;
}

/*
 * S4: read the cluster clock mux (APCS CFG_RCGR, stock qcom,apcs-cfg-rcgr) and PLL (stock qcom,l-val-base) and
 * refuse unless the CPU clock is <= a6l_guard_khz[index]. Source select per the stock driver: 4 = GPLL0 aux
 * (GPLL_SEL 0x400), 3 = PLL main (0x300), 5 = PLL early (0x500). For the PLL, L * 19.2 MHz is used as an upper bound
 * (a post-divider can only lower it). Unknown source = refuse.
 */
static int a6l_boot_clock_check(struct device *cpu_dev, int index)
{
	char rcg_name[] = "apcs-rcgX", pll_name[] = "apcs-pllX";
	void __iomem *rcg, *pll;
	u32 cmd, cfg, src, div, mode, lval, uctl;
	unsigned long khz;

	if (!boot_freq_guard)
		return 0;	/* rev 2: off by default; the APCS RCG/PLL pages are then never touched */
	snprintf(rcg_name, sizeof(rcg_name), "apcs-rcg%d", index);
	snprintf(pll_name, sizeof(pll_name), "apcs-pll%d", index);
	rcg = a6l_map_byname(rcg_name);
	pll = a6l_map_byname(pll_name);
	if (!rcg || !pll) {
		dev_err(cpu_dev, "A6L_OSM d%d: %s/%s not described in DT\n", index, rcg_name, pll_name);
		return boot_freq_guard ? -ENODEV : 0;
	}
	cmd = readl(rcg + A6L_APCS_RCG_CMD);
	cfg = readl(rcg + A6L_APCS_RCG_CFG);
	mode = readl(pll + A6L_PLL_MODE);
	lval = readl(pll + A6L_PLL_L_VAL);
	uctl = readl(pll + A6L_PLL_USER_CTL);
	src = (cfg >> 8) & 0x7;
	div = cfg & 0x1f;
	if (src == 4)
		khz = cpu_hw_rate / 1000;
	else if (src == 3 || src == 5)
		khz = (unsigned long)(lval & 0xff) * (xo_rate / 1000);
	else
		khz = ULONG_MAX;
	dev_info(cpu_dev,
		 "A6L_OSM d%d boot clock: rcg cmd=0x%x cfg=0x%x (src %u div %u) pll mode=0x%x l=0x%x user=0x%x -> <= %lu kHz (guard %u kHz, %s)\n",
		 index, cmd, cfg, src, div, mode, lval, uctl, khz, a6l_guard_khz[index],
		 boot_freq_guard ? "on" : "OFF");
	if (khz > a6l_guard_khz[index]) {
		dev_err(cpu_dev, "A6L_OSM d%d: boot clock above the 724 mV corners%s\n", index,
			boot_freq_guard ? ": refusing (boot_freq_guard=1)" : " (guard disabled by parameter)");
		if (boot_freq_guard)
			return -EPERM;
	}
	return 0;
}

/*
 * S5: OSM core clock = 200 MHz (stock: clk_set_rate(osm_clk_src, 200 MHz) on APCS_COMMON_LMH_CMD_RCGR).
 * Review 20 Nov 2026: still default OFF, the shipped module leaves the boot value (lmh cfg 0x105 = GPLL0-aux 300 MHz
 * / 3 = 100 MHz, half of stock). The OSM timer counts (PLL wait, droop, boost, hysteresis, cycle counter ratio) in this
 * driver are computed for 200 MHz, so at 100 MHz every such delay is twice as long as stock; frequency selection
 * itself is not affected. Run A (phone-runA-freeze.txt) froze with this write enabled, but its last line is the
 * A6L_SNAP taken BEFORE the write, and the later bisection (rev 6-8, S22/S28-S31) found step-3 deaths in the
 * snapshot/read path with the write disabled, so the write itself is neither proven guilty nor proven safe.
 * Before flipping the default an attended test must establish, with the shipped OSM/CPR modules,
 * a6l_snapshots=0, a6l_selftest=1 and osm_clk_setup=1 loaded once by hand (not from init; a freeze = hold power):
 *   1. the "LMH/OSM rcg now cmd=... cfg=..." line appears with cmd bit0 clear and cfg & 0x71f == 0x102 (200 MHz);
 *   2. both domains then enable, A6L_SELFTEST PASS and the A6L_LADDER reaches the top index on both clusters;
 *   3. 30 min of mixed load + 20 suspend/resume cycles without a freeze, and A6L_ALIVE shows all CPUs answering;
 *   4. measured: per-switch latency (A6L_LADDER ~MHz settles in the same 5 ms window) is not worse than at 100 MHz.
 * Only then set the default to 1 (rollback: osm_clk_setup=0 on the module line, reboot).
 */
static int a6l_osm_clk_setup(struct device *dev)
{
	void __iomem *apcs = a6l_map_byname("apcs-common");
	u32 cfg, cmd;
	int i;

	if (!apcs) {
		dev_err(dev, "A6L_OSM: apcs-common not described in DT\n");
		return osm_clk_setup ? -ENODEV : 0;
	}
	cmd = readl(apcs + A6L_LMH_RCG_CMD);
	cfg = readl(apcs + A6L_LMH_RCG_CFG);
	dev_info(dev, "A6L_OSM: LMH/OSM rcg cmd=0x%x cfg=0x%x (200 MHz = cfg 0x%x)\n", cmd, cfg,
		 A6L_LMH_RCG_CFG_200MHZ);
	dev_info(dev, "A6L_OSM: LMH/OSM core clock = src %u div %u.%u of %lu Hz (alternate) -> ~%lu Hz%s\\n",
		 (cfg >> 8) & 7, ((cfg & 0x1f) + 1) / 2, ((cfg & 0x1f) + 1) % 2 ? 5 : 0, cpu_hw_rate,
		 ((cfg >> 8) & 7) == 1 ? cpu_hw_rate * 2 / ((cfg & 0x1f) + 1) : 0UL,
		 osm_clk_setup ? "" : " (osm_clk_setup=0: not written)");
	if ((cfg & 0x71f) == A6L_LMH_RCG_CFG_200MHZ || !osm_clk_setup)
		return 0;
	writel((cfg & ~0x71f) | A6L_LMH_RCG_CFG_200MHZ, apcs + A6L_LMH_RCG_CFG);
	writel(readl(apcs + A6L_LMH_RCG_CMD) | BIT(0), apcs + A6L_LMH_RCG_CMD);
	for (i = 0; i < 500; i++) {
		if (!(readl(apcs + A6L_LMH_RCG_CMD) & BIT(0)))
			break;
		udelay(1);
	}
	cmd = readl(apcs + A6L_LMH_RCG_CMD);
	cfg = readl(apcs + A6L_LMH_RCG_CFG);
	dev_info(dev, "A6L_OSM: LMH/OSM rcg now cmd=0x%x cfg=0x%x\n", cmd, cfg);
	if (cmd & BIT(0)) {
		dev_err(dev, "A6L_OSM: OSM clock RCG update did not complete\n");
		return -ETIMEDOUT;
	}
	return 0;
}

/**
 * qcom_cpufreq_hw_osm_setup() - Setup and enable the OSM''')

# ---- S12 no kfree(data) of devm memory
rep('''	qcom_cpufreq_hw_lmh_exit(data);
	kfree(policy->freq_table);
	kfree(data);
}''', '''	qcom_cpufreq_hw_lmh_exit(data);
	kfree(policy->freq_table);
	/* A6L: data is an element of the devm-allocated qcom_cpufreq.data array: not freed here */
}''')

# ---- 7.2: the cpufreq core adds scaling_available/boost_frequencies itself (attrs no longer exported)
rep('''static struct freq_attr *qcom_cpufreq_hw_attr[] = {
	&cpufreq_freq_attr_scaling_available_freqs,
	&cpufreq_freq_attr_scaling_boost_freqs,
	NULL
};

''', '')
rep('	.attr		= qcom_cpufreq_hw_attr,\n', '')

# ---- S1 names
rep('	.name		= "qcom-cpufreq-hw",', '	.name		= "a6l-cpufreq-osm",')
rep('''		.name = "qcom-cpufreq-hw",
		.of_match_table = qcom_cpufreq_hw_match,''', '''		.name = "a6l-cpufreq-osm",
		.of_match_table = qcom_cpufreq_hw_match,''')
rep('clk_init.name = kasprintf(GFP_KERNEL, "qcom_cpufreq%d", i);', 'clk_init.name = kasprintf(GFP_KERNEL, "a6l_osm%d", i);')
rep('''static const struct of_device_id qcom_cpufreq_hw_match[] = {
	{ .compatible = "qcom,cpufreq-hw", .data = &qcom_soc_data },
	{ .compatible = "qcom,cpufreq-epss", .data = &epss_soc_data },
	{ .compatible = "qcom,msm8998-cpufreq-hw", .data = &msm8998_soc_data },
	{ .compatible = "qcom,sdm660-cpufreq-hw", .data = &sdm660_soc_data },
	{}
};''', '''static const struct of_device_id qcom_cpufreq_hw_match[] = {
	/* A6L: SDM660 only (qcom,cpufreq-hw / epss stay with the built-in upstream driver) */
	{ .compatible = "qcom,sdm660-cpufreq-hw", .data = &sdm660_soc_data },
	{}
};
/* unused SoC data kept for diffability with the in-tree source */
static const void *const a6l_unused_soc_data[] __maybe_unused = { &qcom_soc_data, &epss_soc_data, &msm8998_soc_data };''')
rep('''static int __init qcom_cpufreq_hw_init(void)
{
	return platform_driver_register(&qcom_cpufreq_hw_driver);
}
postcore_initcall(qcom_cpufreq_hw_init);

static void __exit qcom_cpufreq_hw_exit(void)
{
	platform_driver_unregister(&qcom_cpufreq_hw_driver);
}
module_exit(qcom_cpufreq_hw_exit);

MODULE_DESCRIPTION("QCOM CPUFREQ HW Driver");''', '''static int __init qcom_cpufreq_hw_init(void)
{
	return platform_driver_register(&qcom_cpufreq_hw_driver);
}
module_init(qcom_cpufreq_hw_init);
/* A6L: no module_exit: once an OSM domain is enabled it stays enabled, so the module is not unloadable */

MODULE_DESCRIPTION("A6L SDM660 OSM/CPRh cpufreq (out-of-tree, cpufreq-20261007; from SoMainline qcom-cpufreq-hw)");''')

# ---- S2 / S5 in probe: after the pd_dev deferral block (before clk_get xo)
rep('''	clk = clk_get(dev, "xo");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	xo_rate = clk_get_rate(clk);
	clk_put(clk);

	clk = clk_get(dev, "alternate");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	clk_div = soc_data->clk_hw_div ? soc_data->clk_hw_div : 1;
	cpu_hw_rate = clk_get_rate(clk) / clk_div;

	clk_put(clk);

	cpufreq_qcom_hw_driver.driver_data = pdev;
''', r'''	clk = clk_get(dev, "xo");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	xo_rate = clk_get_rate(clk);
	clk_put(clk);

	/* A6L: keep the GPLL0 aux clock (LUT index 0 source and OSM core clock parent) enabled, like stock */
	clk = devm_clk_get_enabled(dev, "alternate");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	clk_div = soc_data->clk_hw_div ? soc_data->clk_hw_div : 1;
	cpu_hw_rate = clk_get_rate(clk) / clk_div;
	if (cpu_hw_rate != 300000000 || xo_rate != 19200000) {
		dev_err(dev, "A6L_OSM: unexpected clocks: alternate %lu Hz, xo %lu Hz\n", cpu_hw_rate, xo_rate);
		return -EINVAL;
	}

	cpufreq_qcom_hw_driver.driver_data = pdev;

	/* A6L S2: speed bin -> OPP supported-hw, only bins 0/1 */
	if (a6l_speed_bin == ~0U) {
		u32 bin;
		int cpu;

		ret = nvmem_cell_read_variable_le_u32(dev, "speedbin", &bin);
		if (ret)
			return dev_err_probe(dev, ret, "A6L_OSM: cannot read the speed bin fuse\n");
		dev_info(dev, "A6L_OSM: speed bin %u, caps pwr %u kHz perf %u kHz, guard %d, osm_clk_setup %d\n",
			 bin, max_pwr_khz, max_perf_khz, boot_freq_guard, osm_clk_setup);
		if (bin > 1) {
			dev_err(dev, "A6L_OSM: speed bin %u not supported by this table (bins 0/1 only)\n", bin);
			return -ENODEV;
		}
		for_each_possible_cpu(cpu) {
			struct device *cdev = get_cpu_device(cpu);
			u32 hw = BIT(bin);
			struct dev_pm_opp_config cfg = { .supported_hw = &hw, .supported_hw_count = 1 };

			if (!cdev)
				return -EPROBE_DEFER;
			ret = dev_pm_opp_set_config(cdev, &cfg);
			if (ret < 0)
				return dev_err_probe(dev, ret, "A6L_OSM: supported-hw for cpu%d\n", cpu);
		}
		a6l_speed_bin = bin;
	}

	/* A6L S5: OSM core clock */
	ret = a6l_osm_clk_setup(dev);
	if (ret)
		return ret;
''')
# =====================================================================================================================
# rev 3 (7 Oct, after the Load-1 freeze inside insmod a6l_cpufreq_osm.ko): instrumentation + stepping + L2 SAW init.
#  S15 a6l_stop_at=N: every hardware/clock action is preceded by "A6L_STEP <N>: <what>" (pr_emerg) and an optional
#      a6l_step_delay_ms sleep (lets the boot-log daemon flush kmsg to /data before the next write). With a6l_stop_at=N
#      the driver prints step N and stops BEFORE doing it (probe/cpu_init returns -EAGAIN). Step numbers are fixed:
#        0 module init (platform driver registration; the core applies the DT assigned-clocks HMSS_GPLL0 -> 300 MHz
#          right after it, before step 1, while the gold cluster runs from that RCG)
#        1 probe entry   2 speed bin / supported-hw   3 OSM core clock (LMH RCG)   4 L2 SAW AVS init   5 register cpufreq
#        domain d (0 silver/pwrcl, 1 gold/perfcl): base = 20 + 20*d
#          +0 cpu_init entry            +1 genpd attach = CPRh thread programming + LOOP_EN + OSM_ENABLED (a6l_cpr3)
#          +2 OSM LUT writes (40 rows)  +3 SCM MEM-ACC writes   +4 SEQ_REG1 write   +5 SCM APM writes
#          +6 OSM tunables (cycle counter, CC/LLM hysteresis, boost/droop FSMs, PLL override)
#          +7 DCVS perf-state = 0       +8 OSM ENABLE              +9 read back LUT, build table, policy done
#      a6l_cpr3.ko has its own a6l_cpr_stop_at with steps 100 + 10*thread + k (see patch-cpr3.py).
#  S16 a6l_domains (bitmask, default 3): OSM domains this load may program; others are left at the boot clock
#      (their cpufreq policy fails with -ENODEV). 2 = gold only (gold already runs from GPLL0-aux like LUT index 0).
#  S17 A6L_SNAP register snapshots (SAW L2 0x17912000/0x17812000, CPRh, OSM, APCS mux, LMH RCG) at every step >= 3.
#  S18 a6l_saw_init (default 1): program the L2 SAW AVS registers like the stock msm_spm driver does at boot from
#      the stock DT (qcom,spm@17912000 "silver-l2" / qcom,spm@17812000 "gold-l2": saw2-avs-ctl 0x1010031,
#      saw2-avs-limit 0x4580458). The mainline DT of the A6L has NO L2 SAW node, so on the frozen run the CPRh drove a
#      SAW that the HLOS had never configured (stock always configures it before the CPRh/OSM run) - prime suspect.
#  S19 a6l_trace_switches=N (default 16): pr_emerg for the first N perf-state requests (target_index/fast_switch).
rep('#include <linux/module.h>\n', '#include <linux/module.h>\n#include <linux/nvmem-consumer.h>\n')
rep('static const char * const cprh_genpd_names[] = { "perf", NULL };\n', r'''static const char * const cprh_genpd_names[] = { "perf", NULL };

/* ---- A6L rev 3 instrumentation (S15-S19) ---- */
static int a6l_stop_at = -1;
module_param(a6l_stop_at, int, 0444);
MODULE_PARM_DESC(a6l_stop_at, "print step N and stop before it (-1 = run everything)");
static unsigned int a6l_step_delay_ms;
module_param(a6l_step_delay_ms, uint, 0444);
MODULE_PARM_DESC(a6l_step_delay_ms, "sleep after every step marker (lets the log daemon flush)");
static unsigned int a6l_domains = 3;
module_param(a6l_domains, uint, 0444);
MODULE_PARM_DESC(a6l_domains, "bitmask of OSM domains to program: 1 silver/pwrcl, 2 gold/perfcl (default 3)");
static bool a6l_saw_init;	/* rev 6: default OFF until diag group 0x10 proves the SAW AVS registers safe */
module_param(a6l_saw_init, bool, 0444);
MODULE_PARM_DESC(a6l_saw_init, "program the L2 SAW AVS ctl/limit like stock msm_spm (default 0 since rev 6)");
static int a6l_trace_switches = 16;
module_param(a6l_trace_switches, int, 0644);
MODULE_PARM_DESC(a6l_trace_switches, "log the first N perf-state requests");

static bool a6l_snapshots = true;
module_param(a6l_snapshots, bool, 0444);
MODULE_PARM_DESC(a6l_snapshots, "A6L_SNAP register snapshots at every step >= 3 (default 1)");

static void a6l_snap(const char *tag);

static int a6l_step(int n, const char *what)
{
	pr_emerg("A6L_STEP %d: %s%s\n", n, what, (a6l_stop_at >= 0 && n >= a6l_stop_at) ? "  -> STOP (a6l_stop_at)" : "");
	if (n >= 3 && a6l_snapshots)
		a6l_snap(what);
	if (a6l_step_delay_ms)
		msleep(a6l_step_delay_ms);
	return (a6l_stop_at >= 0 && n >= a6l_stop_at) ? -EAGAIN : 0;
}

static u32 a6l_rd(phys_addr_t pa)
{
	void __iomem *p = ioremap(pa & ~0xfffULL, 0x1000);
	u32 v;

	if (!p)
		return 0xdeadbeef;
	v = readl(p + (pa & 0xfff));
	iounmap(p);
	return v;
}

static void a6l_snap(const char *tag)
{
	static const u32 sawo[] = { 0xc18 };	/* rev 6: only the PMIC_STS read proven on the phone (diag group 1) */
	static const phys_addr_t saw[2] = { 0x17912000, 0x17812000 };
	char b[200];
	int c, i, n;

	for (c = 0; c < 2; c++) {
		n = scnprintf(b, sizeof(b), "saw%d", c);
		for (i = 0; i < ARRAY_SIZE(sawo); i++)
			n += scnprintf(b + n, sizeof(b) - n, " %x=%x", sawo[i], a6l_rd(saw[c] + sawo[i]));
		pr_emerg("A6L_SNAP [%s] %s\n", tag, b);
	}
	pr_emerg("A6L_SNAP [%s] cprh0 ctl=%x sts=%x hctl=%x hsts=%x | cprh1 ctl=%x sts=%x hctl=%x hsts=%x\n", tag,
		 a6l_rd(0x179c8004), a6l_rd(0x179c8008), a6l_rd(0x179cbaa0), a6l_rd(0x179cbaa4),
		 a6l_rd(0x179c4004), a6l_rd(0x179c4008), a6l_rd(0x179c7aa0), a6l_rd(0x179c7aa4));
	pr_emerg("A6L_SNAP [%s] osm0 en=%x ps=%x vote=%x | osm1 en=%x ps=%x vote=%x | mux0 cfg=%x mux1 cfg=%x | lmh cfg=%x\n", tag,
		 a6l_rd(0x179c1004), a6l_rd(0x179c1f10), a6l_rd(0x179c1b04),
		 a6l_rd(0x179c3004), a6l_rd(0x179c3f10), a6l_rd(0x179c3b04),
		 a6l_rd(0x17911054), a6l_rd(0x17811054), a6l_rd(0x179d1130));
	pr_emerg("A6L_SNAP [%s] lmh cmd=%x\\n", tag, a6l_rd(0x179d112c));	/* rev 6: GCC reads removed */
}

/* S18: stock msm_spm L2 SAW (SAW2 v4.1) AVS setup, values from the stock DT */
static void a6l_saw_setup(void)
{
	static const phys_addr_t saw[2] = { 0x17912000, 0x17812000 };
	int c;

	for (c = 0; c < 2; c++) {
		void __iomem *p = ioremap(saw[c], 0x1000);

		if (!p)
			continue;
		pr_emerg("A6L_SAW%d before: avs_ctl=%x avs_limit=%x pmic_sts=%x\n", c,
			 readl(p + 0x904), readl(p + 0x908), readl(p + 0xc18));
		writel(0x4580458, p + 0x908);		/* qcom,saw2-avs-limit */
		writel(0x1010031, p + 0x904);		/* qcom,saw2-avs-ctl */
		mb();
		pr_emerg("A6L_SAW%d after: avs_ctl=%x avs_limit=%x pmic_sts=%x\n", c,
			 readl(p + 0x904), readl(p + 0x908), readl(p + 0xc18));
		iounmap(p);
	}
}
''')
# step 0 in module init
rep('''static int __init qcom_cpufreq_hw_init(void)
{
	return platform_driver_register(&qcom_cpufreq_hw_driver);
}''', '''static int __init qcom_cpufreq_hw_init(void)
{
	if (a6l_step(0, "module init: registering the platform driver (DT assigned-clocks HMSS_GPLL0 -> 300 MHz follow, gold runs on it)"))
		return -EAGAIN;
	return platform_driver_register(&qcom_cpufreq_hw_driver);
}''')
# probe steps
rep('''	cpu_dev = get_cpu_device(0);
	if (!cpu_dev)
		return -EPROBE_DEFER;

	soc_data = of_device_get_match_data(&pdev->dev);''', '''	cpu_dev = get_cpu_device(0);
	if (!cpu_dev)
		return -EPROBE_DEFER;

	soc_data = of_device_get_match_data(&pdev->dev);
	pr_emerg("A6L_STEP probe entered (DT assigned-clocks already applied)\\n");''')
rep('''	/* A6L S2: speed bin -> OPP supported-hw, only bins 0/1 */
	if (a6l_speed_bin == ~0U) {''', '''	pr_emerg("A6L_STEP probe: alternate (hmss_gpll0) %lu Hz, xo %lu Hz\\n", cpu_hw_rate, xo_rate);
	if (a6l_step(1, "probe: clocks ok"))
		return -EAGAIN;
	if (a6l_step(2, "probe: speed bin fuse + OPP supported-hw"))
		return -EAGAIN;
	/* A6L S2: speed bin -> OPP supported-hw, only bins 0/1 */
	if (a6l_speed_bin == ~0U) {''')
rep('''	/* A6L S5: OSM core clock */
	ret = a6l_osm_clk_setup(dev);
	if (ret)
		return ret;
''', '''	/* A6L S5: OSM core clock */
	if (a6l_step(3, osm_clk_setup ? "probe: OSM core clock (APCS LMH RCG) -> 200 MHz WRITE" :
			"probe: OSM core clock (APCS LMH RCG) read only"))
		return -EAGAIN;
	ret = a6l_osm_clk_setup(dev);
	if (ret)
		return ret;
	if (a6l_saw_init) {
		if (a6l_step(4, "probe: L2 SAW AVS ctl/limit (stock msm_spm values)"))
			return -EAGAIN;
		a6l_saw_setup();
	}
''')
rep('''	ret = cpufreq_register_driver(&cpufreq_qcom_hw_driver);''', '''	if (a6l_step(5, "probe: cpufreq_register_driver (policy init per cluster follows)"))
		return -EAGAIN;
	ret = cpufreq_register_driver(&cpufreq_qcom_hw_driver);''')
# cpu_init: domain mask + step +0 and +9
rep('''	index = args.args[0];
	data = &qcom_cpufreq.data[index];''', '''	index = args.args[0];
	if (!(a6l_domains & BIT(index))) {
		pr_emerg("A6L_STEP domain %d skipped (a6l_domains=0x%x): cpu%u stays at the boot clock\\n",
			 index, a6l_domains, policy->cpu);
		return -ENODEV;
	}
	{
		char w[64];

		snprintf(w, sizeof(w), "domain %d cpu_init (policy cpu%u)", index, policy->cpu);
		if (a6l_step(20 + 20 * index, w))
			return -EAGAIN;
	}
	data = &qcom_cpufreq.data[index];''')
rep('''	ret = qcom_cpufreq_hw_read_lut(cpu_dev, policy);''', '''	if (a6l_step(29 + 20 * index, "read back LUT / build frequency table"))
		return -EAGAIN;
	ret = qcom_cpufreq_hw_read_lut(cpu_dev, policy);''')
# write_lut steps
rep('''	ret = qcom_cpufreq_gen_params(cpu_dev, ddata, &hw_tbl, &apm_vc,''', '''	if (a6l_step(21 + 20 * index, "genpd attach: a6l_cpr3 programs this CPRh thread, LOOP_EN, OSM_ENABLED"))
		return -EAGAIN;
	ret = qcom_cpufreq_gen_params(cpu_dev, ddata, &hw_tbl, &apm_vc,''')
rep('''	for (i = 0; i < LUT_MAX_ENTRIES; i++) {
		struct qcom_cpufreq_hw_params *entry;
		int pos = i * sdata->lut_row_size;

		/* Past the end''', '''	if (a6l_step(22 + 20 * index, "OSM LUT writes (40 rows)"))
		return -EAGAIN;
	for (i = 0; i < LUT_MAX_ENTRIES; i++) {
		struct qcom_cpufreq_hw_params *entry;
		int pos = i * sdata->lut_row_size;

		/* Past the end''')
rep('''	/* MEM-ACC crossover pairs: SEQ_REG(55..58) through TZ (stock TZ path) */''', '''	if (a6l_step(23 + 20 * index, "SCM io_writel MEM-ACC SEQ 55..58"))
		return -EAGAIN;
	/* MEM-ACC crossover pairs: SEQ_REG(55..58) through TZ (stock TZ path) */''')
rep('''	if (apm_vc)
		writel(apm_vc, ddata->base + sregs->reg_seq1);
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_CROSSOVER_VC), num_entries);''', '''	if (a6l_step(24 + 20 * index, "SEQ_REG1 (domain base + 0x48) = APM threshold VC"))
		return -EAGAIN;
	if (apm_vc)
		writel(apm_vc, ddata->base + sregs->reg_seq1);
	if (a6l_step(25 + 20 * index, "SCM io_writel APM SEQ 72/15/31/76"))
		return -EAGAIN;
	ret = qcom_scm_io_writel(SEQUENCER_REG(seq_addr, SEQ_APM_CROSSOVER_VC), num_entries);''')
rep('''	setup_regs = &qcom_cpufreq.soc_data->setup_regs;
''', '''	setup_regs = &qcom_cpufreq.soc_data->setup_regs;
	if (a6l_step(26 + 20 * index, "OSM tunables (cycle counter, CC/LLM, boost/droop FSM, PLL override)"))
		return -EAGAIN;
''')
rep('''	/* A6L: select LUT index 0 (300 MHz from GPLL0, lowest corner) before enabling (stock) */''', '''	if (a6l_step(27 + 20 * index, "DCVS perf-state = 0"))
		return -EAGAIN;
	/* A6L: select LUT index 0 (300 MHz from GPLL0, lowest corner) before enabling (stock) */''')
rep('''	/* We're ready: enable the OSM and give it time to boot (5uS) */''', '''	if (a6l_step(28 + 20 * index, "OSM ENABLE (cluster leaves the boot clock now)"))
		return -EAGAIN;
	/* We're ready: enable the OSM and give it time to boot (5uS) */''')
# S19 trace first switches
rep('''	writel_relaxed(index, data->base + soc_data->reg_perf_state);

	if (data->per_core_dcvs)
		for (i = 1; i < cpumask_weight(policy->related_cpus); i++)
			writel_relaxed(index, data->base + soc_data->reg_perf_state + i * 4);

	/* A6L: no qcom_cpufreq_set_bw()''', '''	if (a6l_trace_switches > 0) {
		a6l_trace_switches--;
		pr_emerg("A6L_SWITCH domain %ld -> index %u (%u kHz)\\n", (long)(data - qcom_cpufreq.data), index,
			 policy->freq_table[index].frequency);
	}
	writel_relaxed(index, data->base + soc_data->reg_perf_state);

	if (data->per_core_dcvs)
		for (i = 1; i < cpumask_weight(policy->related_cpus); i++)
			writel_relaxed(index, data->base + soc_data->reg_perf_state + i * 4);

	/* A6L: no qcom_cpufreq_set_bw()''')
# cpr.h is local in the module dir
rep('#include <soc/qcom/cpr.h>\n', '#include "cpr.h"\n')
# =====================================================================================================================
# rev 5 (7 Oct, after the rev 4 zero-write probe STOP=4 also froze): remove every clock change from the probe path.
#  S20 a6l_drop_assigned_clocks (default 1): module init deletes assigned-clocks/assigned-clock-rates from the live
#      cpufreq DT node BEFORE the platform driver is registered, so the driver core no longer sets HMSS_GPLL0 to 300 MHz
#      at bind (the gold cluster runs from that RCG: apcs1 mux cfg 0x401 = GPLL0-aux). Works on the current boot image.
#  S21 the "alternate" clock is only looked up (no prepare/enable, no rate change) and any rate is accepted at probe;
#      programming an OSM domain (cpu_init) refuses unless it is 300 MHz, or a6l_set_alt=1 sets it in its own step 6.
#  S22 register reads go through persistent mappings (no ioremap/iounmap per read: no TLB-flush broadcast storms).
#  S23 A6L_ALIVE: every snapshot sends an async IPI to each online CPU and reports which ones answered within 50 ms
#      (a dead gold cluster shows up as a missing 0x1e on the A6L: gold = logical cpu1-4).
#  Steps: 0 module init (+ DT property drop), 1 probe/clocks, 2 speed bin, 3 LMH read, 4 SAW, 5 (a6l_set_alt=1 only)
#  HMSS_GPLL0 -> 300 MHz, 6 cpufreq_register_driver; domains 20+/40+ unchanged.
rep('''static u32 a6l_rd(phys_addr_t pa)
{
	void __iomem *p = ioremap(pa & ~0xfffULL, 0x1000);
	u32 v;

	if (!p)
		return 0xdeadbeef;
	v = readl(p + (pa & 0xfff));
	iounmap(p);
	return v;
}''', r'''static struct { phys_addr_t pa; void __iomem *va; } a6l_maps[16];

static u32 a6l_rd(phys_addr_t pa)
{
	phys_addr_t page = pa & ~0xfffULL;
	int i;

	for (i = 0; i < ARRAY_SIZE(a6l_maps); i++) {
		if (!a6l_maps[i].va) {
			a6l_maps[i].va = ioremap(page, 0x1000);	/* kept mapped: the module never unloads */
			if (!a6l_maps[i].va)
				return 0xdeadbeef;
			a6l_maps[i].pa = page;
		}
		if (a6l_maps[i].pa == page)
			return readl(a6l_maps[i].va + (pa & 0xfff));
	}
	return 0xdeadbeef;
}

static DEFINE_PER_CPU(unsigned long, a6l_alive_stamp);
static call_single_data_t a6l_alive_csd[NR_CPUS];

static void a6l_alive_fn(void *info)
{
	this_cpu_write(a6l_alive_stamp, (unsigned long)info);
}

static void a6l_alive(const char *tag)
{
	static unsigned long gen;
	unsigned long want = 0, got = 0, busy = 0;
	int cpu;

	gen++;
	for_each_online_cpu(cpu) {
		want |= BIT(cpu);
		INIT_CSD(&a6l_alive_csd[cpu], a6l_alive_fn, (void *)gen);
		if (smp_call_function_single_async(cpu, &a6l_alive_csd[cpu]))
			busy |= BIT(cpu);
	}
	msleep(50);
	for_each_online_cpu(cpu)
		if (per_cpu(a6l_alive_stamp, cpu) == gen)
			got |= BIT(cpu);
	pr_emerg("A6L_ALIVE [%s] online=0x%lx answered=0x%lx%s%s (snapshot on cpu%d)\n", tag, want, got,
		 busy ? " csd-busy=0x" : "", busy ? "" : "", raw_smp_processor_id());
	if (busy)
		pr_emerg("A6L_ALIVE [%s] csd still busy from the previous round: 0x%lx\n", tag, busy);
}''')
rep('''static void a6l_snap(const char *tag)
{''', '''static void a6l_snap(const char *tag)
{
	a6l_alive(tag);''')
# S21: alternate clock, no enable, no rate requirement at probe
rep('''	/* A6L: keep the GPLL0 aux clock (LUT index 0 source and OSM core clock parent) enabled, like stock */
	clk = devm_clk_get_enabled(dev, "alternate");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	clk_div = soc_data->clk_hw_div ? soc_data->clk_hw_div : 1;
	cpu_hw_rate = clk_get_rate(clk) / clk_div;
	if (cpu_hw_rate != 300000000 || xo_rate != 19200000) {
		dev_err(dev, "A6L_OSM: unexpected clocks: alternate %lu Hz, xo %lu Hz\\n", cpu_hw_rate, xo_rate);
		return -EINVAL;
	}
''', '''	/* A6L rev 5: look the GPLL0-aux clock up only (no prepare/enable, no rate change at probe) */
	clk = devm_clk_get(dev, "alternate");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	a6l_alt_clk = clk;

	clk_div = soc_data->clk_hw_div ? soc_data->clk_hw_div : 1;
	cpu_hw_rate = clk_get_rate(clk) / clk_div;
	if (xo_rate != 19200000) {
		dev_err(dev, "A6L_OSM: unexpected xo %lu Hz\\n", xo_rate);
		return -EINVAL;
	}
''')
rep('''static void a6l_snap(const char *tag);
''', '''static void a6l_snap(const char *tag);
static struct clk *a6l_alt_clk;
static bool a6l_drop_assigned_clocks = true;
module_param(a6l_drop_assigned_clocks, bool, 0444);
MODULE_PARM_DESC(a6l_drop_assigned_clocks, "remove assigned-clocks from the cpufreq DT node before binding (default 1)");
static bool a6l_set_alt;
module_param(a6l_set_alt, bool, 0444);
MODULE_PARM_DESC(a6l_set_alt, "step 5: set HMSS_GPLL0 (gold boot clock source) to 300 MHz for LUT index 0 (default 0)");
''')
# step 5 / 6 renumbering + optional set_alt
rep('''	if (a6l_step(5, "probe: cpufreq_register_driver (policy init per cluster follows)"))
		return -EAGAIN;''', '''	if (a6l_set_alt && cpu_hw_rate != 300000000) {
		if (a6l_step(5, "probe: clk_set_rate(HMSS_GPLL0 = gold boot clock source, 300 MHz)"))
			return -EAGAIN;
		ret = clk_set_rate(a6l_alt_clk, 300000000);
		cpu_hw_rate = clk_get_rate(a6l_alt_clk);
		pr_emerg("A6L_STEP 5 done: rc=%d alternate now %lu Hz\\n", ret, cpu_hw_rate);
		a6l_snap("after HMSS_GPLL0 change");
	}
	if (a6l_step(6, "probe: cpufreq_register_driver (policy init per cluster follows)"))
		return -EAGAIN;''')
# osm_setup refuses unless index-0 source is 300 MHz
rep('''	/* S3: never reprogram a live OSM */''', '''	if (cpu_hw_rate != 300000000) {
		dev_err(cpu_dev, "A6L_OSM d%d: GPLL0-aux is %lu Hz (boot value), LUT index 0 needs 300 MHz: load with a6l_set_alt=1\\n",
			index, cpu_hw_rate);
		return -EINVAL;
	}

	/* S3: never reprogram a live OSM */''')
# S20 drop the DT property in module init
rep('''	if (a6l_step(0, "module init: registering the platform driver (DT assigned-clocks HMSS_GPLL0 -> 300 MHz follow, gold runs on it)"))
		return -EAGAIN;''', '''	if (a6l_step(0, a6l_drop_assigned_clocks ?
		     "module init: drop DT assigned-clocks, then register the platform driver (no clock change at bind)" :
		     "module init: registering the platform driver (DT assigned-clocks HMSS_GPLL0 -> 300 MHz apply at bind)"))
		return -EAGAIN;
	if (a6l_drop_assigned_clocks) {
		struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,sdm660-cpufreq-hw");
		static const char * const props[] = { "assigned-clocks", "assigned-clock-rates" };
		int i;

		for (i = 0; np && i < ARRAY_SIZE(props); i++) {
			struct property *pp = of_find_property(np, props[i], NULL);

			pr_emerg("A6L_STEP 0: %s %s: %d\\n", props[i], pp ? "removed" : "absent",
				 pp ? of_remove_property(np, pp) : 0);
		}
		of_node_put(np);
	}''')
# =====================================================================================================================
# rev 7 (7 Oct, after rev 6 STOP=6 froze with only proven reads): finer stepping + settle-with-liveness at the stop.
#  S24 exact-match stepping: a6l_stop_at=N stops at exactly marker N; every marker is always printed (skipped actions
#      say "skipped"), so a stop target can never be passed by accident. Probe order of markers:
#        0 module init | 13 DT assigned-clocks removed, before platform_driver_register | 11 probe entry, before
#        clk_get(xo) | 12 before devm_clk_get(alternate) | 1 clocks done | 2 speed-bin block | 7 before the nvmem
#        speed-bin read | 8 before dev_pm_opp_set_config(supported-hw) on the 8 CPUs | 9 after it | 3 LMH read |
#        4 SAW (skipped unless a6l_saw_init) | 5 HMSS_GPLL0 300 MHz (skipped unless a6l_set_alt) | 6 register cpufreq
#      then 20+/40+ per domain as before.
#  S25 a6l_settle_ms (default 6000): at the stop, stay in the module and log A6L_ALIVE every 500 ms for that long,
#      so a delayed death caused by an action BEFORE the stop is attributed to it (the stop itself does nothing).
#  S26 a6l_console (default 0): markers/snapshots/alive at KERN_INFO (dmesg -w and the synced file still get them)
#      instead of KERN_EMERG on the console (the console takes ~100 ms per emergency line on this phone);
#      a6l_console=1 restores pr_emerg.
assert s.count('pr_emerg(') == 15, s.count('pr_emerg(')
s = s.replace('pr_emerg(', 'a6l_log(')
rep('''static int a6l_step(int n, const char *what)
{
	a6l_log("A6L_STEP %d: %s%s\\n", n, what, (a6l_stop_at >= 0 && n >= a6l_stop_at) ? "  -> STOP (a6l_stop_at)" : "");
	if (n >= 3 && a6l_snapshots)
		a6l_snap(what);
	if (a6l_step_delay_ms)
		msleep(a6l_step_delay_ms);
	return (a6l_stop_at >= 0 && n >= a6l_stop_at) ? -EAGAIN : 0;
}''', r'''static void a6l_alive(const char *tag);

static int a6l_step(int n, const char *what)
{
	bool stop = a6l_stop_at >= 0 && n == a6l_stop_at;

	a6l_log("A6L_STEP %d: %s%s\n", n, what, stop ? "  -> STOP (a6l_stop_at)" : "");
	if (n >= 3 && n < 7 && a6l_snapshots)
		a6l_snap(what);
	if (n >= 20 && a6l_snapshots)
		a6l_snap(what);
	if (stop) {
		unsigned int t;

		for (t = 0; t < a6l_settle_ms; t += 500) {
			msleep(450);
			a6l_alive("settle after stop");
		}
		a6l_log("A6L_STEP %d: settle %u ms done, returning -EAGAIN\n", n, a6l_settle_ms);
		return -EAGAIN;
	}
	if (a6l_step_delay_ms)
		msleep(a6l_step_delay_ms);
	return 0;
}''')
rep('''static int a6l_stop_at = -1;''', r'''static bool a6l_console;
module_param(a6l_console, bool, 0444);
MODULE_PARM_DESC(a6l_console, "1 = markers at KERN_EMERG (console), 0 = KERN_INFO (default)");
#define a6l_log(fmt, ...) do { if (a6l_console) pr_emerg(fmt, ##__VA_ARGS__); else pr_info(fmt, ##__VA_ARGS__); } while (0)
static unsigned int a6l_settle_ms = 6000;
module_param(a6l_settle_ms, uint, 0444);
MODULE_PARM_DESC(a6l_settle_ms, "at the a6l_stop_at marker: stay and log liveness every 500 ms for this long (default 6000)");
static int a6l_stop_at = -1;''')
# alive: 50 ms wait -> keep; its forward declaration now exists above
# module init: marker 13 between the DT property drop and the driver registration
rep('''		of_node_put(np);
	}''', '''		of_node_put(np);
	}
	if (a6l_step(13, "module init: before platform_driver_register (driver core binds the device next)"))
		return -EAGAIN;''')
# probe: 11 / 12
rep('''	clk = clk_get(dev, "xo");''', '''	if (a6l_step(11, "probe entry: before clk_get(xo)"))
		return -EAGAIN;
	clk = clk_get(dev, "xo");''')
rep('''	clk = devm_clk_get(dev, "alternate");''', '''	if (a6l_step(12, "probe: before devm_clk_get(alternate) (lookup only)"))
		return -EAGAIN;
	clk = devm_clk_get(dev, "alternate");''')
# speed bin: 7 / 8 / 9
rep('''		ret = nvmem_cell_read_variable_le_u32(dev, "speedbin", &bin);''', '''		if (a6l_step(7, "probe: before nvmem speed-bin read (qfprom row 38)"))
			return -EAGAIN;
		ret = nvmem_cell_read_variable_le_u32(dev, "speedbin", &bin);''')
rep('''		for_each_possible_cpu(cpu) {
			struct device *cdev = get_cpu_device(cpu);
			u32 hw = BIT(bin);''', '''		if (a6l_step(8, "probe: before dev_pm_opp_set_config(supported-hw) on every CPU (OPP tables created)"))
			return -EAGAIN;
		for_each_possible_cpu(cpu) {
			struct device *cdev = get_cpu_device(cpu);
			u32 hw = BIT(bin);''')
rep('''		a6l_speed_bin = bin;
	}''', '''		a6l_speed_bin = bin;
		if (a6l_step(9, "probe: OPP supported-hw set on every CPU (no hardware access)"))
			return -EAGAIN;
	}''')
# 4 and 5 always marked
rep('''	if (a6l_saw_init) {
		if (a6l_step(4, "probe: L2 SAW AVS ctl/limit (stock msm_spm values)"))
			return -EAGAIN;
		a6l_saw_setup();
	}''', '''	if (a6l_step(4, a6l_saw_init ? "probe: L2 SAW AVS ctl/limit (stock msm_spm values)" : "probe: L2 SAW AVS init skipped (a6l_saw_init=0)"))
		return -EAGAIN;
	if (a6l_saw_init)
		a6l_saw_setup();''')
rep('''	if (a6l_set_alt && cpu_hw_rate != 300000000) {
		if (a6l_step(5, "probe: clk_set_rate(HMSS_GPLL0 = gold boot clock source, 300 MHz)"))
			return -EAGAIN;''', '''	if (a6l_step(5, (a6l_set_alt && cpu_hw_rate != 300000000) ?
		     "probe: clk_set_rate(HMSS_GPLL0 = gold boot clock source, 300 MHz)" : "probe: HMSS_GPLL0 change skipped"))
		return -EAGAIN;
	if (a6l_set_alt && cpu_hw_rate != 300000000) {''')
# =====================================================================================================================
# rev 8 (7 Oct, after rev 7: STOP<=9 all pass with 6 s settle, STOP=6 dies right after the step-3 marker's ALIVE):
#  S28 every register read goes through a6l_rd() with the diag's method: ioremap(phys page, 4K) + readl + iounmap,
#      hardcoded physical addresses only (no DT-derived base anywhere in step 3 or the snapshot). With a6l_rd_trace=1
#      (default) each read first logs "A6L_RD <phys> ..." and sleeps a6l_rd_delay_ms (default 400 > the 0.3 s sync
#      period of the follower), so a read that kills the SoC is the last line in the synced file.
#  S29 snapshot order: LMH cmd/cfg, APCS mux 0/1, OSM 0/1, CPRh 0/1, SAW 0/1 (same set as rev 6/7); only ONE snapshot
#      per load (the first step >= 3) to keep traced runs short.
#  S30 the step-3 LMH read uses a6l_rd(0x179d112c/0x179d1130) (the DT "apcs-common" base is 0x179d1000, identical,
#      but rev 8 removes the DT path from step 3 entirely); the 200 MHz write (osm_clk_setup=1) keeps the DT mapping.
#  S31 a6l_settle_ipi (default 1): 0 = settle at the stop WITHOUT liveness IPIs (plain msleep + a log line every
#      500 ms), to test whether the IPIs of the rev 7 settle loop kept the system alive after the OPP setup.
rep('''static struct { phys_addr_t pa; void __iomem *va; } a6l_maps[16];

static u32 a6l_rd(phys_addr_t pa)
{
	phys_addr_t page = pa & ~0xfffULL;
	int i;

	for (i = 0; i < ARRAY_SIZE(a6l_maps); i++) {
		if (!a6l_maps[i].va) {
			a6l_maps[i].va = ioremap(page, 0x1000);	/* kept mapped: the module never unloads */
			if (!a6l_maps[i].va)
				return 0xdeadbeef;
			a6l_maps[i].pa = page;
		}
		if (a6l_maps[i].pa == page)
			return readl(a6l_maps[i].va + (pa & 0xfff));
	}
	return 0xdeadbeef;
}''', r'''static bool a6l_rd_trace = true;
module_param(a6l_rd_trace, bool, 0444);
MODULE_PARM_DESC(a6l_rd_trace, "log every register read (physical address) before doing it (default 1)");
static unsigned int a6l_rd_delay_ms = 400;
module_param(a6l_rd_delay_ms, uint, 0444);
MODULE_PARM_DESC(a6l_rd_delay_ms, "sleep after each A6L_RD line before the read (default 400, > the 0.3 s log sync)");

/* diag method: map the 4K page, read, unmap; hardcoded physical address */
static u32 a6l_rd(phys_addr_t pa)
{
	void __iomem *p;
	u32 v;

	if (a6l_rd_trace) {
		a6l_log("A6L_RD about to read phys 0x%08llx (cpu%d)\n", (u64)pa, raw_smp_processor_id());
		if (a6l_rd_delay_ms)
			msleep(a6l_rd_delay_ms);
	}
	p = ioremap(pa & ~0xfffULL, 0x1000);
	if (!p)
		return 0xdeadbeef;
	v = readl(p + (pa & 0xfff));
	iounmap(p);
	if (a6l_rd_trace)
		a6l_log("A6L_RD phys 0x%08llx = 0x%08x\n", (u64)pa, v);
	return v;
}''')
i0 = s.index('static void a6l_snap(const char *tag)\n{\n\ta6l_alive(tag);')
i1 = s.index('\n}\n', i0) + 3
s = s[:i0] + r'''static void a6l_snap(const char *tag)
{
	static bool done;
	u32 lc, lf, m0, m1, o[6], c[8], w0, w1;

	a6l_alive(tag);
	if (done) {
		a6l_log("A6L_SNAP [%s] skipped (rev 8: one snapshot per load)\n", tag);
		return;
	}
	done = true;
	lc = a6l_rd(0x179d112c); lf = a6l_rd(0x179d1130);
	m0 = a6l_rd(0x17911054); m1 = a6l_rd(0x17811054);
	o[0] = a6l_rd(0x179c1004); o[1] = a6l_rd(0x179c1f10); o[2] = a6l_rd(0x179c1b04);
	o[3] = a6l_rd(0x179c3004); o[4] = a6l_rd(0x179c3f10); o[5] = a6l_rd(0x179c3b04);
	c[0] = a6l_rd(0x179c8004); c[1] = a6l_rd(0x179c8008); c[2] = a6l_rd(0x179cbaa0); c[3] = a6l_rd(0x179cbaa4);
	c[4] = a6l_rd(0x179c4004); c[5] = a6l_rd(0x179c4008); c[6] = a6l_rd(0x179c7aa0); c[7] = a6l_rd(0x179c7aa4);
	w0 = a6l_rd(0x17912c18); w1 = a6l_rd(0x17812c18);
	a6l_log("A6L_SNAP [%s] lmh cmd=%x cfg=%x | mux0 cfg=%x mux1 cfg=%x | osm0 en=%x ps=%x vote=%x | osm1 en=%x ps=%x vote=%x\n",
		tag, lc, lf, m0, m1, o[0], o[1], o[2], o[3], o[4], o[5]);
	a6l_log("A6L_SNAP [%s] cprh0 ctl=%x sts=%x hctl=%x hsts=%x | cprh1 ctl=%x sts=%x hctl=%x hsts=%x | saw0 pmic_sts=%x saw1 pmic_sts=%x\n",
		tag, c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7], w0, w1);
}
''' + s[i1:]
# step-3 LMH read through a6l_rd (hardcoded phys); write path unchanged
rep('''	cmd = readl(apcs + A6L_LMH_RCG_CMD);
	cfg = readl(apcs + A6L_LMH_RCG_CFG);
	dev_info(dev, "A6L_OSM: LMH/OSM rcg cmd=0x%x cfg=0x%x (200 MHz = cfg 0x%x)\\n", cmd, cfg,''', '''	cmd = a6l_rd(0x179d1000 + A6L_LMH_RCG_CMD);	/* rev 8: diag-identical access, hardcoded phys */
	cfg = a6l_rd(0x179d1000 + A6L_LMH_RCG_CFG);
	dev_info(dev, "A6L_OSM: LMH/OSM rcg cmd=0x%x cfg=0x%x (200 MHz = cfg 0x%x)\\n", cmd, cfg,''')
rep('''	void __iomem *apcs = a6l_map_byname("apcs-common");
	u32 cfg, cmd;
	int i;

	if (!apcs) {''', '''	void __iomem *apcs = osm_clk_setup ? a6l_map_byname("apcs-common") : (void __iomem *)1;	/* rev 8: DT map only for the write */
	u32 cfg, cmd;
	int i;

	if (!apcs) {''')
# settle without IPIs
rep('''		for (t = 0; t < a6l_settle_ms; t += 500) {
			msleep(450);
			a6l_alive("settle after stop");
		}''', '''		for (t = 0; t < a6l_settle_ms; t += 500) {
			if (a6l_settle_ipi) {
				msleep(450);
				a6l_alive("settle after stop");
			} else {
				msleep(500);
				a6l_log("A6L_SETTLE t=%u ms (no IPI)\\n", t + 500);
			}
		}''')
rep('''static int a6l_stop_at = -1;''', '''static int a6l_stop_at = -1;
static bool a6l_settle_ipi = true;
module_param(a6l_settle_ipi, bool, 0444);
MODULE_PARM_DESC(a6l_settle_ipi, "settle at the stop with liveness IPIs (1, default) or plain sleeps (0)");''')

# =====================================================================================================================
# rev 10 (7 Oct, rev 9 gold run: WARN core.c:2563 + "Could not attach to pm_domain: -16"):
#  S32 devm_pm_domain_attach_list() without PD_FLAG_REQUIRED_OPP. With that flag the 7.2 core calls
#      dev_pm_opp_set_config(cpu, {.required_dev}) AFTER the genpd attach; but the CPRh attach callback (a6l_cpr3)
#      populates the shared CPU OPP table (dev_pm_opp_of_add_table + per-corner voltages) inside that attach, and
#      dev_pm_opp_set_config() refuses a table that already has OPPs (WARN, -EBUSY). The required-dev link is only used
#      by dev_pm_opp_set_opp() to propagate required OPPs to the genpd, which this driver never calls (the OSM hardware
#      owns the CPRh corners; CPRh set_performance_state is a no-op). Keep PD_FLAG_DEV_LINK_ON (CPRh domain powered
#      while the CPU device is). The step-8 supported-hw config (set before any OPP exists) stays.
rep('''			.pd_flags = PD_FLAG_DEV_LINK_ON | PD_FLAG_REQUIRED_OPP,''', '''			.pd_flags = PD_FLAG_DEV_LINK_ON,	/* A6L rev 10: no PD_FLAG_REQUIRED_OPP, see S32 */''')

# =====================================================================================================================
# rev 11 (7 Oct, rev 10: -EBUSY again, from the genpd core itself): the 7.2 __genpd_dev_pm_attach() calls
#  genpd_set_required_opp_dev() -> dev_pm_opp_set_config(cpu, {.required_dev}) for a single PM domain right after
#  genpd_add_device() ran the CPRh attach_dev callback, which used to populate the CPU OPP table. a6l_cpr3 rev 11 only
#  records the device in attach_dev; S33: this driver calls the exported a6l_cpr3_cprh_setup(virtual dev) right after
#  devm_pm_domain_attach_list() returns (new marker 30 + 20*domain) to add the OPP table and program the CPRh.
rep('''		genpd_cpr_vdev = &pd_list->pd_devs[0];
		ret = 0;
	}

	if (IS_ERR_OR_NULL(*genpd_cpr_vdev))
		return dev_err_probe(dev, -EINVAL, "Got a NULL genpd vdev");
''', '''		genpd_cpr_vdev = &pd_list->pd_devs[0];
		ret = 0;
	}

	if (IS_ERR_OR_NULL(*genpd_cpr_vdev))
		return dev_err_probe(dev, -EINVAL, "Got a NULL genpd vdev");

	/* A6L rev 11 (S33): CPRh OPP table + corner programming after the genpd core linked the required dev */
	{
		int dom = data - qcom_cpufreq.data;

		if (a6l_step(30 + 20 * dom, "a6l_cpr3_cprh_setup: CPU OPP table + CPRh corners, LOOP_EN, OSM_ENABLED"))
			return -EAGAIN;
		ret = a6l_cpr3_cprh_setup(*genpd_cpr_vdev);
		if (ret)
			return dev_err_probe(dev, ret, "A6L_OSM: CPRh corner setup failed\\n");
	}
''')
rep('''static const char * const cprh_genpd_names[] = { "perf", NULL };
''', '''static const char * const cprh_genpd_names[] = { "perf", NULL };
int a6l_cpr3_cprh_setup(struct device *dev);	/* exported by a6l_cpr3.ko (rev 11) */
''')

# =====================================================================================================================
# rev 12 (7 Oct, rev 11 full load: both policies up, requests accepted, but the real clock stays at index 0 = 300 MHz
#  on both clusters for every request; ->get only echoed the request):
#  S34 self-test at the end of every policy init: request the highest enabled index, wait 5 ms, measure the real
#      clock on a CPU of that cluster (64-deep dependent-ADD chain, IRQs off, the a6l_cpuclk_diag method), read the
#      OSM status registers, then back to index 0. If the clock did not move, try in order, re-measuring after each:
#        (1) stop honouring LLM frequency+voltage votes (LLM_INTF_DCVS_DISABLE |= 0x3): the stock SDM660 kernel runs
#            the LMh DCVS driver (cpu nodes qcom,lmh-dcvs -> qcom,msm-hw-limits) which feeds the LLM limit inputs;
#            mainline has no LMh driver, so an LLM vote stuck at the floor would pin the OSM at index 0;
#        (2) disable core-count DCVS (SPM_CC_DCVS_DISABLE = 1).
#      The first change that makes the clock follow is kept (logged); a6l_selftest=0 disables the whole thing.
#  S35 ->get reports the truth: after a self-test that saw the clock follow, the requested index is reported;
#      if the clock never followed, ->get reports index 0's frequency (300 MHz) and a loud A6L_OSM STUCK line.
#  S36 no "invalid resource" error from the absent osm-acdN regions (looked up with platform_get_resource first).
rep('''	acd_base = devm_platform_ioremap_resource_byname(pdev, acd_resname);
	if (IS_ERR(acd_base)) {''', '''	acd_base = platform_get_resource_byname(pdev, IORESOURCE_MEM, acd_resname) ?
		   devm_platform_ioremap_resource_byname(pdev, acd_resname) : IOMEM_ERR_PTR(-ENODEV);	/* A6L S36 */
	if (IS_ERR(acd_base)) {''')
rep('''	data = policy->driver_data;

	if (data->throttle_irq >= 0)
		return qcom_lmh_get_throttle_freq(data) / HZ_PER_KHZ;

	return qcom_cpufreq_get_freq(cpu);''', '''	data = policy->driver_data;

	if (data->throttle_irq >= 0)
		return qcom_lmh_get_throttle_freq(data) / HZ_PER_KHZ;

	/* A6L S35: never report a frequency the hardware was not seen to reach */
	if (a6l_dom_stuck[data - qcom_cpufreq.data])
		return policy->freq_table[0].frequency;

	return qcom_cpufreq_get_freq(cpu);''')
rep('''static int qcom_cpufreq_hw_cpu_init(struct cpufreq_policy *policy)
{''', r'''/* ---- A6L rev 12 self-test (S34) ---- */
struct a6l_speed { u64 ns, adds; };

static void a6l_speed_fn(void *arg)
{
	struct a6l_speed *r = arg;
	u64 x = 0, i, t0, t1;
	unsigned long flags;

	local_irq_save(flags);
	t0 = ktime_get_ns();
	for (i = 0; i < 30000; i++)
		asm volatile(".rept 64\n\tadd %0, %0, #1\n\t.endr" : "+r"(x));
	t1 = ktime_get_ns();
	local_irq_restore(flags);
	r->ns = t1 - t0;
	r->adds = x;
}

static unsigned long a6l_measure_mhz(int cpu)
{
	struct a6l_speed r = { 0, 0 };

	if (smp_call_function_single(cpu, a6l_speed_fn, &r, 1) || !r.ns)
		return 0;
	return (unsigned long)div64_u64(r.adds * 1000, r.ns);
}

static int a6l_selftest = 1;
static bool a6l_selftest_saw;
module_param(a6l_selftest_saw, bool, 0444);
MODULE_PARM_DESC(a6l_selftest_saw, "self-test step 3: program the L2 SAW AVS ctl/limit like stock if still stuck (default 0)");
module_param(a6l_selftest, int, 0444);
MODULE_PARM_DESC(a6l_selftest, "after each policy init: request the top index and measure the real clock (default 1)");

static bool a6l_selftest_try(struct qcom_cpufreq_data *data, int cpu, unsigned int top, unsigned int top_khz,
			     const char *what)
{
	const struct qcom_cpufreq_soc_data *sd = qcom_cpufreq.soc_data;
	unsigned long lo, hi;
	int dom = data - qcom_cpufreq.data;

	writel(0, data->base + sd->reg_perf_state);
	usleep_range(5000, 6000);
	lo = a6l_measure_mhz(cpu);
	writel(top, data->base + sd->reg_perf_state);
	usleep_range(5000, 6000);
	hi = a6l_measure_mhz(cpu);
	a6l_log("A6L_SELFTEST d%d [%s] cpu%d: index 0 -> ~%lu MHz, index %u (%u kHz) -> ~%lu MHz | ps=%x vote=%x pstate_status=%x llm_dis=%x cc_dis=%x\n",
		dom, what, cpu, lo, top, top_khz, hi,
		readl(data->base + sd->reg_perf_state), readl(data->base + sd->reg_current_vote),
		readl(data->base + 0xc00), readl(data->base + sd->setup_regs.reg_llm_intf_dcvs_dis),
		readl(data->base + sd->setup_regs.reg_spm_cc_dcvs_dis));
	{
		static const phys_addr_t cprh_sts[2] = { 0x179cbaa4, 0x179c7aa4 }, saw_sts[2] = { 0x17912c18, 0x17812c18 };

		a6l_log("A6L_SELFTEST d%d [%s] at top index: cprh_status=%x saw_pmic_sts=%x\n", dom, what,
			a6l_rd(cprh_sts[dom]), a6l_rd(saw_sts[dom]));
	}
	writel(0, data->base + sd->reg_perf_state);
	/* followed = at least 2/3 of the requested clock (the ADD chain is ~1 add/cycle on both Kryo 260 clusters) */
	return hi * 1000 >= (unsigned long)top_khz * 2 / 3;
}

static void a6l_selftest_run(struct cpufreq_policy *policy, int dom)
{
	struct qcom_cpufreq_data *data = policy->driver_data;
	const struct qcom_cpufreq_soc_setup_data *sr = &qcom_cpufreq.soc_data->setup_regs;
	struct cpufreq_frequency_table *pos;
	unsigned int top = 0, top_khz = 0;
	int cpu = cpumask_first(policy->cpus);

	cpufreq_for_each_valid_entry(pos, policy->freq_table)
		if (pos->frequency > top_khz) {
			top_khz = pos->frequency;
			top = pos - policy->freq_table;
		}
	if (!top) {
		a6l_log("A6L_SELFTEST d%d: only index 0 enabled (cap): nothing to test\n", dom);
		return;
	}
	if (a6l_selftest_try(data, cpu, top, top_khz, "as programmed"))
		goto ok;
	writel(readl(data->base + sr->reg_llm_intf_dcvs_dis) | 0x3, data->base + sr->reg_llm_intf_dcvs_dis);
	if (a6l_selftest_try(data, cpu, top, top_khz, "LLM freq+volt votes ignored"))
		goto ok;
	writel(1, data->base + sr->reg_spm_cc_dcvs_dis);
	if (a6l_selftest_try(data, cpu, top, top_khz, "LLM ignored + core-count DCVS off"))
		goto ok;
	if (a6l_selftest_saw) {
		a6l_saw_setup();
		if (a6l_selftest_try(data, cpu, top, top_khz, "+ L2 SAW AVS init (stock msm_spm values)"))
			goto ok;
	}
	a6l_dom_stuck[dom] = true;
	a6l_log("A6L_OSM d%d STUCK: the clock does not follow perf-state requests; scaling_cur_freq will report index 0\n", dom);
	return;
ok:
	a6l_dom_stuck[dom] = false;
	a6l_log("A6L_SELFTEST d%d: PASS, the clock follows the requested index\n", dom);
}

static int qcom_cpufreq_hw_cpu_init(struct cpufreq_policy *policy)
{''')
rep('''	return qcom_cpufreq_hw_lmh_init(policy, index);''', '''	if (a6l_selftest)
		a6l_selftest_run(policy, index);

	return qcom_cpufreq_hw_lmh_init(policy, index);''')
rep('''static int a6l_stop_at = -1;''', '''static bool a6l_dom_stuck[2];
static int a6l_stop_at = -1;''')

# =====================================================================================================================
# rev 13 (7 Oct, rev 12: both domains STUCK at index 0 with LLM/CC changes; at the top request the CPRh status low byte
#  equals each domain's APM crossover VC (d0 0x..08 with 8 entries, d1 0x..07 with 7 entries), SAW PMIC_STS stays 0):
#  S37 index ladder before the top-index test: request every enabled index in ascending order (5 ms each), measure the
#      real clock, read CPRh status (0x3aa4 of that domain's controller) and SAW PMIC_STS, and stop at the first index
#      that does not take effect. Separates: PLL/source path (index 1 already fails), MEM-ACC level change (fails at
#      the first spare=2 index), APM crossing (fails at the first index >= the APM threshold VC).
#  The LLM/CC cascade of rev 12 stays after the ladder (harmless); a6l_selftest_saw (SELFTESTSAW=1) still adds the
#  stock SAW AVS values as the last attempt; a6l_saw_init (SAW=1) still applies them before any OSM programming.
rep('''static void a6l_selftest_run(struct cpufreq_policy *policy, int dom)
{''', r'''static void a6l_selftest_ladder(struct cpufreq_policy *policy, int dom)
{
	static const phys_addr_t cprh_sts[2] = { 0x179cbaa4, 0x179c7aa4 }, saw_sts[2] = { 0x17912c18, 0x17812c18 };
	struct qcom_cpufreq_data *data = policy->driver_data;
	const struct qcom_cpufreq_soc_data *sd = qcom_cpufreq.soc_data;
	struct cpufreq_frequency_table *pos;
	int cpu = cpumask_first(policy->cpus);

	writel(0, data->base + sd->reg_perf_state);
	usleep_range(5000, 6000);
	a6l_log("A6L_LADDER d%d idx 0 (%u kHz): ~%lu MHz cprh_status=%x saw_pmic_sts=%x\n", dom,
		policy->freq_table[0].frequency, a6l_measure_mhz(cpu), a6l_rd(cprh_sts[dom]), a6l_rd(saw_sts[dom]));
	cpufreq_for_each_valid_entry(pos, policy->freq_table) {
		unsigned int i = pos - policy->freq_table;
		unsigned long mhz;

		if (!i)
			continue;
		writel(i, data->base + sd->reg_perf_state);
		usleep_range(5000, 6000);
		mhz = a6l_measure_mhz(cpu);
		{
			u32 cs = a6l_rd(cprh_sts[dom]);

			/* stock cpr3-regulator.h: CPRH_STATUS corner [5:0], last voltage [17:6] (mV with saw-use-unit-mV) */
			a6l_log("A6L_LADDER d%d idx %u (%u kHz): ~%lu MHz cprh_status=%x (corner %u, last %u mV) saw_pmic_sts=%x\n",
				dom, i, pos->frequency, mhz, cs, cs & 0x3f, (cs >> 6) & 0xfff, a6l_rd(saw_sts[dom]));
		}
		if (mhz * 1000 < (unsigned long)pos->frequency * 2 / 3) {
			a6l_log("A6L_LADDER d%d: first index NOT taking effect: %u (%u kHz)\n", dom, i, pos->frequency);
			break;
		}
	}
	writel(0, data->base + sd->reg_perf_state);
	usleep_range(5000, 6000);
	a6l_log("A6L_LADDER d%d back to idx 0: ~%lu MHz cprh_status=%x\n", dom, a6l_measure_mhz(cpu), a6l_rd(cprh_sts[dom]));
}

static void a6l_selftest_run(struct cpufreq_policy *policy, int dom)
{''')
rep('''	if (!top) {
		a6l_log("A6L_SELFTEST d%d: only index 0 enabled (cap): nothing to test\\n", dom);
		return;
	}''', '''	if (!top) {
		a6l_log("A6L_SELFTEST d%d: only index 0 enabled (cap): nothing to test\\n", dom);
		return;
	}
	a6l_selftest_ladder(policy, dom);''')

# S27: a stopped/failed probe unloads the module again, so several STOP runs fit in one boot (no reboot per marker)
rep('''	return platform_driver_register(&qcom_cpufreq_hw_driver);
}''', '''	{
		int r = platform_driver_register(&qcom_cpufreq_hw_driver);

		if (r)
			return r;
		if (!a6l_probed_ok) {
			a6l_log("A6L_STEP module init: device not bound (stopped or failed probe): unregistering, module unloads\\n");
			platform_driver_unregister(&qcom_cpufreq_hw_driver);
			return -EAGAIN;
		}
		return 0;
	}
}''')
rep('''	ret = cpufreq_register_driver(&cpufreq_qcom_hw_driver);''', '''	ret = cpufreq_register_driver(&cpufreq_qcom_hw_driver);
	if (!ret)
		a6l_probed_ok = true;''')
rep('''static unsigned int a6l_settle_ms = 6000;''', '''static bool a6l_probed_ok;
static unsigned int a6l_settle_ms = 6000;''')
# ---- review 20 Nov 2026
#  S38 LUT row 0 (300 MHz on GPLL0, the OSM's low-power/idle and pre-enable source) is not a governor frequency: stock
#      only selects it before the OSM is enabled and the stock post_boot sets scaling_min_freq 633600 / 1113600 (= row 1
#      of each cluster). Row 0 is marked CPUFREQ_ENTRY_INVALID (its OPP disabled) so schedutil, userspace and thermal
#      never request it; the S11 cap now always keeps row 1. Its real rate is kept in a6l_row0_khz so ->get still
#      reports 300 MHz when the hardware sits at index 0 (boot, self-test, S35 STUCK); the core's initial frequency
#      check then moves the policy to row 1. policy->transition_delay_us = 1000 us set explicitly (schedutil rate
#      limit; the same value the 7.2 core falls back to without transition_latency, so no behaviour change from the
#      installed module, but it no longer depends on the core default).
rep('''	bool per_core_dcvs;
};''', '''	bool per_core_dcvs;
	unsigned int a6l_row0_khz;	/* S38: LUT row 0 rate (not in the governor table) */
};''')
rep('''	/* A6L: software cap (S11). Index 0 (300 MHz, GPLL0) is always kept. */
	{
		int dom = drv_data - qcom_cpufreq.data;
		unsigned int cap = dom == 0 ? max_pwr_khz : max_perf_khz;
		unsigned int j, nvalid = 0;
''', '''	/* A6L: software cap (S11). Index 1 (lowest governor frequency, S38) is always kept. */
	{
		int dom = drv_data - qcom_cpufreq.data;
		unsigned int cap = dom == 0 ? max_pwr_khz : max_perf_khz;
		unsigned int j, nvalid = 0;

		/* S38: row 0 (300 MHz GPLL0, idle/pre-enable source) is not offered to the governor */
		drv_data->a6l_row0_khz = table[0].frequency;
		if (table[0].frequency != CPUFREQ_ENTRY_INVALID && table[0].frequency != CPUFREQ_TABLE_END) {
			dev_info(cpu_dev, "A6L_OSM d%d: index 0 = %u kHz kept out of the governor table (stock minimum = index 1)\\n",
				 dom, table[0].frequency);
			dev_pm_opp_disable(cpu_dev, (unsigned long)table[0].frequency * 1000);
			table[0].frequency = CPUFREQ_ENTRY_INVALID;
			table[0].flags = 0;
		}
''')
rep('''			if (j > 0 && table[j].frequency > cap) {''', '''			if (j > 1 && table[j].frequency > cap) {''')
rep('''	index = min(index, LUT_MAX_ENTRIES - 1);

	return policy->freq_table[index].frequency;''', '''	index = min(index, LUT_MAX_ENTRIES - 1);

	/* S38: row 0 is not in the governor table; report its real rate */
	if (!index)
		return data->a6l_row0_khz;

	return policy->freq_table[index].frequency;''')
rep('''	if (a6l_dom_stuck[data - qcom_cpufreq.data])
		return policy->freq_table[0].frequency;''', '''	if (a6l_dom_stuck[data - qcom_cpufreq.data])
		return data->a6l_row0_khz;	/* S38 */''')
rep('''		policy->freq_table[0].frequency, a6l_measure_mhz(cpu), a6l_rd(cprh_sts[dom]), a6l_rd(saw_sts[dom]));''',
    '''		data->a6l_row0_khz, a6l_measure_mhz(cpu), a6l_rd(cprh_sts[dom]), a6l_rd(saw_sts[dom]));''')
rep('''	policy->dvfs_possible_from_any_cpu = true;
''', '''	policy->dvfs_possible_from_any_cpu = true;
	policy->transition_delay_us = 1000;	/* S38 */
''')
(A / 'osm/a6l-cpufreq-osm.c').write_text(s)
print('A6L_PATCH_OSM OK')
