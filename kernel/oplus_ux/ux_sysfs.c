// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * Procfs and ioctl interface for /proc/oplus_scheduler/sched_assist/.
 */

#define pr_fmt(fmt) "oplus_ux: " fmt

#include <linux/kernel.h>
#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/sched/signal.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/ioctl.h>
#include <linux/compat.h>
#include <linux/mutex.h>
#include <linux/cred.h>
#include <linux/oplus_ux.h>

#include "hmbird_hints.h"

#define OPLUS_SCHEDULER_PROC_DIR	"oplus_scheduler"
#define OPLUS_SCHEDASSIST_PROC_DIR	"sched_assist"

#define MAX_SET				128
#define UX_MAGIC			0x27
#define CMD_UX_READ			_IOR(UX_MAGIC, 0, int[2])
#define CMD_UX_WRITE			_IOW(UX_MAGIC, 1, int[3])

enum {
	OPT_STR_TYPE = 0,
	OPT_STR_PID,
	OPT_STR_VAL,
	OPT_STR_MAX,
};

int global_debug_enabled;
int global_sched_assist_enabled = 1;
int global_sched_assist_scene;
static DEFINE_MUTEX(impt_lock);
static struct pid __rcu *top_app;
static struct pid *audio_app;
static bool top_is_launcher;

static int disable_setting;
static pid_t global_ux_task_pid = -1;
static pid_t global_im_flag_pid = -1;

static struct proc_dir_entry *d_oplus_scheduler;
static struct proc_dir_entry *d_sched_assist;

static inline bool is_kthread_task(struct task_struct *tsk)
{
	return !tsk || (tsk->flags & PF_KTHREAD);
}

static ssize_t proc_debug_enabled_write(struct file *file, const char __user *buf,
					size_t count, loff_t *ppos)
{
	char buffer[8] = {0};
	int err, val;

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	global_debug_enabled = val;
	return count;
}

static ssize_t proc_debug_enabled_read(struct file *file, char __user *buf,
				       size_t count, loff_t *ppos)
{
	char buffer[32];
	int len = scnprintf(buffer, sizeof(buffer), "debug_enabled=%d\n", global_debug_enabled);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_sched_assist_enabled_write(struct file *file, const char __user *buf,
					       size_t count, loff_t *ppos)
{
	char buffer[16] = {0};
	int err, val;

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	WRITE_ONCE(global_sched_assist_enabled, val);
	return count;
}

static ssize_t proc_sched_assist_enabled_read(struct file *file, char __user *buf,
					      size_t count, loff_t *ppos)
{
	char buffer[32];
	int len = scnprintf(buffer, sizeof(buffer), "enabled=%d\n", global_sched_assist_enabled);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_sched_assist_scene_write(struct file *file, const char __user *buf,
					     size_t count, loff_t *ppos)
{
	char buffer[16] = {0};
	int err, val;
	static DEFINE_MUTEX(sa_scene_mutex);

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	mutex_lock(&sa_scene_mutex);
	if (val == SA_SCENE_OPT_CLEAR) {
		global_sched_assist_scene = 0;
	} else if (val & SA_SCENE_OPT_SET) {
		global_sched_assist_scene |= val & (~SA_SCENE_OPT_SET);
	} else if (val & global_sched_assist_scene) {
		global_sched_assist_scene &= ~val;
	}
	mutex_unlock(&sa_scene_mutex);

	return count;
}

static ssize_t proc_sched_assist_scene_read(struct file *file, char __user *buf,
					    size_t count, loff_t *ppos)
{
	char buffer[32];
	int len = scnprintf(buffer, sizeof(buffer), "scene=%d\n", global_sched_assist_scene);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_ux_task_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	char buffer[MAX_SET] = {0};
	char *str, *token;
	char opt_str[OPT_STR_MAX][16] = {"0", "0", "0"};
	int cnt = 0, pid = 0, ux_state = 0, ux_orig = 0, err = 0;
	uid_t uid = task_uid(current).val;

	if (uid != SYSTEM_UID && uid != ROOT_UID && disable_setting)
		return -EFAULT;

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	str = strstrip(buffer);
	while ((token = strsep(&str, " ")) && *token && cnt < OPT_STR_MAX) {
		strscpy(opt_str[cnt], token, sizeof(opt_str[cnt]));
		cnt++;
	}

	if (cnt != OPT_STR_MAX) {
		if (cnt == OPT_STR_MAX - 1 && !strncmp(opt_str[OPT_STR_TYPE], "r", 1)) {
			err = kstrtoint(strstrip(opt_str[OPT_STR_PID]), 10, &pid);
			if (err)
				return err;
			if (pid > 0 && pid <= PID_MAX_DEFAULT)
				global_ux_task_pid = pid;
			return count;
		}
		return -EINVAL;
	}

	err = kstrtoint(strstrip(opt_str[OPT_STR_PID]), 10, &pid);
	if (err)
		return err;

	err = kstrtoint(strstrip(opt_str[OPT_STR_VAL]), 10, &ux_state);
	if (err)
		return err;

	if (!strncmp(opt_str[OPT_STR_TYPE], "p", 1) && ux_state >= 0 &&
	    pid > 0 && pid <= PID_MAX_DEFAULT) {
		struct task_struct *ux_task = NULL;

		rcu_read_lock();
		ux_task = find_task_by_vpid(pid);
		if (ux_task)
			get_task_struct(ux_task);
		rcu_read_unlock();

		if (ux_task) {
			int ux_original;
			bool need_update = true;

			if (im_mali(ux_task->comm)) {
				put_task_struct(ux_task);
				return -EPERM;
			}

			ux_orig = oplus_get_static_ux_state(ux_task);
			ux_original = ux_orig;

			if (ux_state == SA_OPT_CLEAR) {
				if (ux_orig & SA_TYPE_ANIMATOR)
					ux_orig &= SA_TYPE_ANIMATOR;
				else
					ux_orig = 0;
			} else if (ux_state & SA_OPT_SET) {
				if (ux_state & SA_OPT_SET_PRIORITY)
					ux_orig &= ~SCHED_ASSIST_UX_PRIORITY_MASK;
				ux_orig |= ux_state & ~(SA_OPT_SET | SA_OPT_SET_PRIORITY);
			} else if (ux_orig & ux_state) {
				ux_orig &= ~ux_state;
			} else {
				need_update = false;
			}

			if (need_update) {
				bool clearing_swift = (ux_state == SA_OPT_CLEAR) ||
						      (!(ux_state & SA_OPT_SET) &&
						       (ux_state & SA_TYPE_SWIFT));
				if ((ux_original & SA_TYPE_SWIFT) && !clearing_swift)
					ux_orig |= SA_TYPE_SWIFT;
				oplus_set_ux_state_lock(ux_task, ux_orig, -1, true);
			}
			put_task_struct(ux_task);
		}
	}

	return count;
}

static ssize_t proc_ux_task_read(struct file *file, char __user *buf,
				 size_t count, loff_t *ppos)
{
	char buffer[256];
	int len;
	struct task_struct *task = NULL;

	rcu_read_lock();
	if (global_ux_task_pid > 0) {
		task = find_task_by_vpid(global_ux_task_pid);
		if (task)
			get_task_struct(task);
	}
	rcu_read_unlock();

	if (task) {
		struct oplus_task_struct *ots = get_oplus_task_struct(task);

		if (IS_ERR_OR_NULL(ots)) {
			len = scnprintf(buffer, sizeof(buffer), "Ots is null\n");
		} else {
			len = scnprintf(buffer, sizeof(buffer),
				"comm=%s pid=%d tgid=%d ux_state=0x%08x sub_ux=0x%08x ux_prio=%d ux_nice=%d inherit=%llx(bi:%d rw:%d mu:%d fu:%d) im_flag=0x%08lx\n",
				task->comm, task->pid, task->tgid,
				ots->ux_state, ots->sub_ux_state,
				ots->ux_priority, ots->ux_nice,
				oplus_get_inherit_ux(task),
				test_inherit_ux(task, INHERIT_UX_BINDER),
				test_inherit_ux(task, INHERIT_UX_RWSEM),
				test_inherit_ux(task, INHERIT_UX_MUTEX),
				test_inherit_ux(task, INHERIT_UX_FUTEX),
				ots->im_flag);
		}
		put_task_struct(task);
	} else {
		len = scnprintf(buffer, sizeof(buffer), "Task not found\n");
	}

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static long read_task_ux(pid_t pid, pid_t tid, bool from_sys)
{
	long ret = -ESRCH;
	struct task_struct *task;

	rcu_read_lock();
	task = find_task_by_vpid(tid);
	if (task) {
		if (task->tgid == pid) {
			struct oplus_task_struct *ots = get_oplus_task_struct(task);

			if (IS_ERR_OR_NULL(ots)) {
				ret = -EFAULT;
			} else {
				uid_t curr_uid = current_uid().val;
				bool verified;

				if (from_sys) {
					verified = (curr_uid == ROOT_UID || curr_uid == SYSTEM_UID);
				} else {
					curr_uid %= PER_USER_RANGE;
					verified = (current->tgid == task->tgid) &&
						   (curr_uid == SYSTEM_UID ||
						    (curr_uid >= FIRST_APPLICATION_UID &&
						     curr_uid <= LAST_APPLICATION_UID));
				}

				ret = verified ? oplus_get_ux_state(task) : -EPERM;
			}
		} else {
			ret = -EINVAL;
		}
	}
	rcu_read_unlock();

	return ret;
}

static long write_task_ux(pid_t pid, pid_t tid, int ux_value, bool from_sys)
{
	long ret = -ESRCH;
	struct task_struct *ux_task = NULL, *task;
	int ux_orig = 0;

	if ((ux_value & SA_OPT_RESET) && (ux_value & SA_OPT_SET))
		return -EINVAL;

	rcu_read_lock();
	task = find_task_by_vpid(tid);
	if (task) {
		if (task->tgid == pid) {
			struct oplus_task_struct *ots = get_oplus_task_struct(task);

			if (IS_ERR_OR_NULL(ots)) {
				ret = -EFAULT;
			} else {
				uid_t curr_uid = current_uid().val;
				bool verified;

				if (from_sys) {
					verified = (curr_uid == ROOT_UID || curr_uid == SYSTEM_UID);
				} else {
					curr_uid %= PER_USER_RANGE;
					verified = (current->tgid == task->tgid) &&
						   (curr_uid == SYSTEM_UID ||
						    (curr_uid >= FIRST_APPLICATION_UID &&
						     curr_uid <= LAST_APPLICATION_UID));
				}

				if (verified) {
					ux_orig = oplus_get_static_ux_state(task);
					ux_task = task;
					get_task_struct(ux_task);
				} else {
					ret = -EPERM;
				}
			}
		} else {
			ret = -EINVAL;
		}
	}
	rcu_read_unlock();

	if (ux_task) {
		bool need_update = true;
		int ux_state = ux_orig;
		int ux_original = ux_orig;

		if (im_mali(ux_task->comm)) {
			put_task_struct(ux_task);
			return -EPERM;
		}

		if ((ux_value & (SA_OPT_RESET | SA_OPT_SET_PRIORITY)) ==
		    (SA_OPT_RESET | SA_OPT_SET_PRIORITY)) {
			ux_state = ux_value & (SCHED_ASSIST_UX_PRIORITY_MASK | SCHED_ASSIST_UX_MASK);
		} else if (ux_value & SA_OPT_RESET) {
			ux_orig &= SCHED_ASSIST_UX_PRIORITY_MASK;
			ux_state = (ux_value & SCHED_ASSIST_UX_MASK) | ux_orig;
		} else if ((ux_value & (SA_OPT_SET | SA_OPT_SET_PRIORITY)) ==
			   (SA_OPT_SET | SA_OPT_SET_PRIORITY)) {
			if ((ux_value & SCHED_ASSIST_UX_MASK) == SA_OPT_CLEAR) {
				ux_state = ux_value & SCHED_ASSIST_UX_PRIORITY_MASK;
			} else {
				ux_state = ux_value & (SCHED_ASSIST_UX_PRIORITY_MASK | SCHED_ASSIST_UX_MASK);
				ux_orig &= SCHED_ASSIST_UX_MASK;
				ux_state |= ux_orig;
			}
		} else if (ux_value & SA_OPT_SET) {
			if ((ux_value & SCHED_ASSIST_UX_MASK) == SA_OPT_CLEAR) {
				ux_state = ux_orig & SCHED_ASSIST_UX_PRIORITY_MASK;
			} else {
				ux_state = ux_value & SCHED_ASSIST_UX_MASK;
				ux_orig &= (SCHED_ASSIST_UX_PRIORITY_MASK | SCHED_ASSIST_UX_MASK);
				ux_state |= ux_orig;
			}
		} else if (ux_value & SA_OPT_SET_PRIORITY) {
			if (ux_orig & SCHED_ASSIST_UX_MASK) {
				ux_state = (ux_value & SCHED_ASSIST_UX_PRIORITY_MASK) |
					   (ux_orig & SCHED_ASSIST_UX_MASK);
			} else {
				need_update = false;
			}
		} else {
			if ((ux_value & SCHED_ASSIST_UX_MASK) == SA_OPT_CLEAR) {
				ux_state = ux_orig & SCHED_ASSIST_UX_PRIORITY_MASK;
			} else {
				ux_value = ~(ux_value & SCHED_ASSIST_UX_MASK);
				ux_state = ux_orig & (SCHED_ASSIST_UX_PRIORITY_MASK | ux_value);
			}
		}

		if (need_update) {
			bool clearing_swift =
				(ux_value & SA_OPT_RESET) ||
				((ux_value & SA_OPT_SET) &&
				 ((ux_value & SCHED_ASSIST_UX_MASK) == SA_OPT_CLEAR)) ||
				(!(ux_value & (SA_OPT_SET | SA_OPT_SET_PRIORITY | SA_OPT_RESET)) &&
				 (((ux_value & SCHED_ASSIST_UX_MASK) == SA_OPT_CLEAR) ||
				  (ux_value & SA_TYPE_SWIFT)));
			if ((ux_original & SA_TYPE_SWIFT) && !clearing_swift)
				ux_state |= SA_TYPE_SWIFT;
			oplus_set_ux_state_lock(ux_task, ux_state, -1, true);
		}

		put_task_struct(ux_task);
		ret = ux_state;
	}

	return ret;
}

static long do_ux_task_ioctl(unsigned int cmd, unsigned long arg, bool from_sys)
{
	void __user *uarg = (void __user *)arg;

	if (cmd == CMD_UX_READ) {
		int param[2];

		if (copy_from_user(param, uarg, sizeof(param)))
			return -EFAULT;
		return read_task_ux(param[0], param[1], from_sys);
	} else if (cmd == CMD_UX_WRITE) {
		int param[3];

		if (copy_from_user(param, uarg, sizeof(param)))
			return -EFAULT;
		return write_task_ux(param[0], param[1], param[2], from_sys);
	}

	return -EINVAL;
}

static long proc_ux_task_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return do_ux_task_ioctl(cmd, arg, true);
}

static long proc_ux_task_app_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return do_ux_task_ioctl(cmd, arg, false);
}

#ifdef CONFIG_COMPAT
static long proc_ux_task_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return do_ux_task_ioctl(cmd, (unsigned long)compat_ptr(arg), true);
}

static long proc_ux_task_app_compat_ioctl(struct file *file, unsigned int cmd, unsigned long arg)
{
	return do_ux_task_ioctl(cmd, (unsigned long)compat_ptr(arg), false);
}
#endif

static ssize_t do_im_flag_write(const char __user *buf, size_t count, bool app_only)
{
	char buffer[MAX_SET] = {0};
	char *str, *token;
	char opt_str[OPT_STR_MAX][16] = {"0", "0", "0"};
	int cnt = 0, pid = 0, im_flag = 0, err = 0;
	static DEFINE_MUTEX(sa_im_mutex);

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	str = strstrip(buffer);
	while ((token = strsep(&str, " ")) && *token && cnt < OPT_STR_MAX) {
		strscpy(opt_str[cnt], token, sizeof(opt_str[cnt]));
		cnt++;
	}

	if (cnt != OPT_STR_MAX) {
		if (cnt == OPT_STR_MAX - 1 && !strncmp(opt_str[OPT_STR_TYPE], "r", 1)) {
			err = kstrtoint(strstrip(opt_str[OPT_STR_PID]), 10, &pid);
			if (err)
				return err;
			if (pid > 0 && pid <= PID_MAX_DEFAULT) {
				if (app_only) {
					struct task_struct *t;
					bool same_tgid = false;

					rcu_read_lock();
					t = find_task_by_vpid(pid);
					if (t && t->tgid == current->tgid)
						same_tgid = true;
					rcu_read_unlock();
					if (!same_tgid)
						return -EPERM;
				}
				global_im_flag_pid = pid;
			}
			return count;
		}
		return -EINVAL;
	}

	err = kstrtoint(strstrip(opt_str[OPT_STR_PID]), 10, &pid);
	if (err)
		return err;

	err = kstrtoint(strstrip(opt_str[OPT_STR_VAL]), 10, &im_flag);
	if (err)
		return err;

	mutex_lock(&sa_im_mutex);
	if (!strncmp(opt_str[OPT_STR_TYPE], "p", 1) && pid > 0 && pid <= PID_MAX_DEFAULT) {
		struct task_struct *task = NULL;

		rcu_read_lock();
		task = find_task_by_vpid(pid);
		if (task && !is_kthread_task(task))
			get_task_struct(task);
		else
			task = NULL;
		rcu_read_unlock();

		if (task) {
			if (!app_only || task->tgid == current->tgid)
				set_im_flag_with_bit(im_flag, task);
			put_task_struct(task);
		}
	}
	mutex_unlock(&sa_im_mutex);

	return count;
}

static ssize_t proc_im_flag_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	return do_im_flag_write(buf, count, false);
}

static ssize_t proc_im_flag_app_write(struct file *file, const char __user *buf,
				      size_t count, loff_t *ppos)
{
	return do_im_flag_write(buf, count, true);
}

static ssize_t do_im_flag_read(char __user *buf, size_t count, loff_t *ppos, bool app_only)
{
	char buffer[256];
	int len;
	struct task_struct *task = NULL;

	rcu_read_lock();
	if (global_im_flag_pid > 0) {
		task = find_task_by_vpid(global_im_flag_pid);
		if (task && (!app_only || task->tgid == current->tgid))
			get_task_struct(task);
		else
			task = NULL;
	}
	rcu_read_unlock();

	if (task) {
		len = scnprintf(buffer, sizeof(buffer),
				"comm=%s pid=%d tgid=%d im_flag=0x%08lx\n",
				task->comm, task->pid, task->tgid, oplus_get_im_flag(task));
		put_task_struct(task);
	} else {
		len = scnprintf(buffer, sizeof(buffer), "Can not find task\n");
	}

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_im_flag_read(struct file *file, char __user *buf,
				 size_t count, loff_t *ppos)
{
	return do_im_flag_read(buf, count, ppos, false);
}

static ssize_t proc_im_flag_app_read(struct file *file, char __user *buf,
				     size_t count, loff_t *ppos)
{
	return do_im_flag_read(buf, count, ppos, true);
}

bool oplus_saved_top_task(struct task_struct *p)
{
	struct pid *top;

	/* Only compare identities. A task holds its TGID throughout its life. */
	top = rcu_access_pointer(top_app);
	return top && top == task_tgid(p);
}

static ssize_t proc_sched_impt_task_write(struct file *file, const char __user *buf,
					  size_t count, loff_t *ppos)
{
	struct pid *target = NULL, *old;
	char text[32], *name, *value;
	bool audio, launcher;
	int tgid;

	if (!count || count >= sizeof(text))
		return -EINVAL;
	if (copy_from_user(text, buf, count))
		return -EFAULT;
	if (memchr(text, '\0', count))
		return -EINVAL;
	text[count] = '\0';
	value = strim(text);
	name = strsep(&value, " \t");
	if (!value || kstrtoint(skip_spaces(value), 10, &tgid) ||
	    tgid < 0 || tgid >= PID_MAX_LIMIT)
		return -EINVAL;

	audio = !strcmp(name, "au");
	launcher = !strcmp(name, "fgLauncher");
	if (!audio && !launcher && strcmp(name, "fg"))
		return -EINVAL;

	if (tgid) {
		struct task_struct *p;

		guard(rcu)();
		p = find_task_by_vpid(tgid);
		if (!p || !pid_alive(p))
			return -ESRCH;
		if (!thread_group_leader(p) || (p->flags & PF_KTHREAD))
			return -EINVAL;
		target = get_pid(task_tgid(p));
	}

	guard(mutex)(&impt_lock);
	if (audio) {
		old = audio_app;
		audio_app = target;
	} else {
		old = rcu_replace_pointer(top_app, target, lockdep_is_held(&impt_lock));
		top_is_launcher = launcher && target;
	}
	put_pid(old);
	return count;
}

static pid_t active_tgid(struct pid *pid)
{
	guard(rcu)();
	return pid_task(pid, PIDTYPE_TGID) ? pid_vnr(pid) : 0;
}

static ssize_t proc_sched_impt_task_read(struct file *file, char __user *buf,
					 size_t count, loff_t *ppos)
{
	char buffer[64];
	pid_t top;
	int len;

	mutex_lock(&impt_lock);
	top = active_tgid(rcu_dereference_protected(top_app, lockdep_is_held(&impt_lock)));
	len = scnprintf(buffer, sizeof(buffer), "top(%d %u) au(%d)\n",
			top, top && top_is_launcher, active_tgid(audio_app));
	mutex_unlock(&impt_lock);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_disable_setting_write(struct file *file, const char __user *buf,
					  size_t count, loff_t *ppos)
{
	char buffer[8] = {0};
	int err, val;

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	disable_setting = val;
	return count;
}

static ssize_t proc_disable_setting_read(struct file *file, char __user *buf,
					 size_t count, loff_t *ppos)
{
	char buffer[16];
	int len = scnprintf(buffer, sizeof(buffer), "%d\n", disable_setting);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static const struct proc_ops proc_debug_enabled_fops = {
	.proc_write = proc_debug_enabled_write,
	.proc_read  = proc_debug_enabled_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_sched_assist_enabled_fops = {
	.proc_write = proc_sched_assist_enabled_write,
	.proc_read  = proc_sched_assist_enabled_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_sched_assist_scene_fops = {
	.proc_write = proc_sched_assist_scene_write,
	.proc_read  = proc_sched_assist_scene_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_ux_task_fops = {
	.proc_write        = proc_ux_task_write,
	.proc_read         = proc_ux_task_read,
	.proc_ioctl        = proc_ux_task_ioctl,
#ifdef CONFIG_COMPAT
	.proc_compat_ioctl = proc_ux_task_compat_ioctl,
#endif
	.proc_lseek        = default_llseek,
};

static const struct proc_ops proc_ux_task_app_fops = {
	.proc_ioctl        = proc_ux_task_app_ioctl,
#ifdef CONFIG_COMPAT
	.proc_compat_ioctl = proc_ux_task_app_compat_ioctl,
#endif
	.proc_lseek        = default_llseek,
};

static const struct proc_ops proc_im_flag_fops = {
	.proc_write = proc_im_flag_write,
	.proc_read  = proc_im_flag_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_im_flag_app_fops = {
	.proc_write = proc_im_flag_app_write,
	.proc_read  = proc_im_flag_app_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_sched_impt_task_fops = {
	.proc_write = proc_sched_impt_task_write,
	.proc_read  = proc_sched_impt_task_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_disable_setting_fops = {
	.proc_write = proc_disable_setting_write,
	.proc_read  = proc_disable_setting_read,
	.proc_lseek = default_llseek,
};

static void oplus_ux_proc_create_sys(const char *name, umode_t mode,
				     struct proc_dir_entry *parent,
				     const struct proc_ops *ops)
{
	struct proc_dir_entry *ent = proc_create(name, mode, parent, ops);

	if (ent)
		proc_set_user(ent, KUIDT_INIT(ROOT_UID), KGIDT_INIT(SYSTEM_UID));
}

int __init oplus_ux_sysfs_init(void)
{
	d_oplus_scheduler = proc_mkdir(OPLUS_SCHEDULER_PROC_DIR, NULL);
	if (!d_oplus_scheduler) {
		pr_err("failed to create /proc/%s\n", OPLUS_SCHEDULER_PROC_DIR);
		return -ENOMEM;
	}

	d_sched_assist = proc_mkdir(OPLUS_SCHEDASSIST_PROC_DIR, d_oplus_scheduler);
	if (!d_sched_assist) {
		pr_err("failed to create /proc/%s/%s\n",
		       OPLUS_SCHEDULER_PROC_DIR, OPLUS_SCHEDASSIST_PROC_DIR);
		remove_proc_entry(OPLUS_SCHEDULER_PROC_DIR, NULL);
		return -ENOMEM;
	}

	oplus_ux_proc_create_sys("debug_enabled", 0660, d_sched_assist, &proc_debug_enabled_fops);
	oplus_ux_proc_create_sys("sched_assist_enabled", 0660, d_sched_assist, &proc_sched_assist_enabled_fops);
	oplus_ux_proc_create_sys("sched_assist_scene", 0660, d_sched_assist, &proc_sched_assist_scene_fops);
	oplus_ux_proc_create_sys("ux_task", 0660, d_sched_assist, &proc_ux_task_fops);
	proc_create("ux_task_app", 0666, d_sched_assist, &proc_ux_task_app_fops);
	oplus_ux_proc_create_sys("im_flag", 0660, d_sched_assist, &proc_im_flag_fops);
	proc_create("im_flag_app", 0666, d_sched_assist, &proc_im_flag_app_fops);
	oplus_ux_proc_create_sys("sched_impt_task", 0660, d_sched_assist, &proc_sched_impt_task_fops);
	oplus_ux_proc_create_sys("disable_setting", 0660, d_sched_assist, &proc_disable_setting_fops);

	return oplus_hmbird_hints_init(d_sched_assist);
}

void oplus_ux_sysfs_deinit(void)
{
	if (d_sched_assist) {
		remove_proc_subtree(OPLUS_SCHEDASSIST_PROC_DIR, d_oplus_scheduler);
		d_sched_assist = NULL;
	}
	if (d_oplus_scheduler) {
		remove_proc_entry(OPLUS_SCHEDULER_PROC_DIR, NULL);
		d_oplus_scheduler = NULL;
	}
}
