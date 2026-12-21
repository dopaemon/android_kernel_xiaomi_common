// SPDX-License-Identifier: GPL-2.0-only
/* Request full CPU performance for listed Android UIDs within policy limits. */
#include <linux/ctype.h>
#include <linux/fs_struct.h>
#include <linux/fsnotify_backend.h>
#include <linux/hashtable.h>
#include <linux/miscdevice.h>
#include <linux/sched/cputime.h>
#include <linux/sched/thermal_apps.h>
#include <linux/seq_file.h>
#include <linux/workqueue.h>

#include "sched.h"

#define APP_NAME_MAX	255
#define APP_LIMIT	64
#define USER_RANGE	100000U
#define FIRST_APP	10000U
#define LAST_APP	19999U

struct app_rule {
	struct fsnotify_mark mark;
	struct hlist_node node;
	struct rcu_head rcu;
	uid_t uid;
	bool stale;
	char name[];
};

DEFINE_STATIC_KEY_FALSE(thermal_apps_enabled);
EXPORT_SYMBOL_GPL(thermal_apps_enabled);
static DEFINE_HASHTABLE(apps, 6);
static DEFINE_MUTEX(app_lock);
static struct fsnotify_group *app_group;
static unsigned int nr_apps;
static DEFINE_PER_CPU(unsigned int, app_freq_scale);
static void app_prune(struct work_struct *work);
static DECLARE_WORK(app_prune_work, app_prune);

/*
 * Track resolved policy ceilings, including Xiaomi userspace cooling.
 * Zero denotes full capacity or no policy. No cpufreq lock on wakeup.
 */
void thermal_apps_set_limit(const struct cpumask *cpus, unsigned int limit,
			    unsigned int maximum)
{
	unsigned int scale = 0;
	int cpu;

	if (limit && limit < maximum) {
		scale = div_u64((u64)limit * SCHED_CAPACITY_SCALE, maximum);
		scale = max(scale, 1U);
	}
	for_each_cpu(cpu, cpus)
		WRITE_ONCE(per_cpu(app_freq_scale, cpu), scale);
}

static unsigned long app_capacity(int cpu)
{
	unsigned long orig = arch_scale_cpu_capacity(cpu);
	unsigned int scale = READ_ONCE(per_cpu(app_freq_scale, cpu));
	unsigned long pressure = arch_scale_thermal_pressure(cpu);
	unsigned long cap;

	/* The two signals can describe the same cap. Do not subtract twice. */
	cap = orig - min(pressure, orig);
	if (scale)
		cap = min(cap, orig * scale >> SCHED_CAPACITY_SHIFT);
	return cap;
}

static bool app_uid(uid_t uid)
{
	unsigned int appid = uid % USER_RANGE;

	return appid >= FIRST_APP && appid <= LAST_APP && uid <= INT_MAX;
}

/* Match the full UID of the task, including the Android user. Caller holds RCU. */
static bool app_listed(struct task_struct *p)
{
	struct app_rule *rule;
	uid_t uid;

	if (READ_ONCE(p->policy) != SCHED_NORMAL || READ_ONCE(p->flags) & PF_KTHREAD ||
	    is_idle_task(p))
		return false;
	uid = __kuid_val(task_uid(p));
	hash_for_each_possible_rcu(apps, rule, node, uid) {
		if (rule->uid == uid && !READ_ONCE(rule->stale))
			return true;
	}
	return false;
}

/*
 * Enqueue can sample the old task and short bursts may end before the
 * next tick. Notify the governor once rq->curr names the incoming task.
 */
void thermal_apps_switch(struct task_struct *prev, struct task_struct *next)
{
	guard(rcu)();
	if (app_listed(prev) != app_listed(next))
		cpufreq_update_util(this_rq(), SCHED_CPUFREQ_APP);
}

int thermal_apps_pick_cpu(struct task_struct *p, int target, const struct cpumask *idle)
{
	unsigned long best_cap, ceiling;
	int cpu, best = target;

	if (target < 0 || target >= nr_cpu_ids)
		return target;

	guard(rcu)();
	if (!app_listed(p))
		return target;

	/* Prefer the fastest eligible idle CPU even before throttling starts. */
	ceiling = uclamp_eff_value(p, UCLAMP_MAX);
	best_cap = app_capacity(target);
	if (best_cap >= ceiling)
		return target;

	for_each_cpu_and(cpu, p->cpus_ptr, cpu_active_mask) {
		unsigned long cap;

		if (cpu == target || (idle && !cpumask_test_cpu(cpu, idle)) ||
		    !available_idle_cpu(cpu) || !thermal_apps_cpu_allowed(p, cpu))
			continue;
		cap = app_capacity(cpu);
		if (cap > best_cap) {
			best = cpu;
			best_cap = cap;
			if (cap >= ceiling)
				break;
		}
	}
	return best;
}

/*
 * Sample the running task, including when the governor aggregates a remote
 * CPU. Never store a floor in the shared cpufreq policy or in a task.
 */
unsigned long thermal_apps_boost_util(int cpu, unsigned long util)
{
	struct rq *rq = cpu_rq(cpu);
	unsigned long cap = arch_scale_cpu_capacity(cpu);
	struct task_struct *p;

	if (util >= cap)
		return util;

	guard(rcu)();
	p = rcu_dereference(rq->curr);
	if (!p || READ_ONCE(p->on_rq) != TASK_ON_RQ_QUEUED || !app_listed(p))
		return util;

	return max(util, min(cap, uclamp_eff_value(p, UCLAMP_MAX)));
}
EXPORT_SYMBOL_GPL(thermal_apps_boost_util);

/*
 * A removed or renamed package directory must not pass a rule to a new
 * owner of the old UID. Stop matching immediately and unhook it off-path.
 */
static int app_event(struct fsnotify_mark *mark, u32 mask, struct inode *inode,
		     struct inode *dir, const struct qstr *name, u32 cookie)
{
	struct app_rule *rule = container_of(mark, struct app_rule, mark);

	if (mask & (FS_DELETE_SELF | FS_MOVE_SELF | FS_UNMOUNT) ||
	    !inode || __kuid_val(READ_ONCE(inode->i_uid)) != rule->uid) {
		WRITE_ONCE(rule->stale, true);
		schedule_work(&app_prune_work);
	}
	return 0;
}

static void app_free_mark(struct fsnotify_mark *mark)
{
	struct app_rule *rule = container_of(mark, struct app_rule, mark);

	kfree_rcu(rule, rcu);
}

static const struct fsnotify_ops app_notify_ops = {
	.handle_inode_event = app_event,
	.free_mark = app_free_mark,
};

static void app_drop(struct app_rule *rule)
{
	fsnotify_destroy_mark(&rule->mark, app_group);
	fsnotify_put_mark(&rule->mark);
}

static bool app_name_valid(const char *name)
{
	bool first = true, dot = false;

	for (; *name; name++) {
		if (*name == '.') {
			if (first)
				return false;
			first = true;
			dot = true;
		} else if (isalpha(*name) || (!first && (isdigit(*name) || *name == '_'))) {
			first = false;
		} else {
			return false;
		}
	}
	return dot && !first;
}

/*
 * Resolve the package's device-encrypted data directory in the init
 * namespace. Never parse task names or touch a filesystem in the scheduler.
 */
static struct app_rule *app_resolve(const char *name, unsigned int user)
{
	char path[APP_NAME_MAX + 32];
	struct app_rule *rule;
	struct inode *inode;
	struct file *file, *check;
	size_t size = strlen(name) + 1;
	struct path root;
	int ret;

	snprintf(path, sizeof(path), "/data/user_de/%u/%s", user, name);
	task_lock(&init_task);
	get_fs_root(init_task.fs, &root);
	task_unlock(&init_task);
	file = file_open_root(&root, path, O_PATH | O_DIRECTORY | O_NOFOLLOW, 0);
	if (IS_ERR(file)) {
		path_put(&root);
		return ERR_CAST(file);
	}

	inode = file_inode(file);
	rule = kzalloc(struct_size(rule, name, size), GFP_KERNEL);
	if (!rule) {
		path_put(&root);
		fput(file);
		return ERR_PTR(-ENOMEM);
	}
	memcpy(rule->name, name, size);
	rule->uid = __kuid_val(READ_ONCE(inode->i_uid));
	fsnotify_init_mark(&rule->mark, app_group);
	rule->mark.mask = FS_MOVE_SELF | FS_DELETE_SELF | FS_UNMOUNT | FS_ATTRIB;
	ret = fsnotify_add_inode_mark(&rule->mark, inode, 0);
	if (ret) {
		fsnotify_put_mark(&rule->mark);
		path_put(&root);
		fput(file);
		return ERR_PTR(ret);
	}

	/* Recheck after attaching the watch, including a concurrent rename. */
	check = file_open_root(&root, path, O_PATH | O_DIRECTORY | O_NOFOLLOW, 0);
	path_put(&root);
	if (IS_ERR(check))
		ret = PTR_ERR(check);
	else if (!app_uid(rule->uid) || rule->uid / USER_RANGE != user)
		ret = -EINVAL;
	else if (!path_equal(&file->f_path, &check->f_path) ||
		 __kuid_val(READ_ONCE(inode->i_uid)) != rule->uid || READ_ONCE(rule->stale))
		ret = -ESTALE;
	if (!IS_ERR(check))
		fput(check);
	fput(file);
	if (ret) {
		app_drop(rule);
		return ERR_PTR(ret);
	}
	return rule;
}

static void app_remove(struct app_rule *rule)
{
	hash_del_rcu(&rule->node);
	nr_apps--;
	app_drop(rule);
}

/* fsnotify callbacks can run while holding filesystem locks. */
static void app_prune(struct work_struct *work)
{
	struct app_rule *rule;
	struct hlist_node *tmp;
	unsigned int bkt;

	guard(mutex)(&app_lock);
	hash_for_each_safe(apps, bkt, tmp, rule, node) {
		if (READ_ONCE(rule->stale))
			app_remove(rule);
	}
	if (!nr_apps)
		static_branch_disable(&thermal_apps_enabled);
}

static int app_change(char *name, bool remove)
{
	struct app_rule *rule, *other, *old = NULL;
	unsigned int user = 0, bkt;
	char *sep = strchr(name, ':');

	if (sep) {
		*sep = 0;
		if (!*name || strspn(name, "0123456789") != strlen(name) ||
		    kstrtouint(name, 10, &user) || user > INT_MAX / USER_RANGE)
			return -EINVAL;
		name = sep + 1;
	}
	if (strlen(name) > APP_NAME_MAX || !app_name_valid(name))
		return -EINVAL;

	hash_for_each(apps, bkt, rule, node) {
		if (rule->uid / USER_RANGE == user && !strcmp(rule->name, name)) {
			old = rule;
			break;
		}
	}
	if (remove) {
		if (!old)
			return -ENOENT;
		app_remove(old);
		return 0;
	}
	if (!old && nr_apps == APP_LIMIT)
		return -ENOSPC;
	rule = app_resolve(name, user);
	if (IS_ERR(rule))
		return PTR_ERR(rule);
	/* Multiple packages can share a UID. Never silently replace a sibling. */
	hash_for_each_possible(apps, other, node, rule->uid) {
		if (other != old && other->uid == rule->uid && !READ_ONCE(other->stale)) {
			app_drop(rule);
			return -EEXIST;
		}
	}
	hash_add_rcu(apps, &rule->node, rule->uid);
	nr_apps++;
	if (old)
		app_remove(old);
	return 0;
}

static int app_command(char *cmd)
{
	struct app_rule *rule;
	struct hlist_node *tmp;
	unsigned int bkt;

	if (!strcmp(cmd, "clear")) {
		hash_for_each_safe(apps, bkt, tmp, rule, node)
			app_remove(rule);
		return 0;
	}
	if (*cmd == '-')
		return app_change(cmd + 1, true);
	return app_change(cmd, false);
}

static ssize_t app_write(struct file *file, const char __user *buf, size_t count,
			 loff_t *pos)
{
	char text[APP_NAME_MAX + 32];
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!count || count >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, count))
		return -EFAULT;
	if (memchr(text, 0, count))
		return -EINVAL;
	text[count] = 0;

	guard(mutex)(&app_lock);
	ret = app_command(strim(text));
	if (ret)
		return ret;
	if (nr_apps)
		static_branch_enable(&thermal_apps_enabled);
	else
		static_branch_disable(&thermal_apps_enabled);
	return count;
}

static int app_show(struct seq_file *m, void *v)
{
	struct app_rule *rule;
	unsigned int bkt;

	guard(mutex)(&app_lock);
	hash_for_each(apps, bkt, rule, node) {
		unsigned int user = rule->uid / USER_RANGE;

		if (READ_ONCE(rule->stale))
			continue;
		if (user)
			seq_printf(m, "%u:", user);
		seq_printf(m, "%s\n", rule->name);
	}
	return 0;
}

static int app_open(struct inode *inode, struct file *file)
{
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	/* misc_open() supplies its miscdevice, seq_open() expects NULL. */
	file->private_data = NULL;
	return single_open(file, app_show, NULL);
}

static ssize_t app_read(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	/* Check even when seq_read() still has buffered data from the opener. */
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	return seq_read(file, buf, count, pos);
}

static const struct file_operations app_fops = {
	.open = app_open,
	.read = app_read,
	.write = app_write,
	.llseek = seq_lseek,
	.release = single_release,
};

static struct miscdevice app_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "thermal_apps",
	.fops = &app_fops,
	.mode = 0600,
};

static int __init thermal_apps_init(void)
{
	int ret;

	app_group = fsnotify_alloc_group(&app_notify_ops, FSNOTIFY_GROUP_DUPS);
	if (IS_ERR(app_group))
		return PTR_ERR(app_group);
	ret = misc_register(&app_device);
	if (ret)
		fsnotify_destroy_group(app_group);
	return ret;
}
device_initcall(thermal_apps_init);
