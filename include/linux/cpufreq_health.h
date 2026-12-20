/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CPUFREQ_HEALTH_H
#define _LINUX_CPUFREQ_HEALTH_H

#include <linux/types.h>

struct cpufreq_policy;

#if defined(CONFIG_CPU_FREQ_LIMIT_STATS) && IS_ENABLED(CONFIG_SCHED_WALT)
void cpufreq_stats_record_boost(struct cpufreq_policy *policy, bool new_task, bool early);
#else
static inline void cpufreq_stats_record_boost(struct cpufreq_policy *policy,
					      bool new_task, bool early) { }
#endif

#endif
