// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022 Oplus. All rights reserved.
 *
 * Multi-process game runtime and UI wakeup tracking.
 */
#include <linux/atomic.h>
#include <linux/fs.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/uaccess.h>
#include <trace/events/sched.h>

#include "game_ctrl.h"

struct game_sample {
	struct pid *tid;
	u64 runtime;
	u32 wakes;
	bool waiting;
};

struct game_group {
	struct pid *leader;
	raw_spinlock_t lock;
	u64 start;
	unsigned int count;
	struct game_sample sample[MAX_TID_COUNT];
};

struct game_set {
	unsigned int count;
	struct game_group *groups[PROCESS_PID_COUNT];
};

/* Publish complete sets only. CPU hot paths never allocate or sleep. */
static DEFINE_MUTEX(group_lock);
static struct game_set __rcu *active_games;
atomic_t enable_multi_task_util = ATOMIC_INIT(0);

static struct game_group *find_group(struct pid *leader)
{
	struct game_set *set = rcu_dereference(active_games);
	unsigned int i;

	if (!set)
		return NULL;
	for (i = 0; i < set->count; i++) {
		if (set->groups[i]->leader == leader)
			return set->groups[i];
	}
	return NULL;
}

static void free_games(struct game_set *set)
{
	unsigned int i, j;

	if (!set)
		return;
	for (i = 0; i < set->count; i++) {
		struct game_group *group = set->groups[i];

		for (j = 0; j < group->count; j++)
			put_pid(group->sample[j].tid);
		put_pid(group->leader);
		kfree(group);
	}
	kfree(set);
}

static int replace_groups(const s64 *ids, size_t count)
{
	struct game_set *next = NULL, *prev;
	unsigned int i, j;
	int ret = 0;

	if (count > PROCESS_PID_COUNT)
		return -E2BIG;
	if (count) {
		next = kzalloc(sizeof(*next), GFP_KERNEL);
		if (!next)
			return -ENOMEM;
	}

	for (i = 0; i < count; i++) {
		struct task_struct *task;
		struct game_group *group;

		if (ids[i] <= 0 || ids[i] >= PID_MAX_LIMIT) {
			ret = -EINVAL;
			goto fail;
		}
		for (j = 0; j < i; j++) {
			if (ids[j] == ids[i]) {
				ret = -EINVAL;
				goto fail;
			}
		}
		group = kzalloc(sizeof(*group), GFP_KERNEL);
		if (!group) {
			ret = -ENOMEM;
			goto fail;
		}
		next->groups[next->count++] = group;
		task = find_get_task_by_vpid(ids[i]);
		if (!task) {
			ret = -ESRCH;
			goto fail;
		}
		if (thread_group_leader(task) && !(task->flags & PF_KTHREAD))
			group->leader = get_task_pid(task, PIDTYPE_TGID);
		put_task_struct(task);
		if (!group->leader) {
			ret = -EINVAL;
			goto fail;
		}
		raw_spin_lock_init(&group->lock);
		group->start = ktime_get_ns();
	}

	mutex_lock(&group_lock);
	prev = rcu_replace_pointer(active_games, next, lockdep_is_held(&group_lock));
	mutex_unlock(&group_lock);
	synchronize_rcu();
	free_games(prev);
	return 0;
fail:
	free_games(next);
	return ret;
}

static struct game_sample *sample_for(struct game_group *group, struct task_struct *task)
{
	struct game_sample *sample;
	struct pid *tid = task_pid(task);
	unsigned int i;

	for (i = 0; i < group->count; i++)
		if (group->sample[i].tid == tid)
			return &group->sample[i];
	if (group->count == ARRAY_SIZE(group->sample))
		return NULL;
	sample = &group->sample[group->count++];
	sample->tid = get_pid(tid);
	return sample;
}

static void game_stat_runtime(void *unused, struct task_struct *task, u64 delta, u64 vruntime)
{
	struct game_group *group;
	struct game_sample *sample;
	unsigned long flags;
	int cpu;

	if (!atomic_read(&enable_multi_task_util))
		return;
	guard(rcu)();
	group = find_group(task_tgid(task));
	if (!group || !raw_spin_trylock_irqsave(&group->lock, flags))
		return;

	sample = sample_for(group, task);
	if (sample) {
		cpu = task_cpu(task);
		delta = (delta * arch_scale_freq_capacity(cpu)) >> SCHED_CAPACITY_SHIFT;
		sample->runtime += (delta * arch_scale_cpu_capacity(cpu)) >> SCHED_CAPACITY_SHIFT;
	}
	raw_spin_unlock_irqrestore(&group->lock, flags);
}

/* Record UI-to-helper wakeups followed by a wakeup in the other direction. */
bool game_group_wakeup(struct task_struct *task)
{
	struct game_sample *sample;
	struct game_group *group;
	struct task_struct *helper;
	unsigned long flags;
	bool from_ui;

	guard(rcu)();
	group = find_group(task_tgid(task));
	if (!group)
		return false;
	if (!same_thread_group(current, task))
		return true;
	from_ui = thread_group_leader(current);
	if (from_ui == thread_group_leader(task))
		return true;

	helper = from_ui ? task : current;
	if (!raw_spin_trylock_irqsave(&group->lock, flags))
		return true;
	sample = sample_for(group, helper);
	if (sample) {
		if (!from_ui && sample->waiting)
			sample->wakes++;
		sample->waiting = from_ui;
	}
	raw_spin_unlock_irqrestore(&group->lock, flags);
	return true;
}

static int game_enable(int value)
{
	if (value != 0 && value != 1)
		return -EINVAL;
	atomic_set(&enable_multi_task_util, value);
	return 0;
}

static long multi_ctrl_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct multi_task_ctrl_info data;

	if (cmd != CMD_ID_MULTI_TASK_ENABLE && cmd != CMD_ID_MULTI_TASK_TGID)
		return -ENOTTY;
	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;
	if (cmd == CMD_ID_MULTI_TASK_ENABLE) {
		if (data.data[0] != 0 && data.data[0] != 1)
			return -EINVAL;
		return game_enable(data.data[0]);
	}
	return replace_groups(data.data, data.size);
}

static const struct proc_ops multi_ctrl_ops = {
	.proc_ioctl = multi_ctrl_ioctl,
};

static ssize_t enable_write(struct file *file, const char __user *buf,
			    size_t count, loff_t *pos)
{
	int value, ret;

	ret = kstrtoint_from_user(buf, count, 10, &value);
	if (!ret)
		ret = game_enable(value);
	if (ret)
		return ret;
	return count;
}

static ssize_t enable_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	char text[4];
	int len;

	len = scnprintf(text, sizeof(text), "%d\n", atomic_read(&enable_multi_task_util));
	return simple_read_from_buffer(buf, count, pos, text, len);
}

static const struct proc_ops enable_ops = {
	.proc_write = enable_write,
	.proc_read = enable_read,
	.proc_lseek = default_llseek,
};

static ssize_t group_write(struct file *file, const char __user *buf,
			   size_t count, loff_t *pos)
{
	s64 ids[PROCESS_PID_COUNT];
	char text[160], *input, *token;
	unsigned int n = 0;
	int ret;

	if (!count || count >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, count))
		return -EFAULT;
	if (memchr(text, 0, count))
		return -EINVAL;
	text[count] = 0;
	input = strim(text);
	while ((token = strsep(&input, " \t"))) {
		if (!*token)
			continue;
		if (n == ARRAY_SIZE(ids))
			return -E2BIG;
		if (kstrtos64(token, 10, &ids[n++]))
			return -EINVAL;
	}
	if (!n)
		return -EINVAL;
	if (n == 1 && ids[0] <= 0)
		n = 0;
	ret = replace_groups(ids, n);
	if (ret)
		return ret;
	return count;
}

static int group_show(struct seq_file *m, void *unused)
{
	struct game_group *group;
	struct game_set *set;
	unsigned int i;

	guard(mutex)(&group_lock);
	set = rcu_dereference_protected(active_games, lockdep_is_held(&group_lock));
	if (!set)
		return 0;
	for (i = 0; i < set->count; i++) {
		group = set->groups[i];
		seq_printf(m, "process_pid=%d child_num=%u\n", pid_vnr(group->leader),
			   READ_ONCE(group->count));
	}
	return 0;
}

static int group_open(struct inode *inode, struct file *file)
{
	return single_open(file, group_show, NULL);
}

static const struct proc_ops group_ops = {
	.proc_open = group_open,
	.proc_write = group_write,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static int compare_sample(const void *a, const void *b)
{
	const struct game_sample *left = a, *right = b;

	return (right->runtime > left->runtime) - (right->runtime < left->runtime);
}

static int report_show(struct seq_file *m, void *unused)
{
	bool ui = !!m->private;
	struct game_sample *results;
	struct game_group *group;
	struct game_set *set;
	unsigned long flags;
	unsigned int i, j, n;
	u64 now, window;

	guard(mutex)(&group_lock);
	set = rcu_dereference_protected(active_games, lockdep_is_held(&group_lock));
	if (!set)
		return 0;
	results = kmalloc_array(MAX_TID_COUNT, sizeof(*results), GFP_KERNEL);
	if (!results)
		return -ENOMEM;
	for (i = 0; i < set->count; i++) {
		group = set->groups[i];
		raw_spin_lock_irqsave(&group->lock, flags);
		now = ktime_get_ns();
		window = now - group->start;
		n = group->count;
		memcpy(results, group->sample, n * sizeof(*results));
		for (j = 0; j < n; j++) {
			if (ui) {
				results[j].runtime = results[j].wakes;
				group->sample[j].wakes = 0;
			} else {
				group->sample[j].runtime = 0;
			}
		}
		if (!ui)
			group->start = now;
		raw_spin_unlock_irqrestore(&group->lock, flags);
		sort(results, n, sizeof(*results), compare_sample, NULL);
		if (i)
			seq_putc(m, '\n');
		for (j = 0; j < min(n, ui ? 5U : MAX_TASK_NR); j++) {
			struct task_struct *task;
			char name[TASK_COMM_LEN];
			unsigned int value;

			value = ui ? results[j].wakes :
				game_runtime_util(results[j].runtime, window);
			if (!value)
				break;
			task = get_pid_task(results[j].tid, PIDTYPE_PID);
			if (!task)
				continue;
			get_task_comm(name, task);
			seq_printf(m, "%d;%s;%u\n", task_pid_vnr(task), name, value);
			put_task_struct(task);
		}
	}
	kfree(results);
	return 0;
}

int multi_task_util_init(void)
{
	static bool ui = true;

	proc_create("multi_task_ctrl", 0664, multi_task_dir, &multi_ctrl_ops);
	proc_create("multi_task_util_enable", 0664, multi_task_dir, &enable_ops);
	proc_create("multi_task_pid", 0664, multi_task_dir, &group_ops);
	proc_create_single("multi_heavy_task_info", 0444, multi_task_dir, report_show);
	proc_create_single_data("multi_ui_assist_thread", 0444, multi_task_dir, report_show, &ui);
	return register_trace_sched_stat_runtime(game_stat_runtime, NULL);
}
