// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2023-2025 Oplus. All rights reserved.
 * kswapd_opt: reduces kswapd and direct-reclaim overhead for high-order
 * allocations and exposes /proc/oplus_mem/{alloc_adjust_ctrl,kswapd_load_stat,
 * kswapd_debug,costly_alloc_mask_reclaim,mask_kswapd_reclaim,kswapd_nice}.
 */

#define pr_fmt(fmt) "kswapd_opt: " fmt

#include <linux/types.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/seq_file.h>
#include <linux/proc_fs.h>
#include <linux/jump_label.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/string.h>
#include <linux/uaccess.h>
#include <trace/hooks/iommu.h>
#include <trace/hooks/mm.h>
#include <trace/hooks/vmscan.h>
#include <trace/events/vmscan.h>
#include "oplus_mem_proc.h"

#define KBUF_LEN			16
#define NS_PER_MS			1000000ULL
#define ALLOC_MASK_KSWAPD_RECLAIM_ORDER	3
#define KSWAPD_COMM			"kswapd0"

static bool is_digit_str(const char *str)
{
	return *str && strspn(str, "+-0123456789") == strlen(str);
}

static int parse_proc_int(const char __user *buf, size_t count, int *out_val)
{
	char kbuf[KBUF_LEN] = {0};
	char *str;

	if (count == 0 || count > KBUF_LEN - 1)
		return -EINVAL;

	if (copy_from_user(kbuf, buf, count))
		return -EFAULT;

	str = strstrip(kbuf);
	if (!str || !is_digit_str(str))
		return -EINVAL;

	return kstrtoint(str, 0, out_val);
}

/* 1. High-order alloc_adjust_flags */
static DEFINE_STATIC_KEY_TRUE(alloc_adjust_enable);
static bool g_alloc_adjust_enabled = true;
static struct proc_dir_entry *alloc_adjust_ctrl_entry;

static int alloc_adjust_ctrl_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", g_alloc_adjust_enabled ? 1 : 0);
	return 0;
}

static int alloc_adjust_ctrl_open(struct inode *inode, struct file *file)
{
	return single_open(file, alloc_adjust_ctrl_show, NULL);
}

static ssize_t alloc_adjust_ctrl_write(struct file *file, const char __user *buf,
				       size_t count, loff_t *ppos)
{
	int val;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	g_alloc_adjust_enabled = !!val;
	if (g_alloc_adjust_enabled)
		static_branch_enable(&alloc_adjust_enable);
	else
		static_branch_disable(&alloc_adjust_enable);

	return count;
}

static const struct proc_ops proc_alloc_adjust_ctrl_ops = {
	.proc_open    = alloc_adjust_ctrl_open,
	.proc_read    = seq_read,
	.proc_write   = alloc_adjust_ctrl_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static void alloc_adjust_flags(void *data, unsigned int order, gfp_t *flags)
{
	if (!static_branch_likely(&alloc_adjust_enable))
		return;

	if (order > PAGE_ALLOC_COSTLY_ORDER)
		*flags &= ~__GFP_RECLAIM;
}

static void kvmalloc_adjust_flags(void *data, unsigned int order, gfp_t *flags)
{
	if (!static_branch_likely(&alloc_adjust_enable))
		return;

	if (order > PAGE_ALLOC_COSTLY_ORDER)
		*flags &= ~__GFP_RECLAIM;
}

/* 2. Slowpath order statistics (/proc/oplus_mem/kswapd_debug) */
static DEFINE_STATIC_KEY_FALSE(kswapd_debug);
static bool g_kswapd_debug;
static atomic64_t alloc_stats[MAX_ORDER + 1];
static struct proc_dir_entry *kswapd_debug_entry;

static int kswapd_debug_show(struct seq_file *m, void *v)
{
	int i;

	if (g_kswapd_debug) {
		seq_puts(m, "order\t count\n");
		for (i = 0; i <= MAX_ORDER; i++)
			seq_printf(m, "%d\t %lld\n", i, atomic64_read(&alloc_stats[i]));
	} else {
		seq_puts(m, "0\n");
	}

	return 0;
}

static int kswapd_debug_open(struct inode *inode, struct file *file)
{
	return single_open(file, kswapd_debug_show, NULL);
}

static ssize_t kswapd_debug_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	int val;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	g_kswapd_debug = !!val;
	if (g_kswapd_debug)
		static_branch_enable(&kswapd_debug);
	else
		static_branch_disable(&kswapd_debug);

	return count;
}

static const struct proc_ops proc_kswapd_debug_ops = {
	.proc_open    = kswapd_debug_open,
	.proc_read    = seq_read,
	.proc_write   = kswapd_debug_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static void alloc_order_stat(void *data, gfp_t gfp_mask, unsigned int order,
			     unsigned long delta)
{
	if (!static_branch_unlikely(&kswapd_debug))
		return;

	if (!(gfp_mask & __GFP_KSWAPD_RECLAIM) || order > MAX_ORDER)
		return;

	atomic64_inc(&alloc_stats[order]);
}

/* 3. kswapd load statistics (/proc/oplus_mem/kswapd_load_stat) */
static u64 kswapd_start_time[MAX_ORDER + 1];
static u64 kswapd_runtime_sum[MAX_ORDER + 1];
static bool g_kswapd_load_stat_enabled;
static DEFINE_STATIC_KEY_FALSE(kswapd_load_stat_enable);
static struct proc_dir_entry *kswapd_load_stat_entry;

static void kswapd_load_stat_start(void *data, int nid, int zid, int order)
{
	if (!static_branch_unlikely(&kswapd_load_stat_enable))
		return;

	if (order < 0 || order > MAX_ORDER)
		return;

	kswapd_start_time[order] = current->stime;
}

static void kswapd_load_stat_end(void *data, int nid,
				 unsigned int highest_zoneidx,
				 unsigned int alloc_order,
				 unsigned int reclaim_order)
{
	if (!static_branch_unlikely(&kswapd_load_stat_enable))
		return;

	if (alloc_order > MAX_ORDER)
		return;

	if (current->stime >= kswapd_start_time[alloc_order])
		kswapd_runtime_sum[alloc_order] +=
			current->stime - kswapd_start_time[alloc_order];
}

static int kswapd_load_stat_show(struct seq_file *m, void *p)
{
	int i;

	if (g_kswapd_load_stat_enabled) {
		seq_puts(m, "order\t runtime(ms)\n");
		for (i = 0; i <= MAX_ORDER; i++)
			seq_printf(m, "%d\t %llu\n", i, kswapd_runtime_sum[i] / NS_PER_MS);
	} else {
		seq_puts(m, "0\n");
	}

	return 0;
}

static int kswapd_load_stat_open(struct inode *inode, struct file *file)
{
	return single_open(file, kswapd_load_stat_show, NULL);
}

static ssize_t kswapd_load_stat_write(struct file *file, const char __user *buf,
				      size_t count, loff_t *ppos)
{
	int val;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	g_kswapd_load_stat_enabled = !!val;
	if (g_kswapd_load_stat_enabled)
		static_branch_enable(&kswapd_load_stat_enable);
	else
		static_branch_disable(&kswapd_load_stat_enable);

	return count;
}

static const struct proc_ops proc_kswapd_load_stat_ops = {
	.proc_open    = kswapd_load_stat_open,
	.proc_read    = seq_read,
	.proc_write   = kswapd_load_stat_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

/* 4. Optional costly-order global reclaim mask (disabled by default like OP13) */
#ifdef CONFIG_OPLUS_COSTLY_ALLOC_MASK_RECLAIM
static DEFINE_STATIC_KEY_TRUE(costly_alloc_mask_reclaim);
static bool g_mask_reclaim_enabled = true;
static int g_mask_kswapd_reclaim_status;
static struct proc_dir_entry *mask_reclaim_entry;
static struct proc_dir_entry *mask_kswapd_reclaim_entry;

static int mask_reclaim_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", g_mask_reclaim_enabled ? 1 : 0);
	return 0;
}

static int mask_reclaim_open(struct inode *inode, struct file *file)
{
	return single_open(file, mask_reclaim_show, NULL);
}

static ssize_t mask_reclaim_write(struct file *file, const char __user *buf,
				  size_t count, loff_t *ppos)
{
	int val;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	g_mask_reclaim_enabled = !!val;
	if (g_mask_reclaim_enabled)
		static_branch_enable(&costly_alloc_mask_reclaim);
	else
		static_branch_disable(&costly_alloc_mask_reclaim);

	return count;
}

static const struct proc_ops proc_mask_reclaim_ops = {
	.proc_open    = mask_reclaim_open,
	.proc_read    = seq_read,
	.proc_write   = mask_reclaim_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static int mask_kswapd_reclaim_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", g_mask_kswapd_reclaim_status);
	return 0;
}

static int mask_kswapd_reclaim_open(struct inode *inode, struct file *file)
{
	return single_open(file, mask_kswapd_reclaim_show, NULL);
}

static ssize_t mask_kswapd_reclaim_write(struct file *file, const char __user *buf,
					 size_t count, loff_t *ppos)
{
	int val;

	if (g_mask_kswapd_reclaim_status < 0)
		return -EINVAL;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	g_mask_kswapd_reclaim_status = val;
	return count;
}

static const struct proc_ops proc_mask_kswapd_reclaim_ops = {
	.proc_open    = mask_kswapd_reclaim_open,
	.proc_read    = seq_read,
	.proc_write   = mask_kswapd_reclaim_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static void mask_reclaim(void *data, gfp_t *alloc_gfp, unsigned int order)
{
	if (!static_branch_likely(&costly_alloc_mask_reclaim))
		return;

	if (g_mask_kswapd_reclaim_status > 0 &&
	    order == ALLOC_MASK_KSWAPD_RECLAIM_ORDER &&
	    !(*alloc_gfp & __GFP_DMA32))
		*alloc_gfp &= ~__GFP_KSWAPD_RECLAIM;

	if (likely(order <= PAGE_ALLOC_COSTLY_ORDER))
		return;

	*alloc_gfp &= ~__GFP_RECLAIM;
}
#endif /* CONFIG_OPLUS_COSTLY_ALLOC_MASK_RECLAIM */

/* 5. kswapd0 nice control (/proc/oplus_mem/kswapd_nice) */
static struct proc_dir_entry *kswapd_nice_entry;
static int global_kswapd_pid = -1;
static int global_kswapd_nice;

static ssize_t kswapd_nice_write(struct file *file, const char __user *buf,
				 size_t count, loff_t *ppos)
{
	int val;
	struct task_struct *tsk;

	if (parse_proc_int(buf, count, &val))
		return -EINVAL;

	if (val == global_kswapd_nice || val < MIN_NICE || val > MAX_NICE)
		return -EINVAL;

	rcu_read_lock();
	for_each_process(tsk) {
		if ((tsk->flags & PF_KTHREAD) &&
		    !strncmp(tsk->comm, KSWAPD_COMM, sizeof(KSWAPD_COMM) - 1)) {
			global_kswapd_pid = tsk->pid;
			global_kswapd_nice = val;
			set_user_nice(tsk, val);
			break;
		}
	}
	rcu_read_unlock();

	return count;
}

static ssize_t kswapd_nice_read(struct file *file, char __user *buf,
				size_t count, loff_t *ppos)
{
	char buffer[32];
	int len = scnprintf(buffer, sizeof(buffer), "pid=%d nice=%d\n",
			    global_kswapd_pid, global_kswapd_nice);

	return simple_read_from_buffer(buf, count, ppos, buffer, len);
}

static const struct proc_ops proc_kswapd_nice_ops = {
	.proc_read  = kswapd_nice_read,
	.proc_write = kswapd_nice_write,
	.proc_lseek = default_llseek,
};

static int __init kswapd_opt_init(void)
{
	struct proc_dir_entry *root = oplus_mem_get_proc_root();
	int ret;

	ret = register_trace_android_vh_adjust_alloc_flags(alloc_adjust_flags, NULL);
	if (ret)
		pr_err("alloc_adjust_flags hook register failed: %d\n", ret);

	ret = register_trace_android_vh_adjust_kvmalloc_flags(kvmalloc_adjust_flags, NULL);
	if (ret)
		pr_err("kvmalloc_adjust_flags hook register failed: %d\n", ret);

	if (root)
		alloc_adjust_ctrl_entry = proc_create("alloc_adjust_ctrl", 0660, root,
						      &proc_alloc_adjust_ctrl_ops);

	ret = register_trace_android_vh_alloc_pages_slowpath(alloc_order_stat, NULL);
	if (ret)
		pr_err("alloc_pages_slowpath hook register failed: %d\n", ret);
	else if (root)
		kswapd_debug_entry = proc_create("kswapd_debug", 0660, root,
						 &proc_kswapd_debug_ops);

	ret = register_trace_mm_vmscan_kswapd_wake(kswapd_load_stat_start, NULL);
	if (!ret) {
		ret = register_trace_android_vh_vmscan_kswapd_done(kswapd_load_stat_end, NULL);
		if (ret)
			unregister_trace_mm_vmscan_kswapd_wake(kswapd_load_stat_start, NULL);
	}
	if (ret)
		pr_err("kswapd_load_stat hook register failed: %d\n", ret);
	else if (root)
		kswapd_load_stat_entry = proc_create("kswapd_load_stat", 0660, root,
						     &proc_kswapd_load_stat_ops);

#ifdef CONFIG_OPLUS_COSTLY_ALLOC_MASK_RECLAIM
	ret = register_trace_android_vh_customize_alloc_gfp(mask_reclaim, NULL);
	if (ret) {
		pr_err("customize_alloc_gfp hook register failed: %d\n", ret);
	} else if (root) {
		mask_reclaim_entry = proc_create("costly_alloc_mask_reclaim", 0660, root,
						 &proc_mask_reclaim_ops);
		mask_kswapd_reclaim_entry = proc_create("mask_kswapd_reclaim", 0660, root,
							&proc_mask_kswapd_reclaim_ops);
	}
#endif

	if (root)
		kswapd_nice_entry = proc_create("kswapd_nice", 0660, root,
						&proc_kswapd_nice_ops);

	pr_info("initialized successfully\n");
	return 0;
}

static void __exit kswapd_opt_exit(void)
{
	proc_remove(alloc_adjust_ctrl_entry);
	proc_remove(kswapd_debug_entry);
	proc_remove(kswapd_load_stat_entry);
#ifdef CONFIG_OPLUS_COSTLY_ALLOC_MASK_RECLAIM
	proc_remove(mask_reclaim_entry);
	proc_remove(mask_kswapd_reclaim_entry);
#endif
	proc_remove(kswapd_nice_entry);

	unregister_trace_android_vh_adjust_alloc_flags(alloc_adjust_flags, NULL);
	unregister_trace_android_vh_adjust_kvmalloc_flags(kvmalloc_adjust_flags, NULL);
	unregister_trace_android_vh_alloc_pages_slowpath(alloc_order_stat, NULL);
	unregister_trace_mm_vmscan_kswapd_wake(kswapd_load_stat_start, NULL);
	unregister_trace_android_vh_vmscan_kswapd_done(kswapd_load_stat_end, NULL);
#ifdef CONFIG_OPLUS_COSTLY_ALLOC_MASK_RECLAIM
	unregister_trace_android_vh_customize_alloc_gfp(mask_reclaim, NULL);
#endif
}

module_init(kswapd_opt_init);
module_exit(kswapd_opt_exit);
MODULE_LICENSE("GPL v2");
