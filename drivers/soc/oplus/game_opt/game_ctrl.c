// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022-2026 Oplus. All rights reserved.
 *
 * Built-in adaptation for DoraCore 6.6 on SM8475 (1+3+4 clusters):
 * Defers cpufreq-dependent sub-module initialization (cpu_load, frame_load,
 * cpufreq_limits) via a delayed_work until qcom_cpufreq_hw.ko has populated
 * cpufreq policies for all present CPUs.
 */

#include <linux/cpufreq.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/workqueue.h>

#include "game_ctrl.h"
#include "task_load_track.h"
#include "yield_opt.h"
#include "oem_data/game_oem_data.h"
#include "frame_detect/frame_detect.h"
#include "frame_sync.h"
#include "task_boost/heavy_task_boost.h"
#include "critical_task_boost.h"
#include "dsu_freq.h"

struct proc_dir_entry *game_opt_dir;
struct proc_dir_entry *early_detect_dir;
struct proc_dir_entry *critical_heavy_boost_dir;
struct proc_dir_entry *multi_task_dir;

static struct delayed_work game_opt_cpufreq_init_work;
static int game_opt_cpufreq_retries;

static bool all_cpufreq_policies_ready(void)
{
	struct cpufreq_policy policy;
	int cpu;

	for_each_present_cpu(cpu) {
		if (cpufreq_get_policy(&policy, cpu) != 0)
			return false;
	}
	return true;
}

static void game_opt_deferred_cpufreq_init(struct work_struct *work)
{
	if (!all_cpufreq_policies_ready()) {
		if (++game_opt_cpufreq_retries < 240) {
			schedule_delayed_work(&game_opt_cpufreq_init_work,
					      msecs_to_jiffies(250));
		} else {
			pr_warn("game_opt: timed out waiting for cpufreq policies\n");
		}
		return;
	}

	cpu_load_init();
	frame_load_init();
	cpufreq_limits_init();
	pr_info("game_opt: cpufreq-dependent modules initialized (retries=%d)\n",
		game_opt_cpufreq_retries);
}

static int __init game_ctrl_init(void)
{
	int ret;

	game_opt_dir = proc_mkdir("game_opt", NULL);
	if (!game_opt_dir) {
		pr_err("fail to mkdir /proc/game_opt\n");
		return -ENOMEM;
	}
	early_detect_dir = proc_mkdir("early_detect", game_opt_dir);
	if (!early_detect_dir) {
		pr_err("fail to mkdir /proc/game_opt/early_detect\n");
		return -ENOMEM;
	}
	critical_heavy_boost_dir = proc_mkdir("task_boost", game_opt_dir);
	if (!critical_heavy_boost_dir) {
		pr_err("fail to mkdir /proc/game_opt/task_boost\n");
		return -ENOMEM;
	}
	multi_task_dir = proc_mkdir("multi_task", game_opt_dir);
	if (!multi_task_dir) {
		pr_err("fail to mkdir /proc/game_opt/multi_task\n");
		return -ENOMEM;
	}

	ret = game_oem_data_init();
	if (ret) {
		pr_err("game_opt: game_oem_data_init failed: %d\n", ret);
		return ret;
	}

	early_detect_init();
	task_load_track_init();
	task_util_init();
	multi_task_util_init();
	rt_info_init();
	multi_rt_info_init();
	frame_detect_init();
	fake_cpufreq_init();
	debug_init();
	yield_opt_init();
	frame_sync_init();
	heavy_task_boost_init();
	hrtimer_boost_init();
	dsu_freq_init();

	INIT_DELAYED_WORK(&game_opt_cpufreq_init_work, game_opt_deferred_cpufreq_init);
	schedule_delayed_work(&game_opt_cpufreq_init_work, msecs_to_jiffies(250));

	pr_info("game_opt: core initialized (waiting for cpufreq policies)\n");
	return 0;
}

struct task_struct *get_task_struct_by_pid(pid_t pid)
{
	struct task_struct *task = NULL;

	rcu_read_lock();
	task = find_task_by_vpid(pid);
	rcu_read_unlock();
	return task;
}

struct game_task_struct *get_game_task_struct_by_pid(pid_t pid)
{
	struct task_struct *task = NULL;
	struct game_task_struct *game_task = NULL;

	rcu_read_lock();
	task = find_task_by_vpid(pid);
	if (!ts_to_gts(task, &game_task)) {
		rcu_read_unlock();
		return NULL;
	}
	rcu_read_unlock();
	return game_task;
}

struct game_task_struct *get_game_task_struct_and_task_struct_by_pid(pid_t pid)
{
	struct task_struct *leader = NULL;
	struct game_task_struct *tg_g_task = NULL;

	if (pid <= 0)
		return NULL;

	rcu_read_lock();
	leader = find_task_by_vpid(pid);
	if (!leader || leader->pid != leader->tgid) {
		rcu_read_unlock();
		return NULL;
	}
	get_task_struct(leader);
	if (!ts_to_gts(leader, &tg_g_task)) {
		put_task_struct(leader);
		rcu_read_unlock();
		return NULL;
	}
	rcu_read_unlock();
	return tg_g_task;
}

late_initcall(game_ctrl_init);
