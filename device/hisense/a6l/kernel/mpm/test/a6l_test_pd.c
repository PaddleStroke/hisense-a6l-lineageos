// SPDX-License-Identifier: GPL-2.0
/*
 * QEMU-only stand-in for the PSCI system power domain (qemu-mpm-test.py): an IRQ-safe generic power domain with no
 * hardware behind it, so the MPM driver's "consumer of its power domain" path (a6l-mpm-system-pd-consumer.patch) can
 * be exercised where QEMU's PSCI cannot (no OS-initiated mode). Never installed on the phone.
 */
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>
#include <linux/pm_domain.h>

static int a6l_test_pd_off(struct generic_pm_domain *pd)
{
	pr_info("A6L_TESTPD: power off\n");
	return 0;
}

static int a6l_test_pd_on(struct generic_pm_domain *pd)
{
	pr_info("A6L_TESTPD: power on\n");
	return 0;
}

static struct generic_pm_domain a6l_test_pd = {
	.name = "a6l-test-system-pd",
	.flags = GENPD_FLAG_IRQ_SAFE,
	.power_off = a6l_test_pd_off,
	.power_on = a6l_test_pd_on,
};

static int a6l_test_pd_probe(struct platform_device *pdev)
{
	int ret = pm_genpd_init(&a6l_test_pd, NULL, false);

	if (ret)
		return ret;
	return of_genpd_add_provider_simple(pdev->dev.of_node, &a6l_test_pd);
}

static const struct of_device_id a6l_test_pd_match[] = {
	{ .compatible = "a6l,test-pd" },
	{ }
};
MODULE_DEVICE_TABLE(of, a6l_test_pd_match);

static struct platform_driver a6l_test_pd_driver = {
	.probe = a6l_test_pd_probe,
	.driver = { .name = "a6l_test_pd", .of_match_table = a6l_test_pd_match, .suppress_bind_attrs = true },
};
builtin_platform_driver(a6l_test_pd_driver);
MODULE_DESCRIPTION("QEMU stand-in power domain for the A6L MPM test");
MODULE_LICENSE("GPL");
