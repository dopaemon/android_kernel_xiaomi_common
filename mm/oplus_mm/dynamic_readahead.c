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

static unsigned long high_wm;
static bool dynamic_ra_enable = true;
module_param_named(enable, dynamic_ra_enable, bool, 0644);

static unsigned int background_ra_pages;
module_param(background_ra_pages, uint, 0644);

static inline bool is_key_task(struct task_struct *tsk)
{
	return rt_task(tsk) || test_task_ux(tsk) || ta_task(tsk);
}

static inline bool is_lowmem(void)
{
	return global_zone_page_state(NR_FREE_PAGES) < READ_ONCE(high_wm);
}

static void adjust_readaround(void *data, unsigned int ra_pages, pgoff_t offset,
			      pgoff_t *start, unsigned int *size,
			      unsigned int *async_size)
{
	unsigned int limit = READ_ONCE(background_ra_pages);

	if (!READ_ONCE(dynamic_ra_enable) || !ra_pages || !*size)
		return;

	/* A background cap must never expand the mapping's read window. */
	if (limit)
		ra_pages = min(ra_pages, limit);
	if (is_lowmem())
		ra_pages = max(1U, ra_pages / 2);
	if (ra_pages >= *size || is_key_task(current))
		return;

	*start = offset - min_t(pgoff_t, offset, ra_pages / 2);
	*size = ra_pages;
	*async_size = min(*async_size, ra_pages / 4);
}

static void adjust_readahead(void *data, struct readahead_control *ractl,
			     unsigned long *max_pages)
{
	unsigned long limit = READ_ONCE(background_ra_pages);

	if (!READ_ONCE(dynamic_ra_enable))
		return;

	if (!limit)
		limit = *max_pages;
	/* ractl->file is optional. Use the state of this readahead request. */
	if (is_lowmem() && ractl->ra && ractl->ra->ra_pages)
		limit = min(limit, max(1UL, ractl->ra->ra_pages / 2));
	if (limit < *max_pages && !is_key_task(current))
		*max_pages = limit;
}

/* Recomputed after watermark changes, including memory hotplug. Don't
 * freeze a temporary watermark boost into a long-lived read limit.
 */
static void update_high_wm(void *data, bool *skip)
{
	unsigned long high = 0;
	struct zone *zone;

	for_each_populated_zone(zone)
		high += READ_ONCE(zone->_watermark[WMARK_HIGH]);

	WRITE_ONCE(high_wm, high);
}

static int __init dynamic_readahead_init(void)
{
	int ret;

	ret = register_trace_android_vh_calculate_totalreserve_pages(update_high_wm, NULL);
	if (ret)
		return ret;
	update_high_wm(NULL, NULL);

	ret = register_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
	if (ret) {
		pr_err("register tune_mmap_readaround failed: %d\n", ret);
		goto err_wmark;
	}

	ret = register_trace_android_vh_ra_tuning_max_page(adjust_readahead, NULL);
	if (ret) {
		pr_err("register ra_tuning_max_page failed: %d\n", ret);
		unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
		goto err_wmark;
	}

	pr_info("initialized successfully (high_wm=%lu pages)\n", READ_ONCE(high_wm));
	return 0;

err_wmark:
	unregister_trace_android_vh_calculate_totalreserve_pages(update_high_wm, NULL);
	return ret;
}

static void __exit dynamic_readahead_exit(void)
{
	unregister_trace_android_vh_ra_tuning_max_page(adjust_readahead, NULL);
	unregister_trace_android_vh_tune_mmap_readaround(adjust_readaround, NULL);
	unregister_trace_android_vh_calculate_totalreserve_pages(update_high_wm, NULL);
}

module_init(dynamic_readahead_init);
module_exit(dynamic_readahead_exit);
MODULE_LICENSE("GPL v2");
