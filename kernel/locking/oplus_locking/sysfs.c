// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/uaccess.h>
#include "locking_main.h"

#define OPLUS_LOCKING_PROC_DIR	"oplus_locking"

int oplus_locking_thread_info_ctrl;
static struct proc_dir_entry *d_oplus_locking;

static ssize_t thread_ctrl_write(struct file *file, const char __user *buf,
				 size_t count, loff_t *ppos)
{
	char kbuf[8] = {0};
	int err, onoff;

	if (count == 0 || count >= sizeof(kbuf))
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;

	err = kstrtoint(strstrip(kbuf), 0, &onoff);
	if (err < 0)
		return err;

	oplus_locking_thread_info_ctrl = !!onoff;
	return count;
}

static int thread_ctrl_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", oplus_locking_thread_info_ctrl);
	return 0;
}

static int thread_ctrl_open(struct inode *inode, struct file *file)
{
	return single_open(file, thread_ctrl_show, NULL);
}

static const struct proc_ops thread_ctrl_ops = {
	.proc_open    = thread_ctrl_open,
	.proc_write   = thread_ctrl_write,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

void lk_sysfs_init(void)
{
	d_oplus_locking = proc_mkdir(OPLUS_LOCKING_PROC_DIR, NULL);
	if (d_oplus_locking)
		proc_create("thread_info_ctrl", 0666, d_oplus_locking, &thread_ctrl_ops);
}

void lk_sysfs_exit(void)
{
	if (d_oplus_locking) {
		remove_proc_entry("thread_info_ctrl", d_oplus_locking);
		remove_proc_entry(OPLUS_LOCKING_PROC_DIR, NULL);
		d_oplus_locking = NULL;
	}
}
