// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2023-2026 Oplus. All rights reserved.
 *
 * KMI-safe in-tree adaptation for DoraCore 6.6:
 * Elevates small UX / top-app / foreground / metadata BIOs on UFS ("sd*")
 * to IOPRIO_CLASS_RT via android_vh_check_set_ioprio, natively honored by
 * BFQ / mq-deadline without replacing the built-in mq-deadline elevator.
 */

#include <linux/atomic.h>
#include <linux/blkdev.h>
#include <linux/blk-cgroup.h>
#include <linux/blk-mq.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/ioprio.h>
#include <linux/log2.h>
#include <linux/module.h>
#include <linux/oplus_ux.h>
#include <linux/printk.h>
#include <linux/proc_fs.h>
#include <linux/sched.h>
#include <linux/seq_file.h>
#include <linux/spinlock.h>
#include <trace/hooks/blk.h>

#define IOPRIO_PROC_DIR_NAME "oplus_io_priority"
#define IOPRIO_GRANUL_COUNT 9 /* 4 16 32 64 128 256 512 1024 KB */

#define OPLUS_DEFAULT_UX_READ_THRESHOLD  (1 << (20 - SECTOR_SHIFT))  /* 1 MB */
#define OPLUS_DEFAULT_UX_WRITE_THRESHOLD (512 << (10 - SECTOR_SHIFT)) /* 512 KB */

static bool oplus_ioprio_feature_enabled = true;
static bool oplus_ioprio_stat_enabled;

static struct proc_dir_entry *ioprio_proc_dir;

static const int ioprio_granuls[IOPRIO_GRANUL_COUNT] = {
	0, 3, 5, 6, 7, 8, 9, 10, 11
};

enum ioprio_io_type {
	IOPRIO_TYPE_NONE,
	IOPRIO_TYPE_READ,
	IOPRIO_TYPE_WRITE,
	MAX_IOPRIO_TYPE,
};

struct ioprio_dist_stat {
	unsigned int total_cnt[MAX_IOPRIO_TYPE];
	unsigned int granul_dist_cnt[MAX_IOPRIO_TYPE][IOPRIO_GRANUL_COUNT + 1];
	unsigned long long granul_total_sectors[MAX_IOPRIO_TYPE][IOPRIO_GRANUL_COUNT + 1];
};

struct ioprio_sd_info {
	struct ioprio_dist_stat lowpri_stat;
	struct ioprio_dist_stat rt_stat;
	struct ioprio_dist_stat hipri_stat;
	struct ioprio_dist_stat ux_stat;
};

struct ioprio_ux_policy {
	unsigned int max_ux_read_sectors;
	unsigned int max_ux_write_sectors;
};

static const char * const ioprio_type_name[] = {
	[IOPRIO_TYPE_NONE]  = "NON-RW",
	[IOPRIO_TYPE_READ]  = "READ",
	[IOPRIO_TYPE_WRITE] = "WRITE",
};

static DEFINE_SPINLOCK(ioprio_stat_lock);
static struct ioprio_sd_info global_ioprio_sd_info;
static struct ioprio_ux_policy global_ioprio_ux_policy = {
	.max_ux_read_sectors  = OPLUS_DEFAULT_UX_READ_THRESHOLD,
	.max_ux_write_sectors = OPLUS_DEFAULT_UX_WRITE_THRESHOLD,
};

static inline int bio_to_granul_index(struct bio *bio)
{
	unsigned int sectors = bio_sectors(bio);
	int index;

	if (sectors == 0)
		return 0;

	index = ilog2(sectors);
	if (index < ioprio_granuls[1])
		return 0;
	if (index < ioprio_granuls[2])
		return 1;
	if (index < ioprio_granuls[IOPRIO_GRANUL_COUNT - 1])
		return index - 3;
	return IOPRIO_GRANUL_COUNT - 1;
}

static inline int bio_to_ioprio_type(struct bio *bio)
{
	unsigned int sectors = bio_sectors(bio);

	if (sectors == 0)
		return IOPRIO_TYPE_NONE;
	if (bio_flagged(bio, BIO_CHAIN))
		return IOPRIO_TYPE_NONE;
	if (bio_op(bio) != REQ_OP_READ && bio_op(bio) != REQ_OP_WRITE)
		return IOPRIO_TYPE_NONE;

	return bio_data_dir(bio) == WRITE ? IOPRIO_TYPE_WRITE : IOPRIO_TYPE_READ;
}

static void __update_ioprio_dist_stat(struct ioprio_dist_stat *stat, struct bio *bio)
{
	int type = bio_to_ioprio_type(bio);
	int index = bio_to_granul_index(bio);

	stat->total_cnt[type]++;
	if (type == IOPRIO_TYPE_NONE)
		return;
	stat->granul_dist_cnt[type][index]++;
	stat->granul_total_sectors[type][index] += bio_sectors(bio);
	stat->granul_dist_cnt[type][IOPRIO_GRANUL_COUNT]++;
	stat->granul_total_sectors[type][IOPRIO_GRANUL_COUNT] += bio_sectors(bio);
}

static void update_ioprio_dist_stat(struct bio *bio, bool is_ux)
{
	unsigned long flags;

	spin_lock_irqsave(&ioprio_stat_lock, flags);
	if (bio->bi_opf & REQ_BACKGROUND)
		__update_ioprio_dist_stat(&global_ioprio_sd_info.lowpri_stat, bio);
	if (IOPRIO_PRIO_CLASS(bio->bi_ioprio) == IOPRIO_CLASS_RT)
		__update_ioprio_dist_stat(&global_ioprio_sd_info.rt_stat, bio);
	if (bio->bi_opf & (REQ_META | REQ_PRIO))
		__update_ioprio_dist_stat(&global_ioprio_sd_info.hipri_stat, bio);
	else if (is_ux)
		__update_ioprio_dist_stat(&global_ioprio_sd_info.ux_stat, bio);
	spin_unlock_irqrestore(&ioprio_stat_lock, flags);
}

static inline bool is_ux_submitter(void)
{
	return test_task_ux(current) || oplus_fg_or_top_task(current);
}

static void cb_android_vh_check_set_ioprio(void *ignore, struct bio *bio)
{
	enum ioprio_io_type type;
	bool stats, hipri, ux = false;
	unsigned int limit;

	if (!READ_ONCE(oplus_ioprio_feature_enabled))
		return;
	if (!bio || !bio->bi_bdev || !bio->bi_bdev->bd_disk)
		return;
	if (strncmp(bio->bi_bdev->bd_disk->disk_name, "sd", 2))
		return;

	/* Optional statistics describe the original, unboosted request. */
	stats = READ_ONCE(oplus_ioprio_stat_enabled);
	hipri = bio->bi_opf & (REQ_META | REQ_PRIO);
	if (unlikely(stats)) {
		ux = !hipri && is_ux_submitter();
		update_ioprio_dist_stat(bio, ux);
	}

	type = bio_to_ioprio_type(bio);
	if (type == IOPRIO_TYPE_NONE ||
	    IOPRIO_PRIO_CLASS(bio->bi_ioprio) == IOPRIO_CLASS_IDLE ||
	    IOPRIO_PRIO_CLASS(bio->bi_ioprio) == IOPRIO_CLASS_RT)
		return;
	/* Preserve the sequential write ordering required by bio_set_ioprio(). */
	if (type == IOPRIO_TYPE_WRITE && bio_zone_is_seq(bio))
		return;

	if (!hipri) {
		limit = type == IOPRIO_TYPE_READ ?
			READ_ONCE(global_ioprio_ux_policy.max_ux_read_sectors) :
			READ_ONCE(global_ioprio_ux_policy.max_ux_write_sectors);
		if (bio_sectors(bio) > limit)
			return;
		if (IOPRIO_PRIO_CLASS(get_current_ioprio()) != IOPRIO_CLASS_RT &&
		    !(stats ? ux : is_ux_submitter()))
			return;
	}
	if (blkcg_ioprio_allows_rt(bio))
		bio->bi_ioprio = IOPRIO_PRIO_VALUE(IOPRIO_CLASS_RT, 4);
}

static void __ioprio_print_stat(struct ioprio_dist_stat *stat, struct seq_file *m)
{
	int i, j;
	unsigned long long avg;

	for (i = 0; i < MAX_IOPRIO_TYPE; i++) {
		seq_printf(m, "IOPRIO TYPE: %s\n", ioprio_type_name[i]);
		seq_puts(m, "dist: ");
		for (j = 0; j < IOPRIO_GRANUL_COUNT; j++)
			seq_printf(m, "%d\t", j == 0 ? 0 : (1 << ioprio_granuls[j]));
		seq_puts(m, "total\n cnt: ");
		for (j = 0; j <= IOPRIO_GRANUL_COUNT; j++)
			seq_printf(m, "%u\t", stat->granul_dist_cnt[i][j]);
		seq_puts(m, "\n avg: ");
		for (j = 0; j <= IOPRIO_GRANUL_COUNT; j++) {
			avg = stat->granul_dist_cnt[i][j] == 0 ? 0 :
				stat->granul_total_sectors[i][j] / stat->granul_dist_cnt[i][j];
			seq_printf(m, "%llu\t", avg);
		}
		seq_putc(m, '\n');
	}
}

#define IOPRIO_PRINT_SIGN "==================================="
static int ioprio_ux_status_show(struct seq_file *m, void *data)
{
	struct ioprio_sd_info *snapshot;
	unsigned long flags;

	snapshot = kmalloc(sizeof(*snapshot), GFP_KERNEL);
	if (!snapshot)
		return -ENOMEM;
	spin_lock_irqsave(&ioprio_stat_lock, flags);
	*snapshot = global_ioprio_sd_info;
	spin_unlock_irqrestore(&ioprio_stat_lock, flags);

	seq_puts(m, IOPRIO_PRINT_SIGN "LOWPRI STAT" IOPRIO_PRINT_SIGN "\n");
	__ioprio_print_stat(&snapshot->lowpri_stat, m);
	seq_puts(m, IOPRIO_PRINT_SIGN "RT STAT" IOPRIO_PRINT_SIGN "\n");
	__ioprio_print_stat(&snapshot->rt_stat, m);
	seq_puts(m, IOPRIO_PRINT_SIGN "HIPRI STAT" IOPRIO_PRINT_SIGN "\n");
	__ioprio_print_stat(&snapshot->hipri_stat, m);
	seq_puts(m, IOPRIO_PRINT_SIGN "UX STAT" IOPRIO_PRINT_SIGN "\n");
	__ioprio_print_stat(&snapshot->ux_stat, m);
	kfree(snapshot);
	return 0;
}

static int ioprio_ux_status_open(struct inode *inode, struct file *file)
{
	return single_open(file, ioprio_ux_status_show, NULL);
}

static const struct proc_ops ioprio_ux_status_fops = {
	.proc_open    = ioprio_ux_status_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static int ioprio_enable_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", READ_ONCE(oplus_ioprio_feature_enabled));
	return 0;
}

static int ioprio_enable_open(struct inode *inode, struct file *file)
{
	return single_open(file, ioprio_enable_show, NULL);
}

static ssize_t ioprio_enable_write(struct file *file, const char __user *buf,
				   size_t count, loff_t *ppos)
{
	bool val;
	int ret;

	ret = kstrtobool_from_user(buf, count, &val);
	if (ret)
		return ret;
	WRITE_ONCE(oplus_ioprio_feature_enabled, val);
	return count;
}

static const struct proc_ops ioprio_enable_fops = {
	.proc_open    = ioprio_enable_open,
	.proc_read    = seq_read,
	.proc_write   = ioprio_enable_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static int ioprio_stat_enable_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", READ_ONCE(oplus_ioprio_stat_enabled));
	return 0;
}

static int ioprio_stat_enable_open(struct inode *inode, struct file *file)
{
	return single_open(file, ioprio_stat_enable_show, NULL);
}

static ssize_t ioprio_stat_enable_write(struct file *file, const char __user *buf,
					size_t count, loff_t *ppos)
{
	bool val;
	int ret;

	ret = kstrtobool_from_user(buf, count, &val);
	if (ret)
		return ret;
	WRITE_ONCE(oplus_ioprio_stat_enabled, val);
	return count;
}

static const struct proc_ops ioprio_stat_enable_fops = {
	.proc_open    = ioprio_stat_enable_open,
	.proc_read    = seq_read,
	.proc_write   = ioprio_stat_enable_write,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static int __init oplus_io_priority_init(void)
{
	int ret;

	ioprio_proc_dir = proc_mkdir(IOPRIO_PROC_DIR_NAME, NULL);
	if (!ioprio_proc_dir)
		return -ENOMEM;

	proc_create("ioprio_ux_status", 0444, ioprio_proc_dir, &ioprio_ux_status_fops);
	proc_create("enable", 0644, ioprio_proc_dir, &ioprio_enable_fops);
	proc_create("stat_enable", 0644, ioprio_proc_dir, &ioprio_stat_enable_fops);

	ret = register_trace_android_vh_check_set_ioprio(cb_android_vh_check_set_ioprio, NULL);
	if (ret) {
		pr_err("oplus_io_priority: register hook failed: %d\n", ret);
		remove_proc_subtree(IOPRIO_PROC_DIR_NAME, NULL);
		return ret;
	}

	pr_info("oplus_io_priority: UX I/O priority booster initialized\n");
	return 0;
}
late_initcall(oplus_io_priority_init);
