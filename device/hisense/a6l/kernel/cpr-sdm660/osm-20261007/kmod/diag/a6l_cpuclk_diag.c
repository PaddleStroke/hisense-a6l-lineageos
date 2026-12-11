// SPDX-License-Identifier: GPL-2.0-only
/*
 * a6l_cpuclk_diag - READ-ONLY snapshot of the SDM660 CPU clock / OSM / CPRh state left by the boot chain
 * (A6L cpufreq-20261007, stage 0). It writes NO hardware register. Load, read dmesg ("A6L_DIAG"), rmmod.
 *
 * groups= bitmask (default 0x1):
 *   0x1  OSM domains (0x179c1000/0x179c3000, the registers the stock clk-cpu-osm driver reads from EL1),
 *        CPRh controllers (0x179c8000/0x179c4000), L2 SAW4 PMIC status (stock qcom,cpr-panic-reg-addr-list)
 *   0x2  APCS cluster clock mux CMD/CFG_RCGR (0x17911050 / 0x17811050: same 4 KiB pages as the APCS global block the
 *        running kernel already uses, qcom,sdm660-apcs-hmss-global) and the APCS common LMH/OSM clock RCG (0x179d112c,
 *        which the stock kernel itself reprograms from EL1 on every boot). Low risk.
 *   0x8  cluster PLL pages (0x17916000 / 0x17816000): optional, never accessed by the a6l modules at default settings.
 * rev 6 (7 Oct): registers the a6l modules touch that had NEVER been read on the phone, one group per load:
 *   0x10 L2 SAW (0x17912000 / 0x17812000) offsets 0x0 0xc 0x40 0x44 0x900 0x904 0x908 0x90c 0xc0c 0xc14 0xfd0
 *        (read by the rev 3-5 snapshots just before every freeze; written by the SAW AVS init at OSM step 4)
 *   0x20 GCC hmss_gpll0_clk_src CMD/CFG 0x14805c / 0x148060 (rev 4/5 snapshot)
 *   0x40 OSM domain timer/FSM registers written at OSM steps 26/46 (0x74-0xbc range not yet read)
 *   0x80 CPRh GCNT 0xa0-0xbc and TARGET_QUOT 0x840-0x87c (written at genpd attach, OSM steps 21/41)
 *   0x100 APM controller page 0x179d0000-0x1c, SAW L2 0xc00/0xc04/0xc10/0xc1c, CPRh 0x3aa4-0x3ab0 (status decoded)
 * After each group the module waits 20 s and checks that every online CPU still answers an IPI (A6L_DIAG alive ...),
 * so a delayed death (e.g. an XPU violation handled by TZ some time after the access) is attributed to that group.
 *   0x4  CPU speed estimate: a dependent-ADD chain timed on CPU0 (silver) and CPU4 (gold), IRQs off ~10-50 ms.
 */
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/kernel.h>
#include <linux/ktime.h>
#include <linux/module.h>
#include <linux/smp.h>

static unsigned int groups = 0x1;
module_param(groups, uint, 0444);
MODULE_PARM_DESC(groups, "0x1 OSM/CPRh/SAW, 0x2 APCS RCG + LMH RCG, 0x4 speed, 0x8 PLLs, 0x10 SAW ext, 0x20 GCC hmss_gpll0, 0x40 OSM FSM regs, 0x80 CPRh GCNT/QUOT, 0x100 APM ctl + SAW ID/SECURE + CPRh status/band");

static void dump(const char *tag, phys_addr_t base, const u32 *offs, int n)
{
	void __iomem *p = ioremap(base, 0x1000);
	int i;

	if (!p) {
		pr_err("A6L_DIAG %s: ioremap 0x%llx failed\n", tag, (u64)base);
		return;
	}
	for (i = 0; i < n; i++)
		pr_info("A6L_DIAG %s 0x%08llx = 0x%08x\n", tag, (u64)(base + offs[i]), readl(p + offs[i]));
	iounmap(p);
}

static void dump_osm(int d, phys_addr_t base)
{
	static const u32 ctl[] = { 0x4, 0x0c, 0x1c, 0x20, 0x24, 0x2c, 0x30, 0x34, 0x48, 0x70, 0xa4, 0xc0, 0xb04, 0xf00, 0xf04, 0xf10 };
	void __iomem *p = ioremap(base, 0x1000);
	char tag[16];
	int i;

	if (!p)
		return;
	snprintf(tag, sizeof(tag), "osm%d", d);
	for (i = 0; i < ARRAY_SIZE(ctl); i++)
		pr_info("A6L_DIAG %s +0x%03x = 0x%08x\n", tag, ctl[i], readl(p + ctl[i]));
	for (i = 0; i < 10; i++) {
		u32 o = 0x150 + i * 32;

		pr_info("A6L_DIAG %s lut%d idx=0x%x freq=0x%08x volt=0x%08x override=0x%08x spare=0x%x\n", tag, i,
			readl(p + o), readl(p + o + 4), readl(p + o + 8), readl(p + o + 0xc), readl(p + o + 0x14));
	}
	iounmap(p);
}

static void dump_cprh(int c, phys_addr_t base)
{
	static const u32 regs[] = { 0x0, 0x4, 0x8, 0x7f8, 0x3aa0, 0x3aa4 };
	void __iomem *p = ioremap(base, 0x4000);
	int i;

	if (!p)
		return;
	for (i = 0; i < ARRAY_SIZE(regs); i++)
		pr_info("A6L_DIAG cprh%d +0x%04x = 0x%08x\n", c, regs[i], readl(p + regs[i]));
	for (i = 0; i < 10; i++)
		pr_info("A6L_DIAG cprh%d corner%d (+0x%04x) = 0x%08x\n", c, i, 0x3a00 + 4 * i, readl(p + 0x3a00 + 4 * i));
	iounmap(p);
}

/* 64 dependent ADDs per iteration: ~1 cycle each on both Kryo 260 clusters (A53/A73 derived) */
static void speed_fn(void *arg)
{
	u64 *res = arg, x = 0, iters = 200000, i, t0, t1;
	unsigned long flags;

	local_irq_save(flags);
	t0 = ktime_get_ns();
	for (i = 0; i < iters; i++)
		asm volatile(".rept 64\n\tadd %0, %0, #1\n\t.endr" : "+r"(x));
	t1 = ktime_get_ns();
	local_irq_restore(flags);
	res[0] = t1 - t0;
	res[1] = x;
}

static DEFINE_PER_CPU(unsigned long, a6l_stamp);
static call_single_data_t a6l_csd[NR_CPUS];
static void a6l_stamp_fn(void *info) { this_cpu_write(a6l_stamp, (unsigned long)info); }

static void alive_wait(const char *tag, int secs)
{
	static unsigned long gen;
	int s, cpu;

	for (s = 0; s < secs; s += 5) {
		unsigned long want = 0, got = 0;

		msleep(5000);
		gen++;
		for_each_online_cpu(cpu) {
			want |= BIT(cpu);
			INIT_CSD(&a6l_csd[cpu], a6l_stamp_fn, (void *)gen);
			smp_call_function_single_async(cpu, &a6l_csd[cpu]);
		}
		msleep(50);
		for_each_online_cpu(cpu)
			if (per_cpu(a6l_stamp, cpu) == gen)
				got |= BIT(cpu);
		pr_emerg("A6L_DIAG alive after %s +%ds: online=0x%lx answered=0x%lx\n", tag, s + 5, want, got);
	}
}

static void dump2(const char *tag, phys_addr_t base, const u32 *offs, int n, int secs)
{
	pr_emerg("A6L_DIAG reading %s (never read before)\n", tag);
	dump(tag, base, offs, n);
	alive_wait(tag, secs);
}

static int __init a6l_diag_init(void)
{
	pr_info("A6L_DIAG start groups=0x%x (read-only)\n", groups);
	if (groups & 0x1) {
		static const u32 saw[] = { 0xc18 };

		dump_osm(0, 0x179c1000);
		dump_osm(1, 0x179c3000);
		dump_cprh(0, 0x179c8000);
		dump_cprh(1, 0x179c4000);
		dump("saw-pwrcl-l2-pmic-sts", 0x17912000, saw, 1);
		dump("saw-perfcl-l2-pmic-sts", 0x17812000, saw, 1);
		alive_wait("group 1 (osm/cprh/saw)", 10);
	}
	if (groups & 0x2) {
		static const u32 rcg[] = { 0x50, 0x54 };
		static const u32 lmh[] = { 0x12c, 0x130 };

		dump("apcs0-rcg", 0x17911000, rcg, 2);
		dump("apcs1-rcg", 0x17811000, rcg, 2);
		dump("apcs-common-lmh-rcg", 0x179d1000, lmh, 2);
		alive_wait("group 2 (apcs mux / lmh)", 10);
	}
	if (groups & 0x8) {
		static const u32 pll[] = { 0x0, 0x4, 0x8, 0xc, 0x10, 0x14, 0x18, 0x1c, 0x24, 0x2c };

		dump("pll0", 0x17916000, pll, ARRAY_SIZE(pll));
		dump("pll1", 0x17816000, pll, ARRAY_SIZE(pll));
	}
	if (groups & 0x10) {
		static const u32 saw[] = { 0x0, 0xc, 0x40, 0x44, 0x900, 0x904, 0x908, 0x90c, 0xc0c, 0xc14, 0xfd0 };

		dump2("saw0-ext", 0x17912000, saw, ARRAY_SIZE(saw), 20);
		dump2("saw1-ext", 0x17812000, saw, ARRAY_SIZE(saw), 20);
	}
	if (groups & 0x20) {
		static const u32 gcc[] = { 0x5c, 0x60 };

		dump2("gcc-hmss-gpll0", 0x148000, gcc, 2, 20);
	}
	if (groups & 0x40) {
		static const u32 osm[] = { 0x74, 0x78, 0x7c, 0x84, 0x88, 0x8c, 0x94, 0x98, 0x9c, 0xa0, 0xa8, 0xac, 0xb0, 0xb4, 0xb8, 0xbc };

		dump2("osm0-fsm", 0x179c1000, osm, ARRAY_SIZE(osm), 20);
		dump2("osm1-fsm", 0x179c3000, osm, ARRAY_SIZE(osm), 20);
	}
	if (groups & 0x80) {
		static const u32 cpr[] = { 0xa0, 0xa4, 0xa8, 0xac, 0xb0, 0xb4, 0xb8, 0xbc,
					   0x840, 0x844, 0x848, 0x84c, 0x850, 0x854, 0x858, 0x85c,
					   0x860, 0x864, 0x868, 0x86c, 0x870, 0x874, 0x878, 0x87c };

		dump2("cprh0-gcnt-quot", 0x179c8000, cpr, ARRAY_SIZE(cpr), 20);
		dump2("cprh1-gcnt-quot", 0x179c4000, cpr, ARRAY_SIZE(cpr), 20);
	}
	if (groups & 0x100) {
		/* rev 13b: APM controller page (stock qcom,apm-mode-ctl 0x179d0004/0x179d0010, apm-ctrl-status 0x179d000c/0x179d0018) */
		static const u32 apm[] = { 0x0, 0x4, 0x8, 0xc, 0x10, 0x14, 0x18, 0x1c };
		/* SAW L2: SECURE, ID (num PMIC data [6:4], PMIC arbiter present [2]), STS2, RST */
		static const u32 sawx[] = { 0xc00, 0xc04, 0xc10, 0xc1c };
		/* CPRh: status (corner [5:0], last voltage [17:6] mV), corner band 0x3aa8+ */
		static const u32 cprh[] = { 0x3aa4, 0x3aa8, 0x3aac, 0x3ab0 };
		void __iomem *p;
		int c, i;

		dump2("apcs-apm-ctl", 0x179d0000, apm, ARRAY_SIZE(apm), 20);
		dump2("saw0-id-secure", 0x17912000, sawx, ARRAY_SIZE(sawx), 10);
		dump2("saw1-id-secure", 0x17812000, sawx, ARRAY_SIZE(sawx), 10);
		for (c = 0; c < 2; c++) {
			pr_emerg("A6L_DIAG reading cprh%d status/band (0x3aa8+ never read before)\n", c);
			p = ioremap(c ? 0x179c4000 : 0x179c8000, 0x4000);
			if (!p)
				continue;
			for (i = 0; i < ARRAY_SIZE(cprh); i++) {
				u32 v = readl(p + cprh[i]);

				pr_info("A6L_DIAG cprh%d +0x%04x = 0x%08x\n", c, cprh[i], v);
				if (cprh[i] == 0x3aa4)
					pr_info("A6L_DIAG cprh%d status: corner %u, last voltage %u mV\n", c, v & 0x3f, (v >> 6) & 0xfff);
			}
			iounmap(p);
			alive_wait(c ? "cprh1 status/band" : "cprh0 status/band", 10);
		}
	}
	if (groups & 0x4) {
		int cpu;

		for (cpu = 0; cpu < 8; cpu += 4) {
			u64 res[2] = { 0, 0 };

			if (!cpu_online(cpu) || smp_call_function_single(cpu, speed_fn, res, 1))
				continue;
			pr_info("A6L_DIAG speed cpu%d: %llu adds in %llu ns -> ~%llu MHz\n", cpu, res[1], res[0],
				res[0] ? res[1] * 1000 / res[0] : 0);
		}
	}
	pr_info("A6L_DIAG done\n");
	return 0;
}

static void __exit a6l_diag_exit(void)
{
}

module_init(a6l_diag_init);
module_exit(a6l_diag_exit);
MODULE_DESCRIPTION("A6L SDM660 CPU clock/OSM/CPRh read-only diagnostics");
MODULE_LICENSE("GPL");
