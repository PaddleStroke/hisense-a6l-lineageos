// SPDX-License-Identifier: GPL-2.0-only
/*
 * a6l_warmreset - A6L crash-capture helper (crash-20261009, DIAGNOSTIC, not in the ROM).
 *
 * 1. At load: reads and prints the PM660 PON registers (power-on/power-off/warm-reset/fault reasons of the LAST reset,
 *    PS_HOLD reset type, KPDPWR S2 reset type). Read-only unless apply=1. Reading them right after an unexplained reset
 *    tells KPDPWR long press (user) from PS_HOLD (software/TZ/watchdog bite) from a PMIC fault (UVLO, OTST, S3).
 * 2. apply=1: sets the PS_HOLD reset type to WARM_RESET, so that every PS_HOLD reset (panic -> emergency_restart,
 *    sysrq-b, a watchdog bite routed through PS_HOLD) keeps DDR in self-refresh and ramoops (recorder_mem 0xb0180000)
 *    can survive. Without this, the type is whatever the bootloader left (pm8941-pwrkey only sets it from the reboot
 *    notifier, which panic and sysrq-b skip, and it chooses HARD_RESET unless reboot_mode=warm).
 * 3. kpdpwr_warm=1 (with apply=1): sets the KPDPWR S2 (long-press) reset type to WARM_RESET, so a manual long press
 *    out of a hang also keeps DDR. The PMIC stage-3 reset (longer press) remains the hard fallback.
 * 4. direct_pshold=1: registers a restart handler at priority 130 (above PSCI's 129) that drops PS_HOLD directly
 *    (MPM PS_HOLD 0x010ac000, the stock msm-poweroff path), because PSCI 1.0 SYSTEM_RESET in TZ may force a hard reset.
 *    If the write has no effect within 500 ms, the handler returns and PSCI resets as before.
 *
 * Register offsets: PON gen2 layout (qpnp-power-on.c / pm8941-pwrkey.c), PON base from the DT node "qcom,pm8998-pon".
 * Nothing here is written unless apply=1. rmmod restores the PS_HOLD/S2 types read at load.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/reboot.h>
#include <linux/regmap.h>

static bool apply;
module_param(apply, bool, 0444);
MODULE_PARM_DESC(apply, "write the PS_HOLD reset type = WARM (default 0 = read-only report)");
static bool kpdpwr_warm;
module_param(kpdpwr_warm, bool, 0444);
MODULE_PARM_DESC(kpdpwr_warm, "with apply=1: KPDPWR S2 (long press) reset type = WARM");
static bool direct_pshold;
module_param(direct_pshold, bool, 0444);
MODULE_PARM_DESC(direct_pshold, "restart handler prio 130: drop PS_HOLD directly before PSCI");

#define PON_REV2		0x01
#define PON_REASON1		0x08
#define PON_WARM_RESET_REASON1	0x0a
#define PON_WARM_RESET_REASON2	0x0b
#define PON_POFF_REASON1	0x0c
#define PON_POFF_REASON2	0x0d
#define PON_SOFT_RESET_REASON1	0x0e
#define PON_SOFT_RESET_REASON2	0x0f
#define PON_KPDPWR_S1_TIMER	0x40
#define PON_KPDPWR_S2_TIMER	0x41
#define PON_KPDPWR_S2_CNTL	0x42
#define PON_KPDPWR_S2_CNTL2	0x43
#define PON_PS_HOLD_RST_CTL	0x5a
#define PON_PS_HOLD_RST_CTL2	0x5b
#define PON_FAULT_REASON1	0xc8
#define PON_FAULT_REASON2	0xc9
#define PON_S3_RESET_REASON	0xca
#define PON_EN			BIT(7)
#define PON_TYPE_MASK		0x0f
#define TYPE_WARM		1

#define MPM_PS_HOLD		0x010ac000

static struct regmap *map;
static u32 base;
static unsigned int rev, orig_ps_type = 0xff, orig_s2_type = 0xff;
static void __iomem *ps_hold;

static const char *type_name(unsigned int t)
{
	switch (t & PON_TYPE_MASK) {
	case 1: return "WARM_RESET";
	case 4: return "SHUTDOWN";
	case 5: return "DVDD_SHUTDOWN";
	case 7: return "HARD_RESET";
	case 8: return "DVDD_HARD_RESET";
	default: return "other";
	}
}

static unsigned int rd(unsigned int off)
{
	unsigned int v = 0xff;

	if (regmap_read(map, base + off, &v))
		return 0xff;
	return v;
}

/* PS_HOLD and S2 type updates: clear enable, wait >= 3 sleep-clock cycles, write type, re-enable (as pm8941-pwrkey) */
static int set_type(unsigned int ctl, unsigned int en_reg, unsigned int type)
{
	int ret = regmap_update_bits(map, base + en_reg, PON_EN, 0);

	usleep_range(200, 1000);
	ret = ret ?: regmap_update_bits(map, base + ctl, PON_TYPE_MASK, type);
	ret = ret ?: regmap_update_bits(map, base + en_reg, PON_EN, PON_EN);
	return ret;
}

static void report(const char *when)
{
	pr_info("a6l_warmreset %s: PON@0x%x rev2=0x%02x PON_REASON1=0x%02x (b0 HARD_RESET b1 SMPL b2 RTC b3 DC b4 USB b5 PON1 b6 CBL b7 KPDPWR)\n",
		when, base, rev, rd(PON_REASON1));
	pr_info("a6l_warmreset %s: WARM_RESET_REASON1=0x%02x REASON2=0x%02x POFF_REASON1=0x%02x POFF_REASON2=0x%02x SOFT_RESET1=0x%02x SOFT_RESET2=0x%02x\n",
		when, rd(PON_WARM_RESET_REASON1), rd(PON_WARM_RESET_REASON2), rd(PON_POFF_REASON1),
		rd(PON_POFF_REASON2), rd(PON_SOFT_RESET_REASON1), rd(PON_SOFT_RESET_REASON2));
	pr_info("a6l_warmreset %s:   (REASON1 bits: b0 SOFT b1 PS_HOLD b2 PMIC_WD b3 GP1 b4 GP2 b5 KPDPWR+RESIN b6 RESIN b7 KPDPWR; POFF2: b0 CHARGER b1 TFT b2 UVLO b3 OTST3 b4 STAGE3)\n",
		when);
	pr_info("a6l_warmreset %s: FAULT_REASON1=0x%02x FAULT_REASON2=0x%02x S3_RESET_REASON=0x%02x\n",
		when, rd(PON_FAULT_REASON1), rd(PON_FAULT_REASON2), rd(PON_S3_RESET_REASON));
	pr_info("a6l_warmreset %s: PS_HOLD type=0x%02x (%s) en=0x%02x; KPDPWR S1_TIMER=0x%02x S2_TIMER=0x%02x S2 type=0x%02x (%s) en=0x%02x\n",
		when, rd(PON_PS_HOLD_RST_CTL), type_name(rd(PON_PS_HOLD_RST_CTL)),
		rd(rev ? PON_PS_HOLD_RST_CTL2 : PON_PS_HOLD_RST_CTL), rd(PON_KPDPWR_S1_TIMER),
		rd(PON_KPDPWR_S2_TIMER), rd(PON_KPDPWR_S2_CNTL), type_name(rd(PON_KPDPWR_S2_CNTL)),
		rd(PON_KPDPWR_S2_CNTL2));
}

static int a6l_restart(struct notifier_block *nb, unsigned long mode, void *cmd)
{
	if (ps_hold) {
		writel(0, ps_hold);
		mdelay(500);
		pr_emerg("a6l_warmreset: PS_HOLD write had no effect, falling back to PSCI\n");
	}
	return NOTIFY_DONE;
}

static struct notifier_block a6l_restart_nb = {
	.notifier_call = a6l_restart,
	.priority = 130,
};

static int __init a6l_warmreset_init(void)
{
	struct device_node *np = of_find_compatible_node(NULL, NULL, "qcom,pm8998-pon");
	struct platform_device *pdev;
	int ret;

	if (!np)
		return -ENODEV;
	ret = of_property_read_u32(np, "reg", &base);
	pdev = of_find_device_by_node(np);
	of_node_put(np);
	if (ret || !pdev || !pdev->dev.parent)
		return -ENODEV;
	map = dev_get_regmap(pdev->dev.parent, NULL);
	put_device(&pdev->dev);
	if (!map)
		return -ENODEV;
	rev = rd(PON_REV2);
	report("load");
	orig_ps_type = rd(PON_PS_HOLD_RST_CTL) & PON_TYPE_MASK;
	orig_s2_type = rd(PON_KPDPWR_S2_CNTL) & PON_TYPE_MASK;

	if (apply) {
		ret = set_type(PON_PS_HOLD_RST_CTL, rev ? PON_PS_HOLD_RST_CTL2 : PON_PS_HOLD_RST_CTL, TYPE_WARM);
		if (!ret && kpdpwr_warm)
			ret = set_type(PON_KPDPWR_S2_CNTL, PON_KPDPWR_S2_CNTL2, TYPE_WARM);
		if (ret)
			pr_err("a6l_warmreset: PON write failed %d\n", ret);
		report("applied");
	}
	if (direct_pshold) {
		ps_hold = ioremap(MPM_PS_HOLD, 4);
		if (ps_hold && !register_restart_handler(&a6l_restart_nb))
			pr_info("a6l_warmreset: direct PS_HOLD restart handler at priority 130\n");
		else if (ps_hold) {
			iounmap(ps_hold);
			ps_hold = NULL;
		}
	}
	return 0;
}

static void __exit a6l_warmreset_exit(void)
{
	if (ps_hold) {
		unregister_restart_handler(&a6l_restart_nb);
		iounmap(ps_hold);
	}
	if (apply) {
		if (orig_ps_type != 0xf)
			set_type(PON_PS_HOLD_RST_CTL, rev ? PON_PS_HOLD_RST_CTL2 : PON_PS_HOLD_RST_CTL, orig_ps_type);
		if (kpdpwr_warm && orig_s2_type != 0xf)
			set_type(PON_KPDPWR_S2_CNTL, PON_KPDPWR_S2_CNTL2, orig_s2_type);
		report("restored");
	}
}

module_init(a6l_warmreset_init);
module_exit(a6l_warmreset_exit);
MODULE_DESCRIPTION("A6L diagnostic: PON reset reasons + warm PS_HOLD/KPDPWR reset for ramoops retention");
MODULE_LICENSE("GPL");
