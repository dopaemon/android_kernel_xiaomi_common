// SPDX-License-Identifier: GPL-2.0-only
/* Oplus scheduler assist hints implemented on Mayfly's HMBIRD queues. */
#include <linux/capability.h>
#include <linux/compat.h>
#include <linux/mutex.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/uaccess.h>

#include "hmbird_hints.h"

#define DDL_MAX_MS	5000
#define DDL_THREAD	_IOW(0xdd, 0, struct ddl_request)
#define DDL_PROCESS	_IOW(0xdd, 1, struct ddl_request)

struct ddl_request {
	__s32 tid;
	__aligned_u64 ms;
};

bool oplus_ddl_enabled = true;
static DEFINE_MUTEX(ddl_lock);
static struct pid *ddl_target;

static ssize_t ddl_enabled_read(struct file *file, char __user *buf, size_t len, loff_t *pos)
{
	const char *value = READ_ONCE(oplus_ddl_enabled) ? "1\n" : "0\n";

	return simple_read_from_buffer(buf, len, pos, value, 2);
}

static ssize_t ddl_enabled_write(struct file *file, const char __user *buf,
				 size_t len, loff_t *pos)
{
	unsigned int value;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!len || len > 12 || kstrtouint_from_user(buf, len, 10, &value) || value > 1)
		return -EINVAL;
	WRITE_ONCE(oplus_ddl_enabled, value);
	return len;
}

static const struct proc_ops ddl_enabled_ops = {
	.proc_read = ddl_enabled_read,
	.proc_write = ddl_enabled_write,
	.proc_lseek = default_llseek,
};

/* Update threads that exist at the time of the request. New threads opt in separately. */
static int set_ddl(pid_t tid, u64 ms, bool group)
{
	struct oplus_task_struct *ots;
	struct task_struct *p, *t;

	if (tid <= 0 || tid >= PID_MAX_LIMIT || ms > DDL_MAX_MS)
		return -EINVAL;
	guard(rcu)();
	p = find_task_by_vpid(tid);
	if (!p || !pid_alive(p))
		return -ESRCH;
	if (p->flags & PF_KTHREAD)
		return -EINVAL;
	ots = get_oplus_task_struct(p);
	if (!ots)
		return -ENODATA;
	if (!group) {
		WRITE_ONCE(ots->ddl_ms, ms);
		return 0;
	}
	for_each_thread(p, t) {
		ots = get_oplus_task_struct(t);
		if (ots)
			WRITE_ONCE(ots->ddl_ms, ms);
	}
	return 0;
}

static long ddl_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	struct ddl_request request;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!(file->f_mode & FMODE_WRITE))
		return -EBADF;
	if (cmd != DDL_THREAD && cmd != DDL_PROCESS)
		return -ENOTTY;
	if (copy_from_user(&request, (void __user *)arg, sizeof(request)))
		return -EFAULT;
	return set_ddl(request.tid, request.ms, cmd == DDL_PROCESS);
}

static int select_ddl(pid_t tid)
{
	struct pid *target = NULL;

	if (tid < 0 || tid >= PID_MAX_LIMIT)
		return -EINVAL;
	if (tid) {
		target = find_get_pid(tid);
		if (!target)
			return -ESRCH;
	}

	guard(mutex)(&ddl_lock);
	put_pid(ddl_target);
	ddl_target = target;
	return 0;
}

static ssize_t ddl_write(struct file *file, const char __user *buf, size_t len, loff_t *pos)
{
	char text[48], *cursor, *op, *pid;
	unsigned int ms;
	int tid, ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!len || len >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, len))
		return -EFAULT;
	if (memchr(text, '\0', len))
		return -EINVAL;
	text[len] = '\0';
	cursor = strim(text);
	op = strsep(&cursor, " \t");
	pid = strsep(&cursor, " \t");
	if (!pid || kstrtoint(pid, 10, &tid))
		return -EINVAL;
	if (!strcmp(op, "r") && !cursor)
		ret = select_ddl(tid);
	else if (!strcmp(op, "p") && cursor && !kstrtouint(cursor, 10, &ms))
		ret = set_ddl(tid, ms, false);
	else
		return -EINVAL;
	if (ret)
		return ret;
	return len;
}

static int ddl_show(struct seq_file *m, void *unused)
{
	struct oplus_task_struct *ots;
	struct task_struct *p;
	pid_t tid;

	guard(mutex)(&ddl_lock);
	guard(rcu)();
	p = pid_task(ddl_target, PIDTYPE_PID);
	ots = get_oplus_task_struct(p);
	tid = pid_vnr(ddl_target);
	if (!ots || !tid)
		return 0;
	if (m->private)
		seq_printf(m, "%d misses = %llu\n", tid, READ_ONCE(ots->ddl_misses));
	else
		seq_printf(m, "%d ddl = %u\n", tid, READ_ONCE(ots->ddl_ms));
	return 0;
}

static int ddl_open(struct inode *inode, struct file *file)
{
	return single_open(file, ddl_show, NULL);
}

#ifdef CONFIG_COMPAT
static long ddl_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return ddl_ioctl(file, cmd, (unsigned long)compat_ptr(arg));
}
#endif

static const struct proc_ops ddl_ops = {
	.proc_open = ddl_open,
	.proc_read = seq_read,
	.proc_write = ddl_write,
	.proc_ioctl = ddl_ioctl,
#ifdef CONFIG_COMPAT
	.proc_compat_ioctl = ddl_compat_ioctl,
#endif
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

#define PIPELINE_MAX_TASKS	6

struct pipeline_entry {
	struct pid *pid;
	int code;
};

struct pipeline_set {
	struct pipeline_entry entries[PIPELINE_MAX_TASKS];
	unsigned int count;
	struct rcu_head rcu;
};

static struct pipeline_set __rcu *pipeline;
static DEFINE_MUTEX(pipeline_lock);

static void pipeline_free(struct pipeline_set *set)
{
	unsigned int i;

	for (i = 0; i < set->count; i++)
		put_pid(set->entries[i].pid);
	kfree(set);
}

static void pipeline_retire(struct rcu_head *rcu)
{
	pipeline_free(container_of(rcu, struct pipeline_set, rcu));
}

/* Copy the scalar hint. Neither tasks nor Oplus task extensions are pinned. */
int oplus_pipeline_hint(struct task_struct *task)
{
	const struct pipeline_set *set;
	unsigned int i;
	int code = 0;

	if (!rcu_access_pointer(pipeline) || !READ_ONCE(global_sched_assist_enabled) ||
	    task->policy == SCHED_IDLE || (task->flags & PF_KTHREAD))
		return 0;

	rcu_read_lock();
	set = rcu_dereference(pipeline);
	if (set) {
		for (i = 0; i < set->count; i++) {
			if (set->entries[i].pid == task_pid(task)) {
				code = set->entries[i].code;
				break;
			}
		}
	}
	rcu_read_unlock();
	return code;
}

static int pipeline_add(struct pipeline_set *set, int tid, int code)
{
	int cpu = oplus_pipeline_cpu(code);
	struct task_struct *task;
	struct pid *pid;
	unsigned int i;

	if (tid == -1 && code == -1)
		return 0;
	if (tid <= 0 || tid >= PID_MAX_LIMIT || code < -3 || !code)
		return -EINVAL;
	if (code > 0 && (cpu <= 0 || cpu >= nr_cpu_ids || !cpu_possible(cpu)))
		return -EINVAL;

	guard(rcu)();
	pid = find_vpid(tid);
	task = pid_task(pid, PIDTYPE_PID);
	if (!task || !pid_alive(task))
		return -ESRCH;
	if (task->flags & PF_KTHREAD)
		return -EINVAL;
	for (i = 0; i < set->count; i++)
		if (set->entries[i].pid == pid)
			return -EINVAL;

	set->entries[set->count].pid = get_pid(pid);
	set->entries[set->count++].code = code;
	return 0;
}

static char *pipeline_word(char **cursor)
{
	if (!*cursor)
		return NULL;
	*cursor = skip_spaces(*cursor);
	return strsep(cursor, " \t\n");
}

static ssize_t pipeline_write(struct file *file, const char __user *buf,
			      size_t len, loff_t *pos)
{
	struct pipeline_set *set, *old;
	char text[256], *cursor, *pid, *value;
	int tid, code, ret;
	unsigned int pairs = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!len || len >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, len))
		return -EFAULT;
	if (memchr(text, '\0', len))
		return -EINVAL;
	text[len] = '\0';
	cursor = strim(text);
	set = kzalloc(sizeof(*set), GFP_KERNEL);
	if (!set)
		return -ENOMEM;
	if (strcmp(cursor, "-1")) {
		while (cursor) {
			pid = pipeline_word(&cursor);
			value = pipeline_word(&cursor);
			if (++pairs > PIPELINE_MAX_TASKS || !value ||
			    kstrtoint(pid, 10, &tid) || kstrtoint(value, 10, &code)) {
				ret = -EINVAL;
				goto fail;
			}
			ret = pipeline_add(set, tid, code);
			if (ret)
				goto fail;
		}
	}
	if (!set->count) {
		kfree(set);
		set = NULL;
	}
	mutex_lock(&pipeline_lock);
	old = rcu_replace_pointer(pipeline, set, lockdep_is_held(&pipeline_lock));
	mutex_unlock(&pipeline_lock);
	if (old)
		call_rcu(&old->rcu, pipeline_retire);
	return len;

fail:
	pipeline_free(set);
	return ret;
}

static int pipeline_show(struct seq_file *m, void *unused)
{
	const struct pipeline_set *set;
	unsigned int i;

	guard(rcu)();
	set = rcu_dereference(pipeline);
	for (i = 0; i < PIPELINE_MAX_TASKS; i++) {
		int tid = -1, code = -1;

		if (set && i < set->count) {
			struct pid *pid = set->entries[i].pid;

			if (pid_task(pid, PIDTYPE_PID) && pid_vnr(pid)) {
				tid = pid_vnr(pid);
				code = set->entries[i].code;
			}
		}
		seq_printf(m, "%d\t%d%c", tid, code, i == PIPELINE_MAX_TASKS - 1 ? '\n' : '\t');
	}
	return 0;
}

static int pipeline_open(struct inode *inode, struct file *file)
{
	return single_open(file, pipeline_show, NULL);
}

static const struct proc_ops pipeline_ops = {
	.proc_open = pipeline_open,
	.proc_read = seq_read,
	.proc_write = pipeline_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

int __init oplus_hmbird_hints_init(struct proc_dir_entry *dir)
{
	if (!proc_create("pipeline_pids_cpus", 0600, dir, &pipeline_ops) ||
	    !proc_create("sched_ddl_enabled", 0600, dir, &ddl_enabled_ops) ||
	    !proc_create("ddl_task", 0600, dir, &ddl_ops) ||
	    !proc_create_single_data("ddl_sinfo", 0400, dir, ddl_show, &ddl_target))
		return -ENOMEM;
	return 0;
}
