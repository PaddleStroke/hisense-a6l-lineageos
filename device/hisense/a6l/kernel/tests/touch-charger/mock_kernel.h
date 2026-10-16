/* Minimal kernel API mock for the A6L block of edt-ft5x06.c (host logic test, wake-touch-20261011; charger mode
 * mocks added for touch-charger-20261016 at the end).
 * input-mt semantics follow drivers/input/input-mt.c of the 7.2.3 tree: per-slot frame stamp, tracking id kept while
 * a slot stays active, input_mt_drop_unused() lifts active slots not stamped in the current frame then frame++. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8; typedef uint16_t u16; typedef uint32_t u32; typedef uint64_t u64; typedef int64_t s64;
typedef int64_t ktime_t; typedef uint32_t __be32;
#define __iomem
#define min(a, b) ((a) < (b) ? (a) : (b))
#define swap(a, b) do { typeof(a) _t = (a); (a) = (b); (b) = _t; } while (0)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#include <stddef.h>
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define GFP_KERNEL 0
#define HZ 1000
#define EPROBE_DEFER 517
#define module_param(n, t, p)
#define MODULE_PARM_DESC(n, d)
#define CONFIG_DEBUG_FS 1

/* time: 1 jiffy = 1 ms */
extern unsigned long jiffies;
static inline unsigned long msecs_to_jiffies(unsigned int m) { return m; }
static inline unsigned int jiffies_to_msecs(unsigned long j) { return (unsigned int)j; }
#define time_before(a, b) ((long)((a) - (b)) < 0)
static inline ktime_t ktime_get(void) { return (ktime_t)jiffies * 1000000; }
static inline s64 ktime_ms_delta(ktime_t a, ktime_t b) { return (a - b) / 1000000; }

struct mutex { int locked; };
static inline void mutex_init(struct mutex *m) { m->locked = 0; }
static inline void mutex_lock(struct mutex *m) { if (m->locked) { fprintf(stderr, "FAIL: recursive mutex\n"); exit(2); } m->locked = 1; }
static inline void mutex_unlock(struct mutex *m) { m->locked = 0; }

struct work_struct { void (*fn)(struct work_struct *); };
struct delayed_work { struct work_struct work; int pending; unsigned long due; };
#define INIT_DELAYED_WORK(d, f) do { (d)->work.fn = (f); (d)->pending = 0; } while (0)
static inline struct delayed_work *to_delayed_work(struct work_struct *w) { return container_of(w, struct delayed_work, work); }
struct workqueue_struct; extern struct workqueue_struct *system_wq;
static inline bool mod_delayed_work(struct workqueue_struct *q, struct delayed_work *d, unsigned long delay)
{ (void)q; d->pending = 1; d->due = jiffies + delay; return true; }
static inline bool schedule_delayed_work(struct delayed_work *d, unsigned long delay) { return mod_delayed_work(NULL, d, delay); }
static inline bool cancel_delayed_work(struct delayed_work *d) { d->pending = 0; return true; }
static inline bool cancel_delayed_work_sync(struct delayed_work *d) { d->pending = 0; return true; }
static inline void synchronize_irq(unsigned int irq) { (void)irq; }

/* logging */
extern int log_quiet;
#define dev_info(d, ...) do { if (!log_quiet) { printf("    [info] "); printf(__VA_ARGS__); } } while (0)
#define dev_info_ratelimited dev_info
#define dev_warn dev_info
#define dev_err_ratelimited dev_info

/* devices, DT */
struct device_node { const char *compat; unsigned int phandle; int has_panel; };
struct device { struct device_node *of_node; };
struct i2c_client { struct device dev; int irq; };
struct property { char *name; int length; void *value; };
static inline void *kzalloc(size_t s, int f) { (void)f; return calloc(1, s); }
static inline void kfree(const void *p) { free((void *)p); }
static inline char *kstrdup(const char *s, int f) { (void)f; return strdup(s); }
static inline __be32 cpu_to_be32(u32 v) { return __builtin_bswap32(v); }
extern struct device_node mock_panel_node;
static inline struct device_node *of_find_compatible_node(struct device_node *f, const char *t, const char *c)
{ (void)f; (void)t; return strcmp(c, mock_panel_node.compat) ? NULL : &mock_panel_node; }
static inline void of_node_put(struct device_node *n) { (void)n; }
static inline int of_add_property(struct device_node *n, struct property *p) { n->has_panel = !strcmp(p->name, "panel"); return 0; }
static inline bool drm_is_panel_follower(struct device *d) { return d->of_node && d->of_node->has_panel; }
#define pr_dev_node(n) ((n)->compat)

struct drm_panel_follower;
struct drm_panel_follower_funcs {
	int (*panel_prepared)(struct drm_panel_follower *);
	int (*panel_unpreparing)(struct drm_panel_follower *);
	int (*panel_enabled)(struct drm_panel_follower *);
	int (*panel_disabling)(struct drm_panel_follower *);
};
struct drm_panel_follower { const struct drm_panel_follower_funcs *funcs; void *panel; };
extern int mock_panel_prepared, mock_add_follower_ret;
static inline int drm_panel_add_follower(struct device *d, struct drm_panel_follower *f)
{ (void)d; if (mock_add_follower_ret) return mock_add_follower_ret; if (mock_panel_prepared) f->funcs->panel_prepared(f); return 0; }
static inline void drm_panel_remove_follower(struct drm_panel_follower *f) { if (mock_panel_prepared) f->funcs->panel_unpreparing(f); }

/* input + mt */
#define MT_TOOL_FINGER 0
#define EV_ABS 3
#define ABS_MT_SLOT 0x2f
#define ABS_MT_TRACKING_ID 0x39
struct input_mt_slot { int trkid; int frame; int x, y; };
struct input_mt { int num_slots; int frame; int trkid; int slot; struct input_mt_slot slots[10]; };
struct input_dev { struct input_mt *mt; };
struct touchscreen_properties { int dummy; };
struct regulator; struct gpio_desc; struct regmap;
static inline bool input_mt_is_active(const struct input_mt_slot *s) { return s->trkid >= 0; }
void mock_event(const char *what, int slot, int a, int b);
static inline void input_mt_slot(struct input_dev *d, int s) { d->mt->slot = s; }
static inline bool input_mt_report_slot_state(struct input_dev *d, unsigned int tool, bool active)
{
	struct input_mt_slot *s = &d->mt->slots[d->mt->slot]; (void)tool;
	s->frame = d->mt->frame;
	if (!active) { if (s->trkid >= 0) mock_event("up", d->mt->slot, s->trkid, 0); s->trkid = -1; return false; }
	if (s->trkid < 0) { s->trkid = d->mt->trkid++; mock_event("down", d->mt->slot, s->trkid, 0); }
	return true;
}
static inline void touchscreen_report_pos(struct input_dev *d, const struct touchscreen_properties *p, int x, int y, bool mt)
{ (void)p; (void)mt; d->mt->slots[d->mt->slot].x = x; d->mt->slots[d->mt->slot].y = y; mock_event("pos", d->mt->slot, x, y); }
static inline void input_mt_drop_unused(struct input_dev *d)
{
	for (int i = 0; i < d->mt->num_slots; i++) {
		struct input_mt_slot *s = &d->mt->slots[i];
		if (s->trkid >= 0 && s->frame != d->mt->frame) { mock_event("up", i, s->trkid, 1); s->trkid = -1; }
	}
	d->mt->frame++;
}
static inline void input_mt_report_pointer_emulation(struct input_dev *d, bool c) { (void)d; (void)c; }
static inline void input_sync(struct input_dev *d) { (void)d; mock_event("syn", -1, 0, 0); }

/* i2c data */
extern int mock_read_ret; extern u8 mock_buf[63]; extern int mock_reads;
static inline int regmap_bulk_read(struct regmap *m, unsigned int reg, void *buf, size_t n)
{ (void)m; (void)reg; mock_reads++; if (mock_read_ret) return mock_read_ret; memcpy(buf, mock_buf, n); return 0; }
static inline u16 get_unaligned_be16(const void *p) { const u8 *b = p; return (u16)(b[0] << 8 | b[1]); }

/* touch-charger-20261016: register writes/reads (reg 0x8b of the controller), power_supply class + notifier */
#define EIO 5
#define EINVAL 22
extern int mock_reg8b, mock_write_fail, mock_read8b_override, mock_reg_writes, mock_reg_writes_lcd_off;
extern bool mock_lcd_powered;
static inline int regmap_write(struct regmap *m, unsigned int reg, unsigned int val)
{
	(void)m; mock_reg_writes++; if (!mock_lcd_powered) mock_reg_writes_lcd_off++;
	if (mock_write_fail) { mock_write_fail--; return -EIO; }
	if (reg == 0x8b) mock_reg8b = (int)val;
	return 0;
}
static inline int regmap_read(struct regmap *m, unsigned int reg, unsigned int *val)
{ (void)m; *val = reg == 0x8b ? (unsigned int)(mock_read8b_override >= 0 ? mock_read8b_override : mock_reg8b) : 0; return 0; }

struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
#define NOTIFY_DONE 0
#define NOTIFY_OK 1
enum { PSY_EVENT_PROP_CHANGED };
enum { POWER_SUPPLY_TYPE_UNKNOWN, POWER_SUPPLY_TYPE_BATTERY, POWER_SUPPLY_TYPE_UPS, POWER_SUPPLY_TYPE_MAINS, POWER_SUPPLY_TYPE_USB };
enum power_supply_property { POWER_SUPPLY_PROP_ONLINE, POWER_SUPPLY_PROP_SCOPE };
enum { POWER_SUPPLY_SCOPE_UNKNOWN, POWER_SUPPLY_SCOPE_SYSTEM, POWER_SUPPLY_SCOPE_DEVICE };
union power_supply_propval { int intval; };
struct power_supply_desc { int type; };
struct power_supply { const struct power_supply_desc *desc; int online, has_online, scope, has_scope; };
extern struct power_supply *mock_psy[4]; extern int mock_npsy;
extern struct notifier_block *mock_psy_nb;
static inline int power_supply_get_property(struct power_supply *p, enum power_supply_property psp, union power_supply_propval *v)
{
	if (psp == POWER_SUPPLY_PROP_ONLINE && p->has_online) { v->intval = p->online; return 0; }
	if (psp == POWER_SUPPLY_PROP_SCOPE && p->has_scope) { v->intval = p->scope; return 0; }
	return -EINVAL;
}
static inline int power_supply_for_each_psy(void *data, int (*fn)(struct power_supply *, void *))
{ for (int i = 0; i < mock_npsy; i++) { int r = fn(mock_psy[i], data); if (r) return r; } return 0; }
static inline int power_supply_reg_notifier(struct notifier_block *nb) { mock_psy_nb = nb; return 0; }
static inline void power_supply_unreg_notifier(struct notifier_block *nb) { if (mock_psy_nb == nb) mock_psy_nb = NULL; }

typedef int irqreturn_t;
#define IRQ_HANDLED 1
