// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020 Oplus. All rights reserved.
 */

#include <linux/sched.h>
#include <linux/sched/task.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/cred.h>
#include <linux/rcupdate.h>
#if IS_ENABLED(CONFIG_OPLUS_FEATURE_SCHED_ASSIST)
#include <linux/oplus_ux.h>
#endif

#include "binder_sched.h"
#include "binder_sysfs.h"

#ifndef ROOT_UID
#define ROOT_UID 0
#endif
#ifndef SYSTEM_UID
#define SYSTEM_UID 1000
#endif

#define OPLUS_BINDER_PROC_DIR	"oplus_binder"

static struct proc_dir_entry *d_oplus_binder;

enum {
	BINDER_OPT_STR_TYPE = 0,
	BINDER_OPT_STR_PID,
	BINDER_OPT_STR_VAL,
	BINDER_OPT_STR_MAX = 3,
};

static ssize_t proc_async_ux_enable_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[8];
	int err, val;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	g_async_ux_enable = val;

	return count;
}

static ssize_t proc_async_ux_enable_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", g_async_ux_enable);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_set_last_async_ux_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[8];
	int err, val;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	g_set_last_async_ux = val;

	return count;
}

static ssize_t proc_set_last_async_ux_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", g_set_last_async_ux);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_set_async_ux_after_pending_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[8];
	int err, val;
	memset(buffer, 0, sizeof(buffer));
	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;
	if (copy_from_user(buffer, buf, count))
		return -EFAULT;
	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;
	g_set_async_ux_after_pending = val;
	return count;
}
static ssize_t proc_set_async_ux_after_pending_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;
	len = snprintf(buffer, sizeof(buffer), "%d\n", g_set_async_ux_after_pending);
	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_async_ux_flag_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[64];
	char *str, *token;
	char opt_str[BINDER_OPT_STR_MAX][8];
	int cnt = 0;
	int pid = 0;
	int ux_flag = 0;
	int err = 0;

	if (unlikely(!g_async_ux_enable)) {
		return count;
	}
	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	str = strstrip(buffer);
	while ((token = strsep(&str, " ")) && *token && (cnt < BINDER_OPT_STR_MAX)) {
		strscpy(opt_str[cnt], token, sizeof(opt_str[cnt]));
		cnt += 1;
	}

	if (cnt != BINDER_OPT_STR_MAX) {
		if (cnt == (BINDER_OPT_STR_MAX - 1) && !strncmp(opt_str[BINDER_OPT_STR_TYPE], "r", 1)) {
			err = kstrtoint(strstrip(opt_str[BINDER_OPT_STR_PID]), 10, &pid);
			if (err)
				return err;

			return count;
		} else {
			return -EFAULT;
		}
	}

	err = kstrtoint(strstrip(opt_str[BINDER_OPT_STR_PID]), 10, &pid);
	if (err)
		return err;

	err = kstrtoint(strstrip(opt_str[BINDER_OPT_STR_VAL]), 10, &ux_flag);
	if (err)
		return err;

	if (!strncmp(opt_str[BINDER_OPT_STR_TYPE], "p", 1)) {
		uid_t uid = current_uid().val;

		if (uid != ROOT_UID && uid != SYSTEM_UID) {
			struct task_struct *t;
			bool same_tgid = false;

			if (pid == CURRENT_TASK_PID) {
				same_tgid = true;
			} else if (pid > 0 && pid <= PID_MAX_DEFAULT) {
				rcu_read_lock();
				t = find_task_by_vpid(pid);
				if (t && t->tgid == current->tgid)
					same_tgid = true;
				rcu_read_unlock();
			}
			if (!same_tgid)
				return -EPERM;
		}
		set_task_async_ux_enable(pid, ux_flag);
	}

	return count;
}

static ssize_t proc_async_ux_flag_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[256];
	size_t len = 0;
	struct task_struct *task = current;

	len = snprintf(buffer, sizeof(buffer), "comm=%s pid=%d tgid=%d enable=%d\n",
		task->comm, task->pid, task->tgid, get_task_async_ux_enable(CURRENT_TASK_PID));

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_binder_all_tasks_async_ux_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[256];
	size_t len = 0;

	get_all_tasks_async_ux_enable();
	len = snprintf(buffer, sizeof(buffer), "pls check dmesg [async_ux_tasks]\n");

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_sched_debug_enable_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[16];
	unsigned long long val = 0;
	int err;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtou64(strstrip(buffer), 10, &val);
	if (err)
		return err;

	if (val)
		g_sched_debug |= val;
	else
		g_sched_debug = val;

	return count;
}

static ssize_t proc_sched_debug_enable_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%lld\n", g_sched_debug);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_unset_ux_match_t_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[8];
	int err, val;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	unset_ux_match_t = val;

	return count;
}

static ssize_t proc_unset_ux_match_t_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", unset_ux_match_t);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_sync_insert_queue_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[16];
	int val = 0;
	int err;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	sync_insert_queue = val;

	return count;
}

static ssize_t proc_sync_insert_queue_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", sync_insert_queue);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_fg_list_enable_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[16];
	int val = 0;
	int err;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	fg_list_dynamic_enable = val;

	return count;
}

static ssize_t proc_fg_list_enable_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", fg_list_dynamic_enable);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_fg_list_async_first_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[16];
	int val = 0;
	int err;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	fg_list_async_first = val;

	return count;
}

static ssize_t proc_fg_list_async_first_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", fg_list_async_first);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static ssize_t proc_get_random_binder_task_write(struct file *file, const char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[8];
	int err, val;

	memset(buffer, 0, sizeof(buffer));

	if (count > sizeof(buffer) - 1)
		count = sizeof(buffer) - 1;

	if (copy_from_user(buffer, buf, count))
		return -EFAULT;

	buffer[count] = '\0';
	err = kstrtoint(strstrip(buffer), 10, &val);
	if (err)
		return err;

	get_random_binder_task = val;

	return count;
}

static ssize_t proc_get_random_binder_task_read(struct file *file, char __user *buf,
		size_t count, loff_t *ppos)
{
	char buffer[20];
	size_t len = 0;

	len = snprintf(buffer, sizeof(buffer), "%d\n", get_random_binder_task);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static const struct proc_ops proc_async_ux_enable_fops = {
	.proc_write		= proc_async_ux_enable_write,
	.proc_read		= proc_async_ux_enable_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_set_last_async_ux_fops = {
	.proc_write		= proc_set_last_async_ux_write,
	.proc_read		= proc_set_last_async_ux_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_set_async_ux_after_pending_fops = {
	.proc_write		= proc_set_async_ux_after_pending_write,
	.proc_read		= proc_set_async_ux_after_pending_read,
	.proc_lseek		= default_llseek,
};
static const struct proc_ops proc_binder_async_ux_flag_fops = {
	.proc_write		= proc_async_ux_flag_write,
	.proc_read		= proc_async_ux_flag_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_binder_all_tasks_ux_sts_fops = {
	.proc_write		= NULL,
	.proc_read		= proc_binder_all_tasks_async_ux_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_binder_sched_debug_enable_fops = {
	.proc_write		= proc_sched_debug_enable_write,
	.proc_read		= proc_sched_debug_enable_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_unset_ux_match_t_fops = {
	.proc_write		= proc_unset_ux_match_t_write,
	.proc_read		= proc_unset_ux_match_t_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_sync_insert_queue_fops = {
	.proc_write		= proc_sync_insert_queue_write,
	.proc_read		= proc_sync_insert_queue_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_fg_list_enable_fops = {
	.proc_write		= proc_fg_list_enable_write,
	.proc_read		= proc_fg_list_enable_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_fg_list_async_first_fops = {
	.proc_write		= proc_fg_list_async_first_write,
	.proc_read		= proc_fg_list_async_first_read,
	.proc_lseek		= default_llseek,
};

static const struct proc_ops proc_get_random_binder_task_fops = {
	.proc_write		= proc_get_random_binder_task_write,
	.proc_read		= proc_get_random_binder_task_read,
	.proc_lseek		= default_llseek,
};

static struct proc_dir_entry *binder_proc_create_sys(const char *name,
		umode_t mode, struct proc_dir_entry *parent,
		const struct proc_ops *ops)
{
	struct proc_dir_entry *ent = proc_create(name, mode, parent, ops);

	if (ent)
		proc_set_user(ent, KUIDT_INIT(ROOT_UID), KGIDT_INIT(SYSTEM_UID));
	return ent;
}

int oplus_binder_sysfs_init(void)
{
	struct proc_dir_entry *proc_node;

	d_oplus_binder = proc_mkdir(OPLUS_BINDER_PROC_DIR, NULL);
	if (!d_oplus_binder) {
		pr_err("failed to create proc dir d_oplus_binder\n");
		goto err_create_d_oplus_binder;
	}

	proc_node = binder_proc_create_sys("async_ux_enable", 0660, d_oplus_binder, &proc_async_ux_enable_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_async_ux_enable_fops\n");
		goto err_create_async_ux_enable;
	}

	proc_node = binder_proc_create_sys("set_last_async_ux", 0660, d_oplus_binder, &proc_set_last_async_ux_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_set_last_async_ux_fops\n");
		goto err_create_set_last_async_ux;
	}
	proc_node = binder_proc_create_sys("set_async_ux_after_pending", 0660, d_oplus_binder, &proc_set_async_ux_after_pending_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_set_async_ux_after_pending_fops\n");
		goto err_create_set_async_ux_after_pending;
	}

	proc_node = proc_create("ux_flag", 0666, d_oplus_binder, &proc_binder_async_ux_flag_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_binder_async_ux_flag_fops\n");
		goto err_create_async_ux_flag;
	}

	proc_node = proc_create("all_tasks_ux_sts", 0400, d_oplus_binder, &proc_binder_all_tasks_ux_sts_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_binder_all_tasks_ux_sts_fops\n");
		goto err_create_all_tasks_ux_sts;
	}

	proc_node = binder_proc_create_sys("sched_debug", 0660, d_oplus_binder, &proc_binder_sched_debug_enable_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_binder_sched_debug_enable_fops\n");
		goto err_create_sched_debug;
	}

	proc_node = binder_proc_create_sys("unset_ux_match_t", 0660, d_oplus_binder, &proc_unset_ux_match_t_fops);
	if (!proc_node) {
		pr_err("failed to create proc node proc_use_t_vendordata_fops\n");
		goto err_create_unset_ux_match_t;
	}

	proc_node = binder_proc_create_sys("sync_insert_queue", 0660, d_oplus_binder, &proc_sync_insert_queue_fops);
	if (!proc_node) {
		pr_err("failed to create proc node sync_insert_queue\n");
		goto err_create_sync_insert_queue;
	}

	proc_node = binder_proc_create_sys("fg_list_enable", 0660, d_oplus_binder, &proc_fg_list_enable_fops);
	if (!proc_node) {
		pr_err("failed to create proc node fg_list_enable\n");
		goto err_create_fg_list_enable;
	}

	proc_node = binder_proc_create_sys("fg_list_async_first", 0660, d_oplus_binder, &proc_fg_list_async_first_fops);
	if (!proc_node) {
		pr_err("failed to create proc node fg_list_async_first\n");
		goto err_create_fg_list_async_first;
	}

	proc_node = binder_proc_create_sys("get_random_binder_task", 0660, d_oplus_binder, &proc_get_random_binder_task_fops);
	if (!proc_node) {
		pr_err("failed to create proc node get_random_binder_task\n");
		goto err_create_get_random_binder_task;
	}

	pr_info("%s success\n", __func__);
	return 0;

err_create_get_random_binder_task:
	remove_proc_entry("fg_list_async_first", d_oplus_binder);
err_create_fg_list_async_first:
	remove_proc_entry("fg_list_enable", d_oplus_binder);
err_create_fg_list_enable:
	remove_proc_entry("sync_insert_queue", d_oplus_binder);
err_create_sync_insert_queue:
	remove_proc_entry("unset_ux_match_t", d_oplus_binder);
err_create_unset_ux_match_t:
	remove_proc_entry("sched_debug", d_oplus_binder);
err_create_sched_debug:
	remove_proc_entry("all_tasks_ux_sts", d_oplus_binder);
err_create_all_tasks_ux_sts:
	remove_proc_entry("ux_flag", d_oplus_binder);
err_create_async_ux_flag:
	remove_proc_entry("set_async_ux_after_pending", d_oplus_binder);
err_create_set_async_ux_after_pending:
	remove_proc_entry("set_last_async_ux", d_oplus_binder);
err_create_set_last_async_ux:
	remove_proc_entry("async_ux_enable", d_oplus_binder);
err_create_async_ux_enable:
	remove_proc_entry(OPLUS_BINDER_PROC_DIR, NULL);
err_create_d_oplus_binder:
	return -ENOENT;
}

void oplus_binder_sysfs_deinit(void)
{
	remove_proc_entry("async_ux_enable", d_oplus_binder);
	remove_proc_entry("set_last_async_ux", d_oplus_binder);
	remove_proc_entry("set_async_ux_after_pending", d_oplus_binder);
	remove_proc_entry("ux_flag", d_oplus_binder);
	remove_proc_entry("all_tasks_ux_sts", d_oplus_binder);
	remove_proc_entry("sched_debug", d_oplus_binder);
	remove_proc_entry("unset_ux_match_t", d_oplus_binder);
	remove_proc_entry("sync_insert_queue", d_oplus_binder);
	remove_proc_entry("fg_list_enable", d_oplus_binder);
	remove_proc_entry("fg_list_async_first", d_oplus_binder);
	remove_proc_entry("get_random_binder_task", d_oplus_binder);
	remove_proc_entry(OPLUS_BINDER_PROC_DIR, NULL);
}
