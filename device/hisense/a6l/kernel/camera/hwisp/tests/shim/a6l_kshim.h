/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Host test shim for camss-vfe-4-8-isp.c: just enough of the kernel API to compile the driver file unchanged with a
 * host compiler and record every register write. Not kernel code; written for these tests only.
 */
#ifndef A6L_KSHIM_H
#define A6L_KSHIM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;
typedef unsigned int uint;

#define BIT(n) (1U << (n))
#define GENMASK(h, l) (((~0U) << (l)) & (~0U >> (31 - (h))))
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define max_t(t, a, b) ((t)(a) > (t)(b) ? (t)(a) : (t)(b))
#define clamp_t(t, v, lo, hi) min_t(t, max_t(t, v, lo), hi)
#define clamp(v, lo, hi) ((v) < (lo) ? (lo) : (v) > (hi) ? (hi) : (v))
#define min(a, b) ((a) < (b) ? (a) : (b))
#define max(a, b) ((a) > (b) ? (a) : (b))
#define DIV_ROUND_CLOSEST(x, d) (((x) + ((d) / 2)) / (d))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
static inline s64 div_s64(s64 a, s32 b) { return a / b; }
static inline u64 div_u64(u64 a, u32 b) { return a / b; }

/* register space: a word array; every write is appended to the log the test reads */
extern u32 kshim_regs[0x1000 / 4];
extern FILE *kshim_log;
void kshim_write(u32 val, void *addr);
u32 kshim_read(void *addr);
#define writel(v, a) kshim_write((v), (a))
#define writel_relaxed(v, a) kshim_write((v), (a))
#define readl_relaxed(a) kshim_read((a))
#define wmb() do { } while (0)

extern unsigned long jiffies;
#define HZ 250
static inline unsigned long msecs_to_jiffies(unsigned int ms) { return (unsigned long)ms * HZ / 1000; }
#define time_after(a, b) ((long)((b) - (a)) < 0)
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)

#define module_param(name, type, perm) struct kshim_unused_##name
#define MODULE_PARM_DESC(name, desc) struct kshim_unused_desc_##name

struct work_struct { void (*func)(struct work_struct *); };
struct delayed_work { struct work_struct work; unsigned long due; bool pending; };
#define to_delayed_work(w) container_of(w, struct delayed_work, work)
#define INIT_DELAYED_WORK(d, f) do { (d)->work.func = (f); (d)->pending = false; } while (0)
static inline bool schedule_delayed_work(struct delayed_work *d, unsigned long delay)
{
	if (d->pending)
		return false;
	d->pending = true;
	d->due = jiffies + delay;
	return true;
}
/* patch 0009: run now (or after delay) even when already queued for later */
struct workqueue_struct;
#define system_wq ((struct workqueue_struct *)0)
static inline bool mod_delayed_work(struct workqueue_struct *wq, struct delayed_work *d, unsigned long delay)
{
	bool was = d->pending;

	(void)wq;
	d->pending = true;
	d->due = jiffies + delay;
	return was;
}
static inline bool cancel_delayed_work_sync(struct delayed_work *d)
{
	bool was = d->pending;

	d->pending = false;
	return was;
}

/*
 * The lock: a depth counter, so that a test can see what is written inside one locked section, and a hook the test
 * may set to act between two sections (what another thread or an interrupt could do there).
 */
typedef int spinlock_t;
extern int kshim_lock_depth;
extern void (*kshim_unlock_hook)(void);
#define spin_lock_irqsave(l, f) do { (void)(l); (f) = 0; kshim_lock_depth++; } while (0)
#define spin_unlock_irqrestore(l, f) do { \
	(void)(l); (void)(f); \
	if (--kshim_lock_depth == 0 && kshim_unlock_hook) \
		kshim_unlock_hook(); \
} while (0)

struct device { int unused; };
#define dev_info(dev, ...) do { (void)(dev); if (kshim_log) { fprintf(kshim_log, "# "); fprintf(kshim_log, __VA_ARGS__); } } while (0)
#define dev_warn dev_info
#define dev_info_ratelimited dev_info
#define EINVAL 22
#define ERANGE 34

/* V4L2 controls: the driver only needs creation and the s_ctrl / g_volatile_ctrl callbacks */
#define V4L2_CID_USER_BASE 0x00980900
#define V4L2_CID_RED_BALANCE (V4L2_CID_USER_BASE + 14)
#define V4L2_CID_BLUE_BALANCE (V4L2_CID_USER_BASE + 15)
#define V4L2_CID_DIGITAL_GAIN (0x009f0900 + 5)
enum { V4L2_CTRL_TYPE_INTEGER = 1, V4L2_CTRL_TYPE_MENU = 3, V4L2_CTRL_TYPE_BITMASK = 8, V4L2_CTRL_TYPE_U8 = 0x100,
       V4L2_CTRL_TYPE_U16 = 0x101, V4L2_CTRL_TYPE_U32 = 0x102 };
#define V4L2_CTRL_FLAG_READ_ONLY 0x0004
#define V4L2_CTRL_FLAG_VOLATILE 0x0080
struct v4l2_ctrl;
struct v4l2_ctrl_ops {
	int (*s_ctrl)(struct v4l2_ctrl *ctrl);
	int (*g_volatile_ctrl)(struct v4l2_ctrl *ctrl);
};
struct v4l2_ctrl_handler { int error; struct v4l2_ctrl *ctrls[64]; unsigned int n; };
union v4l2_ctrl_ptr { u8 *p_u8; u16 *p_u16; u32 *p_u32; void *p; };
struct v4l2_ctrl {
	struct v4l2_ctrl_handler *handler;
	u32 id;
	const char *name;
	int type;
	s64 minimum, maximum;
	s32 val;
	u32 flags;
	bool is_array;
	u32 elems;
	union v4l2_ctrl_ptr p_new;
};
struct v4l2_ctrl_config {
	const struct v4l2_ctrl_ops *ops;
	u32 id;
	const char *name;
	int type;
	s64 min, max;
	u64 step;
	s64 def;
	u32 dims[4];
	u32 flags;
	const char * const *qmenu;
};
int v4l2_ctrl_handler_init(struct v4l2_ctrl_handler *hdl, unsigned int n);
struct v4l2_ctrl *v4l2_ctrl_new_custom(struct v4l2_ctrl_handler *hdl, const struct v4l2_ctrl_config *cfg, void *priv);
struct v4l2_ctrl *v4l2_ctrl_new_std(struct v4l2_ctrl_handler *hdl, const struct v4l2_ctrl_ops *ops, u32 id, s64 min,
				    s64 max, u64 step, s64 def);
void v4l2_ctrl_handler_free(struct v4l2_ctrl_handler *hdl);
struct v4l2_subdev { struct v4l2_ctrl_handler *ctrl_handler; };

#define MEDIA_BUS_FMT_SBGGR10_1X10 0x3007
#define MEDIA_BUS_FMT_SGBRG10_1X10 0x300e
#define MEDIA_BUS_FMT_SGRBG10_1X10 0x300a
#define MEDIA_BUS_FMT_SRGGB10_1X10 0x300f

#endif
