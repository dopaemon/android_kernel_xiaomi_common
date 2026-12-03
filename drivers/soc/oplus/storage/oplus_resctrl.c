// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2023-2026 Oplus. All rights reserved.
 */

#include <linux/fs.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/slab.h>
#include <linux/string.h>

#include "oplus_resctrl.h"

#define OPLUS_RESCTRL_PROC  "oplus_resctrl"
#define RESCTRL_BUFSIZE_MAX 4096
#define RESCTRL_CONFIG_MAX  64

static ssize_t iocost_latest_bps_read(struct file *filp, char __user *buff,
				      size_t count, loff_t *off)
{
	char page[48];
	int len = ioc_latest_bps_read(page, sizeof(page));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_max_bps_read(struct file *filp, char __user *buff,
				   size_t count, loff_t *off)
{
	char page[48];
	int len = ioc_max_bps_read(page, sizeof(page));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_avg_bps_read(struct file *filp, char __user *buff,
				   size_t count, loff_t *off)
{
	char page[48];
	int len = ioc_avg_bps_read(page, sizeof(page));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_xsecs_max_bps_read(struct file *filp, char __user *buff,
					 size_t count, loff_t *off)
{
	char page[48];
	int len = ioc_xsecs_max_bps_read(page, sizeof(page));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_xsecs_avg_bps_read(struct file *filp, char __user *buff,
					 size_t count, loff_t *off)
{
	char page[48];
	int len = ioc_xsecs_avg_bps_read(page, sizeof(page));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_ppm_read(struct file *filp, char __user *buff,
			       size_t count, loff_t *off)
{
	char page[32];
	int len = scnprintf(page, sizeof(page), "%d\n", ioc_iop_read());

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_ppm_write(struct file *filp, const char __user *buff,
				size_t count, loff_t *off)
{
	char str[RESCTRL_CONFIG_MAX] = { 0 };
	u32 new_start;
	int ret;

	if (count == 0 || count >= sizeof(str))
		return -EINVAL;
	if (copy_from_user(str, buff, count))
		return -EFAULT;

	ret = kstrtouint(strim(str), 10, &new_start);
	if (ret)
		return ret;

	if (new_start == READ_ONCE(iocost_config.ppm_start))
		return count;

	WRITE_ONCE(iocost_config.ppm_start, new_start);
	if (new_start)
		mod_timer(&iocost_config.timer, jiffies + HZ);
	else
		del_timer_sync(&iocost_config.timer);

	return count;
}

static ssize_t iocost_xsec_value_read(struct file *filp, char __user *buff,
				      size_t count, loff_t *off)
{
	char page[32];
	int len = scnprintf(page, sizeof(page), "%u\n",
			    READ_ONCE(iocost_config.ioc_loop_xsecs));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_xsec_value_write(struct file *filp, const char __user *buff,
				       size_t count, loff_t *off)
{
	char str[RESCTRL_CONFIG_MAX] = { 0 };
	u32 val;
	int ret;

	if (count == 0 || count >= sizeof(str))
		return -EINVAL;
	if (copy_from_user(str, buff, count))
		return -EFAULT;

	ret = kstrtouint(strim(str), 10, &val);
	if (ret || val == 0)
		return -EINVAL;

	WRITE_ONCE(iocost_config.ioc_loop_xsecs, val);
	return count;
}

static ssize_t iocost_feature_enable_read(struct file *filp, char __user *buff,
					  size_t count, loff_t *off)
{
	char page[16];
	int len = scnprintf(page, sizeof(page), "%d\n",
			    READ_ONCE(iocost_config.feature_enable));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t iocost_feature_enable_write(struct file *filp, const char __user *buff,
					   size_t count, loff_t *off)
{
	char str[RESCTRL_CONFIG_MAX] = { 0 };
	u32 new_start;
	int ret;

	if (count == 0 || count >= sizeof(str))
		return -EINVAL;
	if (copy_from_user(str, buff, count))
		return -EFAULT;

	ret = kstrtouint(strim(str), 10, &new_start);
	if (ret)
		return ret;

	WRITE_ONCE(iocost_config.feature_enable, !!new_start);
	if (new_start && READ_ONCE(iocost_config.ppm_start))
		mod_timer(&iocost_config.timer, jiffies + HZ);

	return count;
}

static ssize_t io_debug_enable_read(struct file *filp, char __user *buff,
				    size_t count, loff_t *off)
{
	char page[16];
	int len = scnprintf(page, sizeof(page), "%d\n",
			    READ_ONCE(iocost_config.debug_enable));

	return simple_read_from_buffer(buff, count, off, page, len);
}

static ssize_t ioc_debug_enable_write(struct file *filp, const char __user *buff,
				      size_t count, loff_t *off)
{
	char str[RESCTRL_CONFIG_MAX] = { 0 };
	u32 val;
	int ret;

	if (count == 0 || count >= sizeof(str))
		return -EINVAL;
	if (copy_from_user(str, buff, count))
		return -EFAULT;

	ret = kstrtouint(strim(str), 10, &val);
	if (ret)
		return ret;

	WRITE_ONCE(iocost_config.debug_enable, !!val);
	return count;
}

static ssize_t ioc_dist_read(int rw, char __user *buff, size_t count, loff_t *off)
{
	static const char * const time_str[IOC_DIST_TIMESTAT] = {
		"1us",      "2us",      "4us",
		"8us",      "16us",     "32us",
		"64us",     "128us",    "256us",
		"512us",    "1024us",   "2048us",
		"4096us",   "8192us",   "16384us",
		"32768us",  "65536us",  "131072us",
		"262144us", "524288us", "other"
	};
	char *page;
	int len = 0, i, j;
	ssize_t ret;

	page = kzalloc(RESCTRL_BUFSIZE_MAX, GFP_KERNEL);
	if (!page)
		return -ENOMEM;

	len += scnprintf(page + len, RESCTRL_BUFSIZE_MAX - len,
			 "%-10s%-10s%-10s%-10s%-10s%-10s%-10s%-10s%-10s%-10s%-10s\n",
			 "latency", "1", "2", "4", "8", "16", "32", "64", "128",
			 "256", "other");

	for (i = 0; i < IOC_DIST_TIMESTAT; i++) {
		u64 request[IOC_DIST_SEGMENTS] = { 0 };

		ioc_dist_get_stat(rw, request, i);
		len += scnprintf(page + len, RESCTRL_BUFSIZE_MAX - len,
				 "%-10s", time_str[i]);
		for (j = 0; j < IOC_DIST_SEGMENTS; j++)
			len += scnprintf(page + len, RESCTRL_BUFSIZE_MAX - len,
					 "%-10llu", request[j]);
		len += scnprintf(page + len, RESCTRL_BUFSIZE_MAX - len, "\n");
	}

	ret = simple_read_from_buffer(buff, count, off, page, len);
	kfree(page);
	return ret;
}

static ssize_t ioc_dist_read_read(struct file *filp, char __user *buff,
				  size_t count, loff_t *off)
{
	return ioc_dist_read(RESCTRL_READ, buff, count, off);
}

static ssize_t ioc_dist_write_read(struct file *filp, char __user *buff,
				   size_t count, loff_t *off)
{
	return ioc_dist_read(RESCTRL_WRITE, buff, count, off);
}

static void ioc_parse_config(const char *key, char *value)
{
	u32 v;

	value = strim(value);
	if (strcmp(key, "read_lat") == 0) {
		if (!kstrtouint(value, 10, &v))
			WRITE_ONCE(iocost_config.read_lat, v);
	} else if (strcmp(key, "write_lat") == 0) {
		if (!kstrtouint(value, 10, &v))
			WRITE_ONCE(iocost_config.write_lat, v);
	} else if (strcmp(key, "part_name") == 0) {
		if (strlen(value) > 0 && strlen(value) < sizeof(iocost_config.part_name)) {
			strscpy(iocost_config.part_name, value, sizeof(iocost_config.part_name));
			WRITE_ONCE(iocost_config.part, NULL);
		}
	}
}

static ssize_t ioc_dist_write(struct file *filp, const char __user *buff,
			      size_t count, loff_t *off)
{
	char str[RESCTRL_CONFIG_MAX] = { 0 };
	char *sptr, *split, *key;

	if (count == 0 || count >= sizeof(str))
		return -EINVAL;
	if (copy_from_user(str, buff, count))
		return -EFAULT;

	sptr = strim(str);
	while ((split = strsep(&sptr, " ")) != NULL) {
		key = strsep(&split, "=");
		if (key && split)
			ioc_parse_config(key, split);
	}

	ioc_dist_clear_stat();
	return count;
}

static const struct proc_ops proc_ioc_debug_enable_fops = {
	.proc_read  = io_debug_enable_read,
	.proc_write = ioc_debug_enable_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_feature_enable_fops = {
	.proc_read  = iocost_feature_enable_read,
	.proc_write = iocost_feature_enable_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_xsec_value_fops = {
	.proc_read  = iocost_xsec_value_read,
	.proc_write = iocost_xsec_value_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_latest_bps_fops = {
	.proc_read  = iocost_latest_bps_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_max_bps_fops = {
	.proc_read  = iocost_max_bps_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_avg_bps_fops = {
	.proc_read  = iocost_avg_bps_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_xsecs_max_bps_fops = {
	.proc_read  = iocost_xsecs_max_bps_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_user_xsecs_avg_bps_fops = {
	.proc_read  = iocost_xsecs_avg_bps_read,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_iocost_ppm_fops = {
	.proc_read  = iocost_ppm_read,
	.proc_write = iocost_ppm_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_ioc_dist_read_fops = {
	.proc_read  = ioc_dist_read_read,
	.proc_write = ioc_dist_write,
	.proc_lseek = default_llseek,
};

static const struct proc_ops proc_ioc_dist_write_fops = {
	.proc_read  = ioc_dist_write_read,
	.proc_write = ioc_dist_write,
	.proc_lseek = default_llseek,
};

static int __init oplus_resctrl_init(void)
{
	struct proc_dir_entry *pentry_dir;

	memset(&iocost_config, 0, sizeof(iocost_config));
	strscpy(iocost_config.part_name, "userdata", sizeof(iocost_config.part_name));

	iocost_config.ioc_dist_stat = alloc_percpu(struct ioc_dist_stat);
	if (!iocost_config.ioc_dist_stat)
		return -ENOMEM;

	pentry_dir = proc_mkdir(OPLUS_RESCTRL_PROC, NULL);
	if (!pentry_dir) {
		free_percpu(iocost_config.ioc_dist_stat);
		return -ENOMEM;
	}

	proc_create("ioc_debug_enable", 0664, pentry_dir, &proc_ioc_debug_enable_fops);
	proc_create("iocost_user_feature_enable", 0664, pentry_dir, &proc_user_feature_enable_fops);
	proc_create("iocost_user_xsec_value", 0664, pentry_dir, &proc_user_xsec_value_fops);
	proc_create("iocost_user_latest_bps", 0444, pentry_dir, &proc_user_latest_bps_fops);
	proc_create("iocost_user_max_bps", 0444, pentry_dir, &proc_user_max_bps_fops);
	proc_create("iocost_user_avg_bps", 0444, pentry_dir, &proc_user_avg_bps_fops);
	proc_create("iocost_user_60secs_max_bps", 0444, pentry_dir, &proc_user_xsecs_max_bps_fops);
	proc_create("iocost_user_60secs_avg_bps", 0444, pentry_dir, &proc_user_xsecs_avg_bps_fops);
	proc_create("iocost_ppm", 0664, pentry_dir, &proc_iocost_ppm_fops);
	proc_create("ioc_dist_read", 0664, pentry_dir, &proc_ioc_dist_read_fops);
	proc_create("ioc_dist_write", 0664, pentry_dir, &proc_ioc_dist_write_fops);

	timer_setup(&iocost_config.timer, ioc_timer_fn, TIMER_DEFERRABLE);
	iocost_config.ppm_start = 1;
	iocost_config.xsec_cnt = 0;
	iocost_config.ioc_loop_xsecs = IOC_LOOP_XSECS_WINDOW;
	iocost_config.feature_enable = true;
	iocost_config.module_init = true;
	iocost_config.debug_enable = false;

	ioc_register_tracepoint_probes();
	mod_timer(&iocost_config.timer, jiffies + HZ);

	pr_info("oplus_resctrl: initialized (default part=%s)\n", iocost_config.part_name);
	return 0;
}
late_initcall(oplus_resctrl_init);
