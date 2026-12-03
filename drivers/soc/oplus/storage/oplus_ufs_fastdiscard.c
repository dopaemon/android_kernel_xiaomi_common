// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2025-2026 Oplus. All rights reserved.
 *
 * Hardened in-tree port of oplus_ufs_fastdiscard for Linux 6.6:
 * - Bounds multi-segment UNMAP descriptors to the single PAGE_SIZE special_vec
 *   buffer allocated by sd_set_special_bvec() ((PAGE_SIZE - 8) / 16 = 255).
 * - Null/length checks VPD page 0xB0 under RCU before dereferencing.
 * - Updates cmd->transfersize alongside rq->special_vec.bv_len.
 */

#include <linux/blk_types.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/minmax.h>
#include <linux/module.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/version.h>
#include <trace/hooks/sd.h>
#include <scsi/scsi_proto.h>
#include <scsi/scsi_cmnd.h>
#include <asm-generic/unaligned.h>
#include "sd.h"

#define UFS_FEATURE_DIR "ufs_feature"
#define FASTDISCARD_DIR "fastdiscard_en"
#define FASTDISCARD_ENABLE_DIR "fastdiscard_enable"
#define MULTI_DISCARD_SEGMENTS_DIR "dev_max_discard_segments"
#define OPLUS_MAX_UNMAP_SEGMENTS ((PAGE_SIZE - 8) / 16)

static bool fastdiscard_en;
static unsigned int dev_max_discard_segments = 1;

static ssize_t fastdiscard_proc_write(struct file *file,
	const char __user *buffer, size_t count, loff_t *ppos)
{
	bool val;
	int ret;

	ret = kstrtobool_from_user(buffer, count, &val);
	if (ret)
		return ret;

	WRITE_ONCE(fastdiscard_en, val);
	return count;
}

static int fastdiscard_proc_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%d\n", READ_ONCE(fastdiscard_en));
	return 0;
}

static int fastdiscard_proc_open(struct inode *inode, struct file *file)
{
	return single_open(file, fastdiscard_proc_show, NULL);
}

static const struct proc_ops fastdiscard_proc_ops = {
	.proc_open    = fastdiscard_proc_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
	.proc_write   = fastdiscard_proc_write,
};

static int multi_discard_segments_show(struct seq_file *m, void *v)
{
	seq_printf(m, "%u\n", READ_ONCE(dev_max_discard_segments));
	return 0;
}

static int multi_discard_segments_open(struct inode *inode, struct file *file)
{
	return single_open(file, multi_discard_segments_show, NULL);
}

static const struct proc_ops multi_discard_segments_proc_ops = {
	.proc_open    = multi_discard_segments_open,
	.proc_read    = seq_read,
	.proc_lseek   = seq_lseek,
	.proc_release = single_release,
};

static int __init proc_oplus_ufs_fastdiscard_init(void)
{
	struct proc_dir_entry *oplus_ufs_feature, *oplus_fastdiscard,
		*oplus_fastdiscard_enable, *oplus_multi_discard_segments;

	oplus_ufs_feature = proc_mkdir(UFS_FEATURE_DIR, NULL);
	if (!oplus_ufs_feature)
		return -ENOMEM;

	oplus_fastdiscard = proc_create(FASTDISCARD_DIR, 0644,
		oplus_ufs_feature, &fastdiscard_proc_ops);
	if (!oplus_fastdiscard) {
		remove_proc_subtree(UFS_FEATURE_DIR, NULL);
		return -ENOMEM;
	}

	oplus_fastdiscard_enable = proc_create(FASTDISCARD_ENABLE_DIR, 0644,
		oplus_ufs_feature, &fastdiscard_proc_ops);
	if (!oplus_fastdiscard_enable) {
		remove_proc_subtree(UFS_FEATURE_DIR, NULL);
		return -ENOMEM;
	}

	oplus_multi_discard_segments = proc_create(MULTI_DISCARD_SEGMENTS_DIR, 0444,
		oplus_ufs_feature, &multi_discard_segments_proc_ops);
	if (!oplus_multi_discard_segments) {
		remove_proc_subtree(UFS_FEATURE_DIR, NULL);
		return -ENOMEM;
	}

	return 0;
}

static void sd_vh_setup_unmap_multi_segment(void *data,
	struct scsi_cmnd *cmd, char *buf)
{
	struct request *rq = scsi_cmd_to_rq(cmd);
	struct request_queue *q = rq->q;
	unsigned short segments = blk_rq_nr_discard_segments(rq);
	struct scsi_device *sdp = cmd->device;
	struct scsi_vpd *vpd;
	bool enabled = READ_ONCE(fastdiscard_en);

	if (segments > 1 && segments <= OPLUS_MAX_UNMAP_SEGMENTS) {
		unsigned int data_len = 8 + 16 * segments;
		struct bio *bio;
		unsigned int descriptor_offset = 8;

		put_unaligned_be16(data_len, &cmd->cmnd[7]);

		rq->special_vec.bv_len = data_len;
		cmd->transfersize = data_len;
		put_unaligned_be16(6 + 16 * segments, &buf[0]);
		put_unaligned_be16(16 * segments, &buf[2]);

		__rq_for_each_bio(bio, rq) {
			u64 lba = sectors_to_logical(sdp, bio->bi_iter.bi_sector);
			u32 nr_blocks = sectors_to_logical(sdp, bio_sectors(bio));

			if (descriptor_offset + 16 > PAGE_SIZE)
				break;
			put_unaligned_be64(lba, &buf[descriptor_offset]);
			put_unaligned_be32(nr_blocks, &buf[descriptor_offset + 8]);
			descriptor_offset += 16;
		}
	}

	if (!enabled) {
		if (queue_max_discard_segments(q) > 1)
			blk_queue_max_discard_segments(q, 1);
	} else if (queue_max_discard_segments(q) == 1) {
		unsigned int segs = 1;

		rcu_read_lock();
		vpd = rcu_dereference(sdp->vpd_pgb0);
		if (vpd && vpd->len >= 28)
			segs = min_t(unsigned int,
				     get_unaligned_be32(&vpd->data[24]),
				     OPLUS_MAX_UNMAP_SEGMENTS);
		rcu_read_unlock();

		if (segs > 1) {
			WRITE_ONCE(dev_max_discard_segments, segs);
			blk_queue_max_discard_segments(q, segs);
		}
	}
}

static void sd_vh_init_unmap_multi_segment(void *data,
	struct scsi_disk *sdkp, struct scsi_vpd *vpd)
{
	unsigned int max_unmap_block_desc_count;

	if (!vpd || vpd->len < 28)
		return;

	max_unmap_block_desc_count = min_t(unsigned int,
					   get_unaligned_be32(&vpd->data[24]),
					   OPLUS_MAX_UNMAP_SEGMENTS);
	if (max_unmap_block_desc_count > READ_ONCE(dev_max_discard_segments))
		WRITE_ONCE(dev_max_discard_segments, max_unmap_block_desc_count);
}

static int __init oplus_ufs_fastdiscard_init(void)
{
	int ret;

	ret = proc_oplus_ufs_fastdiscard_init();
	if (ret) {
		pr_err("oplus_ufs_fastdiscard: proc init failed: %d\n", ret);
		return ret;
	}

	ret = register_trace_android_vh_sd_setup_unmap_multi_segment(
			sd_vh_setup_unmap_multi_segment, NULL);
	if (ret < 0) {
		remove_proc_subtree(UFS_FEATURE_DIR, NULL);
		pr_err("oplus_ufs_fastdiscard: setup hook failed: %d\n", ret);
		return ret;
	}

	ret = register_trace_android_vh_sd_init_unmap_multi_segment(
			sd_vh_init_unmap_multi_segment, NULL);
	if (ret < 0) {
		unregister_trace_android_vh_sd_setup_unmap_multi_segment(
			sd_vh_setup_unmap_multi_segment, NULL);
		remove_proc_subtree(UFS_FEATURE_DIR, NULL);
		pr_err("oplus_ufs_fastdiscard: init hook failed: %d\n", ret);
		return ret;
	}

	pr_info("oplus_ufs_fastdiscard: initialized\n");
	return 0;
}
subsys_initcall(oplus_ufs_fastdiscard_init);
