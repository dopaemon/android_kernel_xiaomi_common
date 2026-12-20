// SPDX-License-Identifier: GPL-2.0-only
/*
 *  drivers/cpufreq/cpufreq_stats.c
 *
 *  Copyright (C) 2003-2004 Venkatesh Pallipadi <venkatesh.pallipadi@intel.com>.
 *  (C) 2004 Zou Nan hai <nanhai.zou@intel.com>.
 */

#include <linux/cpu.h>
#include <linux/cpufreq.h>
#include <linux/cpufreq_health.h>
#include <linux/module.h>
#include <linux/pm_opp.h>
#include <linux/sched/clock.h>
#include <linux/slab.h>

#include "limit_stats.h"

#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
struct limit_state {
	u64 time;
	u64 count;
};

#if IS_ENABLED(CONFIG_SCHED_WALT)
struct boost_history {
	struct limit_state active;
	u64 start;
};
#endif

struct limit_history {
	struct limit_state *states;
	u64 start;
	int index;
};
#endif

struct cpufreq_stats {
	unsigned int total_trans;
	unsigned long long last_time;
	unsigned int max_state;
	unsigned int state_num;
	unsigned int last_index;
	u64 *time_in_state;
	unsigned int *freq_table;
	unsigned int *trans_table;

	/* Deferred reset */
	unsigned int reset_pending;
	unsigned long long reset_time;
#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
	struct limit_history floor;
	struct limit_history ceiling;
	u64 limit_start;
#if IS_ENABLED(CONFIG_SCHED_WALT)
	raw_spinlock_t boost_lock;
	struct boost_history new_task;
	struct boost_history early;
#endif
#endif
};

static void cpufreq_stats_update(struct cpufreq_stats *stats,
				 unsigned long long time)
{
	unsigned long long cur_time = local_clock();

	stats->time_in_state[stats->last_index] += cur_time - time;
	stats->last_time = cur_time;
}

static void cpufreq_stats_reset_table(struct cpufreq_stats *stats)
{
	unsigned int count = stats->max_state;

	memset(stats->time_in_state, 0, count * sizeof(u64));
	memset(stats->trans_table, 0, count * count * sizeof(int));
	stats->last_time = local_clock();
	stats->total_trans = 0;

	/* Adjust for the time elapsed since reset was requested */
	WRITE_ONCE(stats->reset_pending, 0);
	/*
	 * Prevent the reset_time read from being reordered before the
	 * reset_pending accesses in cpufreq_stats_record_transition().
	 */
	smp_rmb();

	if (stats->last_index == -1)
		return;

	cpufreq_stats_update(stats, READ_ONCE(stats->reset_time));
}

static ssize_t show_total_trans(struct cpufreq_policy *policy, char *buf)
{
	struct cpufreq_stats *stats = policy->stats;

	if (READ_ONCE(stats->reset_pending))
		return sprintf(buf, "%d\n", 0);
	else
		return sprintf(buf, "%u\n", stats->total_trans);
}
cpufreq_freq_attr_ro(total_trans);

static ssize_t show_time_in_state(struct cpufreq_policy *policy, char *buf)
{
	struct cpufreq_stats *stats = policy->stats;
	bool pending = READ_ONCE(stats->reset_pending);
	unsigned long long time;
	ssize_t len = 0;
	int i;

	for (i = 0; i < stats->state_num; i++) {
		if (pending) {
			if (i == stats->last_index) {
				/*
				 * Prevent the reset_time read from occurring
				 * before the reset_pending read above.
				 */
				smp_rmb();
				time = local_clock() - READ_ONCE(stats->reset_time);
			} else {
				time = 0;
			}
		} else {
			time = stats->time_in_state[i];
			if (i == stats->last_index)
				time += local_clock() - stats->last_time;
		}

		len += sprintf(buf + len, "%u %llu\n", stats->freq_table[i],
			       nsec_to_clock_t(time));
	}
	return len;
}
cpufreq_freq_attr_ro(time_in_state);

/* We don't care what is written to the attribute */
static ssize_t store_reset(struct cpufreq_policy *policy, const char *buf,
			   size_t count)
{
	struct cpufreq_stats *stats = policy->stats;

	/*
	 * Defer resetting of stats to cpufreq_stats_record_transition() to
	 * avoid races.
	 */
	WRITE_ONCE(stats->reset_time, local_clock());
	/*
	 * The memory barrier below is to prevent the readers of reset_time from
	 * seeing a stale or partially updated value.
	 */
	smp_wmb();
	WRITE_ONCE(stats->reset_pending, 1);

	return count;
}
cpufreq_freq_attr_wo(reset);

static ssize_t show_trans_table(struct cpufreq_policy *policy, char *buf)
{
	struct cpufreq_stats *stats = policy->stats;
	bool pending = READ_ONCE(stats->reset_pending);
	ssize_t len = 0;
	int i, j, count;

	len += sysfs_emit_at(buf, len, "   From  :    To\n");
	len += sysfs_emit_at(buf, len, "         : ");
	for (i = 0; i < stats->state_num; i++) {
		if (len >= PAGE_SIZE - 1)
			break;
		len += sysfs_emit_at(buf, len, "%9u ", stats->freq_table[i]);
	}
	if (len >= PAGE_SIZE - 1)
		return PAGE_SIZE - 1;

	len += sysfs_emit_at(buf, len, "\n");

	for (i = 0; i < stats->state_num; i++) {
		if (len >= PAGE_SIZE - 1)
			break;

		len += sysfs_emit_at(buf, len, "%9u: ", stats->freq_table[i]);

		for (j = 0; j < stats->state_num; j++) {
			if (len >= PAGE_SIZE - 1)
				break;

			if (pending)
				count = 0;
			else
				count = stats->trans_table[i * stats->max_state + j];

			len += sysfs_emit_at(buf, len, "%9u ", count);
		}
		if (len >= PAGE_SIZE - 1)
			break;
		len += sysfs_emit_at(buf, len, "\n");
	}

	if (len >= PAGE_SIZE - 1) {
		pr_warn_once("cpufreq transition table exceeds PAGE_SIZE. Disabling\n");
		return -EFBIG;
	}
	return len;
}
cpufreq_freq_attr_ro(trans_table);

static struct attribute *default_attrs[] = {
	&total_trans.attr,
	&time_in_state.attr,
	&reset.attr,
	&trans_table.attr,
	NULL
};
static const struct attribute_group stats_attr_group = {
	.attrs = default_attrs,
	.name = "stats"
};

static int freq_table_get_index(struct cpufreq_stats *stats, unsigned int freq)
{
	int index;
	for (index = 0; index < stats->max_state; index++)
		if (stats->freq_table[index] == freq)
			return index;
	return -1;
}

#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
/* Policy limits change under policy->rwsem, independently of fast switches. */
static void update_bound(struct cpufreq_stats *stats, struct limit_history *history,
			 unsigned int freq, u64 now)
{
	int index = freq_table_get_index(stats, freq);

	if (history->index == index)
		return;
	if (history->index >= 0)
		history->states[history->index].time += now - history->start;
	history->index = index;
	history->start = now;
	if (index >= 0)
		history->states[index].count++;
}

void cpufreq_stats_record_limits(struct cpufreq_policy *policy)
{
	struct cpufreq_stats *stats = policy->stats;
	u64 now;

	if (!stats || !stats->floor.states)
		return;
	now = ktime_get_ns();
	update_bound(stats, &stats->floor, policy->min, now);
	update_bound(stats, &stats->ceiling, policy->max, now);
}

static ssize_t show_bound(struct cpufreq_stats *stats, struct limit_history *history, char *buf)
{
	u64 now = ktime_get_ns();
	ssize_t len = 0;
	unsigned int i;

	for (i = 0; i < stats->state_num; i++) {
		u64 time = history->states[i].time;

		if (history->index == i)
			time += now - history->start;
		len += sysfs_emit_at(buf, len, "%u %llu %llu\n", stats->freq_table[i],
				     nsec_to_clock_t(time), history->states[i].count);
		if (len >= PAGE_SIZE - 1)
			return -EFBIG;
	}
	len += sysfs_emit_at(buf, len, "elapsed %llu\n",
			     nsec_to_clock_t(now - stats->limit_start));
	return len >= PAGE_SIZE - 1 ? -EFBIG : len;
}

static ssize_t show_floor_limit(struct cpufreq_policy *policy, char *buf)
{
	return show_bound(policy->stats, &policy->stats->floor, buf);
}
cpufreq_freq_attr_ro(floor_limit);

static ssize_t show_ceiling_limit(struct cpufreq_policy *policy, char *buf)
{
	return show_bound(policy->stats, &policy->stats->ceiling, buf);
}
cpufreq_freq_attr_ro(ceiling_limit);

#if IS_ENABLED(CONFIG_PM_OPP)
/* Read the current OPP table. The voltage can change after policy creation. */
static ssize_t show_cpu_voltage(struct cpufreq_policy *policy, char *buf)
{
	struct cpufreq_stats *stats = policy->stats;
	struct device *dev = get_cpu_device(policy->cpu);
	ssize_t len = 0;
	unsigned int i;

	if (!dev)
		return -ENODEV;
	for (i = 0; i < stats->state_num; i++) {
		unsigned long hz, uv;
		struct dev_pm_opp *opp;

		if (check_mul_overflow((unsigned long)stats->freq_table[i], 1000UL, &hz))
			return -EOVERFLOW;
		opp = dev_pm_opp_find_freq_exact(dev, hz, true);
		if (IS_ERR(opp))
			return PTR_ERR(opp);
		uv = dev_pm_opp_get_voltage(opp);
		dev_pm_opp_put(opp);
		if (!uv)
			return -ENODATA;
		len += sysfs_emit_at(buf, len, "%u %lu\n", stats->freq_table[i], uv / 1000);
		if (len >= PAGE_SIZE - 1)
			return -EFBIG;
	}
	return len;
}
cpufreq_freq_attr_ro(cpu_voltage);
#endif

#if IS_ENABLED(CONFIG_SCHED_WALT)
static void update_boost(struct boost_history *history, bool active, u64 now)
{
	if (active) {
		history->start = now;
		history->active.count++;
	} else {
		history->active.time += now - history->start;
		history->start = 0;
	}
}

/* WALT serializes writers under its policy lock and drains them on stop. */
void cpufreq_stats_record_boost(struct cpufreq_policy *policy, bool new_task, bool early)
{
	struct cpufreq_stats *stats = policy->stats;
	unsigned long flags;
	u64 now;

	if (!stats || !stats->floor.states)
		return;
	if (!!stats->new_task.start == new_task && !!stats->early.start == early)
		return;

	raw_spin_lock_irqsave(&stats->boost_lock, flags);
	now = ktime_get_ns();
	if (!!stats->new_task.start != new_task)
		update_boost(&stats->new_task, new_task, now);
	if (!!stats->early.start != early)
		update_boost(&stats->early, early, now);
	raw_spin_unlock_irqrestore(&stats->boost_lock, flags);
}
EXPORT_SYMBOL_GPL(cpufreq_stats_record_boost);

static u64 boost_ticks(const struct boost_history *history, u64 now)
{
	u64 elapsed = history->start ? now - history->start : 0;

	return nsec_to_clock_t(history->active.time + elapsed);
}

static ssize_t show_util_boost(struct cpufreq_policy *policy, char *buf)
{
	struct cpufreq_stats *stats = policy->stats;
	struct boost_history new_task, early;
	unsigned long flags;
	u64 now;

	raw_spin_lock_irqsave(&stats->boost_lock, flags);
	now = ktime_get_ns();
	new_task = stats->new_task;
	early = stats->early;
	raw_spin_unlock_irqrestore(&stats->boost_lock, flags);

	return sysfs_emit(buf, "newtask_boost %llu %llu\nedtask_boost %llu %llu\nelapsed %llu\n",
			  boost_ticks(&new_task, now), new_task.active.count,
			  boost_ticks(&early, now), early.active.count,
			  nsec_to_clock_t(now - stats->limit_start));
}
cpufreq_freq_attr_ro(util_boost);
#endif

static struct attribute *limit_attrs[] = {
	&floor_limit.attr,
	&ceiling_limit.attr,
#if IS_ENABLED(CONFIG_SCHED_WALT)
	&util_boost.attr,
#endif
#if IS_ENABLED(CONFIG_PM_OPP)
	&cpu_voltage.attr,
#endif
	NULL,
};

static const struct attribute_group limit_group = {
	.name = "cpufreq_health",
	.attrs = limit_attrs,
};

static void create_limit_stats(struct cpufreq_policy *policy)
{
	struct cpufreq_stats *stats = policy->stats;

	stats->floor.states = kcalloc(stats->state_num, 2 * sizeof(struct limit_state),
				      GFP_KERNEL);
	if (!stats->floor.states)
		return;
	stats->ceiling.states = stats->floor.states + stats->state_num;
	stats->floor.index = -1;
	stats->ceiling.index = -1;
#if IS_ENABLED(CONFIG_SCHED_WALT)
	raw_spin_lock_init(&stats->boost_lock);
#endif
	stats->limit_start = ktime_get_ns();
	cpufreq_stats_record_limits(policy);
	if (sysfs_create_group(&policy->kobj, &limit_group)) {
		kfree(stats->floor.states);
		stats->floor.states = NULL;
		stats->ceiling.states = NULL;
	}
}
#endif

void cpufreq_stats_free_table(struct cpufreq_policy *policy)
{
	struct cpufreq_stats *stats = policy->stats;

	/* Already freed */
	if (!stats)
		return;

	pr_debug("%s: Free stats table\n", __func__);

#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
	if (stats->floor.states) {
		sysfs_remove_group(&policy->kobj, &limit_group);
		kfree(stats->floor.states);
	}
#endif
	sysfs_remove_group(&policy->kobj, &stats_attr_group);
	kfree(stats->time_in_state);
	kfree(stats);
	policy->stats = NULL;
}

void cpufreq_stats_create_table(struct cpufreq_policy *policy)
{
	unsigned int i = 0, count;
	struct cpufreq_stats *stats;
	unsigned int alloc_size;
	struct cpufreq_frequency_table *pos;

	count = cpufreq_table_count_valid_entries(policy);
	if (!count)
		return;

	/* stats already initialized */
	if (policy->stats)
		return;

	stats = kzalloc(sizeof(*stats), GFP_KERNEL);
	if (!stats)
		return;

	alloc_size = count * sizeof(int) + count * sizeof(u64);

	alloc_size += count * count * sizeof(int);

	/* Allocate memory for time_in_state/freq_table/trans_table in one go */
	stats->time_in_state = kzalloc(alloc_size, GFP_KERNEL);
	if (!stats->time_in_state)
		goto free_stat;

	stats->freq_table = (unsigned int *)(stats->time_in_state + count);

	stats->trans_table = stats->freq_table + count;

	stats->max_state = count;

	/* Find valid-unique entries */
	cpufreq_for_each_valid_entry(pos, policy->freq_table)
		if (policy->freq_table_sorted != CPUFREQ_TABLE_UNSORTED ||
		    freq_table_get_index(stats, pos->frequency) == -1)
			stats->freq_table[i++] = pos->frequency;

	stats->state_num = i;
	stats->last_time = local_clock();
	stats->last_index = freq_table_get_index(stats, policy->cur);

	policy->stats = stats;
	if (!sysfs_create_group(&policy->kobj, &stats_attr_group)) {
#ifdef CONFIG_CPU_FREQ_LIMIT_STATS
		create_limit_stats(policy);
#endif
		return;
	}

	/* We failed, release resources */
	policy->stats = NULL;
	kfree(stats->time_in_state);
free_stat:
	kfree(stats);
}

void cpufreq_stats_record_transition(struct cpufreq_policy *policy,
				     unsigned int new_freq)
{
	struct cpufreq_stats *stats = policy->stats;
	int old_index, new_index;

	if (unlikely(!stats))
		return;

	if (unlikely(READ_ONCE(stats->reset_pending)))
		cpufreq_stats_reset_table(stats);

	old_index = stats->last_index;
	new_index = freq_table_get_index(stats, new_freq);

	/* We can't do stats->time_in_state[-1]= .. */
	if (unlikely(old_index == -1 || new_index == -1 || old_index == new_index))
		return;

	cpufreq_stats_update(stats, stats->last_time);

	stats->last_index = new_index;
	stats->trans_table[old_index * stats->max_state + new_index]++;
	stats->total_trans++;
}
