// SPDX-License-Identifier: GPL-2.0-only
/* Oplus multi-process render-thread wakeup statistics. */
#include <linux/atomic.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/sort.h>
#include <linux/uaccess.h>

#include "game_ctrl.h"

struct render_stat {
	struct pid *tid;
	u32 wakes;
};

struct render_group {
	struct pid *leader;
	raw_spinlock_t lock;
	unsigned int nr_render;
	unsigned int nr_threads;
	struct render_stat threads[MAX_TID_COUNT];
};

struct render_set {
	unsigned int count;
	struct render_group *groups[RT_PROCESS_GROUP_COUNT];
};

static DEFINE_MUTEX(render_lock);
static struct render_set __rcu *render_groups;

static void free_render_group(struct render_group *group)
{
	unsigned int i;

	for (i = 0; i < group->nr_threads; i++)
		put_pid(group->threads[i].tid);
	put_pid(group->leader);
	kfree(group);
}

static void free_render_set(struct render_set *set)
{
	unsigned int i;

	if (!set)
		return;
	for (i = 0; i < set->count; i++)
		free_render_group(set->groups[i]);
	kfree(set);
}

static int render_index(struct render_group *group, struct pid *tid)
{
	int i;

	for (i = 0; i < group->nr_threads; i++)
		if (group->threads[i].tid == tid)
			return i;
	return -1;
}

static void note_wakeup(struct render_group *group, int index, struct pid *tid)
{
	if (index < 0) {
		if (group->nr_threads == ARRAY_SIZE(group->threads))
			return;
		index = group->nr_threads++;
		group->threads[index].tid = get_pid(tid);
		group->threads[index].wakes = 0;
	}
	group->threads[index].wakes++;
}

static int group_index(const struct render_set *set, struct pid *leader)
{
	int i;

	for (i = 0; i < set->count; i++)
		if (set->groups[i]->leader == leader)
			return i;
	return -1;
}

void ttwu_multi_rt_info_hook(struct task_struct *task)
{
	struct render_set *set;
	struct render_group *group;
	unsigned long flags;
	int index, waker, wakee;

	if (!atomic_read(&enable_multi_task_util) || !game_group_wakeup(task))
		return;

	guard(rcu)();
	set = rcu_dereference(render_groups);
	if (!set)
		return;
	index = group_index(set, task_tgid(task));
	if (index < 0)
		return;
	group = set->groups[index];
	if (!raw_spin_trylock_irqsave(&group->lock, flags))
		return;

	wakee = render_index(group, task_pid(task));
	if (same_thread_group(current, task)) {
		waker = render_index(group, task_pid(current));
		if (wakee >= 0) {
			note_wakeup(group, waker, task_pid(current));
			if (wakee < group->nr_render || !strcmp(current->comm, "UnityMain") ||
			    !strcmp(task->comm, "UnityMain"))
				note_wakeup(group, wakee, task_pid(task));
		} else if (waker >= 0 && (waker < group->nr_render ||
					  !strcmp(current->comm, "UnityMain"))) {
			note_wakeup(group, wakee, task_pid(task));
			note_wakeup(group, waker, task_pid(current));
		}
	} else if (!strcmp(current->comm, "app") &&
		   !strcmp(current->group_leader->comm, "surfaceflinger")) {
		note_wakeup(group, wakee, task_pid(task));
	}
	raw_spin_unlock_irqrestore(&group->lock, flags);
}

/* Process and thread IDs refer to the writer's namespace. */
static int add_render_group(struct render_set *set, const s64 *ids, size_t n)
{
	struct render_group *group;
	struct task_struct *task;
	unsigned int i;

	if (n < 2 || n > MAX_TID_COUNT + 1)
		return -EINVAL;
	if (set->count == ARRAY_SIZE(set->groups))
		return -E2BIG;
	group = kzalloc(sizeof(*group), GFP_KERNEL);
	if (!group)
		return -ENOMEM;
	raw_spin_lock_init(&group->lock);
	set->groups[set->count++] = group;
	for (i = 0; i < n; i++) {
		struct pid *pid;

		if (ids[i] <= 0 || ids[i] >= PID_MAX_LIMIT)
			return -EINVAL;
		task = find_get_task_by_vpid(ids[i]);
		if (!task)
			return -ESRCH;
		pid = get_task_pid(task, PIDTYPE_PID);
		if (!pid || (task->flags & PF_KTHREAD) || (!i && !thread_group_leader(task)) ||
		    (i && (task_tgid(task) != group->leader || render_index(group, pid) >= 0))) {
			put_task_struct(task);
			put_pid(pid);
			return -EINVAL;
		}
		put_task_struct(task);
		if (!i) {
			if (group_index(set, pid) >= 0) {
				put_pid(pid);
				return -EINVAL;
			}
			group->leader = pid;
		} else {
			group->threads[group->nr_threads++].tid = pid;
		}
	}
	group->nr_render = group->nr_threads;
	return 0;
}

/*
 * A text write replaces every group. The ioctl replaces one group, so move
 * the remaining pointers to the new set and free only the old target.
 */
static int install_render_set(struct render_set *next, bool single)
{
	struct render_set *old;
	int index = -1;
	unsigned int i;

	mutex_lock(&render_lock);
	old = rcu_dereference_protected(render_groups, lockdep_is_held(&render_lock));
	if (single && old) {
		index = group_index(old, next->groups[0]->leader);
		if (index < 0 && old->count == ARRAY_SIZE(old->groups)) {
			mutex_unlock(&render_lock);
			return -E2BIG;
		}
		for (i = 0; i < old->count; i++) {
			if (i != index)
				next->groups[next->count++] = old->groups[i];
		}
	}
	rcu_assign_pointer(render_groups, next);
	mutex_unlock(&render_lock);
	synchronize_rcu();
	if (single) {
		if (index >= 0)
			free_render_group(old->groups[index]);
		kfree(old);
	} else {
		free_render_set(old);
	}
	return 0;
}

static ssize_t multi_rt_write(struct file *file, const char __user *buf,
			      size_t count, loff_t *pos)
{
	struct render_set *set;
	char *input, *text, *list;
	s64 *ids;
	int ret = 0;

	if (!count || count >= PAGE_SIZE)
		return -EINVAL;
	text = memdup_user_nul(buf, count);
	if (IS_ERR(text))
		return PTR_ERR(text);
	if (memchr(text, 0, count)) {
		kfree(text);
		return -EINVAL;
	}
	input = strim(text);
	if (!strcmp(input, "0") || !strcmp(input, "-1")) {
		kfree(text);
		install_render_set(NULL, false);
		return count;
	}

	set = kzalloc(sizeof(*set), GFP_KERNEL);
	ids = kmalloc_array(MAX_TID_COUNT + 1, sizeof(*ids), GFP_KERNEL);
	if (!set || !ids) {
		ret = -ENOMEM;
		goto out;
	}
	while ((list = strsep(&input, "#"))) {
		char *word;
		size_t n = 0;

		while ((word = strsep(&list, " \t"))) {
			if (!*word)
				continue;
			if (n == MAX_TID_COUNT + 1 || kstrtos64(word, 10, &ids[n++])) {
				ret = -EINVAL;
				goto out;
			}
		}
		ret = add_render_group(set, ids, n);
		if (ret)
			goto out;
	}
	ret = install_render_set(set, false);
out:
	if (ret)
		free_render_set(set);
	kfree(ids);
	kfree(text);
	if (ret)
		return ret;
	return count;
}

static long multi_rt_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct multi_rt_ctrl_info data;
	struct render_set *set;
	int ret;

	if (cmd != CMD_ID_MULTI_RT_PIDS)
		return -ENOTTY;
	if (copy_from_user(&data, (void __user *)arg, sizeof(data)))
		return -EFAULT;
	if (data.size < 2 || data.size > ARRAY_SIZE(data.data))
		return -EINVAL;

	set = kzalloc(sizeof(*set), GFP_KERNEL);
	if (!set)
		return -ENOMEM;
	ret = add_render_group(set, data.data, data.size);
	if (!ret)
		ret = install_render_set(set, true);
	if (ret)
		free_render_set(set);
	return ret;
}

static int compare_wakes(const void *a, const void *b)
{
	const struct render_stat *left = a, *right = b;

	return (right->wakes > left->wakes) - (right->wakes < left->wakes);
}

static int render_show(struct seq_file *m, void *unused)
{
	struct render_stat *snapshot;
	struct render_set *set;
	bool summary = !!m->private;
	unsigned long flags;
	unsigned int i, j, n, nr;

	guard(mutex)(&render_lock);
	set = rcu_dereference_protected(render_groups, lockdep_is_held(&render_lock));
	if (!set)
		return 0;
	snapshot = kmalloc_array(MAX_TID_COUNT, sizeof(*snapshot), GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	for (i = 0; i < set->count; i++) {
		struct render_group *group = set->groups[i];

		raw_spin_lock_irqsave(&group->lock, flags);
		nr = group->nr_render;
		n = group->nr_threads;
		memcpy(snapshot, group->threads, n * sizeof(*snapshot));
		if (!summary) {
			for (j = 0; j < nr; j++)
				group->threads[j].wakes = 0;
			group->nr_threads = nr;
		}
		raw_spin_unlock_irqrestore(&group->lock, flags);

		if (i)
			seq_putc(m, '\n');
		if (summary) {
			seq_printf(m, "rt_num=%u total_num=%u\n", nr, n);
		} else {
			sort(snapshot, nr, sizeof(*snapshot), compare_wakes, NULL);
			sort(snapshot + nr, n - nr, sizeof(*snapshot), compare_wakes, NULL);
		}
		for (j = 0; j < (summary ? nr : min_t(unsigned int, n, MAX_TASK_NR)); j++) {
			struct task_struct *task;
			char name[TASK_COMM_LEN];

			task = get_pid_task(snapshot[j].tid, PIDTYPE_PID);
			if (!task)
				continue;
			get_task_comm(name, task);
			if (summary)
				seq_printf(m, "tgid:%d pid:%d comm:%s\n", pid_vnr(group->leader),
					   task_pid_vnr(task), name);
			else
				seq_printf(m, "%d;%s;%u\n", task_pid_vnr(task), name,
					   snapshot[j].wakes);
			put_task_struct(task);
		}
		/* Only dynamic wakeup records were transferred to this snapshot. */
		if (!summary)
			for (j = nr; j < n; j++)
				put_pid(snapshot[j].tid);
	}
	kfree(snapshot);
	return 0;
}

static int render_open(struct inode *inode, struct file *file)
{
	return single_open(file, render_show, NULL);
}

static const struct proc_ops render_ops = {
	.proc_open = render_open,
	.proc_write = multi_rt_write,
	.proc_read = seq_read,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

static const struct proc_ops render_ctrl_ops = {
	.proc_ioctl = multi_rt_ioctl,
};

int multi_rt_info_init(void)
{
	static bool summary = true;

	proc_create("multi_rt_ctrl", 0664, multi_task_dir, &render_ctrl_ops);
	proc_create("multi_rt_info", 0664, multi_task_dir, &render_ops);
	proc_create_single_data("multi_rt_num", 0444, multi_task_dir, render_show, &summary);
	return 0;
}
