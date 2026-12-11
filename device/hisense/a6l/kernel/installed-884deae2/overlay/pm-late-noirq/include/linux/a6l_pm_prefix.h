/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_A6L_PM_PREFIX_H
#define _LINUX_A6L_PM_PREFIX_H
#include <linux/types.h>
#ifdef CONFIG_PM_DEBUG
bool a6l_pm_prefix_sync(void);
void a6l_pm_prefix_begin(unsigned int limit);
void a6l_pm_prefix_begin_late_noirq(unsigned int limit);
void a6l_pm_prefix_end(void);
#else
static inline bool a6l_pm_prefix_sync(void) { return false; }
static inline void a6l_pm_prefix_begin(unsigned int limit) { }
static inline void a6l_pm_prefix_begin_late_noirq(unsigned int limit) { }
static inline void a6l_pm_prefix_end(void) { }
#endif
#endif
