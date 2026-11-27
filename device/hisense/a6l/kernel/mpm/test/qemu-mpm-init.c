// QEMU init for the MPM tests (qemu-mpm-test.py). Static, bionic. Kernel command line switches:
//   a6l_insmod=1  load /irq-qcom-mpm.ko after 5 s (the 26 Nov "driver as a vendor module" case)
//   a6l_testpd=1  load /a6l_test_pd.ko first (stand-in for the PSCI system power domain)
//   a6l_pmtest=1  run a test suspend (pm_test=platform, freeze: devices suspended down to the noirq phase, 5 s, resume)
// Prints MPMTEST_* lines and sysfs/debugfs state, then powers off.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

static void cat(const char *path, int max)
{
	char b[4096]; int f = open(path, O_RDONLY), total = 0; ssize_t n;
	printf("MPMTEST_FILE %s%s\n", path, f < 0 ? " (absent)" : "");
	if (f < 0) return;
	while (total < max && (n = read(f, b, sizeof(b))) > 0) { fwrite(b, 1, (size_t)n, stdout); total += (int)n; }
	close(f); printf("\nMPMTEST_END\n");
}

static void value(const char *name, const char *path)      // first word of a small file
{
	char b[128] = { 0 }; int f = open(path, O_RDONLY);
	if (f >= 0) { if (read(f, b, sizeof(b) - 1) < 0) b[0] = 0; close(f); }
	b[strcspn(b, " \t\r\n")] = 0;
	printf("MPMTEST_VALUE %s = %s\n", name, f < 0 ? "absent" : b);
}

static void deferred(const char *name)                     // deferred devices, without QEMU's own gpio-keys (no pl061 driver)
{
	char line[512]; int n = 0; FILE *f = fopen("/sys/kernel/debug/devices_deferred", "r");
	while (f && fgets(line, sizeof(line), f)) if (strncmp(line, "gpio-keys\t", 10) && line[0] != '\n') n++;
	if (f) fclose(f);
	printf("MPMTEST_VALUE %s = %d\n", name, f ? n : -1);
}

static void ls(const char *path)
{
	DIR *d = opendir(path); struct dirent *e;
	printf("MPMTEST_DIR %s:", path);
	if (!d) { printf(" (absent)\n"); return; }
	while ((e = readdir(d))) if (e->d_name[0] != '.') printf(" %s", e->d_name);
	printf("\n"); closedir(d);
}

static int wr(const char *path, const char *v)
{
	int f = open(path, O_WRONLY), r = -1, e = 0;
	if (f >= 0) { r = (int)write(f, v, strlen(v)); e = errno; close(f); } else e = errno;
	printf("MPMTEST_WRITE %s <- %s : %s\n", path, v, r < 0 ? strerror(e) : "ok");
	return r;
}

static void insmod(const char *path)
{
	int f = open(path, O_RDONLY), r = (int)syscall(SYS_finit_module, f, "", 0);
	printf("MPMTEST_INSMOD %s rc=%d (%s)\n", path, r, r ? strerror(errno) : "ok");
	close(f);
}

int main(void)
{
	char cmd[4096] = { 0 }; int f;

	mount("proc", "/proc", "proc", 0, NULL); mount("sysfs", "/sys", "sysfs", 0, NULL);
	mount("debugfs", "/sys/kernel/debug", "debugfs", 0, NULL);
	f = open("/dev/console", O_RDWR); if (f >= 0) { dup2(f, 1); dup2(f, 2); if (f > 2) close(f); }
	setvbuf(stdout, NULL, _IONBF, 0);
	f = open("/proc/cmdline", O_RDONLY); if (f >= 0) { if (read(f, cmd, sizeof(cmd) - 1) < 0) cmd[0] = 0; close(f); }
	printf("MPMTEST_START %s", cmd);
	cat("/sys/kernel/debug/devices_deferred", 8192);
	if (strstr(cmd, "a6l_testpd=1")) insmod("/a6l_test_pd.ko");
	if (strstr(cmd, "a6l_insmod=1")) { sleep(5); insmod("/irq-qcom-mpm.ko"); }
	sleep(4);
	cat("/sys/kernel/debug/devices_deferred", 8192); deferred("deferred_after");
	cat("/proc/interrupts", 16384);
	cat("/sys/kernel/debug/pm_genpd/pm_genpd_summary", 16384);
	ls("/sys/bus/platform/drivers/qcom_mpm"); ls("/sys/bus/platform/drivers/sdm660-pinctrl");
	ls("/sys/bus/platform/drivers/spmi_pmic_arb"); ls("/sys/bus/platform/drivers/gpio-keys");
	ls("/sys/bus/platform/drivers/qcom_apcs_ipc"); ls("/sys/class/input"); ls("/sys/bus/spmi/devices");
	cat("/sys/kernel/debug/wakeup_sources", 4096);
	value("power_offs_before", "/sys/module/irq_qcom_mpm/parameters/a6l_power_offs");
	if (strstr(cmd, "a6l_pmtest=1")) {
		wr("/sys/power/pm_test", "platform");   // "core" is refused for suspend-to-idle; "platform" stops after the noirq phase
		wr("/sys/power/state", "freeze");
		value("suspend_success", "/sys/power/suspend_stats/success"); value("suspend_fail", "/sys/power/suspend_stats/fail");
		value("power_offs_after", "/sys/module/irq_qcom_mpm/parameters/a6l_power_offs");
		cat("/proc/interrupts", 16384);
		cat("/sys/kernel/debug/pm_genpd/pm_genpd_summary", 16384);
	}
	printf("MPMTEST_DONE\n");
	sync(); reboot(RB_POWER_OFF);
	return 0;
}
