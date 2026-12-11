/* SPDX-License-Identifier: GPL-2.0-only */
/* Debug only: no workqueues, allocation or power/register writes. */
#include <linux/jiffies.h>
#include <linux/moduleparam.h>
#include <linux/of.h>
#include <linux/spinlock.h>
static DEFINE_SPINLOCK(a6l_restore_control_lock);
static atomic_t a6l_restore_state = ATOMIC_INIT(0); /* off/armed/active/init */
static atomic_t a6l_restore_epoch = ATOMIC_INIT(0);
static atomic_t a6l_restore_consumed = ATOMIC_INIT(0);
static atomic_t a6l_restore_generic = ATOMIC_INIT(0);
static atomic_t a6l_restore_fault = ATOMIC_INIT(0);
static atomic_t a6l_restore_submits = ATOMIC_INIT(0);
static atomic_t a6l_restore_points[A6L_RESTORE_POINTS];
static unsigned long a6l_restore_deadline;
static struct msm_gpu *a6l_restore_gpu;

static bool a6l_restore_claim(atomic_t *counter, int maximum, int cost)
{
	int old = atomic_read(counter);
	while (old <= maximum - cost) {
		int actual = atomic_cmpxchg(counter, old, old + cost);
		if (actual == old)
			return true;
		old = actual;
	}
	return false;
}

static int a6l_restore_live(void)
{
	unsigned long flags;
	int state = atomic_read_acquire(&a6l_restore_state);
	if ((state == 1 || state == 2) &&
	    time_after_eq(jiffies, READ_ONCE(a6l_restore_deadline))) {
		spin_lock_irqsave(&a6l_restore_control_lock, flags);
		state = atomic_read(&a6l_restore_state);
		if ((state == 1 || state == 2) &&
		    time_after_eq(jiffies, a6l_restore_deadline))
			atomic_set_release(&a6l_restore_state, 0);
		state = atomic_read(&a6l_restore_state);
		spin_unlock_irqrestore(&a6l_restore_control_lock, flags);
	}
	return state;
}

static int a6l_restore_set(const char *value, const struct kernel_param *kp)
{
	unsigned long flags;
	int arm, ret = kstrtoint(value, 0, &arm);
	if (ret)
		return ret;
	if (arm != 0 && arm != 1)
		return -EINVAL;
	if (arm && !of_machine_is_compatible("hisense,hlte730t"))
		return -ENODEV;
	spin_lock_irqsave(&a6l_restore_control_lock, flags);
	if (!arm) {
		atomic_set_release(&a6l_restore_state, 0);
	} else if (atomic_read(&a6l_restore_consumed)) {
		ret = -EALREADY;
	} else if (atomic_read(&a6l_restore_state) == 1 &&
		   time_before(jiffies, a6l_restore_deadline)) {
		ret = -EBUSY;
	} else {
		a6l_restore_deadline = jiffies + 300 * HZ;
		atomic_set_release(&a6l_restore_state, 1);
	}
	spin_unlock_irqrestore(&a6l_restore_control_lock, flags);
	return ret;
}

static int a6l_restore_get(char *buffer, const struct kernel_param *kp)
{
	return scnprintf(buffer, PAGE_SIZE, "%d\n", a6l_restore_live());
}
static const struct kernel_param_ops a6l_restore_ops = {
	.set = a6l_restore_set, .get = a6l_restore_get,
};
module_param_cb(restore_trace, &a6l_restore_ops, NULL, 0600);
MODULE_PARM_DESC(restore_trace, "A6L/A512 one-shot restore trace: 0 off, 1 arm; read 2 active; bounded 120s");

void msm_a6l_restore_begin(struct msm_gpu *gpu, bool a512)
{
	unsigned long flags;
	unsigned int i;
	if (!gpu || !a512 || a6l_restore_live() != 1)
		return;
	spin_lock_irqsave(&a6l_restore_control_lock, flags);
	if (atomic_read(&a6l_restore_state) != 1 ||
	    atomic_read(&a6l_restore_consumed) ||
	    time_after_eq(jiffies, a6l_restore_deadline)) {
		spin_unlock_irqrestore(&a6l_restore_control_lock, flags);
		return;
	}
	atomic_set(&a6l_restore_consumed, 1);
	atomic_inc(&a6l_restore_epoch);
	atomic_set(&a6l_restore_generic, 0);
	atomic_set(&a6l_restore_fault, 0);
	atomic_set(&a6l_restore_submits, 0);
	for (i = 0; i < A6L_RESTORE_POINTS; i++)
		atomic_set(&a6l_restore_points[i], 0);
	WRITE_ONCE(a6l_restore_gpu, gpu);
	WRITE_ONCE(a6l_restore_deadline, jiffies + 120 * HZ);
	atomic_set_release(&a6l_restore_state, 2);
	spin_unlock_irqrestore(&a6l_restore_control_lock, flags);
}

static bool a6l_restore_active(struct msm_gpu *gpu)
{
	return gpu && a6l_restore_live() == 2 &&
	       READ_ONCE(a6l_restore_gpu) == gpu;
}

void msm_a6l_restore_event(struct msm_gpu *gpu, const char *stage, int ret)
{
	if (!a6l_restore_active(gpu) ||
	    !a6l_restore_claim(&a6l_restore_generic, 96, 1))
		return;
	pr_info("A6L_GPU_RESTORE epoch=%d stage=%s ret=%d runtime=%d depth=%u needs_init=%d active=%d\n",
		atomic_read(&a6l_restore_epoch), stage, ret,
		READ_ONCE(gpu->pdev->dev.power.runtime_status),
		/* Bitfield: observational plain read, not a locked PM snapshot. */
		gpu->pdev->dev.power.disable_depth,
		READ_ONCE(gpu->needs_hw_init), READ_ONCE(gpu->active_submits));
}

bool msm_a6l_restore_submit(struct msm_gpu *gpu)
{
	return a6l_restore_active(gpu) &&
	       a6l_restore_claim(&a6l_restore_submits, 4, 1);
}

u64 msm_a6l_restore_take(struct msm_gpu *gpu, unsigned int point)
{
	bool fault = point == A6L_IRQ_FAULT;
	if (!a6l_restore_active(gpu) || point >= A6L_RESTORE_POINTS ||
	    !a6l_restore_claim(&a6l_restore_points[point], fault ? 4 : 2, 1) ||
	    !a6l_restore_claim(fault ? &a6l_restore_fault : &a6l_restore_generic,
			      fault ? 12 : 96, 3))
		return 0;
	return ((u64)(unsigned int)atomic_read(&a6l_restore_epoch) << 32) |
		(unsigned int)atomic_read(&a6l_restore_points[point]);
}
