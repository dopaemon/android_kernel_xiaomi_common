// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * Exposes /proc/oplus_mem/fragmentation_index external fragmentation score.
 */

#define pr_fmt(fmt) "proactive_compact: " fmt

#include <linux/module.h>
#include <linux/types.h>
#include <linux/swap.h>
#include <linux/mm.h>
#include <linux/math64.h>
#include <linux/proc_fs.h>
#include <linux/uaccess.h>
#include "oplus_mem_proc.h"

#define PARA_BUF_LEN 128

static unsigned int g_compaction_hpage_order = 4;
static unsigned int g_compaction_proactiveness = 20;
static struct proc_dir_entry *fragmentation_index_entry;

struct oplus_contig_page_info {
	unsigned long free_pages;
	unsigned long free_blocks_total;
	unsigned long free_blocks_suitable;
};

static int debug_get_val(char *buf, const char *token, unsigned long *val)
{
	int ret;
	char *str = strstr(buf, token);

	if (!str)
		return -EINVAL;

	ret = kstrtoul(str + strlen(token), 0, val);
	if (ret || *val > 200)
		return -EINVAL;

	return 0;
}

static void fill_contig_page_info(struct zone *zone,
				  unsigned int suitable_order,
				  struct oplus_contig_page_info *info)
{
	unsigned int order;

	info->free_pages = 0;
	info->free_blocks_total = 0;
	info->free_blocks_suitable = 0;

	for (order = 0; order < MAX_ORDER; order++) {
		unsigned long blocks = data_race(zone->free_area[order].nr_free);

		info->free_blocks_total += blocks;
		info->free_pages += blocks << order;
		if (order >= suitable_order)
			info->free_blocks_suitable += blocks << (order - suitable_order);
	}
}

static unsigned int external_fragmentation_for_order(struct zone *zone, unsigned int order)
{
	struct oplus_contig_page_info info;

	fill_contig_page_info(zone, order, &info);
	if (info.free_pages == 0)
		return 0;

	return div_u64((info.free_pages - (info.free_blocks_suitable << order)) * 100,
		       info.free_pages);
}

static unsigned int fragmentation_score_zone_weighted(struct zone *zone)
{
	unsigned long score;

	score = zone->present_pages *
		external_fragmentation_for_order(zone, g_compaction_hpage_order);
	return div64_ul(score, zone->zone_pgdat->node_present_pages + 1);
}

static unsigned int fragmentation_score_node(pg_data_t *pgdat)
{
	unsigned int score = 0;
	int zoneid;

	for (zoneid = 0; zoneid < MAX_NR_ZONES; zoneid++) {
		struct zone *zone = &pgdat->node_zones[zoneid];

		if (!populated_zone(zone))
			continue;
		score += fragmentation_score_zone_weighted(zone);
	}

	return score;
}

static bool should_proactive_compact_node(pg_data_t *pgdat)
{
	unsigned int wmark_low = max(100U - g_compaction_proactiveness, 5U);
	unsigned int wmark_high = min(wmark_low + 10U, 100U);

	return fragmentation_score_node(pgdat) > wmark_high;
}

static ssize_t fragmentation_index_write(struct file *file,
					 const char __user *buff,
					 size_t len, loff_t *ppos)
{
	char kbuf[PARA_BUF_LEN] = {0};
	char *str;
	unsigned long val;

	if (len == 0 || len > PARA_BUF_LEN - 1)
		return -EINVAL;

	if (copy_from_user(kbuf, buff, len))
		return -EFAULT;

	str = strstrip(kbuf);
	if (!str || !*str)
		return -EINVAL;

	if (!debug_get_val(str, "compaction_hpage_order=", &val)) {
		if (val >= MAX_ORDER)
			return -EINVAL;
		g_compaction_hpage_order = val;
		return len;
	}

	if (!debug_get_val(str, "compaction_proactiveness=", &val)) {
		if (val > 100)
			return -EINVAL;
		g_compaction_proactiveness = val;
		return len;
	}

	return -EINVAL;
}

static ssize_t fragmentation_index_read(struct file *file,
					char __user *buffer,
					size_t count, loff_t *off)
{
	char kbuf[PARA_BUF_LEN];
	int len, is_fragmented = 0;
	pg_data_t *pgdat = NODE_DATA(0);

	if (should_proactive_compact_node(pgdat))
		is_fragmented = 1;

	len = scnprintf(kbuf, sizeof(kbuf), "%d %u %u\n", is_fragmented,
			g_compaction_hpage_order, g_compaction_proactiveness);

	return simple_read_from_buffer(buffer, count, off, kbuf, len);
}

static const struct proc_ops proc_fragmentation_index_ops = {
	.proc_write = fragmentation_index_write,
	.proc_read  = fragmentation_index_read,
	.proc_lseek = default_llseek,
};

static int __init proactive_compact_init(void)
{
	struct proc_dir_entry *root = oplus_mem_get_proc_root();

	if (!root)
		return -ENOMEM;

	fragmentation_index_entry = proc_create("fragmentation_index", 0666, root,
						&proc_fragmentation_index_ops);
	if (!fragmentation_index_entry) {
		pr_err("failed to create /proc/oplus_mem/fragmentation_index\n");
		return -ENOMEM;
	}

	pr_info("initialized successfully\n");
	return 0;
}

static void __exit proactive_compact_exit(void)
{
	proc_remove(fragmentation_index_entry);
	fragmentation_index_entry = NULL;
}

module_init(proactive_compact_init);
module_exit(proactive_compact_exit);
module_param_named(compaction_hpage_order, g_compaction_hpage_order, uint, 0644);
module_param_named(compaction_proactiveness, g_compaction_proactiveness, uint, 0644);
MODULE_LICENSE("GPL v2");
