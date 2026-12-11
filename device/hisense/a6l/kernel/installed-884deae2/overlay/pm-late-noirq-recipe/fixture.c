/*
 * Host fixture for the A6L late/noirq PM prefix candidate.
 * Every PM function below is the ACTUAL kernel body extracted verbatim by replay.py
 * (inc-source/ = candidate, inc-baseline/ = installed ordinary-prefix kernel).
 * Hardware, IRQs, platform ops, runtime PM, device links and scheduling are mocked.
 */
#define CONFIG_PM_DEBUG 1
#define CONFIG_SUSPEND 1
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>

#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define pr_info(...) logline(__VA_ARGS__)
#define pr_warn(...) logline(__VA_ARGS__)
#define pr_err(...) logline(__VA_ARGS__)
#define pm_pr_dbg(...) ((void)0)
#define pm_dev_err(...) ((void)0)
#define trace_suspend_resume(...) ((void)0)
#define trace_device_pm_callback_start(...) ((void)0)
#define trace_device_pm_callback_end(...) ((void)0)
#define TRACE_DEVICE(x) ((void)0)
#define TRACE_RESUME(x) ((void)0)
#define TRACE_SUSPEND(x) ((void)0)
#define TPS(x) x
#define might_sleep() ((void)0)
#define guard(t) (void)
#define BUG_ON(x) assert(!(x))
#define DECLARE_DPM_WATCHDOG_ON_STACK(wd) int wd = 0
#define ECANCELED 125

#define PM_EVENT_ON 0x0000
#define PM_EVENT_FREEZE 0x0001
#define PM_EVENT_SUSPEND 0x0002
#define PM_EVENT_HIBERNATE 0x0004
#define PM_EVENT_QUIESCE 0x0008
#define PM_EVENT_RESUME 0x0010
#define PM_EVENT_RECOVER 0x0080
#define PM_EVENT_RESTORE 0x0040
#define PMSG_ON ((pm_message_t){PM_EVENT_ON})
#define PMSG_SUSPEND ((pm_message_t){PM_EVENT_SUSPEND})
#define PMSG_RESUME ((pm_message_t){PM_EVENT_RESUME})
#define PMSG_RECOVER ((pm_message_t){PM_EVENT_RECOVER})
#define PMSG_RESTORE ((pm_message_t){PM_EVENT_RESTORE})
#define PM_SUSPEND_ON 0
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
enum { TEST_NONE, TEST_CORE, TEST_CPUS, TEST_PLATFORM, TEST_DEVICES, TEST_FREEZER };
enum { SUSPEND_NONE, SUSPEND_FREEZE, SUSPEND_PREPARE, SUSPEND_SUSPEND, SUSPEND_SUSPEND_LATE,
       SUSPEND_SUSPEND_NOIRQ, SUSPEND_RESUME_NOIRQ, SUSPEND_RESUME_EARLY, SUSPEND_RESUME };
enum { SYSTEM_RUNNING, SYSTEM_SUSPEND };
#define DPM_FLAG_MAY_SKIP_RESUME 1

struct list_head { struct list_head *next, *prev; };
static void initlist(struct list_head *h) { h->next = h->prev = h; }
static bool list_empty(struct list_head *h) { return h->next == h; }
static void del(struct list_head *n) { n->prev->next = n->next; n->next->prev = n->prev; }
static void list_move(struct list_head *n, struct list_head *h) { del(n); n->next = h->next; n->prev = h; h->next->prev = n; h->next = n; }
static void tail(struct list_head *n, struct list_head *h) { n->next = h; n->prev = h->prev; h->prev->next = n; h->prev = n; }
static void list_move_tail(struct list_head *n, struct list_head *h) { del(n); tail(n, h); }
/* Kernel list_splice*(list, head) inserts list in order at the front of head. */
static void list_splice_init(struct list_head *a, struct list_head *b) { while (!list_empty(a)) list_move(a->prev, b); }
#define list_splice(a, b) list_splice_init(a, b)
#define INIT_LIST_HEAD(h) initlist(h)

typedef struct { int event; } pm_message_t;
typedef int suspend_state_t;
typedef long long ktime_t;
typedef unsigned long long async_cookie_t;
typedef void (*async_func_t)(void *data, async_cookie_t cookie);
struct device;
typedef int (*pm_callback_t)(struct device *);
struct dev_pm_ops {
	pm_callback_t suspend, resume, suspend_late, resume_early, suspend_noirq, resume_noirq;
	void (*complete)(struct device *);
};
struct dev_pm_domain { struct dev_pm_ops ops; };
struct device_type { const struct dev_pm_ops *pm; };
struct class { const struct dev_pm_ops *pm; };
struct bus_type { const struct dev_pm_ops *pm; int (*suspend)(struct device *, pm_message_t); int (*resume)(struct device *); };
struct device_driver { const struct dev_pm_ops *pm; };
struct dev_pm_info {
	bool no_pm, no_pm_callbacks, is_prepared, async_suspend, work_in_progress, direct_complete, syscore,
	     may_skip_resume, must_resume, is_suspended, is_late_suspended, is_noirq_suspended, wakeup_path;
	int completion, lock, rpm_disable;
	struct list_head entry;
};
struct device {
	const char *name; int id; int refs; bool runtime_suspended, wakeup, smart;
	struct dev_pm_domain *pm_domain; const struct device_type *type; const struct class *class;
	const struct bus_type *bus; struct device_driver *driver; struct dev_pm_info power;
};
struct kernel_param { void *arg; };
struct kernel_param_ops { int (*set)(const char *, const struct kernel_param *); int (*get)(char *, const struct kernel_param *); };
struct platform_suspend_ops { int (*enter)(suspend_state_t); };

/* ---------------- global state used by the extracted bodies ---------------- */
static int pm_async_enabled = 1, pm_test_level = TEST_DEVICES, system_transition_mutex, dpm_list_mtx, async_wip_mtx;
static struct list_head dpm_list, dpm_prepared_list, dpm_suspended_list, dpm_late_early_list, dpm_noirq_list;
static int async_error; static pm_message_t pm_transition;
static int pm_suspend_target_state, events_check_enabled, system_state;
static bool sync_on_suspend_enabled = true, irqs_off, irqs_suspended;
static const struct platform_suspend_ops *suspend_ops;

/* ---------------- fixture knobs and counters ---------------- */
enum { PH_SUSPEND, PH_LATE, PH_NOIRQ, PH_RNOIRQ, PH_EARLY, PH_RESUME, PH_N };
static const char *const phname[PH_N] = {"suspend", "late", "noirq", "resume_noirq", "resume_early", "resume"};
static unsigned calls[PH_N], complete_calls, schedcalls, waitcalls, platform_waits, idle_loops, checks;
static unsigned prep_late_calls, prep_noirq_calls, restore_early_calls, restore_calls, logcount;
static int err_id[PH_N], wake_id, arm_during, arm_during_phase, changed_async, last_step;
static bool board, wakeup_pending, filesystem_error, freeze_error, prepare_error, platform_begin_error,
	    unsupported_sleep, prep_late_error;
#define MAXLOG 4096
static char logbuf[MAXLOG][400];
static struct { const void *p; const char *n; } syms[32]; static int nsyms;
static void addsym(const void *ptr, const char *n) { syms[nsyms].p = ptr; syms[nsyms].n = n; nsyms++; }
static void logline(const char *f, ...)
{
	char fmt[400], out[400], tmp[400];
	va_list v;
	snprintf(fmt, sizeof(fmt), "%s", f);
	char *t = strstr(fmt, "%ps");
	if (t) memmove(t + 2, t + 3, strlen(t + 3) + 1); /* %ps -> %p, then symbolized below */
	va_start(v, f); vsnprintf(out, sizeof(out), fmt, v); va_end(v);
	for (int i = 0; i < nsyms; i++) {
		char pv[40]; snprintf(pv, sizeof(pv), "%p", syms[i].p);
		char *q = strstr(out, pv);
		size_t l = strlen(pv);
		if (q && !strchr("0123456789abcdefABCDEF", q[l] ? q[l] : 'x')) {
			snprintf(tmp, sizeof(tmp), "%.*s%s%s", (int)(q - out), out, syms[i].n, q + l);
			memcpy(out, tmp, sizeof(out));
		}
	}
	if (logcount < MAXLOG) memcpy(logbuf[logcount], out, sizeof(out));
	logcount++;
}
#define CHECK(x) do { checks++; if (!(x)) { fprintf(stderr, "FAIL %d %s\n", __LINE__, #x); dumplog(); abort(); } } while (0)
static void dumplog(void) { for (unsigned i = 0; i < logcount && i < MAXLOG; i++) fprintf(stderr, "  | %s", logbuf[i]); }

/* ---------------- kernel service mocks ---------------- */
static const char *dev_name(struct device *d) { return d->name; }
static bool mutex_trylock(int *m) { if (*m) return false; *m = 1; return true; }
static void mutex_lock(int *m) { assert(!*m); *m = 1; }
static void mutex_unlock(int *m) { assert(*m); *m = 0; }
static int kstrtoint(const char *s, int base, int *out) { char *end; long v = strtol(s, &end, base); if (!*s || *end || v > INT32_MAX || v < INT32_MIN) return -EINVAL; *out = (int)v; return 0; }
static int param_get_int(char *b, const struct kernel_param *kp) { return sprintf(b, "%d", *(int *)kp->arg); }
#define module_param_cb(name, ops, arg, perm) \
	static const struct { const char *n; const struct kernel_param_ops *o; void *a; int perm_; } \
	__attribute__((unused)) reg_##name = { #name, ops, arg, perm }
#define MODULE_PARM_DESC(name, text) static const char __attribute__((unused)) desc_##name[] = text
static bool of_machine_is_compatible(const char *s) { return board && !strcmp(s, "hisense,hlte730t"); }
static bool valid_state(suspend_state_t s) { return false; }
static bool sleep_state_supported(suspend_state_t s) { return s == PM_SUSPEND_TO_IDLE && !unsupported_sleep; }
static bool pm_trace_is_enabled(void) { return false; }
static void s2idle_begin(void) { }
static int pm_sleep_fs_sync(void) { return filesystem_error ? -EIO : 0; }
static void pm_suspend_clear_flags(void) { }
static int suspend_prepare(suspend_state_t s) { return freeze_error ? -EBUSY : 0; }
static void suspend_finish(void) { }
static int suspend_test(int level) { if (pm_test_level == level) { if (level == TEST_PLATFORM) platform_waits++; return 1; } return 0; }
static int platform_suspend_begin(suspend_state_t s) { return platform_begin_error ? -EIO : 0; }
static void platform_resume_end(suspend_state_t s) { }
static void platform_recover(suspend_state_t s) { }
static int platform_suspend_prepare(suspend_state_t s) { return 0; }
static int platform_suspend_prepare_late(suspend_state_t s) { prep_late_calls++; return prep_late_error ? -EIO : 0; }
static int platform_suspend_prepare_noirq(suspend_state_t s) { prep_noirq_calls++; return 0; }
static void platform_resume_noirq(suspend_state_t s) { restore_early_calls++; }
static void platform_resume_early(suspend_state_t s) { restore_calls++; }
static void platform_resume_finish(suspend_state_t s) { }
static bool platform_suspend_again(suspend_state_t s) { return false; }
static void s2idle_loop(void) { idle_loops++; }
static int pm_sleep_disable_secondary_cpus(void) { return 0; }
static void pm_sleep_enable_secondary_cpus(void) { }
static void arch_suspend_disable_irqs(void) { irqs_off = true; }
static void arch_suspend_enable_irqs(void) { irqs_off = false; }
static bool irqs_disabled(void) { return irqs_off; }
static int syscore_suspend(void) { return 0; }
static void syscore_resume(void) { }
static void console_suspend_all(void) { }
static void console_resume_all(void) { }
static void suspend_test_start(void) { }
static void suspend_test_finish(const char *s) { }
static void pm_set_suspend_no_platform(void) { }
static ktime_t ktime_get(void) { return 0; }
static ktime_t initcall_debug_start(struct device *d, const void *cb) { return 0; }
static void initcall_debug_report(struct device *d, ktime_t t, const void *cb, int e) { }
static void suspend_report_result(struct device *d, const void *cb, int e) { }
static void pm_runtime_barrier(struct device *d) { }
static bool pm_wakeup_pending(void) { return wakeup_pending; }
static bool device_may_wakeup(struct device *d) { return d->wakeup; }
static bool device_wakeup_path(struct device *d) { return d->power.wakeup_path; }
static bool pm_runtime_status_suspended(struct device *d) { return d->runtime_suspended; }
static void pm_runtime_disable(struct device *d) { d->power.rpm_disable++; }
static void pm_runtime_enable(struct device *d) { assert(d->power.rpm_disable > 0); d->power.rpm_disable--; }
static void pm_runtime_set_suspended(struct device *d) { }
static void pm_runtime_set_active(struct device *d) { }
static bool pm_runtime_need_not_resume(struct device *d) { return true; }
static bool dev_pm_smart_suspend(struct device *d) { return d->smart; }
static bool dev_pm_skip_suspend(struct device *d) { return d->smart && d->runtime_suspended; }
static bool dev_pm_skip_resume(struct device *d) { return !d->power.must_resume; }
static bool dev_pm_test_driver_flags(struct device *d, int f) { return false; }
static void dpm_watchdog_set(int *w, struct device *d) { }
static void dpm_watchdog_clear(int *w) { }
static void device_lock(struct device *d) { assert(!d->power.lock); d->power.lock = 1; }
static void device_unlock(struct device *d) { assert(d->power.lock); d->power.lock = 0; }
static void pm_dev_dbg(struct device *d, pm_message_t s, const char *info) { }
/* Parent/child/link waits are no-ops in the serial host model (list order is the dependency order). */
static bool dpm_wait_for_superior(struct device *d, bool async) { return true; }
static void dpm_wait_for_subordinate(struct device *d, bool async) { }
static void dpm_propagate_wakeup_to_parent(struct device *d) { }
static void dpm_clear_superiors_direct_complete(struct device *d) { }
static void dpm_superior_set_must_resume(struct device *d) { }
static void dpm_save_failed_dev(const char *s) { }
static void dpm_save_failed_step(int s) { last_step = s; }
static void complete_all(int *c) { *c = 1; }
static void reinit_completion(int *c) { *c = 0; }
static void wait_for_completion(int *c) { assert(*c); waitcalls++; }
static void devfreq_suspend(void) { }
static void cpufreq_suspend(void) { }
static void cpufreq_resume(void) { }
static void devfreq_resume(void) { }
static void thermal_pm_complete(void) { }
static void device_unblock_probing(void) { }
static void pm_restore_gfp_mask(void) { }
static void pm_runtime_unblock(struct device *d) { }
static void pm_runtime_put(struct device *d) { }
static void wake_up_all_idle_cpus(void) { }
static void device_wakeup_arm_wake_irqs(void) { }
static void suspend_device_irqs(void) { assert(!irqs_suspended); irqs_suspended = true; }
static void resume_device_irqs(void) { assert(irqs_suspended); irqs_suspended = false; }
static void device_wakeup_disarm_wake_irqs(void) { }
static void dpm_show_time(ktime_t t, pm_message_t s, int e, const char *i) { }
static void async_synchronize_full(void) { }
static void get_device(struct device *d) { d->refs++; }
static void put_device(struct device *d) { d->refs--; }
#define to_device(n) ((struct device *)((char *)(n) - offsetof(struct device, power.entry)))
#define list_for_each_entry(d, h, member) for (struct list_head *_n = (h)->next; _n != (h) && ((d) = to_device(_n)); _n = _n->next)
#define list_for_each_entry_reverse(d, h, member) for (struct list_head *_n = (h)->prev; _n != (h) && ((d) = to_device(_n)); _n = _n->prev)
/* Host model: an "async" dispatch runs to completion immediately (serial state machine). */
static bool async_schedule_dev_nocall(async_func_t f, struct device *d) { schedcalls++; f(d, 0); return true; }
static bool dpm_root_device(struct device *d) { return false; }
static bool dpm_leaf_device(struct device *d) { return false; }
static int dpm_async_with_cleanup(struct device *d, void *fn) { assert(0); return 0; }
static void dpm_async_resume_subordinate(struct device *d, async_func_t f) { }
static void dpm_async_suspend_superior(struct device *d, async_func_t f) { }
static void dpm_async_suspend_complete_all(struct list_head *h)
{
	struct device *d;
	list_for_each_entry_reverse(d, h, power.entry)
		if (!d->power.work_in_progress)
			complete_all(&d->power.completion);
}
static void async_resume_noirq(void *data, async_cookie_t cookie);
static void async_resume_early(void *data, async_cookie_t cookie);
static void async_resume(void *data, async_cookie_t cookie);
static void async_suspend_noirq(void *data, async_cookie_t cookie);
static void async_suspend_late(void *data, async_cookie_t cookie);
static void async_suspend(void *data, async_cookie_t cookie);

/* ---------------- ACTUAL extracted bodies ---------------- */
#include "fn_helper.inc"
#include "fn_params.inc"
#include "fn_dpm_wait.inc"
#include "fn_pm_op.inc"
#include "fn_pm_late_early_op.inc"
#include "fn_pm_noirq_op.inc"
#include "fn_dpm_run_callback.inc"
#include "fn_is_async.inc"
#include "fn___dpm_async.inc"
#include "fn_dpm_async_fn.inc"
#include "fn_dpm_clear_async_state.inc"
#include "fn_device_resume_noirq.inc"
#include "fn_async_resume_noirq.inc"
#include "fn_dpm_noirq_resume_devices.inc"
#include "fn_dpm_resume_noirq.inc"
#include "fn_device_resume_early.inc"
#include "fn_async_resume_early.inc"
#include "fn_dpm_resume_early.inc"
#include "fn_device_resume.inc"
#include "fn_async_resume.inc"
#include "fn_dpm_resume.inc"
#include "fn_device_complete.inc"
#include "fn_dpm_complete.inc"
#include "fn_dpm_resume_end.inc"
#include "fn_resume_event.inc"
#include "fn_device_suspend_noirq.inc"
#include "fn_async_suspend_noirq.inc"
#include "fn_dpm_noirq_suspend_devices.inc"
#include "fn_dpm_suspend_noirq.inc"
#include "fn_device_suspend_late.inc"
#include "fn_async_suspend_late.inc"
#include "fn_dpm_suspend_late.inc"
#include "fn_legacy_suspend.inc"
#include "fn_device_suspend.inc"
#include "fn_async_suspend.inc"
#include "fn_dpm_suspend.inc"
/* dpm_prepare is mocked: it only moves every registered device to the prepared list. */
static int dpm_suspend_start(pm_message_t s)
{
	if (prepare_error)
		return -EIO;
	while (!list_empty(&dpm_list)) {
		struct device *d = to_device(dpm_list.next);
		d->power.is_prepared = true;
		list_move_tail(&d->power.entry, &dpm_prepared_list);
	}
	return dpm_suspend(s);
}
#include "fn_suspend_enter.inc"
#include "fn_suspend_devices_and_enter.inc"
#include "fn_enter_state.inc"

/* ---------------- device model ---------------- */
static int cb_common(struct device *d, int ph)
{
	calls[ph]++;
	if (arm_during != -999 && arm_during_phase == ph) {
		char v[20]; struct kernel_param kp = {reg_a6l_prefix_callbacks.a};
		snprintf(v, sizeof(v), "%d", arm_during);
		CHECK(a6l_prefix_set(v, &kp) == -EBUSY);
	}
	if (changed_async >= 0 && ph == PH_LATE)
		pm_async_enabled = changed_async;
	if (ph == PH_LATE && d->id == wake_id)
		wakeup_pending = true;
	return d->id == err_id[ph] ? -EIO : 0;
}
static int cb_suspend(struct device *d) { return cb_common(d, PH_SUSPEND); }
static int cb_resume(struct device *d) { return cb_common(d, PH_RESUME); }
static int cb_late(struct device *d) { return cb_common(d, PH_LATE); }
static int cb_early(struct device *d) { return cb_common(d, PH_EARLY); }
static int cb_noirq(struct device *d) { return cb_common(d, PH_NOIRQ); }
static int cb_rnoirq(struct device *d) { return cb_common(d, PH_RNOIRQ); }
static int cb_legacy(struct device *d, pm_message_t s) { return cb_common(d, PH_SUSPEND); }
static void cb_complete(struct device *d) { complete_calls++; }
static const struct dev_pm_ops ops_full = {cb_suspend, cb_resume, cb_late, cb_early, cb_noirq, cb_rnoirq, cb_complete};
static const struct dev_pm_ops ops_noirq = {cb_suspend, cb_resume, NULL, NULL, cb_noirq, cb_rnoirq, cb_complete};
static struct device_driver drv_full = {&ops_full}, drv_noirq = {&ops_noirq};
static struct dev_pm_domain dom = {{cb_suspend, cb_resume, cb_late, cb_early, cb_noirq, cb_rnoirq, cb_complete}};
static struct device devices[4];

/*
 * Registration order root, domain, child2, child3.  Suspend runs in reverse order:
 *   late:  child3(1) child2(null) domain(2) root(3)        -> L = 3
 *   noirq: child3(4) child2(5)    domain(6) root(7)        -> M = 4, total 7
 */
static void reset(int ord, int ln, int level)
{
	memset(&a6l_prefix, 0, sizeof(a6l_prefix));
	memset(devices, 0, sizeof(devices));
	initlist(&dpm_list); initlist(&dpm_prepared_list); initlist(&dpm_suspended_list);
	initlist(&dpm_late_early_list); initlist(&dpm_noirq_list);
	for (int i = 0; i < 4; i++) {
		devices[i].id = i;
		devices[i].name = i == 0 ? "root" : i == 1 ? "domain" : i == 2 ? "child2" : "child3";
		devices[i].driver = i == 2 ? &drv_noirq : &drv_full;
		devices[i].power.async_suspend = true;
		devices[i].power.completion = 1;
		tail(&devices[i].power.entry, &dpm_list);
	}
	devices[1].pm_domain = &dom;
	system_transition_mutex = dpm_list_mtx = async_wip_mtx = 0;
	async_error = 0; pm_async_enabled = 1; pm_test_level = level; board = true;
	wakeup_pending = filesystem_error = freeze_error = prepare_error = platform_begin_error = false;
	unsupported_sleep = prep_late_error = irqs_off = irqs_suspended = false;
	for (int i = 0; i < PH_N; i++) { err_id[i] = -1; calls[i] = 0; }
	wake_id = -1; arm_during = -999; arm_during_phase = -1; changed_async = -1; last_step = SUSPEND_NONE;
	complete_calls = schedcalls = waitcalls = platform_waits = idle_loops = logcount = 0;
	prep_late_calls = prep_noirq_calls = restore_early_calls = restore_calls = 0;
	a6l_prefix_callbacks = ord;
#ifndef BASELINE
	a6l_prefix_late_noirq = ln;
#endif
}
static unsigned list_count(struct list_head *h) { unsigned n = 0; for (struct list_head *q = h->next; q != h; q = q->next) n++; return n; }
static void checkclean(void)
{
	CHECK(!a6l_pm_prefix_sync());
	CHECK(system_transition_mutex == 0 && dpm_list_mtx == 0);
	CHECK(!irqs_off && !irqs_suspended);
	CHECK(list_empty(&dpm_prepared_list) && list_empty(&dpm_suspended_list));
	CHECK(list_empty(&dpm_late_early_list) && list_empty(&dpm_noirq_list));
	CHECK(list_count(&dpm_list) == 4);
	CHECK(idle_loops == 0 || pm_test_level == TEST_NONE);
	for (int i = 0; i < 4; i++) {
		struct dev_pm_info *pw = &devices[i].power;
		CHECK(!pw->is_suspended && !pw->is_late_suspended && !pw->is_noirq_suspended);
		CHECK(!pw->lock && pw->rpm_disable == 0 && pw->completion == 1 && !pw->is_prepared);
		CHECK(devices[i].refs == 0);
	}
	/* Late/noirq platform callbacks pair up: s2idle prepare <-> restore, prepare_late <-> restore_early. */
	CHECK(prep_late_error ? restore_calls == 0 : prep_late_calls == restore_calls);
	CHECK(prep_noirq_calls == restore_early_calls);
#ifndef BASELINE
	CHECK(!a6l_prefix.late_noirq && a6l_prefix.phase == A6L_LN_NONE);
#endif
}
static unsigned find_log(unsigned from, const char *needle)
{
	for (unsigned i = from; i < logcount && i < MAXLOG; i++)
		if (strstr(logbuf[i], needle))
			return i;
	fprintf(stderr, "Missing log after %u: %s\n", from, needle); dumplog(); abort();
}
static bool has_log(const char *needle) { for (unsigned i = 0; i < logcount && i < MAXLOG; i++) if (strstr(logbuf[i], needle)) return true; return false; }

static void transcript(const char *label, int rc)
{
	printf("SCENARIO %s rc=%d calls", label, rc);
	for (int i = 0; i < PH_N; i++) printf(" %s=%u", phname[i], calls[i]);
	printf(" complete=%u sched=%u wait=%u platform_wait=%u idle=%u prep_late=%u prep_noirq=%u restore_early=%u restore=%u step=%d ord=%d log=%u\n",
	       complete_calls, schedcalls, waitcalls, platform_waits, idle_loops, prep_late_calls, prep_noirq_calls,
	       restore_early_calls, restore_calls, last_step, a6l_prefix_callbacks, logcount);
	for (unsigned i = 0; i < logcount && i < MAXLOG; i++) printf("  %s", logbuf[i]);
}

/*
 * --compare: everything reachable with a6l_prefix_late_noirq unarmed (-1), i.e. the
 * installed kernel's behavior.  Candidate and baseline transcripts must be byte-identical.
 */
static int compare_mode(void)
{
	static const int levels[] = {TEST_NONE, TEST_PLATFORM, TEST_DEVICES, TEST_FREEZER};
	char label[96];
	for (int policy = 0; policy <= 1; policy++)
		for (unsigned l = 0; l < sizeof(levels) / sizeof(levels[0]); l++) {
			reset(-1, -1, levels[l]); pm_async_enabled = policy;
			int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean();
			snprintf(label, sizeof(label), "unarmed policy=%d level=%d", policy, levels[l]); transcript(label, rc);
		}
	for (int ph = PH_SUSPEND; ph <= PH_RESUME; ph++)
		for (int id = 0; id < 4; id++) {
			reset(-1, -1, TEST_PLATFORM); err_id[ph] = id;
			int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean();
			snprintf(label, sizeof(label), "unarmed platform native-error phase=%s id=%d", phname[ph], id); transcript(label, rc);
		}
	reset(-1, -1, TEST_PLATFORM); wake_id = 3; { int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("unarmed platform wake-during-late", rc); }
	reset(-1, -1, TEST_PLATFORM); prep_late_error = true; { int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("unarmed platform prepare-late-error", rc); }
	for (int policy = 0; policy <= 1; policy++)
		for (int limit = 0; limit <= 6; limit++) {
			reset(limit == 6 ? 2048 : limit, -1, TEST_DEVICES); pm_async_enabled = policy;
			int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean();
			snprintf(label, sizeof(label), "ordinary policy=%d limit=%d", policy, limit == 6 ? 2048 : limit); transcript(label, rc);
		}
	for (int id = 0; id < 4; id++) {
		reset(4, -1, TEST_DEVICES); err_id[PH_SUSPEND] = id; int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean();
		snprintf(label, sizeof(label), "ordinary native-error id=%d", id); transcript(label, rc);
		reset(4, -1, TEST_DEVICES); err_id[PH_RESUME] = id; rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean();
		snprintf(label, sizeof(label), "ordinary resume-error id=%d", id); transcript(label, rc);
	}
	static const int bad[] = {TEST_NONE, TEST_PLATFORM, TEST_FREEZER};
	for (unsigned l = 0; l < 3; l++) { reset(2, -1, bad[l]); int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); snprintf(label, sizeof(label), "ordinary refused level=%d", bad[l]); transcript(label, rc); }
	reset(2, -1, TEST_DEVICES); board = false; { int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("ordinary refused board", rc); }
	reset(2, -1, TEST_DEVICES); system_transition_mutex = 1; { int rc = enter_state(PM_SUSPEND_TO_IDLE); system_transition_mutex = 0; transcript("ordinary busy", rc); rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("ordinary busy-retry", rc); }
	reset(2, -1, TEST_DEVICES); { int rc = enter_state(PM_SUSPEND_MEM); transcript("ordinary invalid-state retained", rc); rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("ordinary invalid-state retry", rc); }
	reset(4, -1, TEST_DEVICES); devices[3].power.direct_complete = true; devices[3].runtime_suspended = true; { int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("ordinary direct-complete", rc); }
	reset(4, -1, TEST_DEVICES); { static const struct bus_type lb = {NULL, cb_legacy, cb_resume}; devices[3].bus = &lb; devices[3].driver = NULL; int rc = enter_state(PM_SUSPEND_TO_IDLE); checkclean(); transcript("ordinary legacy-bus", rc); }
	reset(-1, -1, TEST_DEVICES);
	{
		char buf[16]; struct kernel_param kp = {reg_a6l_prefix_callbacks.a};
		const struct kernel_param_ops *o = reg_a6l_prefix_callbacks.o;
		int r1 = o->set("-2", &kp), r2 = o->set("2049", &kp), r3 = o->set("junk", &kp), r4 = o->set("2048", &kp);
		printf("PARAM set(-2)=%d set(2049)=%d set(junk)=%d set(2048)=%d", r1, r2, r3, r4);
		o->get(buf, &kp); printf(" get=%s", buf); system_transition_mutex = 1; r1 = o->set("-1", &kp); printf(" busy=%d", r1); system_transition_mutex = 0;
		r1 = o->set("-1", &kp); printf(" set(-1)=%d value=%d perm=%o\n", r1, a6l_prefix_callbacks, reg_a6l_prefix_callbacks.perm_);
	}
	reset(-1, -1, TEST_DEVICES); dpm_wait(&devices[0], false); a6l_pm_prefix_begin(0); dpm_wait(&devices[0], false); a6l_pm_prefix_end(); dpm_wait(&devices[0], false); printf("DPM_WAIT waits=%u log=%u\n", waitcalls, logcount);
	return 0;
}

#ifndef BASELINE
static int run_ln(int n, int level) { reset(-1, n, level); return enter_state(PM_SUSPEND_TO_IDLE); }
static void expect_ln(int n)
{
	static const char *const bdev[7] = {"child3", "domain", "root", "child3", "child2", "domain", "root"};
	static const char *const blayer[7] = {"late driver ", "late power domain ", "late driver ", "noirq driver ", "noirq driver ", "noirq power domain ", "noirq driver "};
	unsigned late = n < 3 ? (unsigned)n : 3, noirq = n < 3 ? 0 : n < 7 ? (unsigned)n - 3 : 4;
	char want[200];
	int rc = run_ln(n, TEST_PLATFORM);
	CHECK(rc == -ECANCELED);
	CHECK(calls[PH_SUSPEND] == 4 && calls[PH_RESUME] == 4 && complete_calls == 4);
	CHECK(calls[PH_LATE] == late && calls[PH_NOIRQ] == noirq);
	CHECK(calls[PH_RNOIRQ] == noirq && calls[PH_EARLY] == late);
	CHECK(schedcalls == 0 && waitcalls == 0 && pm_async_enabled == 1);
	CHECK(platform_waits == 0 && idle_loops == 0 && prep_noirq_calls == 0 && restore_early_calls == 0);
	CHECK(prep_late_calls == (n >= 3 ? 1u : 0u) && restore_calls == prep_late_calls);
	CHECK(last_step == (n < 3 ? SUSPEND_SUSPEND_LATE : SUSPEND_SUSPEND_NOIRQ));
	CHECK(a6l_prefix_late_noirq == -1 && a6l_prefix_callbacks == -1);
	CHECK(!has_log("A6L_PM_PREFIX"));
	snprintf(want, sizeof(want), "A6L_PM_LN begin limit=%d effective_async=0 underlying_async=1", n);
	unsigned ix = find_log(0, want);
	CHECK(ix == 0);
	/* Ordered paired records for every suspend callback that ran. */
	for (unsigned k = 1; k <= late + noirq; k++) {
		snprintf(want, sizeof(want), "A6L_PM_LN before phase=%s ordinal=%u device=%s layer=%s callback=%s\n",
			 k <= 3 ? "late" : "noirq", k, bdev[k - 1], blayer[k - 1], k <= 3 ? "cb_late" : "cb_noirq");
		ix = find_log(ix + 1, want);
		snprintf(want, sizeof(want), "A6L_PM_LN after phase=%s ordinal=%u device=%s layer=%s callback=%s retval=0\n",
			 k <= 3 ? "late" : "noirq", k, bdev[k - 1], blayer[k - 1], k <= 3 ? "cb_late" : "cb_noirq");
		CHECK(find_log(ix + 1, want) == ix + 1);
		ix++;
		if (k == 3) ix = find_log(ix + 1, "A6L_PM_LN phase-end phase=late suspend_count=3 resume_count=0 error=0");
	}
	if (n < 7) {
		snprintf(want, sizeof(want), "A6L_PM_LN boundary before phase=%s ordinal=%d device=%s layer=%s callback=%s\n",
			 n < 3 ? "late" : "noirq", n + 1, bdev[n], blayer[n], n < 3 ? "cb_late" : "cb_noirq");
		ix = find_log(ix + 1, want);
		CHECK(!has_log("after-all"));
	} else {
		ix = find_log(ix + 1, "A6L_PM_LN boundary after-all count=7 late=3 noirq=4\n");
		CHECK(!has_log("boundary before"));
	}
	snprintf(want, sizeof(want), "A6L_PM_LN phase-end phase=%s suspend_count=%u resume_count=0 error=-125", n < 3 ? "late" : "noirq", late + noirq);
	ix = find_log(ix + 1, want);
	if (n >= 3) {
		static const char *const rn[4] = {"root", "domain", "child2", "child3"};
		unsigned r = 0;
		for (int i = 0; i < 4; i++) {
			/* Only devices whose noirq suspend succeeded resume (forward order). */
			int ord = i == 0 ? 7 : i == 1 ? 6 : i == 2 ? 5 : 4;
			if (ord > n) continue;
			r++;
			snprintf(want, sizeof(want), "A6L_PM_LN before phase=resume_noirq ordinal=%u device=%s layer=noirq %s", r, rn[i], i == 1 ? "power domain " : "driver ");
			ix = find_log(ix + 1, want);
			snprintf(want, sizeof(want), "A6L_PM_LN after phase=resume_noirq ordinal=%u device=%s", r, rn[i]);
			CHECK(find_log(ix + 1, want) == ix + 1); ix++;
		}
		snprintf(want, sizeof(want), "A6L_PM_LN phase-end phase=resume_noirq suspend_count=%u resume_count=%u error=0", late + noirq, r);
		ix = find_log(ix + 1, want);
	}
	snprintf(want, sizeof(want), "A6L_PM_LN phase-end phase=resume_early suspend_count=%u resume_count=%u error=0", late + noirq, noirq + late);
	ix = find_log(ix + 1, want);
	snprintf(want, sizeof(want), "A6L_PM_LN end attempted_suspend_callbacks=%u late=%u noirq=%u resumed_callbacks=%u underlying_async=1\n", late + noirq, late, noirq, late + noirq);
	CHECK(find_log(ix + 1, want) == logcount - 1);
	checkclean();
}

static int test_mode(void)
{
	for (int n = 0; n <= 9; n++) expect_ln(n == 9 ? 2048 : n);
	expect_ln(2047);

	/* Native late error keeps its errno; nothing after it; resumes what suspended. */
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_LATE] = 3;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO);
	CHECK(calls[PH_LATE] == 1 && calls[PH_EARLY] == 0 && calls[PH_NOIRQ] == 0 && calls[PH_RESUME] == 4);
	find_log(0, "A6L_PM_LN after phase=late ordinal=1 device=child3 layer=late driver  callback=cb_late retval=-5");
	find_log(0, "phase-end phase=late suspend_count=1 resume_count=0 error=-5");
	find_log(0, "A6L_PM_LN end attempted_suspend_callbacks=1 late=1 noirq=0 resumed_callbacks=0");
	CHECK(!has_log("boundary")); CHECK(last_step == SUSPEND_SUSPEND_LATE); checkclean();
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_LATE] = 0;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO);
	CHECK(calls[PH_LATE] == 3 && calls[PH_EARLY] == 2 && calls[PH_NOIRQ] == 0 && prep_late_calls == 0); checkclean();

	/* Native noirq error. */
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_NOIRQ] = 2;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO);
	CHECK(calls[PH_LATE] == 3 && calls[PH_NOIRQ] == 2 && calls[PH_RNOIRQ] == 1 && calls[PH_EARLY] == 3);
	find_log(0, "after phase=noirq ordinal=5 device=child2 layer=noirq driver  callback=cb_noirq retval=-5");
	find_log(0, "phase-end phase=noirq suspend_count=5 resume_count=0 error=-5");
	find_log(0, "A6L_PM_LN end attempted_suspend_callbacks=5 late=3 noirq=2 resumed_callbacks=4");
	CHECK(!has_log("boundary")); CHECK(last_step == SUSPEND_SUSPEND_NOIRQ); checkclean();

	/* Resume errors: every remaining resume still runs, errno logged, trial still -ECANCELED. */
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_RNOIRQ] = 3;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_RNOIRQ] == 4 && calls[PH_EARLY] == 3 && calls[PH_RESUME] == 4 && complete_calls == 4);
	find_log(0, "after phase=resume_noirq ordinal=4 device=child3 layer=noirq driver  callback=cb_rnoirq retval=-5");
	find_log(0, "phase-end phase=resume_noirq suspend_count=7 resume_count=4 error=-5");
	CHECK(last_step == SUSPEND_RESUME_NOIRQ); checkclean();
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_EARLY] = 1;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_EARLY] == 3 && calls[PH_RESUME] == 4);
	find_log(0, "after phase=resume_early ordinal=6 device=domain layer=early power domain  callback=cb_early retval=-5");
	CHECK(last_step == SUSPEND_RESUME_EARLY); checkclean();
	reset(-1, 3, TEST_PLATFORM); err_id[PH_EARLY] = 0;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_EARLY] == 3 && calls[PH_RNOIRQ] == 0); checkclean();

	/* Ordinary-phase native error: no late phase, ordinary not logged in late/noirq mode. */
	reset(-1, 2048, TEST_PLATFORM); err_id[PH_SUSPEND] = 2;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO);
	CHECK(calls[PH_SUSPEND] == 2 && calls[PH_LATE] == 0 && calls[PH_RESUME] == 1);
	CHECK(logcount == 3); find_log(0, "Some devices failed to suspend"); find_log(0, "A6L_PM_LN end attempted_suspend_callbacks=0 late=0 noirq=0 resumed_callbacks=0"); checkclean();

	/* Wakeup becoming pending during late: native -EBUSY, unwound. */
	reset(-1, 2048, TEST_PLATFORM); wake_id = 3;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EBUSY);
	CHECK(calls[PH_LATE] == 1 && calls[PH_EARLY] == 1 && calls[PH_NOIRQ] == 0);
	find_log(0, "phase-end phase=late suspend_count=1 resume_count=0 error=-16"); checkclean();

	/* s2idle prepare (prepare_late) error after a complete late phase. */
	reset(-1, 2048, TEST_PLATFORM); prep_late_error = true;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO);
	CHECK(calls[PH_LATE] == 3 && calls[PH_EARLY] == 3 && calls[PH_NOIRQ] == 0 && restore_calls == 0);
	find_log(0, "phase-end phase=late suspend_count=3 resume_count=0 error=0"); CHECK(!has_log("boundary")); checkclean();

	/* Errors before devices: sync/freezer/prepare/platform begin/unsupported. */
	reset(-1, 0, TEST_PLATFORM); filesystem_error = true; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO); CHECK(!calls[PH_SUSPEND]); checkclean();
	reset(-1, 0, TEST_PLATFORM); freeze_error = true; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EBUSY); CHECK(!calls[PH_SUSPEND]); checkclean();
	reset(-1, 0, TEST_PLATFORM); prepare_error = true; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO); CHECK(!calls[PH_SUSPEND]); checkclean();
	reset(-1, 0, TEST_PLATFORM); platform_begin_error = true; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EIO); CHECK(!calls[PH_SUSPEND]); checkclean();
	reset(-1, 0, TEST_PLATFORM); unsupported_sleep = true; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ENOSYS); CHECK(!calls[PH_SUSPEND]); checkclean();

	/* Layers, null/syscore/direct-complete/legacy skips are not counted. */
	for (int layer = 0; layer < 3; layer++) {
		static const struct device_type dt = {&ops_full}; static const struct class dc = {&ops_full};
		static const struct bus_type db = {&ops_full, NULL, NULL};
		reset(-1, 2048, TEST_PLATFORM);
		if (layer == 0) devices[3].type = &dt; else if (layer == 1) devices[3].class = &dc; else devices[3].bus = &db;
		CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
		find_log(0, layer == 0 ? "phase=late ordinal=1 device=child3 layer=late type " : layer == 1 ? "phase=late ordinal=1 device=child3 layer=late class " : "phase=late ordinal=1 device=child3 layer=late bus ");
		find_log(0, layer == 0 ? "phase=noirq ordinal=4 device=child3 layer=noirq type " : layer == 1 ? "phase=noirq ordinal=4 device=child3 layer=noirq class " : "phase=noirq ordinal=4 device=child3 layer=noirq bus ");
		find_log(0, layer == 0 ? "phase=resume_early ordinal=7 device=child3 layer=early type " : layer == 1 ? "phase=resume_early ordinal=7 device=child3 layer=early class " : "phase=resume_early ordinal=7 device=child3 layer=early bus ");
		checkclean();
	}
	reset(-1, 2048, TEST_PLATFORM); devices[3].power.syscore = true;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_SUSPEND] == 3 && calls[PH_LATE] == 2 && calls[PH_NOIRQ] == 3 && calls[PH_EARLY] == 2 && calls[PH_RNOIRQ] == 3);
	find_log(0, "boundary after-all count=5 late=2 noirq=3"); checkclean();
	reset(-1, 2048, TEST_PLATFORM); devices[3].power.direct_complete = true; devices[3].runtime_suspended = true;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_SUSPEND] == 3 && calls[PH_LATE] == 2 && calls[PH_NOIRQ] == 3 && calls[PH_RESUME] == 3);
	find_log(0, "boundary after-all count=5 late=2 noirq=3"); checkclean();
	reset(-1, 2048, TEST_PLATFORM); { static const struct bus_type lb = {NULL, cb_legacy, cb_resume}; devices[3].bus = &lb; devices[3].driver = NULL; }
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_SUSPEND] == 4 && calls[PH_LATE] == 2 && calls[PH_NOIRQ] == 3 && complete_calls == 3);
	find_log(0, "boundary after-all count=5 late=2 noirq=3"); checkclean();
	reset(-1, 0, TEST_PLATFORM); devices[3].driver = NULL; devices[2].driver = NULL;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	find_log(0, "boundary before phase=late ordinal=1 device=domain"); checkclean();

	/* Smart-suspend skip of driver noirq callback is not counted. */
	reset(-1, 2048, TEST_PLATFORM); devices[3].smart = true; devices[3].runtime_suspended = true;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	CHECK(calls[PH_LATE] == 2 && calls[PH_NOIRQ] == 3); find_log(0, "boundary after-all count=5 late=2 noirq=3"); checkclean();

	/* Effective synchronous dispatch; independent policy change survives. */
	reset(-1, 2048, TEST_PLATFORM); changed_async = 0;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); CHECK(pm_async_enabled == 0 && schedcalls == 0);
	find_log(0, "A6L_PM_LN end attempted_suspend_callbacks=7 late=3 noirq=4 resumed_callbacks=7 underlying_async=0"); checkclean();
	reset(-1, 2048, TEST_PLATFORM); pm_async_enabled = 0;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); find_log(0, "begin limit=2048 effective_async=0 underlying_async=0"); checkclean();
	/* Arm writes while the transition mutex is held are refused (from late and noirq callbacks). */
	reset(-1, 2048, TEST_PLATFORM); arm_during = 0; arm_during_phase = PH_LATE;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); CHECK(a6l_prefix_callbacks == -1); checkclean();
	reset(-1, 2048, TEST_PLATFORM); arm_during = 5; arm_during_phase = PH_NOIRQ;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); CHECK(a6l_prefix_callbacks == -1); checkclean();

	/* One-shot: the next suspend is a plain platform test with no records. */
	reset(-1, 1, TEST_PLATFORM); CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
	{
		unsigned prev = logcount;
		for (int i = 0; i < PH_N; i++) calls[i] = 0;
		CHECK(enter_state(PM_SUSPEND_TO_IDLE) == 0);
		CHECK(logcount == prev && platform_waits == 1 && calls[PH_LATE] == 3 && calls[PH_NOIRQ] == 4 && schedcalls == 24);
		CHECK(calls[PH_RNOIRQ] == 4 && calls[PH_EARLY] == 3 && prep_noirq_calls == 1 && restore_early_calls == 1);
		checkclean();
	}

	/* Scope: refused (EINVAL) and consumed unless exact A6L s2idle platform test. */
	static const int badlevels[] = {TEST_NONE, TEST_DEVICES, TEST_FREEZER};
	for (unsigned l = 0; l < 3; l++) {
		CHECK(run_ln(4, badlevels[l]) == -EINVAL);
		CHECK(a6l_prefix_late_noirq == -1 && calls[PH_SUSPEND] == 0 && logcount == 1);
		find_log(0, "A6L_PM_LN refused: requires A6L s2idle platform test and no ordinary arm"); checkclean();
	}
	reset(-1, 4, TEST_PLATFORM); board = false; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EINVAL); CHECK(a6l_prefix_late_noirq == -1); checkclean();
	reset(3, 4, TEST_PLATFORM); CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EINVAL);
	CHECK(a6l_prefix_late_noirq == -1 && a6l_prefix_callbacks == -1 && calls[PH_SUSPEND] == 0); checkclean();
	reset(3, 4, TEST_DEVICES); CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EINVAL);
	CHECK(a6l_prefix_late_noirq == -1 && a6l_prefix_callbacks == -1 && calls[PH_SUSPEND] == 0); checkclean();
	/* Rejections before the mutex has been taken have not begun: the arm is retained. */
	reset(-1, 4, TEST_PLATFORM); system_transition_mutex = 1; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EBUSY);
	CHECK(a6l_prefix_late_noirq == 4 && !a6l_pm_prefix_sync()); system_transition_mutex = 0;
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); find_log(0, "boundary before phase=noirq ordinal=5 device=child2"); checkclean();
	reset(-1, 4, TEST_PLATFORM); CHECK(enter_state(PM_SUSPEND_MEM) == -EINVAL); CHECK(a6l_prefix_late_noirq == 4);
	CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); checkclean();
	reset(-1, 4, TEST_CPUS); CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -EAGAIN); CHECK(a6l_prefix_late_noirq == 4);
	pm_test_level = TEST_PLATFORM; CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED); checkclean();

	/* Parameter registration, bounds, busy, separate storage, 0600. */
	reset(-1, -1, TEST_PLATFORM);
	{
		char buf[16]; struct kernel_param ln = {reg_a6l_prefix_late_noirq.a}, od = {reg_a6l_prefix_callbacks.a};
		const struct kernel_param_ops *o = reg_a6l_prefix_late_noirq.o;
		CHECK(reg_a6l_prefix_late_noirq.a == &a6l_prefix_late_noirq && reg_a6l_prefix_late_noirq.perm_ == 0600);
		CHECK(!strcmp(reg_a6l_prefix_late_noirq.n, "a6l_prefix_late_noirq"));
		CHECK(o->set("-2", &ln) == -EINVAL && o->set("2049", &ln) == -EINVAL && o->set("junk", &ln) == -EINVAL);
		CHECK(o->set("2048", &ln) == 0 && a6l_prefix_late_noirq == 2048 && a6l_prefix_callbacks == -1);
		CHECK(o->get(buf, &ln) > 0 && !strcmp(buf, "2048"));
		CHECK(o->set("7", &od) == 0 && a6l_prefix_callbacks == 7 && a6l_prefix_late_noirq == 2048);
		system_transition_mutex = 1; CHECK(o->set("-1", &ln) == -EBUSY); system_transition_mutex = 0;
		CHECK(o->set("-1", &ln) == 0 && o->set("-1", &od) == 0 && a6l_prefix_late_noirq == -1 && a6l_prefix_callbacks == -1);
		CHECK(o->set("0x10", &ln) == 0 && a6l_prefix_late_noirq == 16);
	}

	/* Unarmed platform/none tests reach the wait/idle with no records; dispatch policy unchanged. */
	for (int policy = 0; policy <= 1; policy++) {
		reset(-1, -1, TEST_PLATFORM); pm_async_enabled = policy;
		CHECK(enter_state(PM_SUSPEND_TO_IDLE) == 0); CHECK(logcount == 0 && platform_waits == 1 && schedcalls == (policy ? 24u : 0u));
		CHECK(calls[PH_LATE] == 3 && calls[PH_NOIRQ] == 4 && calls[PH_RNOIRQ] == 4 && calls[PH_EARLY] == 3); checkclean();
		reset(-1, -1, TEST_NONE); pm_async_enabled = policy;
		CHECK(enter_state(PM_SUSPEND_TO_IDLE) == 0); CHECK(logcount == 0 && idle_loops == 1 && platform_waits == 0); checkclean();
	}

	/* Ordinary-prefix mode still never reaches late/noirq and logs nothing in A6L_PM_LN form. */
	for (int limit = 0; limit <= 5; limit++) {
		reset(limit, -1, TEST_DEVICES); CHECK(enter_state(PM_SUSPEND_TO_IDLE) == -ECANCELED);
		CHECK(calls[PH_LATE] == 0 && calls[PH_NOIRQ] == 0 && calls[PH_EARLY] == 0 && calls[PH_RNOIRQ] == 0);
		CHECK(calls[PH_SUSPEND] == (unsigned)(limit < 4 ? limit : 4) && calls[PH_RESUME] == calls[PH_SUSPEND]);
		CHECK(!has_log("A6L_PM_LN")); checkclean();
	}

	/* Phase hooks are inert outside an armed late/noirq context. */
	reset(-1, -1, TEST_PLATFORM); a6l_ln_phase_start(A6L_LN_LATE); CHECK(a6l_prefix.phase == A6L_LN_NONE); CHECK(a6l_ln_phase_end(0) == 0 && a6l_ln_phase_end(-5) == -5);
	a6l_pm_prefix_begin(3); a6l_ln_phase_start(A6L_LN_NOIRQ); CHECK(a6l_prefix.phase == A6L_LN_NONE); CHECK(a6l_ln_phase_end(0) == 0); a6l_pm_prefix_end();
	a6l_pm_prefix_begin_late_noirq(3); CHECK(a6l_pm_prefix_sync()); a6l_ln_phase_start(A6L_LN_NOIRQ); CHECK(a6l_ln_phase_end(0) == -ECANCELED);
	a6l_ln_phase_start(A6L_LN_LATE); CHECK(a6l_ln_phase_end(0) == 0); a6l_pm_prefix_end(); a6l_pm_prefix_end(); CHECK(!a6l_pm_prefix_sync() && !a6l_prefix.late_noirq);
	/* dpm_wait: no superior waits while any trial context is active. */
	reset(-1, -1, TEST_PLATFORM); dpm_wait(&devices[0], false); CHECK(waitcalls == 1); a6l_pm_prefix_begin_late_noirq(0); dpm_wait(&devices[0], false); CHECK(waitcalls == 1); dpm_wait(&devices[0], true); CHECK(waitcalls == 2); a6l_pm_prefix_end(); dpm_wait(&devices[0], false); CHECK(waitcalls == 3);
	printf("PASS %u actual-function assertions\n", checks);
	return 0;
}
#endif

int main(int argc, char **argv)
{
	addsym(cb_suspend, "cb_suspend"); addsym(cb_resume, "cb_resume"); addsym(cb_late, "cb_late"); addsym(cb_early, "cb_early");
	addsym(cb_noirq, "cb_noirq"); addsym(cb_rnoirq, "cb_rnoirq"); addsym(cb_legacy, "cb_legacy");
	if (argc == 2 && !strcmp(argv[1], "--compare"))
		return compare_mode();
#ifndef BASELINE
	if (argc == 2 && !strcmp(argv[1], "--test"))
		return test_mode();
	if (argc == 2 && !strcmp(argv[1], "--sample")) {
		static const int ns[] = {1, 5, 2048};
		char label[64];
		for (int i = 0; i < 3; i++) {
			int rc = run_ln(ns[i], TEST_PLATFORM); checkclean();
			snprintf(label, sizeof(label), "late_noirq=%d platform", ns[i]); transcript(label, rc);
		}
		return 0;
	}
#endif
	fprintf(stderr, "usage: fixture --test|--compare\n");
	return 2;
}
