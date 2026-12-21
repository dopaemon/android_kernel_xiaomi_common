/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SCHED_THERMAL_APPS_H
#define _LINUX_SCHED_THERMAL_APPS_H

#include <linux/jump_label.h>

struct cpumask;
struct task_struct;

#ifdef CONFIG_SCHED_THERMAL_APPS
DECLARE_STATIC_KEY_FALSE(thermal_apps_enabled);
void thermal_apps_switch(struct task_struct *prev, struct task_struct *next);
bool thermal_apps_cpu_allowed(struct task_struct *p, int cpu);
unsigned long thermal_apps_boost_util(int cpu, unsigned long util);
void thermal_apps_set_limit(const struct cpumask *cpus, unsigned int limit,
			    unsigned int maximum);
int thermal_apps_pick_cpu(struct task_struct *p, int target, const struct cpumask *idle);
#else
static inline void thermal_apps_set_limit(const struct cpumask *cpus,
					  unsigned int limit, unsigned int maximum) { }
#endif

static inline unsigned long thermal_apps_util(int cpu, unsigned long util)
{
#ifdef CONFIG_SCHED_THERMAL_APPS
	if (static_branch_unlikely(&thermal_apps_enabled))
		return thermal_apps_boost_util(cpu, util);
#endif
	return util;
}

#endif
