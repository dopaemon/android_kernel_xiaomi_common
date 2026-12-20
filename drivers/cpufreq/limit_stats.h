/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _CPUFREQ_LIMIT_STATS_H
#define _CPUFREQ_LIMIT_STATS_H

#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
void cpufreq_stats_record_limits(struct cpufreq_policy *policy);
#else
static inline void cpufreq_stats_record_limits(struct cpufreq_policy *policy) { }
#endif

#endif
