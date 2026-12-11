// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2018, The Linux Foundation. All rights reserved.
 *
 * OSM hardware initial programming
 * Copyright (C) 2020, AngeloGioacchino Del Regno
 *                     <angelogioacchino.delregno@somainline.org>
 */

#include <linux/bitfield.h>
#include <linux/clk-provider.h>
#include <linux/cpufreq.h>
#include <linux/delay.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/init.h>
#include <linux/interconnect.h>
#include <linux/iopoll.h>
#include <linux/interrupt.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/nvmem-consumer.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>
#include <linux/pm_opp.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/units.h>
#include "cpr.h"

#define LUT_MAX_ENTRIES			40U
#define LUT_SRC_845			GENMASK(31, 30)
#define LUT_SRC_8998			GENMASK(27, 26)
#define LUT_PLL_DIV			GENMASK(25, 24)
#define LUT_L_VAL			GENMASK(7, 0)
#define LUT_CORE_COUNT			GENMASK(18, 16)
#define LUT_VOLT_VC			GENMASK(21, 16)
#define LUT_VOLT			GENMASK(11, 0)
#define LUT_TURBO_IND			1
#define OSM_BOOT_TIME_US		5

#define GT_IRQ_STATUS			BIT(2)

#define MAX_FREQ_DOMAINS		4

#define CYCLE_COUNTER_CLK_RATIO		GENMASK(5, 1)
#define OSM_XO_RATIO_VAL		(10 - 1)
#define CYCLE_COUNTER_USE_XO_EDGE	BIT(8)

/* FSM Boost Control */
#define CC_BOOST_EN			BIT(0)
#define PS_BOOST_EN			BIT(1)
#define DCVS_BOOST_EN			BIT(2)
#define BOOST_TIMER_REG_HI		GENMASK(31, 16)
#define BOOST_TIMER_REG_LO		GENMASK(15, 0)

#define PLL_WAIT_LOCK_TIME_NS		2000
#define SAFE_FREQ_WAIT_NS		1000
#define DEXT_DECREMENT_WAIT_NS		200

#define BOOST_SYNC_DELAY		5

#define HYSTERESIS_UP_MASK		GENMASK(31, 16)
#define HYSTERESIS_DN_MASK		GENMASK(15, 0)
#define HYSTERESIS_CC_NS		200
#define HYSTERESIS_LLM_NS		65535

/* FSM Droop Control */
#define PC_RET_EXIT_DROOP_EN		BIT(3)
#define WFX_DROOP_EN			BIT(4)
#define DCVS_DROOP_EN			BIT(5)
#define DROOP_TIMER1			GENMASK(31, 16)
#define DROOP_TIMER0			GENMASK(15, 0)
#define DROOP_CTRL_VAL			(BIT(3) | BIT(17) | BIT(31))
#define DROOP_TIMER_NS			100
#define DROOP_WAIT_RELEASE_TIMER_NS	50
#define DROOP_RELEASE_TIMER_NS		1

/* PLL Override Control */
#define PLL_OVERRIDE_DROOP_EN		BIT(0)

/* Sequencer */
#define SEQUENCER_REG(base, n)		(base + (n * 4))
#define SEQ_APM_THRESH_VC		15
#define SEQ_APM_THRESH_PREVC		31
#define SEQ_MEM_ACC_LVAL		32
#define SEQ_MEM_ACC_0			55
#define SEQ_APM_CROSSOVER_VC		72
#define SEQ_APM_PARAM			76
#define SEQ_MEM_ACC_CROSSOVER_VC	88
#define SEQ_MEM_ACC_MAX_LEVELS		4
#define SEQ_MEMACC_REG(base, n)		SEQUENCER_REG(base, SEQ_MEM_ACC_0 + n)

/* ACD */
#define ACD_WRITE_CTL_UPDATE_EN		BIT(0)
#define ACD_WRITE_CTL_SELECT_SHIFT	1

/**
 * struct qcom_cpufreq_soc_setup_data - Register offsets for OSM setup
 *
 * @reg_osm_sequencer:      OSM Sequencer (used to get physical address)
 * @reg_override:           Override parameters
 * @reg_spare:              Spare parameters (MEMACC-to-VC)
 * @reg_cc_zero_behav:      Virtual Corner for cluster power collapse
 * @reg_spm_cc_hyst:        DCVS-CC Wait time for frequency inc/decrement
 * @reg_spm_cc_dcvs_dis:    DCVS-CC en/disable control
 * @reg_spm_core_ret_map:   Treat cores in retention as active/inactive
 * @reg_llm_freq_vote_hyst: DCVS-LLM Wait time for frequency inc/decrement
 * @reg_llm_volt_vote_hyst: DCVS-LLM Wait time for voltage inc/decrement
 * @reg_llm_intf_dcvs_dis:  DCVS-LLM en/disable control
 * @reg_seq1:               Sequencer extra register
 * @reg_pdn_fsm_ctrl:       Boost and Droop FSMs en/disable control
 * @reg_cc_boost_timer:     CC-Boost FSM wait first timer register
 * @reg_dcvs_boost_timer:   DCVS-Boost FSM wait first timer register
 * @reg_ps_boost_timer:     PS-Boost FSM wait first timer register
 * @boost_timer_reg_len:    Length of boost timer registers
 * @reg_boost_sync_delay:   PLL signal timing control for Boost
 * @reg_droop_ctrl:         Droop control value
 * @reg_droop_release_ctrl: Wait for Droop release
 * @reg_droop_unstall_ctrl: Wait for Droop unstall
 * @reg_droop_wait_release_ctrl: Time to wait for state release
 * @reg_droop_timer_ctrl:   Droop timer
 * @reg_droop_sync_delay:   PLL signal timing control for Droop
 * @reg_pll_override:       PLL Droop Override en/disable control
 * @reg_cycle_counter:      OSM CPU cycle counter
 *
 * This structure holds the register offsets that are used to set-up
 * the Operating State Manager (OSM) parameters, when it is not (or
 * not entirely) configured from the bootloader and TrustZone.
 *
 * Acronyms used in this documentation:
 * CC = Core Count
 * PS = Power-Save
 * VC = Virtual Corner
 * LLM = Limits Load Management
 * DCVS = Dynamic Clock and Voltage Scaling
 */
struct qcom_cpufreq_soc_setup_data {
	/* OSM phys register offsets */
	u16 reg_osm_sequencer;

	/* Frequency domain register offsets */
	u16 reg_override;
	u16 reg_spare;
	u16 reg_cc_zero_behav;
	u16 reg_spm_cc_hyst;
	u16 reg_spm_cc_dcvs_dis;
	u16 reg_spm_core_ret_map;
	u16 reg_llm_freq_vote_hyst;
	u16 reg_llm_volt_vote_hyst;
	u16 reg_llm_intf_dcvs_dis;
	u16 reg_seq1;
	u16 reg_pdn_fsm_ctrl;
	u16 reg_cc_boost_timer;
	u16 reg_dcvs_boost_timer;
	u16 reg_ps_boost_timer;
	u16 boost_timer_reg_len;
	u16 reg_boost_sync_delay;
	u16 reg_droop_ctrl;
	u16 reg_droop_release_ctrl;
	u16 reg_droop_unstall_ctrl;
	u16 reg_droop_wait_release_ctrl;
	u16 reg_droop_timer_ctrl;
	u16 reg_droop_sync_delay;
	u16 reg_pll_override;
	u16 reg_cycle_counter;
};

/**
 * struct qcom_cpufreq_soc_acd_data - Adaptive Clock Distribution data
 *
 * @tl_delay_reg:      Tunable-Length Delay (TLD) register offset
 * @acd_ctrl_reg:      Control Register (CR) register offset
 * @softstart_reg:     Soft Start Control Register (SSCR) register offset
 * @ext_intf_reg:      External interface configuration register offset
 * @auto_xfer_reg:     Auto Register-Transfer register offset
 * @auto_xfer_cfg_reg: Auto Register-Transfer Configuration reg offset
 * @auto_xfer_ctl_reg: Auto Register-Transfer Control register offset
 * @auto_xfer_sts_reg: Auto Register-Transfer Status register offset
 * @dcvs_sw_reg:       Software DCVS register offset
 * @gfmux_cfg_reg:     Glitch-Free MUX configuration register offset
 * @write_ctl_reg:     Write Control register
 * @write_sts_reg:     Write Status register
 * @tl_delay_val:      Tunable-Length Delay (TLD) value
 * @acd_ctrl_val:      Control Register (CR) value
 * @softstart_val:     Soft Start Control Register (SSCR) value
 * @ext_intf0_val:     Initial external interface configuration value
 * @ext_intf1_val:     Final external interface configuration value
 * @auto_xfer_val:     Auto-register Transfer Control value
 *
 * This structure holds the register offsets (from the ACD iospace base)
 * and the parameters that are required to configure the OSM to
 * initialize the Adaptive Clock Distribution (ACD) system.
 */
struct qcom_cpufreq_soc_acd_data {
	u8 tl_delay_reg;
	u8 acd_ctrl_reg;
	u8 softstart_reg;
	u8 ext_intf_reg;
	u8 auto_xfer_reg;
	u8 auto_xfer_cfg_reg;
	u8 auto_xfer_ctl_reg;
	u8 auto_xfer_sts_reg;
	u8 dcvs_sw_reg;
	u8 gfmux_cfg_reg;
	u8 write_ctl_reg;
	u8 write_sts_reg;
	u32 tl_delay_val;
	u32 acd_ctrl_val;
	u32 softstart_val;
	u32 ext_intf0_val;
	u32 ext_intf1_val;
	u32 auto_xfer_val;
};

/**
 * struct qcom_cpufreq_hw_params - Operating State Manager (OSM) Parameters
 *
 * @volt_lut_val: Value composed of: virtual corner (vc) and voltage in mV.
 * @freq_lut_val: Value composed of: core count, clock source and output
 *                frequency in MHz.
 * @override_val: PLL parameters that the OSM uses to override the previous
 *                setting coming from the bootloader, or when uninitialized.
 * @spare_val:    Spare register, used by both this driver and the OSM HW
 *                to identify MEM-ACC levels in relation to virtual corners.
 *
 * This structure holds the parameters to write to the OSM registers for
 * one "Virtual Corner" (VC), or one Performance State (p-state).
 */
struct qcom_cpufreq_hw_params {
	u32 volt_lut_val;
	u32 freq_lut_val;
	u32 override_val;
	u32 spare_val;
};

/**
 * struct qcom_cpufreq_soc_data - SoC specific register offsets of the OSM
 *
 * @num_freq_domains:      Number of frequency domains
 * @reg_enable:            OSM enable status
 * @reg_index:             Index of the Virtual Corner
 * @reg_freq_lut:          Frequency Lookup Table
 * @reg_freq_lut_src_mask: Frequency Lookup Table clock-source mask
 * @reg_volt_lut:          Voltage Lookup Table
 * @reg_perf_state:        Performance State request register
 * @lut_row_size:          Lookup Table row size
 * @clk_hw_div:            Divider for "alternate" OSM clock-source
 * @uses_tz:               OSM already set-up and protected by TrustZone
 * @setup_regs:            Register offsets for OSM setup
 */

struct qcom_cpufreq_soc_data {
	u8 num_freq_domains;
	u32 reg_enable;
	u32 reg_index;
	u32 reg_domain_state;
	u32 reg_dcvs_ctrl;
	u32 reg_freq_lut;
	u32 reg_freq_lut_src_mask;
	u32 reg_volt_lut;
	u32 reg_intr_clr;
	u32 reg_current_vote;
	u32 reg_perf_state;
	u8 lut_row_size;
	u8 clk_hw_div;
	bool uses_tz;
	const struct qcom_cpufreq_soc_setup_data setup_regs;
	const struct qcom_cpufreq_soc_acd_data acd_data;
};

struct qcom_cpufreq_data {
	void __iomem *base;

	/*
	 * Mutex to synchronize between de-init sequence and re-starting LMh
	 * polling/interrupts
	 */
	struct mutex throttle_lock;
	int throttle_irq;
	char irq_name[15];
	bool cancel_throttle;
	struct delayed_work throttle_work;
	struct cpufreq_policy *policy;
	struct clk_hw cpu_clk;

	bool per_core_dcvs;
	unsigned int a6l_row0_khz;	/* S38: LUT row 0 rate (not in the governor table) */
};

static struct {
	struct qcom_cpufreq_data *data;
	const struct qcom_cpufreq_soc_data *soc_data;
} qcom_cpufreq;

static const char * const cprh_genpd_names[] = { "perf", NULL };
int a6l_cpr3_cprh_setup(struct device *dev);	/* exported by a6l_cpr3.ko (rev 11) */

/* ---- A6L rev 3 instrumentation (S15-S19) ---- */
static bool a6l_console;
module_param(a6l_console, bool, 0444);
MODULE_PARM_DESC(a6l_console, "1 = markers at KERN_EMERG (console), 0 = KERN_INFO (default)");
#define a6l_log(fmt, ...) do { if (a6l_console) pr_emerg(fmt, ##__VA_ARGS__); else pr_info(fmt, ##__VA_ARGS__); } while (0)
static bool a6l_probed_ok;
static unsigned int a6l_settle_ms = 6000;
module_param(a6l_settle_ms, uint, 0444);
MODULE_PARM_DESC(a6l_settle_ms, "at the a6l_stop_at marker: stay and log liveness every 500 ms for this long (default 6000)");
static bool a6l_dom_stuck[2];
static int a6l_stop_at = -1;
static bool a6l_settle_ipi = true;
module_param(a6l_settle_ipi, bool, 0444);
MODULE_PARM_DESC(a6l_settle_ipi, "settle at the stop with liveness IPIs (1, default) or plain sleeps (0)");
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
static struct clk *a6l_alt_clk;
static bool a6l_drop_assigned_clocks = true;
module_param(a6l_drop_assigned_clocks, bool, 0444);
MODULE_PARM_DESC(a6l_drop_assigned_clocks, "remove assigned-clocks from the cpufreq DT node before binding (default 1)");
static bool a6l_set_alt;
module_param(a6l_set_alt, bool, 0444);
MODULE_PARM_DESC(a6l_set_alt, "step 5: set HMSS_GPLL0 (gold boot clock source) to 300 MHz for LUT index 0 (default 0)");

static void a6l_alive(const char *tag);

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
			if (a6l_settle_ipi) {
				msleep(450);
				a6l_alive("settle after stop");
			} else {
				msleep(500);
				a6l_log("A6L_SETTLE t=%u ms (no IPI)\n", t + 500);
			}
		}
		a6l_log("A6L_STEP %d: settle %u ms done, returning -EAGAIN\n", n, a6l_settle_ms);
		return -EAGAIN;
	}
	if (a6l_step_delay_ms)
		msleep(a6l_step_delay_ms);
	return 0;
}

static bool a6l_rd_trace = true;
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
	a6l_log("A6L_ALIVE [%s] online=0x%lx answered=0x%lx%s%s (snapshot on cpu%d)\n", tag, want, got,
		 busy ? " csd-busy=0x" : "", busy ? "" : "", raw_smp_processor_id());
	if (busy)
		a6l_log("A6L_ALIVE [%s] csd still busy from the previous round: 0x%lx\n", tag, busy);
}

static void a6l_snap(const char *tag)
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

/* S18: stock msm_spm L2 SAW (SAW2 v4.1) AVS setup, values from the stock DT */
static void a6l_saw_setup(void)
{
	static const phys_addr_t saw[2] = { 0x17912000, 0x17812000 };
	int c;

	for (c = 0; c < 2; c++) {
		void __iomem *p = ioremap(saw[c], 0x1000);

		if (!p)
			continue;
		a6l_log("A6L_SAW%d before: avs_ctl=%x avs_limit=%x pmic_sts=%x\n", c,
			 readl(p + 0x904), readl(p + 0x908), readl(p + 0xc18));
		writel(0x4580458, p + 0x908);		/* qcom,saw2-avs-limit */
		writel(0x1010031, p + 0x904);		/* qcom,saw2-avs-ctl */
		mb();
		a6l_log("A6L_SAW%d after: avs_ctl=%x avs_limit=%x pmic_sts=%x\n", c,
			 readl(p + 0x904), readl(p + 0x908), readl(p + 0xc18));
		iounmap(p);
	}
}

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
static unsigned long cpu_hw_rate, xo_rate;
static bool icc_scaling_enabled;

/**
 * qcom_cpufreq_set_bw() - Set interconnect bandwidth
 * @policy:   CPUFreq policy structure
 * @freq_khz: CPU Frequency in KHz
 *
 * Returns: Zero for success, otherwise negative value on errors
 */
/* A6L: unused while the OSM hardware owns the CPRh corners (a dev_pm_opp_set_opp() here would also vote required-opps) */
static int __maybe_unused qcom_cpufreq_set_bw(struct cpufreq_policy *policy,
					      unsigned long freq_khz)
{
	unsigned long freq_hz = freq_khz * 1000;
	struct dev_pm_opp *opp;
	struct device *dev;
	int ret;

	dev = get_cpu_device(policy->cpu);
	if (!dev)
		return -ENODEV;

	opp = dev_pm_opp_find_freq_exact(dev, freq_hz, true);
	if (IS_ERR(opp))
		return PTR_ERR(opp);

	ret = dev_pm_opp_set_opp(dev, opp);
	dev_pm_opp_put(opp);
	return ret;
}

/**
 * qcom_cpufreq_update_opp() - Update CPU OPP tables
 * @policy:   CPUFreq policy structure
 * @freq_khz: CPU Frequency for OPP entry in KHz
 * @volt:     CPU Voltage for OPP entry in microvolts
 *
 * The CPU frequencies and voltages are being read from the Operating
 * State Manager (OSM) and the related OPPs, read from DT, need to be
 * updated to reflect what the hardware will set for each p-state.
 * If there is no OPP table specified in DT, then this function will
 * add dynamic ones.
 *
 * Returns: Zero for success, otherwise negative value on errors
 */
static int qcom_cpufreq_update_opp(struct device *cpu_dev,
				   unsigned long freq_khz,
				   unsigned long volt)
{
	unsigned long freq_hz = freq_khz * 1000;
	int ret;

	/* Skip voltage update if the opp table is not available */
	if (!icc_scaling_enabled)
		return dev_pm_opp_add(cpu_dev, freq_hz, volt);

	ret = dev_pm_opp_adjust_voltage(cpu_dev, freq_hz, volt, volt, volt);
	if (ret) {
		dev_err(cpu_dev, "Voltage update failed freq=%ld\n", freq_khz);
		return ret;
	}

	return dev_pm_opp_enable(cpu_dev, freq_hz);
}

/**
 * qcom_cpufreq_hw_target_index() - Set frequency/voltage
 * @policy:   CPUFreq policy structure
 * @index:    Performance state index to be set
 *
 * This function sends a request to the Operating State Manager
 * to set a Performance State index, so, to set frequency and
 * voltage for the target CPU/cluster.
 *
 * Returns: Always zero
 */
static int qcom_cpufreq_hw_target_index(struct cpufreq_policy *policy,
					unsigned int index)
{
	struct qcom_cpufreq_data *data = policy->driver_data;
	const struct qcom_cpufreq_soc_data *soc_data = qcom_cpufreq.soc_data;
	unsigned int i;

	if (a6l_trace_switches > 0) {
		a6l_trace_switches--;
		a6l_log("A6L_SWITCH domain %ld -> index %u (%u kHz)\n", (long)(data - qcom_cpufreq.data), index,
			 policy->freq_table[index].frequency);
	}
	writel_relaxed(index, data->base + soc_data->reg_perf_state);

	if (data->per_core_dcvs)
		for (i = 1; i < cpumask_weight(policy->related_cpus); i++)
			writel_relaxed(index, data->base + soc_data->reg_perf_state + i * 4);

	/* A6L: no qcom_cpufreq_set_bw() here, see above (was commented out in the forward port) */

	return 0;
}

static unsigned long qcom_lmh_get_throttle_freq(struct qcom_cpufreq_data *data)
{
	unsigned int lval;

	if (qcom_cpufreq.soc_data->reg_current_vote)
		lval = readl_relaxed(data->base + qcom_cpufreq.soc_data->reg_current_vote) & 0x3ff;
	else
		lval = readl_relaxed(data->base + qcom_cpufreq.soc_data->reg_domain_state) & 0xff;

	return lval * xo_rate;
}

/* Get the frequency requested by the cpufreq core for the CPU */
static unsigned int qcom_cpufreq_get_freq(unsigned int cpu)
{
	struct qcom_cpufreq_data *data;
	const struct qcom_cpufreq_soc_data *soc_data;
	struct cpufreq_policy *policy;
	unsigned int index;

	policy = cpufreq_cpu_get_raw(cpu);
	if (!policy)
		return 0;

	data = policy->driver_data;
	soc_data = qcom_cpufreq.soc_data;

	index = readl_relaxed(data->base + soc_data->reg_perf_state);
	index = min(index, LUT_MAX_ENTRIES - 1);

	/* S38: row 0 is not in the governor table; report its real rate */
	if (!index)
		return data->a6l_row0_khz;

	return policy->freq_table[index].frequency;
}

/**
 * qcom_cpufreq_hw_get() - Get current Performance State from OSM
 *                         (after throttling, if supported)
 * @cpu:      CPU number
 *
 * Returns: Current CPU/Cluster frequency or zero
 */
static unsigned int qcom_cpufreq_hw_get(unsigned int cpu)
{
	struct qcom_cpufreq_data *data;
	struct cpufreq_policy *policy;

	policy = cpufreq_cpu_get_raw(cpu);
	if (!policy)
		return 0;

	data = policy->driver_data;

	if (data->throttle_irq >= 0)
		return qcom_lmh_get_throttle_freq(data) / HZ_PER_KHZ;

	/* A6L S35: never report a frequency the hardware was not seen to reach */
	if (a6l_dom_stuck[data - qcom_cpufreq.data])
		return data->a6l_row0_khz;	/* S38 */

	return qcom_cpufreq_get_freq(cpu);
}

static unsigned int qcom_cpufreq_hw_fast_switch(struct cpufreq_policy *policy,
						unsigned int target_freq)
{
	struct qcom_cpufreq_data *data = policy->driver_data;
	const struct qcom_cpufreq_soc_data *soc_data = qcom_cpufreq.soc_data;
	unsigned int index;
	unsigned int i;

	index = policy->cached_resolved_idx;
	writel_relaxed(index, data->base + soc_data->reg_perf_state);

	if (data->per_core_dcvs)
		for (i = 1; i < cpumask_weight(policy->related_cpus); i++)
			writel_relaxed(index, data->base + soc_data->reg_perf_state + i * 4);

	return policy->freq_table[index].frequency;
}

/**
 * qcom_cpufreq_hw_boost_setup() - Sets up OSM boost timer registers
 * @timer0_addr: Start of boost timer0 register group
 * @len: Length (size) of "sub" registers in timer0 group
 */
static void qcom_cpufreq_hw_boost_setup(void __iomem *timer0_addr, u32 len)
{
	u32 val;

	/* timer_reg0 */
	val = FIELD_PREP(BOOST_TIMER_REG_LO, PLL_WAIT_LOCK_TIME_NS);
	val |= FIELD_PREP(BOOST_TIMER_REG_HI, SAFE_FREQ_WAIT_NS);
	writel(val, timer0_addr);

	/* timer_reg1 */
	val = FIELD_PREP(BOOST_TIMER_REG_LO, PLL_WAIT_LOCK_TIME_NS);
	val |= FIELD_PREP(BOOST_TIMER_REG_HI, PLL_WAIT_LOCK_TIME_NS);
	writel(val, timer0_addr + len);

	/* timer_reg2 */
	val = FIELD_PREP(BOOST_TIMER_REG_LO, DEXT_DECREMENT_WAIT_NS);
	writel(val, timer0_addr + (2 * len));
}

/**
 * qcom_cpufreq_gen_params() - Generate parameters to send to the hardware
 * @cpu_dev:     CPU device
 * @data:        SoC specific register offsets
 * @hw_tbl:      Pointer to return the array of parameters
 * @apm_vc:      APM Virtual Corner crossover number, returned to the caller
 * @acc_vc:      MEMACC Virtual Corner crossover number, returned to the caller
 * @cpu_count:   Number of CPUs in the frequency domain
 * @num_entries: Number of allocated (and filled) elements in the table,
 *               returned to the caller
 *
 * This function allocates a 'qcom_cpufreq_hw_params' parameters table,
 * fills it and returns it to the consumer, ready to get sent to the HW.
 * Since the APM threshold is just one
 * Freeing the table after usage is left to the caller.
 *
 * Returns: Zero for success, otherwise negative value on errors.
 */
static int qcom_cpufreq_gen_params(struct device *cpu_dev,
				   struct qcom_cpufreq_data *data,
				   struct qcom_cpufreq_hw_params **hw_tbl,
				   int *apm_vc, int *acc_vc, int cpu_count,
				   u8 *num_entries)
{
	struct device **genpd_cpr_vdev;
	struct platform_device *pdev = cpufreq_get_driver_data();
	const struct qcom_cpufreq_soc_data *soc_data = qcom_cpufreq.soc_data;
	struct device *dev = &pdev->dev;
	struct cpr_ext_data *cpr_data;
	struct dev_pm_opp *genpd_opp;
	unsigned long rate;
	int apm_uV, acc_uV, i, gpd_opp_cnt, ret = 0;

	{
		/* 7.x: devm_pm_opp_attach_genpd() is gone -> pm_domain attach list */
		struct dev_pm_domain_attach_data pd_data = {
			.pd_names = cprh_genpd_names,
			.num_pd_names = 1,
			.pd_flags = PD_FLAG_DEV_LINK_ON,	/* A6L rev 10: no PD_FLAG_REQUIRED_OPP, see S32 */
		};
		struct dev_pm_domain_list *pd_list;

		ret = devm_pm_domain_attach_list(cpu_dev, &pd_data, &pd_list);
		if (ret <= 0)
			return dev_err_probe(dev, ret ? ret : -ENODEV,
					     "Could not attach to pm_domain: %d\n", ret);
		genpd_cpr_vdev = &pd_list->pd_devs[0];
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
			return dev_err_probe(dev, ret, "A6L_OSM: CPRh corner setup failed\n");
	}

	/*
	 * In the CPR3 driver we have assigned data to the genpd newly created
	 * virtual device: this contains MEMACC and APM thresholds, as passing
	 * them through OPPs would be an API abuse.
	 */
	cpr_data = dev_get_drvdata(*genpd_cpr_vdev);
	if (!cpr_data)
		return dev_err_probe(dev, -ENODATA, "Cannot get CPR data\n");

	/* Get the count of available OPPs coming from the power domain */
	gpd_opp_cnt = dev_pm_opp_get_opp_count(cpu_dev);
	if (gpd_opp_cnt < 2) {
		ret = gpd_opp_cnt > 0 ? -EINVAL : gpd_opp_cnt;
		return dev_err_probe(dev, ret, "Got invalid number of OPPs\n");
	}

	/* If we get no APM voltage, the system is going to be unstable */
	apm_uV = cpr_data->apm_threshold_uV;
	if (apm_uV <= 0)
		return dev_err_probe(dev, -EINVAL, "Got invalid apm_uV value\n");

	/*
	 * Set apm_vc to a less than zero value: this is used later in the
	 * logic making sure that we're returning the right virtual corner
	 * for APM switch.
	 */
	*apm_vc = -1;

	/*
	 * Get the ACC threshold voltage: this is optional and not every
	 * SoC, or every SoC version, or every binning, needs it.
	 */
	if (cpr_data->mem_acc_threshold_uV <= 0) {
		acc_uV = INT_MAX;
		*acc_vc = U8_MAX;
	} else {
		acc_uV = cpr_data->mem_acc_threshold_uV;
		*acc_vc = -1;
	}

	*hw_tbl = devm_kmalloc_array(&pdev->dev, gpd_opp_cnt,
				     sizeof(**hw_tbl), GFP_KERNEL);
	if (!*hw_tbl)
		return -ENOMEM;

	for (i = 0, rate = 1000; i <= gpd_opp_cnt ; rate++, i++) {
		struct qcom_cpufreq_hw_params *entry = *hw_tbl + i;
		struct device_node *np;
		u32 pll_div, millivolts, f_src;

		/*
		 * Find the next enabled OPP's frequency (ignores APM/ACC).
		 *
		 * We expect to get an error when we try to go past the last
		 * defined frequency, so we quit the loop gracefully without
		 * signaling any error, as this is the expected behavior.
		 */
		genpd_opp = dev_pm_opp_find_freq_ceil(cpu_dev, &rate);
		if (IS_ERR(genpd_opp))
			break;

		/* Get mandatory and optional properties from the OPP DT */
		np = dev_pm_opp_get_of_node(genpd_opp);
		if (!np)
			return dev_err_probe(dev, -ENOENT, "Couldn't get OPP table");

		if (of_property_read_u32(np, "qcom,pll-override",
					 &entry->override_val)) {
			of_node_put(np);
			return dev_err_probe(dev, -EINVAL, "Couldn't get qcom,pll-override\n");
		}

		if (of_property_read_u32(np, "qcom,spare-data",
					 &entry->spare_val))
			entry->spare_val = 0;

		if (of_property_read_u32(np, "qcom,pll-div", &pll_div))
			pll_div = 0;

		of_node_put(np);

		/* Get voltage in microvolts, then convert to millivolts */
		millivolts = dev_pm_opp_get_voltage(genpd_opp);
		if (millivolts >= apm_uV && *apm_vc < 0)
			*apm_vc = i;
		if (millivolts >= acc_uV && *acc_vc < 0)
			*acc_vc = i;

		millivolts /= 1000;

		if (millivolts < 150 || millivolts > 1400) {
			dev_err(&pdev->dev,
				"Read invalid voltage: %u.\n", millivolts);
			return -EINVAL;
		}

		/* In the OSM firmware, "Virtual Corner" levels start from 0 */
		entry->volt_lut_val = FIELD_PREP(LUT_VOLT_VC, i);
		entry->volt_lut_val |= FIELD_PREP(LUT_VOLT, millivolts);

		/*
		 * Only the first frequency has an alternate source (LMh GPLL,
		 * index 0), as it is always that one that is used for low
		 * power idle states. Other frequencies use the PLL at index 1.
		 */
		f_src = !!i;
		f_src <<= ffs(soc_data->reg_freq_lut_src_mask) - 1;
		entry->freq_lut_val = f_src | div_u64(rate, xo_rate);
		entry->freq_lut_val |= FIELD_PREP(LUT_CORE_COUNT, cpu_count);

		/*
		 * PLL divider is not always 0 and there is no way to determine
		 * it automatically, as setting this value higher than DIV1
		 * will make the OSM HW to effectively set the PLL at 2-4x
		 * the CPU frequency and then divide the CPU clock by this div,
		 * so this value is effectively used as both a multiplier and
		 * divider.
		 * This value cannot be calculated because it depends on
		 * manual calibration and is (most probably) used to choose
		 * a PLL frequency that gives the least possible jitter.
		 */
		entry->freq_lut_val |= FIELD_PREP(LUT_PLL_DIV, pll_div);

		dev_dbg(&pdev->dev,
			"[%d] freq=0x%x volt=0x%x override=0x%x spare=0x%x\n",
			i, entry->freq_lut_val, entry->volt_lut_val,
			entry->override_val, entry->spare_val);
		dev_pm_opp_put(genpd_opp);
		genpd_opp = NULL;
	}

	/*
	 * If we've got a customized mem-acc corner but we couldn't
	 * find any suitable crossover, or the corner is less than
	 * the minimum amount of required corners for mem-acc scaling,
	 * the values are not valid, hence fall back to LUT values.
	 */
	if (acc_uV != INT_MAX && *acc_vc < SEQ_MEM_ACC_MAX_LEVELS - 1) {
		dev_dbg(&pdev->dev,
			"MEM-ACC corner: invalid values VC%d %duV\n",
			*acc_vc, acc_uV);
		*acc_vc = U8_MAX;
	}

	/*
	 * If we have probed less params than what we need, then the
	 * OPP table that we got from the genpd is malformed for some
	 * reason: in this case, do not apply the table to the HW.
	 */
	if (i < gpd_opp_cnt)
		return dev_err_probe(dev, -EINVAL, "Got bad OPP table from power domain.\n");

	*num_entries = i;

	return ret;
}

static inline u32 qcom_cpufreq_acd_regbit(u8 acd_reg_offset)
{
	return BIT(acd_reg_offset / 4);
}

static int qcom_cpufreq_hw_acd_write_autoxfer(struct qcom_cpufreq_data *data,
					      void __iomem *acd_base, u32 val)
{
	const struct qcom_cpufreq_soc_data *sdata = qcom_cpufreq.soc_data;
	const struct qcom_cpufreq_soc_acd_data *aregs = &sdata->acd_data;
	u32 regval = 0;

	writel(val, acd_base + aregs->auto_xfer_cfg_reg);

	/* (Clear, then) Set AUTOXFER START */
	writel(0, acd_base + aregs->auto_xfer_reg);
	writel(1, acd_base + aregs->auto_xfer_reg);

	/* Poll for status: if the first bit is set the transfer is done. */
	return readl_poll_timeout(acd_base + aregs->auto_xfer_sts_reg, regval,
				  regval & BIT(0), 1, 3);
}

static int qcom_cpufreq_hw_acd_write_xfer(struct qcom_cpufreq_data *data,
					  void __iomem *acd_base, u8 reg,
					  u32 val)
{
	const struct qcom_cpufreq_soc_data *sdata = qcom_cpufreq.soc_data;
	const struct qcom_cpufreq_soc_acd_data *aregs = &sdata->acd_data;
	u32 regval = 0;

	/* Write to the register, then initiate manual transfer */
	writel(val, acd_base + reg);

	/* Clear write control register */
	writel(0, acd_base + aregs->write_ctl_reg);

	regval = (reg / 4) << ACD_WRITE_CTL_SELECT_SHIFT;
	regval |= ACD_WRITE_CTL_UPDATE_EN;
	writel(regval, acd_base + aregs->write_ctl_reg);

	/* Wait until ACD Local Transfer is done */
	return readl_poll_timeout(acd_base + aregs->write_sts_reg, regval,
				  regval & qcom_cpufreq_acd_regbit(reg), 1, 3);
}

/**
 * qcom_cpufreq_hw_acd_init() - Initialize ACD params in the OSM
 * @cpu_dev:   CPU device
 * @policy:    CPUFreq policy structure
 * @index:     Instance number (CPU cluster number)
 *
 * On some SoCs it is required to send the ACD configuration parameters
 * to the OSM. This function takes the parameters from the SoC specific
 * configuration and writes them only if a "osm-acdN" iospace has been
 * declared (hence, it's present).
 *
 * Returns: Zero for success, otherwise negative number on error.
 */
static int qcom_cpufreq_hw_acd_init(struct device *cpu_dev,
				    struct cpufreq_policy *policy,
				    int index)
{
	struct platform_device *pdev = cpufreq_get_driver_data();
	struct qcom_cpufreq_data *ddata = policy->driver_data;
	const struct qcom_cpufreq_soc_data *sdata = qcom_cpufreq.soc_data;
	const struct qcom_cpufreq_soc_acd_data *aregs = &sdata->acd_data;
	char acd_resname[] = "osm-acdX";
	void __iomem *acd_base;
	u32 rmask;
	int ret;

	snprintf(acd_resname, sizeof(acd_resname), "osm-acd%d", index);

	acd_base = platform_get_resource_byname(pdev, IORESOURCE_MEM, acd_resname) ?
		   devm_platform_ioremap_resource_byname(pdev, acd_resname) : IOMEM_ERR_PTR(-ENODEV);	/* A6L S36 */
	if (IS_ERR(acd_base)) {
		dev_vdbg(cpu_dev, "Skipping ACD initialization.\n");
		return 0;
	}

	writel(aregs->tl_delay_val, acd_base + aregs->tl_delay_reg);
	writel(aregs->acd_ctrl_val, acd_base + aregs->acd_ctrl_reg);
	writel(aregs->softstart_val, acd_base + aregs->softstart_reg);
	writel(aregs->ext_intf0_val, acd_base + aregs->ext_intf_reg);
	writel(aregs->auto_xfer_val, acd_base + aregs->auto_xfer_ctl_reg);

	rmask = qcom_cpufreq_acd_regbit(aregs->acd_ctrl_reg) |
		qcom_cpufreq_acd_regbit(aregs->tl_delay_reg) |
		qcom_cpufreq_acd_regbit(aregs->softstart_reg) |
		qcom_cpufreq_acd_regbit(aregs->ext_intf_reg);
	ret = qcom_cpufreq_hw_acd_write_autoxfer(ddata, acd_base, rmask);
	if (ret)
		return ret;

	/* Switch CPUSS clock source to ACD clock */
	ret = qcom_cpufreq_hw_acd_write_xfer(ddata, acd_base,
					     aregs->gfmux_cfg_reg, 1);
	if (ret)
		return ret;

	/* (Set, then) Clear DCVS_SW */
	ret = qcom_cpufreq_hw_acd_write_xfer(ddata, acd_base,
					     aregs->dcvs_sw_reg, 1);
	if (ret)
		return ret;
	ret = qcom_cpufreq_hw_acd_write_xfer(ddata, acd_base,
					     aregs->dcvs_sw_reg, 0);
	if (ret)
		return ret;

	/* Wait for clock switch time */
	udelay(1);

	/* Program the final ACD external interface */
	ret = qcom_cpufreq_hw_acd_write_xfer(ddata, acd_base,
					     aregs->ext_intf_reg,
					     aregs->ext_intf1_val);
	if (ret)
		return ret;

	/* Initiate transfer of the final ACD value */
	rmask |= qcom_cpufreq_acd_regbit(aregs->gfmux_cfg_reg);
	writel(rmask, acd_base + aregs->auto_xfer_cfg_reg);

	/* Wait for ACD to stabilize. Same wait as the OSM boot time... */
	udelay(OSM_BOOT_TIME_US);
	return 0;
}

/**
 * qcom_cpufreq_hw_write_lut() - Write Lookup Table params to the OSM
 * @cpu_dev:   CPU device
 * @policy:    CPUFreq policy structure
 * @cpu_count: Number of CPUs in the frequency domain
 * @index:     Instance number (CPU cluster number)
 *
 * Program all the Lookup Table (LUT) entries and related thresholds
 * to the Operating State Manager on platforms where the same hasn't
 * been done already by the bootloader or TrustZone before booting
 * the operating system's kernel;
 * On these platforms, write access to the OSM is (obviously) not
 * blocked by the hypervisor.
 *
 * Returns: Zero for success, otherwise negative number on error.
 */
static int qcom_cpufreq_hw_write_lut(struct device *cpu_dev,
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

	if (a6l_step(21 + 20 * index, "genpd attach: a6l_cpr3 programs this CPRh thread, LOOP_EN, OSM_ENABLED"))
		return -EAGAIN;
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

	if (a6l_step(22 + 20 * index, "OSM LUT writes (40 rows)"))
		return -EAGAIN;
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

	if (a6l_step(23 + 20 * index, "SCM io_writel MEM-ACC SEQ 55..58"))
		return -EAGAIN;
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
	if (a6l_step(24 + 20 * index, "SEQ_REG1 (domain base + 0x48) = APM threshold VC"))
		return -EAGAIN;
	if (apm_vc)
		writel(apm_vc, ddata->base + sregs->reg_seq1);
	if (a6l_step(25 + 20 * index, "SCM io_writel APM SEQ 72/15/31/76"))
		return -EAGAIN;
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

/**
 * qcom_cpufreq_hw_read_lut() - Read Lookup Table from the OSM
 * @cpu_dev:   CPU device
 * @policy:    CPUFreq policy structure
 *
 * The Operating State Manager Lookup Table can always be read, even
 * in case it was pre-programmed by the bootloader or by TrustZone.
 * Read the LUT from it in order to build OPPs containing DVFS info.
 *
 * Returns: Zero for success, otherwise negative number on errors.
 */
static int qcom_cpufreq_hw_read_lut(struct device *cpu_dev,
				    struct cpufreq_policy *policy)
{
	u32 data, src, lval, i, core_count, prev_freq = 0, freq;
	u32 volt;
	struct cpufreq_frequency_table	*table;
	struct dev_pm_opp *opp;
	unsigned long rate;
	int ret;
	struct qcom_cpufreq_data *drv_data = policy->driver_data;
	const struct qcom_cpufreq_soc_data *soc_data = qcom_cpufreq.soc_data;

	table = kcalloc(LUT_MAX_ENTRIES + 1, sizeof(*table), GFP_KERNEL);
	if (!table)
		return -ENOMEM;

	ret = dev_pm_opp_of_add_table(cpu_dev);
	if (!ret) {
		/* Disable all opps and cross-validate against LUT later */
		icc_scaling_enabled = true;
		for (rate = 0; ; rate++) {
			opp = dev_pm_opp_find_freq_ceil(cpu_dev, &rate);
			if (IS_ERR(opp))
				break;

			dev_pm_opp_put(opp);
			dev_pm_opp_disable(cpu_dev, rate);
		}
	} else if (ret != -ENODEV) {
		dev_err(cpu_dev, "Invalid opp table in device tree\n");
		kfree(table);
		return ret;
	} else {
		policy->fast_switch_possible = true;
		icc_scaling_enabled = false;
	}

	for (i = 0; i < LUT_MAX_ENTRIES; i++) {
		data = readl(drv_data->base + soc_data->reg_freq_lut + i * soc_data->lut_row_size);
		src = data & soc_data->reg_freq_lut_src_mask;
		src >>= ffs(soc_data->reg_freq_lut_src_mask) - 1;

		lval = FIELD_GET(LUT_L_VAL, data);
		core_count = FIELD_GET(LUT_CORE_COUNT, data);

		data = readl(drv_data->base + soc_data->reg_volt_lut + i * soc_data->lut_row_size);
		volt = FIELD_GET(LUT_VOLT, data) * 1000;

		if (src)
			freq = xo_rate * lval / 1000;
		else
			freq = cpu_hw_rate / 1000;

		if (freq != prev_freq && core_count != LUT_TURBO_IND) {
			if (!qcom_cpufreq_update_opp(cpu_dev, freq, volt)) {
				table[i].frequency = freq;
				dev_dbg(cpu_dev, "index=%d freq=%d, core_count %d\n", i,
				freq, core_count);
			} else {
				dev_warn(cpu_dev, "failed to update OPP for freq=%d\n", freq);
				table[i].frequency = CPUFREQ_ENTRY_INVALID;
			}

		} else if (core_count == LUT_TURBO_IND) {
			table[i].frequency = CPUFREQ_ENTRY_INVALID;
		}

		/*
		 * Two of the same frequencies with the same core counts means
		 * end of table
		 */
		if (i > 0 && prev_freq == freq) {
			struct cpufreq_frequency_table *prev = &table[i - 1];

			/*
			 * Only treat the last frequency that might be a boost
			 * as the boost frequency
			 */
			if (prev->frequency == CPUFREQ_ENTRY_INVALID) {
				if (!qcom_cpufreq_update_opp(cpu_dev, prev_freq, volt)) {
					prev->frequency = prev_freq;
					prev->flags = CPUFREQ_BOOST_FREQ;
				} else
					dev_warn(cpu_dev, "can't update OPP for freq=%u\n", freq);
			}

			break;
		}

		prev_freq = freq;
	}

	table[i].frequency = CPUFREQ_TABLE_END;

	/* A6L: software cap (S11). Index 1 (lowest governor frequency, S38) is always kept. */
	{
		int dom = drv_data - qcom_cpufreq.data;
		unsigned int cap = dom == 0 ? max_pwr_khz : max_perf_khz;
		unsigned int j, nvalid = 0;

		/* S38: row 0 (300 MHz GPLL0, idle/pre-enable source) is not offered to the governor */
		drv_data->a6l_row0_khz = table[0].frequency;
		if (table[0].frequency != CPUFREQ_ENTRY_INVALID && table[0].frequency != CPUFREQ_TABLE_END) {
			dev_info(cpu_dev, "A6L_OSM d%d: index 0 = %u kHz kept out of the governor table (stock minimum = index 1)\n",
				 dom, table[0].frequency);
			dev_pm_opp_disable(cpu_dev, (unsigned long)table[0].frequency * 1000);
			table[0].frequency = CPUFREQ_ENTRY_INVALID;
			table[0].flags = 0;
		}

		for (j = 0; table[j].frequency != CPUFREQ_TABLE_END; j++) {
			if (table[j].frequency == CPUFREQ_ENTRY_INVALID)
				continue;
			if (j > 1 && table[j].frequency > cap) {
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
}

/*
 * qcom_get_related_cpus - Get mask of CPUs in the same frequency domain
 * @index: CPU number
 * @m:     Returned CPU mask
 *
 * Returns: Count of CPUs inserted in the cpumask or negative number for error.
 */
static int qcom_get_related_cpus(int index, struct cpumask *m)
{
	struct device_node *cpu_np;
	struct of_phandle_args args;
	int count = 0;
	int cpu, ret;

	for_each_possible_cpu(cpu) {
		cpu_np = of_cpu_device_node_get(cpu);
		if (!cpu_np)
			continue;

		ret = of_parse_phandle_with_args(cpu_np, "qcom,freq-domain",
						 "#freq-domain-cells", 0,
						 &args);
		of_node_put(cpu_np);
		if (ret < 0)
			continue;

		if (index == args.args[0]) {
			cpumask_set_cpu(cpu, m);
			count++;
		}
	}

	return count > 0 ? count : -EINVAL;
}

static void qcom_lmh_dcvs_notify(struct qcom_cpufreq_data *data)
{
	struct cpufreq_policy *policy = data->policy;
	int cpu = cpumask_first(policy->related_cpus);
	struct device *dev = get_cpu_device(cpu);
	unsigned long freq_hz, throttled_freq;
	struct dev_pm_opp *opp;

	/*
	 * Get the h/w throttled frequency, normalize it using the
	 * registered opp table and use it to calculate thermal pressure.
	 */
	freq_hz = qcom_lmh_get_throttle_freq(data);

	opp = dev_pm_opp_find_freq_floor(dev, &freq_hz);
	if (IS_ERR(opp) && PTR_ERR(opp) == -ERANGE)
		opp = dev_pm_opp_find_freq_ceil(dev, &freq_hz);

	if (IS_ERR(opp)) {
		dev_warn(dev, "Can't find the OPP for throttling: %pe!\n", opp);
	} else {
		dev_pm_opp_put(opp);
	}

	throttled_freq = freq_hz / HZ_PER_KHZ;

	/* Update HW pressure (the boost frequencies are accepted) */
	arch_update_hw_pressure(policy->related_cpus, throttled_freq);

	/*
	 * In the unlikely case policy is unregistered do not enable
	 * polling or h/w interrupt
	 */
	mutex_lock(&data->throttle_lock);
	if (data->cancel_throttle)
		goto out;

	/*
	 * If h/w throttled frequency is higher than what cpufreq has requested
	 * for, then stop polling and switch back to interrupt mechanism.
	 */
	if (throttled_freq >= qcom_cpufreq_get_freq(cpu))
		enable_irq(data->throttle_irq);
	else
		mod_delayed_work(system_highpri_wq, &data->throttle_work,
				 msecs_to_jiffies(10));

out:
	mutex_unlock(&data->throttle_lock);
}

static void qcom_lmh_dcvs_poll(struct work_struct *work)
{
	struct qcom_cpufreq_data *data;

	data = container_of(work, struct qcom_cpufreq_data, throttle_work.work);
	qcom_lmh_dcvs_notify(data);
}

static irqreturn_t qcom_lmh_dcvs_handle_irq(int irq, void *data)
{
	struct qcom_cpufreq_data *c_data = data;

	/* Disable interrupt and enable polling */
	disable_irq_nosync(c_data->throttle_irq);
	schedule_delayed_work(&c_data->throttle_work, 0);

	if (qcom_cpufreq.soc_data->reg_intr_clr)
		writel_relaxed(GT_IRQ_STATUS,
			       c_data->base + qcom_cpufreq.soc_data->reg_intr_clr);

	return IRQ_HANDLED;
}

static const struct qcom_cpufreq_soc_data qcom_soc_data = {
	.reg_enable = 0x0,
	.reg_dcvs_ctrl = 0xbc,
	.reg_freq_lut = 0x110,
	.reg_freq_lut_src_mask = LUT_SRC_845,
	.reg_volt_lut = 0x114,
	.reg_current_vote = 0x704,
	.reg_perf_state = 0x920,
	.lut_row_size = 32,
	.clk_hw_div = 2,
	.uses_tz = true,
};

static const struct qcom_cpufreq_soc_data msm8998_soc_data = {
	.num_freq_domains = 2,
	.reg_enable = 0x4,
	.reg_index = 0x150,
	.reg_freq_lut = 0x154,
	.reg_freq_lut_src_mask = LUT_SRC_8998,
	.reg_volt_lut = 0x158,
	.reg_current_vote = 0xb04,
	.reg_perf_state = 0xf10,
	.lut_row_size = 32,
	.clk_hw_div = 1,
	.uses_tz = false,
	.setup_regs = {
		/* Physical offset for sequencer scm calls */
		.reg_osm_sequencer = 0x300,

		/* Frequency domain offsets */
		.reg_override = 0x15c,
		.reg_spare = 0x164,
		.reg_cc_zero_behav = 0x0c,
		.reg_spm_cc_hyst = 0x1c,
		.reg_spm_cc_dcvs_dis = 0x20,
		.reg_spm_core_ret_map = 0x24,
		.reg_llm_freq_vote_hyst = 0x2c,
		.reg_llm_volt_vote_hyst = 0x30,
		.reg_llm_intf_dcvs_dis = 0x34,
		.reg_seq1 = 0x48,
		.reg_pdn_fsm_ctrl = 0x70,
		.reg_cc_boost_timer = 0x74,
		.reg_dcvs_boost_timer = 0x84,
		.reg_ps_boost_timer = 0x94,
		.boost_timer_reg_len = 0x4,
		.reg_boost_sync_delay = 0xa0,
		.reg_droop_ctrl = 0xa4,
		.reg_droop_release_ctrl = 0xa8,
		.reg_droop_unstall_ctrl = 0xac,
		.reg_droop_wait_release_ctrl = 0xb0,
		.reg_droop_timer_ctrl = 0xb8,
		.reg_droop_sync_delay = 0xbc,
		.reg_pll_override = 0xc0,
		.reg_cycle_counter = 0xf00,
	},
	.acd_data = {
		.acd_ctrl_reg = 0x4,
		.tl_delay_reg = 0x8,
		.softstart_reg = 0x28,
		.ext_intf_reg = 0x30,
		.dcvs_sw_reg = 0x34,
		.gfmux_cfg_reg = 0x3c,
		.auto_xfer_cfg_reg = 0x80,
		.auto_xfer_reg = 0x84,
		.auto_xfer_ctl_reg = 0x88,
		.auto_xfer_sts_reg = 0x8c,
		.write_ctl_reg = 0x90,
		.write_sts_reg = 0x94,
		.tl_delay_val = 38417,
		.acd_ctrl_val = 0x2b5ffd,
		.softstart_val = 0x501,
		.ext_intf0_val = 0x2cf9ae8,
		.ext_intf1_val = 0x2cf9afe,
		.auto_xfer_val = 0x15,
	},
};

/* SDM660: OSM v1 like MSM8998 (stock clk-cpu-osm programs the same LUT format); no ACD in stock DT */
static const struct qcom_cpufreq_soc_data sdm660_soc_data = {
	.num_freq_domains = 2,
	.reg_enable = 0x4,
	.reg_index = 0x150,
	.reg_freq_lut = 0x154,
	.reg_freq_lut_src_mask = LUT_SRC_8998,
	.reg_volt_lut = 0x158,
	.reg_current_vote = 0xb04,
	.reg_perf_state = 0xf10,
	.lut_row_size = 32,
	.clk_hw_div = 1,
	.uses_tz = false,
	.setup_regs = {
		/* Physical offset for sequencer scm calls */
		.reg_osm_sequencer = 0x300,

		/* Frequency domain offsets */
		.reg_override = 0x15c,
		.reg_spare = 0x164,
		.reg_cc_zero_behav = 0x0c,
		.reg_spm_cc_hyst = 0x1c,
		.reg_spm_cc_dcvs_dis = 0x20,
		.reg_spm_core_ret_map = 0x24,
		.reg_llm_freq_vote_hyst = 0x2c,
		.reg_llm_volt_vote_hyst = 0x30,
		.reg_llm_intf_dcvs_dis = 0x34,
		.reg_seq1 = 0x48,
		.reg_pdn_fsm_ctrl = 0x70,
		.reg_cc_boost_timer = 0x74,
		.reg_dcvs_boost_timer = 0x84,
		.reg_ps_boost_timer = 0x94,
		.boost_timer_reg_len = 0x4,
		.reg_boost_sync_delay = 0xa0,
		.reg_droop_ctrl = 0xa4,
		.reg_droop_release_ctrl = 0xa8,
		.reg_droop_unstall_ctrl = 0xac,
		.reg_droop_wait_release_ctrl = 0xb0,
		.reg_droop_timer_ctrl = 0xb8,
		.reg_droop_sync_delay = 0xbc,
		.reg_pll_override = 0xc0,
		.reg_cycle_counter = 0xf00,
	},
};

static const struct qcom_cpufreq_soc_data epss_soc_data = {
	.reg_enable = 0x0,
	.reg_domain_state = 0x20,
	.reg_dcvs_ctrl = 0xb0,
	.reg_freq_lut = 0x100,
	.reg_freq_lut_src_mask = LUT_SRC_845,
	.reg_volt_lut = 0x200,
	.reg_intr_clr = 0x308,
	.reg_perf_state = 0x320,
	.lut_row_size = 4,
	.clk_hw_div = 2,
	.uses_tz = true,
};

static const struct of_device_id qcom_cpufreq_hw_match[] = {
	/* A6L: SDM660 only (qcom,cpufreq-hw / epss stay with the built-in upstream driver) */
	{ .compatible = "qcom,sdm660-cpufreq-hw", .data = &sdm660_soc_data },
	{}
};
/* unused SoC data kept for diffability with the in-tree source */
static const void *const a6l_unused_soc_data[] __maybe_unused = { &qcom_soc_data, &epss_soc_data, &msm8998_soc_data };
MODULE_DEVICE_TABLE(of, qcom_cpufreq_hw_match);

static int qcom_cpufreq_hw_lmh_init(struct cpufreq_policy *policy, int index)
{
	struct qcom_cpufreq_data *data = policy->driver_data;
	struct platform_device *pdev = cpufreq_get_driver_data();
	int ret;

	/*
	 * Look for LMh interrupt. If no interrupt line is specified /
	 * if there is an error, allow cpufreq to be enabled as usual.
	 */
	data->throttle_irq = platform_get_irq_optional(pdev, index);
	if (data->throttle_irq == -ENXIO)
		return 0;
	if (data->throttle_irq < 0)
		return data->throttle_irq;

	data->cancel_throttle = false;
	data->policy = policy;

	mutex_init(&data->throttle_lock);
	INIT_DEFERRABLE_WORK(&data->throttle_work, qcom_lmh_dcvs_poll);

	snprintf(data->irq_name, sizeof(data->irq_name), "dcvsh-irq-%u", policy->cpu);
	ret = request_threaded_irq(data->throttle_irq, NULL, qcom_lmh_dcvs_handle_irq,
				   IRQF_ONESHOT | IRQF_NO_AUTOEN, data->irq_name, data);
	if (ret) {
		dev_err(&pdev->dev, "Error registering %s: %d\n", data->irq_name, ret);
		return 0;
	}

	ret = irq_set_affinity_and_hint(data->throttle_irq, policy->cpus);
	if (ret)
		dev_err(&pdev->dev, "Failed to set CPU affinity of %s[%d]\n",
			data->irq_name, data->throttle_irq);

	return 0;
}

static int qcom_cpufreq_hw_cpu_online(struct cpufreq_policy *policy)
{
	struct qcom_cpufreq_data *data = policy->driver_data;
	struct platform_device *pdev = cpufreq_get_driver_data();
	int ret;

	if (data->throttle_irq <= 0)
		return 0;

	mutex_lock(&data->throttle_lock);
	data->cancel_throttle = false;
	mutex_unlock(&data->throttle_lock);

	ret = irq_set_affinity_and_hint(data->throttle_irq, policy->cpus);
	if (ret)
		dev_err(&pdev->dev, "Failed to set CPU affinity of %s[%d]\n",
			data->irq_name, data->throttle_irq);

	return ret;
}

static int qcom_cpufreq_hw_cpu_offline(struct cpufreq_policy *policy)
{
	struct qcom_cpufreq_data *data = policy->driver_data;

	if (data->throttle_irq <= 0)
		return 0;

	mutex_lock(&data->throttle_lock);
	data->cancel_throttle = true;
	mutex_unlock(&data->throttle_lock);

	cancel_delayed_work_sync(&data->throttle_work);
	irq_set_affinity_and_hint(data->throttle_irq, NULL);
	disable_irq_nosync(data->throttle_irq);

	return 0;
}

static void qcom_cpufreq_hw_lmh_exit(struct qcom_cpufreq_data *data)
{
	if (data->throttle_irq <= 0)
		return;

	free_irq(data->throttle_irq, data);
}

static void __iomem *a6l_map_byname(const char *name)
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
	void __iomem *apcs = osm_clk_setup ? a6l_map_byname("apcs-common") : (void __iomem *)1;	/* rev 8: DT map only for the write */
	u32 cfg, cmd;
	int i;

	if (!apcs) {
		dev_err(dev, "A6L_OSM: apcs-common not described in DT\n");
		return osm_clk_setup ? -ENODEV : 0;
	}
	cmd = a6l_rd(0x179d1000 + A6L_LMH_RCG_CMD);	/* rev 8: diag-identical access, hardcoded phys */
	cfg = a6l_rd(0x179d1000 + A6L_LMH_RCG_CFG);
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
 * qcom_cpufreq_hw_osm_setup() - Setup and enable the OSM
 * @cpu_dev:   CPU device
 * @policy:    CPUFreq policy structure
 * @cpu_count: Number of CPUs in the frequency domain
 *
 * On some platforms, the Operating State Manager (OSM) is not getting
 * programmed by the bootloader, nor by TrustZone before booting the OS
 * and its register space is not write-protected by the hypervisor.
 * In this case, to achieve CPU DVFS, it is needed to program it from
 * the OS itself, which includes setting LUT and all the various tunables
 * that are required for it to manage the CPU frequencies and voltages
 * on its own.
 * Calling this function on a platform that had the OSM set-up by TZ
 * will result in a hypervisor fault with system reboot in most cases.
 *
 * Returns: Zero for success, otherwise negative number on errors.
 */
static int qcom_cpufreq_hw_osm_setup(struct device *cpu_dev,
				     struct cpufreq_policy *policy,
				     int cpu_count, int index)
{
	struct qcom_cpufreq_data *drv_data = policy->driver_data;
	const struct qcom_cpufreq_soc_setup_data *setup_regs;
	u32 val;
	int ret;

	if (cpu_hw_rate != 300000000) {
		dev_err(cpu_dev, "A6L_OSM d%d: GPLL0-aux is %lu Hz (boot value), LUT index 0 needs 300 MHz: load with a6l_set_alt=1\n",
			index, cpu_hw_rate);
		return -EINVAL;
	}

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

	ret = qcom_cpufreq_hw_write_lut(cpu_dev, policy, cpu_count, index);
	if (ret)
		return dev_err_probe(cpu_dev, ret, "Couldn't write LUT to hardware\n");

	setup_regs = &qcom_cpufreq.soc_data->setup_regs;
	if (a6l_step(26 + 20 * index, "OSM tunables (cycle counter, CC/LLM, boost/droop FSM, PLL override)"))
		return -EAGAIN;

	/* Set OSM to XO clock ratio and use XO edge for the cycle counter */
	val = FIELD_PREP(CYCLE_COUNTER_CLK_RATIO, OSM_XO_RATIO_VAL);
	val |= CYCLE_COUNTER_USE_XO_EDGE;

	/* Enable the CPU cycle counter */
	val |= BIT(0);
	writel(val, drv_data->base + setup_regs->reg_cycle_counter);

	/* CoreCount DCVS Policy: Wait time for frequency inc/decrement */
	val = FIELD_PREP(HYSTERESIS_UP_MASK, HYSTERESIS_CC_NS);
	val |= FIELD_PREP(HYSTERESIS_DN_MASK, HYSTERESIS_CC_NS);
	writel(val, drv_data->base + setup_regs->reg_spm_cc_hyst);

	/* A6L: stock SDM660 has no qcom,pc-override-index -> no override on cluster power collapse */
	writel(0, drv_data->base + setup_regs->reg_cc_zero_behav);

	/* Treat cores in retention as active */
	writel(0, drv_data->base + setup_regs->reg_spm_core_ret_map);

	/* Enable CoreCount based DCVS */
	writel(0, drv_data->base + setup_regs->reg_spm_cc_dcvs_dis);

	/* CoreCount DCVS-LLM Policy: Wait time for frequency inc/decrement */
	val = FIELD_PREP(HYSTERESIS_UP_MASK, HYSTERESIS_LLM_NS);
	val |= FIELD_PREP(HYSTERESIS_DN_MASK, HYSTERESIS_LLM_NS);
	writel(val, drv_data->base + setup_regs->reg_llm_freq_vote_hyst);

	/* CoreCount DCVS-LLM Policy: Wait time for voltage inc/decrement */
	val = FIELD_PREP(HYSTERESIS_UP_MASK, HYSTERESIS_LLM_NS);
	val |= FIELD_PREP(HYSTERESIS_DN_MASK, HYSTERESIS_LLM_NS);
	writel(val, drv_data->base + setup_regs->reg_llm_volt_vote_hyst);

	/* Enable LLM frequency+voltage voting */
	writel(0, drv_data->base + setup_regs->reg_llm_intf_dcvs_dis);

	/* Setup Boost FSM Timers */
	qcom_cpufreq_hw_boost_setup(drv_data->base + setup_regs->reg_cc_boost_timer,
				    setup_regs->boost_timer_reg_len);
	qcom_cpufreq_hw_boost_setup(drv_data->base + setup_regs->reg_dcvs_boost_timer,
				    setup_regs->boost_timer_reg_len);
	qcom_cpufreq_hw_boost_setup(drv_data->base + setup_regs->reg_ps_boost_timer,
				    setup_regs->boost_timer_reg_len);

	/* PLL signal timing control for Boost */
	writel(BOOST_SYNC_DELAY, drv_data->base + setup_regs->reg_boost_sync_delay);

	/* Setup WFx and PC/RET droop unstall */
	val = FIELD_PREP(DROOP_TIMER1, DROOP_TIMER_NS);
	val |= FIELD_PREP(DROOP_TIMER0, DROOP_TIMER_NS);
	writel(val, drv_data->base + setup_regs->reg_droop_unstall_ctrl);

	/* Setup WFx and PC/RET droop wait-to-release */
	val = FIELD_PREP(DROOP_TIMER1, DROOP_WAIT_RELEASE_TIMER_NS);
	val |= FIELD_PREP(DROOP_TIMER0, DROOP_WAIT_RELEASE_TIMER_NS);
	writel(val, drv_data->base + setup_regs->reg_droop_wait_release_ctrl);

	/* PLL signal timing control for Droop */
	writel(1, drv_data->base + setup_regs->reg_droop_sync_delay);

	/* Setup DCVS timers */
	writel(DROOP_RELEASE_TIMER_NS,
	       drv_data->base + setup_regs->reg_droop_release_ctrl);
	writel(DROOP_TIMER_NS, drv_data->base + setup_regs->reg_droop_timer_ctrl);

	/* Setup Droop control */
	val = readl(drv_data->base + setup_regs->reg_droop_ctrl);
	val |= DROOP_CTRL_VAL;
	writel(val, drv_data->base + setup_regs->reg_droop_ctrl);

	/* Enable CC-Boost, DCVS-Boost, PS-Boost, WFx, PC/RET, DCVS FSM */
	val = readl(drv_data->base + setup_regs->reg_pdn_fsm_ctrl);
	val |= CC_BOOST_EN | PS_BOOST_EN | DCVS_BOOST_EN;
	val |= WFX_DROOP_EN | PC_RET_EXIT_DROOP_EN | DCVS_DROOP_EN;
	writel(val, drv_data->base + setup_regs->reg_pdn_fsm_ctrl);

	/* Enable PLL Droop Override */
	val = PLL_OVERRIDE_DROOP_EN;
	writel(val, drv_data->base + setup_regs->reg_pll_override);

	/* Initialize the Adaptive Clock Distribution */
	ret = qcom_cpufreq_hw_acd_init(cpu_dev, policy, index);
	if (ret)
		return ret;

	if (a6l_step(27 + 20 * index, "DCVS perf-state = 0"))
		return -EAGAIN;
	/* A6L: select LUT index 0 (300 MHz from GPLL0, lowest corner) before enabling (stock) */
	writel(0, drv_data->base + qcom_cpufreq.soc_data->reg_perf_state);
	udelay(OSM_BOOT_TIME_US);

	if (a6l_step(28 + 20 * index, "OSM ENABLE (cluster leaves the boot clock now)"))
		return -EAGAIN;
	/* We're ready: enable the OSM and give it time to boot (5uS) */
	dev_info(cpu_dev, "A6L_OSM d%d: enabling OSM\n", index);
	writel(1, drv_data->base + qcom_cpufreq.soc_data->reg_enable);
	udelay(OSM_BOOT_TIME_US);
	dev_info(cpu_dev, "A6L_OSM d%d: enabled, enable=0x%x perf_state=%u current_vote=0x%x\n", index,
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_enable),
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_perf_state),
		 readl(drv_data->base + qcom_cpufreq.soc_data->reg_current_vote));

	return 0;
}

/* ---- A6L rev 12 self-test (S34) ---- */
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

static void a6l_selftest_ladder(struct cpufreq_policy *policy, int dom)
{
	static const phys_addr_t cprh_sts[2] = { 0x179cbaa4, 0x179c7aa4 }, saw_sts[2] = { 0x17912c18, 0x17812c18 };
	struct qcom_cpufreq_data *data = policy->driver_data;
	const struct qcom_cpufreq_soc_data *sd = qcom_cpufreq.soc_data;
	struct cpufreq_frequency_table *pos;
	int cpu = cpumask_first(policy->cpus);

	writel(0, data->base + sd->reg_perf_state);
	usleep_range(5000, 6000);
	a6l_log("A6L_LADDER d%d idx 0 (%u kHz): ~%lu MHz cprh_status=%x saw_pmic_sts=%x\n", dom,
		data->a6l_row0_khz, a6l_measure_mhz(cpu), a6l_rd(cprh_sts[dom]), a6l_rd(saw_sts[dom]));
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
	a6l_selftest_ladder(policy, dom);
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
{
	struct platform_device *pdev = cpufreq_get_driver_data();
	struct device *dev = &pdev->dev;
	struct of_phandle_args args;
	struct device_node *cpu_np;
	struct device *cpu_dev;
	struct qcom_cpufreq_data *data;
	u32 reg_dcvs_ctrl = qcom_cpufreq.soc_data->reg_dcvs_ctrl;
	int cpu_count, ret, index;

	cpu_dev = get_cpu_device(policy->cpu);
	if (!cpu_dev) {
		pr_err("%s: failed to get cpu%d device\n", __func__,
		       policy->cpu);
		return -ENODEV;
	}

	cpu_np = of_cpu_device_node_get(policy->cpu);
	if (!cpu_np)
		return -EINVAL;

	ret = of_parse_phandle_with_args(cpu_np, "qcom,freq-domain",
					 "#freq-domain-cells", 0, &args);
	of_node_put(cpu_np);
	if (ret)
		return ret;

	index = args.args[0];
	if (!(a6l_domains & BIT(index))) {
		a6l_log("A6L_STEP domain %d skipped (a6l_domains=0x%x): cpu%u stays at the boot clock\n",
			 index, a6l_domains, policy->cpu);
		return -ENODEV;
	}
	{
		char w[64];

		snprintf(w, sizeof(w), "domain %d cpu_init (policy cpu%u)", index, policy->cpu);
		if (a6l_step(20 + 20 * index, w))
			return -EAGAIN;
	}
	data = &qcom_cpufreq.data[index];
	policy->driver_data = data;

	if (reg_dcvs_ctrl && readl_relaxed(data->base + reg_dcvs_ctrl) & 0x1)
		data->per_core_dcvs = true;

	cpu_count = qcom_get_related_cpus(index, policy->cpus);

	policy->dvfs_possible_from_any_cpu = true;
	policy->transition_delay_us = 1000;	/* S38 */

	if (!qcom_cpufreq.soc_data->uses_tz) {
		ret = qcom_cpufreq_hw_osm_setup(cpu_dev, policy, cpu_count, index);
		if (ret) {
			dev_err(dev, "Cannot setup the OSM for CPU%d: %d\n", policy->cpu, ret);
			return ret;
		}
	}

	/* HW should be in enabled state to proceed */
	if (!(readl_relaxed(data->base + qcom_cpufreq.soc_data->reg_enable) & 0x1)) {
		dev_err(dev, "Domain-%d cpufreq hardware not enabled\n", index);
		return -ENODEV;
	}

	if (a6l_step(29 + 20 * index, "read back LUT / build frequency table"))
		return -EAGAIN;
	ret = qcom_cpufreq_hw_read_lut(cpu_dev, policy);
	if (ret) {
		dev_err(dev, "Domain-%d failed to read LUT\n", index);
		return ret;
	}

	ret = dev_pm_opp_get_opp_count(cpu_dev);
	if (ret <= 0) {
		dev_err(cpu_dev, "Failed to add OPPs\n");
		return -ENODEV;
	}


	if (a6l_selftest)
		a6l_selftest_run(policy, index);

	return qcom_cpufreq_hw_lmh_init(policy, index);
}

static void qcom_cpufreq_hw_cpu_exit(struct cpufreq_policy *policy)
{
	struct device *cpu_dev = get_cpu_device(policy->cpu);
	struct qcom_cpufreq_data *data = policy->driver_data;

	dev_pm_opp_remove_all_dynamic(cpu_dev);
	dev_pm_opp_of_cpumask_remove_table(policy->related_cpus);
	qcom_cpufreq_hw_lmh_exit(data);
	kfree(policy->freq_table);
	/* A6L: data is an element of the devm-allocated qcom_cpufreq.data array: not freed here */
}

static void qcom_cpufreq_ready(struct cpufreq_policy *policy)
{
	struct qcom_cpufreq_data *data = policy->driver_data;

	if (data->throttle_irq >= 0)
		enable_irq(data->throttle_irq);
}

static struct cpufreq_driver cpufreq_qcom_hw_driver = {
	.flags		= CPUFREQ_NEED_INITIAL_FREQ_CHECK |
			  CPUFREQ_HAVE_GOVERNOR_PER_POLICY |
			  CPUFREQ_IS_COOLING_DEV,
	.verify		= cpufreq_generic_frequency_table_verify,
	.target_index	= qcom_cpufreq_hw_target_index,
	.get		= qcom_cpufreq_hw_get,
	.init		= qcom_cpufreq_hw_cpu_init,
	.exit		= qcom_cpufreq_hw_cpu_exit,
	.online		= qcom_cpufreq_hw_cpu_online,
	.offline	= qcom_cpufreq_hw_cpu_offline,
	.register_em	= cpufreq_register_em_with_opp,
	.fast_switch    = qcom_cpufreq_hw_fast_switch,
	.name		= "a6l-cpufreq-osm",
	.ready		= qcom_cpufreq_ready,
	.set_boost	= cpufreq_boost_set_sw,
};

static unsigned long qcom_cpufreq_hw_recalc_rate(struct clk_hw *hw, unsigned long parent_rate)
{
	struct qcom_cpufreq_data *data = container_of(hw, struct qcom_cpufreq_data, cpu_clk);

	return qcom_lmh_get_throttle_freq(data);
}

static const struct clk_ops qcom_cpufreq_hw_clk_ops = {
	.recalc_rate = qcom_cpufreq_hw_recalc_rate,
};

static int qcom_cpufreq_hw_driver_probe(struct platform_device *pdev)
{
	const struct qcom_cpufreq_soc_data *soc_data;
	struct clk_hw_onecell_data *clk_data;
	struct device *dev = &pdev->dev;
	struct platform_device *pd_dev;
	struct device_node *pd_node;
	struct device *cpu_dev;
	struct clk *clk;
	int clk_div, i, num_domains, ret;

	cpu_dev = get_cpu_device(0);
	if (!cpu_dev)
		return -EPROBE_DEFER;

	soc_data = of_device_get_match_data(&pdev->dev);
	a6l_log("A6L_STEP probe entered (DT assigned-clocks already applied)\n");
	if (!soc_data)
		return -EINVAL;

	if (!soc_data->uses_tz) {
		/*
		 * When the OSM is not pre-programmed from TZ, we will
		 * need to program the sequencer through SCM calls.
		 */
		if (!qcom_scm_is_available())
			return -EPROBE_DEFER;

		/*
		 * If there are no power-domains, OSM programming cannot be
		 * performed, as in that case, we wouldn't know where to take
		 * the params from...
		 */
		pd_node = of_parse_phandle(cpu_dev->of_node, "power-domains", 0);
		if (!pd_node) {
			ret = PTR_ERR(pd_node);
			dev_err(cpu_dev, "power domain not found: %d\n", ret);
			return ret;
		}

		/*
		 * If the power domain device is not registered yet, then
		 * defer probing this driver until that is available.
		 */
		pd_dev = of_find_device_by_node(pd_node);
		if (!pd_dev || !pd_dev->dev.driver ||
		    !device_is_bound(&pd_dev->dev))
			return -EPROBE_DEFER;
	}

	if (a6l_step(11, "probe entry: before clk_get(xo)"))
		return -EAGAIN;
	clk = clk_get(dev, "xo");
	if (IS_ERR(clk))
		return PTR_ERR(clk);

	xo_rate = clk_get_rate(clk);
	clk_put(clk);

	/* A6L rev 5: look the GPLL0-aux clock up only (no prepare/enable, no rate change at probe) */
	if (a6l_step(12, "probe: before devm_clk_get(alternate) (lookup only)"))
		return -EAGAIN;
	clk = devm_clk_get(dev, "alternate");
	if (IS_ERR(clk))
		return PTR_ERR(clk);
	a6l_alt_clk = clk;

	clk_div = soc_data->clk_hw_div ? soc_data->clk_hw_div : 1;
	cpu_hw_rate = clk_get_rate(clk) / clk_div;
	if (xo_rate != 19200000) {
		dev_err(dev, "A6L_OSM: unexpected xo %lu Hz\n", xo_rate);
		return -EINVAL;
	}

	cpufreq_qcom_hw_driver.driver_data = pdev;

	a6l_log("A6L_STEP probe: alternate (hmss_gpll0) %lu Hz, xo %lu Hz\n", cpu_hw_rate, xo_rate);
	if (a6l_step(1, "probe: clocks ok"))
		return -EAGAIN;
	if (a6l_step(2, "probe: speed bin fuse + OPP supported-hw"))
		return -EAGAIN;
	/* A6L S2: speed bin -> OPP supported-hw, only bins 0/1 */
	if (a6l_speed_bin == ~0U) {
		u32 bin;
		int cpu;

		if (a6l_step(7, "probe: before nvmem speed-bin read (qfprom row 38)"))
			return -EAGAIN;
		ret = nvmem_cell_read_variable_le_u32(dev, "speedbin", &bin);
		if (ret)
			return dev_err_probe(dev, ret, "A6L_OSM: cannot read the speed bin fuse\n");
		dev_info(dev, "A6L_OSM: speed bin %u, caps pwr %u kHz perf %u kHz, guard %d, osm_clk_setup %d\n",
			 bin, max_pwr_khz, max_perf_khz, boot_freq_guard, osm_clk_setup);
		if (bin > 1) {
			dev_err(dev, "A6L_OSM: speed bin %u not supported by this table (bins 0/1 only)\n", bin);
			return -ENODEV;
		}
		if (a6l_step(8, "probe: before dev_pm_opp_set_config(supported-hw) on every CPU (OPP tables created)"))
			return -EAGAIN;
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
		if (a6l_step(9, "probe: OPP supported-hw set on every CPU (no hardware access)"))
			return -EAGAIN;
	}

	/* A6L S5: OSM core clock */
	if (a6l_step(3, osm_clk_setup ? "probe: OSM core clock (APCS LMH RCG) -> 200 MHz WRITE" :
			"probe: OSM core clock (APCS LMH RCG) read only"))
		return -EAGAIN;
	ret = a6l_osm_clk_setup(dev);
	if (ret)
		return ret;
	if (a6l_step(4, a6l_saw_init ? "probe: L2 SAW AVS ctl/limit (stock msm_spm values)" : "probe: L2 SAW AVS init skipped (a6l_saw_init=0)"))
		return -EAGAIN;
	if (a6l_saw_init)
		a6l_saw_setup();

	/* Check for optional interconnect paths on CPU0 */
	ret = dev_pm_opp_of_find_icc_paths(cpu_dev, NULL);
	if (ret)
		return dev_err_probe(dev, ret, "Failed to find icc paths\n");

	if (soc_data->num_freq_domains)
		num_domains = soc_data->num_freq_domains;
	else
		for (num_domains = 0; num_domains < MAX_FREQ_DOMAINS; num_domains++)
			if (!platform_get_resource(pdev, IORESOURCE_MEM, num_domains))
				break;

	qcom_cpufreq.data = devm_kzalloc(dev, sizeof(struct qcom_cpufreq_data) * num_domains,
					 GFP_KERNEL);
	if (!qcom_cpufreq.data)
		return -ENOMEM;

	qcom_cpufreq.soc_data = of_device_get_match_data(dev);
	if (!qcom_cpufreq.soc_data)
		return -ENODEV;

	clk_data = devm_kzalloc(dev, struct_size(clk_data, hws, num_domains), GFP_KERNEL);
	if (!clk_data)
		return -ENOMEM;

	clk_data->num = num_domains;

	for (i = 0; i < num_domains; i++) {
		struct qcom_cpufreq_data *data = &qcom_cpufreq.data[i];
		struct clk_init_data clk_init = {};
		void __iomem *base;

		base = devm_platform_ioremap_resource(pdev, i);
		if (IS_ERR(base)) {
			dev_err(dev, "Failed to map resource index %d\n", i);
			return PTR_ERR(base);
		}

		data->base = base;

		/* Register CPU clock for each frequency domain */
		clk_init.name = kasprintf(GFP_KERNEL, "a6l_osm%d", i);
		if (!clk_init.name)
			return -ENOMEM;

		clk_init.flags = CLK_GET_RATE_NOCACHE;
		clk_init.ops = &qcom_cpufreq_hw_clk_ops;
		data->cpu_clk.init = &clk_init;

		ret = devm_clk_hw_register(dev, &data->cpu_clk);
		if (ret < 0) {
			dev_err(dev, "Failed to register clock %d: %d\n", i, ret);
			kfree(clk_init.name);
			return ret;
		}

		clk_data->hws[i] = &data->cpu_clk;
		kfree(clk_init.name);
	}

	ret = devm_of_clk_add_hw_provider(dev, of_clk_hw_onecell_get, clk_data);
	if (ret < 0) {
		dev_err(dev, "Failed to add clock provider\n");
		return ret;
	}

	if (a6l_step(5, (a6l_set_alt && cpu_hw_rate != 300000000) ?
		     "probe: clk_set_rate(HMSS_GPLL0 = gold boot clock source, 300 MHz)" : "probe: HMSS_GPLL0 change skipped"))
		return -EAGAIN;
	if (a6l_set_alt && cpu_hw_rate != 300000000) {
		ret = clk_set_rate(a6l_alt_clk, 300000000);
		cpu_hw_rate = clk_get_rate(a6l_alt_clk);
		a6l_log("A6L_STEP 5 done: rc=%d alternate now %lu Hz\n", ret, cpu_hw_rate);
		a6l_snap("after HMSS_GPLL0 change");
	}
	if (a6l_step(6, "probe: cpufreq_register_driver (policy init per cluster follows)"))
		return -EAGAIN;
	ret = cpufreq_register_driver(&cpufreq_qcom_hw_driver);
	if (!ret)
		a6l_probed_ok = true;
	if (ret)
		dev_err(dev, "CPUFreq HW driver failed to register\n");
	else
		dev_dbg(dev, "QCOM CPUFreq HW driver initialized\n");

	return ret;
}

static void qcom_cpufreq_hw_driver_remove(struct platform_device *pdev)
{
	cpufreq_unregister_driver(&cpufreq_qcom_hw_driver);
}

static struct platform_driver qcom_cpufreq_hw_driver = {
	.probe = qcom_cpufreq_hw_driver_probe,
	.remove = qcom_cpufreq_hw_driver_remove,
	.driver = {
		.name = "a6l-cpufreq-osm",
		.of_match_table = qcom_cpufreq_hw_match,
	},
};

static int __init qcom_cpufreq_hw_init(void)
{
	if (a6l_step(0, a6l_drop_assigned_clocks ?
		     "module init: drop DT assigned-clocks, then register the platform driver (no clock change at bind)" :
		     "module init: registering the platform driver (DT assigned-clocks HMSS_GPLL0 -> 300 MHz apply at bind)"))
		return -EAGAIN;
	if (a6l_drop_assigned_clocks) {
		struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,sdm660-cpufreq-hw");
		static const char * const props[] = { "assigned-clocks", "assigned-clock-rates" };
		int i;

		for (i = 0; np && i < ARRAY_SIZE(props); i++) {
			struct property *pp = of_find_property(np, props[i], NULL);

			a6l_log("A6L_STEP 0: %s %s: %d\n", props[i], pp ? "removed" : "absent",
				 pp ? of_remove_property(np, pp) : 0);
		}
		of_node_put(np);
	}
	if (a6l_step(13, "module init: before platform_driver_register (driver core binds the device next)"))
		return -EAGAIN;
	{
		int r = platform_driver_register(&qcom_cpufreq_hw_driver);

		if (r)
			return r;
		if (!a6l_probed_ok) {
			a6l_log("A6L_STEP module init: device not bound (stopped or failed probe): unregistering, module unloads\n");
			platform_driver_unregister(&qcom_cpufreq_hw_driver);
			return -EAGAIN;
		}
		return 0;
	}
}
module_init(qcom_cpufreq_hw_init);
/* A6L: no module_exit: once an OSM domain is enabled it stays enabled, so the module is not unloadable */

MODULE_DESCRIPTION("A6L SDM660 OSM/CPRh cpufreq (out-of-tree, cpufreq-20261007; from SoMainline qcom-cpufreq-hw)");
MODULE_LICENSE("GPL v2");
