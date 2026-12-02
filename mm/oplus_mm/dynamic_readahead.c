// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * Dynamic readahead/readaround throttling under memory pressure.
 */

#define pr_fmt(fmt) "dynamic_readahead: " fmt

#include <linux/module.h>
#include <linux/mm.h>
#include <linux/mmzone.h>
#include <linux/vmstat.h>
#include <linux/pagemap.h>
#include <linux/sched.h>
#include <linux/sched/rt.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/mm.h>
#include "../internal.h"

static unsigned long long high_wm;
static bool dynamic_ra_enable = true;
module_param_named(enable, dynamic_ra_enable, bool, 0644);

static unsigned int background_ra_pages;
module_param(background_ra_pages, uint, 0644);

static inline bool is_key_task(struct task_struct *tsk)
{
	return test_task_ux(tsk) || ta_task(tsk) || rt_task(tsk);
}

static inline bool is_lowmem(void)
{
	return global_zone_page_state(NR_FREE_PAGES) < high_wm;
}

static void adjust_readaround(void *data, unsigned int ra_pages, pgoff_t offset,
			      pgoff_t *start, unsigned int *size,
			      unsigned int *async_size)
{
	if (!dynamic_ra_enable || is_key_task(current))
		return;

	if (background_ra_pages || is_lowmem()) {
		if (background_ra_pages)
			ra_pages = background_ra_pages;
		if (is_lowmem())
			ra_pages /= 2;
		*start = max_t(long, 0, (long)offset - (long)(ra_pages / 2));
		*size = ra_pages;
		*async_size = ra_pages / 4;
	}
}

static void adjust_readahead(void *data, struct readahead_control *ractl,
			     unsigned long *max_pages)
{
	struct file_ra_state *ra = &ractl->file->f_ra;

	if (!dynamic_ra_enable || is_key_task(current))
		return;

	if (background_ra_pages)
		*max_pages = min_t(unsigned long, *max_pages, background_ra_pages);
	if (is_lowmem())
		*max_pages = min_t(unsigned long, *max_pages, ra->ra_pages / 2);
}

static int __init dynamic_readahead_init(void)
{
	struct zone *zone;
	int ret;

	for_each_zone(zone) {
		if (populated_zone(zone))
			high_wm += high_wmark_pages(zone);
	}

	ret = register_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
	if (ret) {
		pr_err("register tune_mmap_readaround failed: %d\n", ret);
		return ret;
	}

	ret = register_trace_android_vh_ra_tuning_max_page(adjust_readahead, NULL);
	if (ret) {
		pr_err("register ra_tuning_max_page failed: %d\n", ret);
		unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
		return ret;
	}

	pr_info("initialized successfully (high_wm=%llu pages)\n", high_wm);
	return 0;
}

static void __exit dynamic_readahead_exit(void)
{
	unregister_trace_android_vh_ra_tuning_max_page(adjust_readahead, NULL);
	unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
}

module_init(dynamic_readahead_init);
module_exit(dynamic_readahead_exit);
MODULE_LICENSE("GPL v2");
