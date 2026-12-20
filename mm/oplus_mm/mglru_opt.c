// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * Clean in-tree port of OnePlus 13 MGLRU folio activation/deactivation opt.
 */

#define pr_fmt(fmt) "mglru_opt: " fmt

#include <linux/module.h>
#include <linux/mm.h>
#include <linux/mm_inline.h>
#include <linux/swap.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sched.h>
#include <linux/atomic.h>
#include <linux/percpu.h>
#include <trace/hooks/vmscan.h>
#include <trace/hooks/mm.h>
#include "../internal.h"
#include "oplus_mem_proc.h"

static atomic_t mglru_opt_enable = ATOMIC_INIT(0);

/* Keep the frequently updated counters local to the faulting CPU. */
struct mglru_opt_stats {
	u64 lru_activate_bypass;
	u64 fault_folio_activate;
	u64 fault_cache_activate;
	u64 unmap_deactivate;
};

static DEFINE_PER_CPU(struct mglru_opt_stats, mglru_stats);

static void oplus_folio_add_lru_folio_activate(void *data,
					       struct folio *folio, bool *bypass)
{
	if (lru_gen_enabled()) {
		*bypass = true;
		this_cpu_inc(mglru_stats.lru_activate_bypass);
	}
}

static void oplus_filemap_fault_folio_activate(void *data, struct folio *folio)
{
	if (lru_gen_enabled() &&
	    lru_gen_in_fault() &&
	    !(current->flags & PF_MEMALLOC) &&
	    !folio_test_active(folio) &&
	    !folio_test_unevictable(folio)) {
		if (folio_test_lru(folio)) {
			folio_activate(folio);
			this_cpu_inc(mglru_stats.fault_folio_activate);
		} else {
			oplus_lru_cache_activate_folio(folio);
			this_cpu_inc(mglru_stats.fault_cache_activate);
		}
	}
}

static void oplus_hook_folio_remove_rmap_ptes(void *data, struct folio *folio)
{
	/* Move unmapped file folios to the tail of min gen for fast reclaim */
	if (lru_gen_enabled() && !folio_test_anon(folio) && !folio_mapped(folio)) {
		deactivate_file_folio(folio);
		this_cpu_inc(mglru_stats.unmap_deactivate);
	}
}

static int register_mglru_opt_vendor_hooks(void)
{
	int ret;

	ret = register_trace_android_vh_folio_add_lru_folio_activate(
			oplus_folio_add_lru_folio_activate, NULL);
	if (ret) {
		pr_err("register folio_add_lru_folio_activate failed: %d\n", ret);
		return ret;
	}

	ret = register_trace_android_vh_filemap_fault_pre_folio_locked(
			oplus_filemap_fault_folio_activate, NULL);
	if (ret) {
		pr_err("register filemap_fault_pre_folio_locked failed: %d\n", ret);
		goto err_pre;
	}

	ret = register_trace_android_vh_filemap_folio_mapped(
			oplus_filemap_fault_folio_activate, NULL);
	if (ret) {
		pr_err("register filemap_folio_mapped failed: %d\n", ret);
		goto err_mapped;
	}

	ret = register_trace_android_vh_folio_remove_rmap_ptes(
			oplus_hook_folio_remove_rmap_ptes, NULL);
	if (ret) {
		pr_err("register folio_remove_rmap_ptes failed: %d\n", ret);
		goto err_rmap;
	}

	return 0;

err_rmap:
	unregister_trace_android_vh_filemap_folio_mapped(
			oplus_filemap_fault_folio_activate, NULL);
err_mapped:
	unregister_trace_android_vh_filemap_fault_pre_folio_locked(
			oplus_filemap_fault_folio_activate, NULL);
err_pre:
	unregister_trace_android_vh_folio_add_lru_folio_activate(
			oplus_folio_add_lru_folio_activate, NULL);
	return ret;
}

static void unregister_mglru_opt_vendor_hooks(void)
{
	unregister_trace_android_vh_folio_remove_rmap_ptes(
			oplus_hook_folio_remove_rmap_ptes, NULL);
	unregister_trace_android_vh_filemap_folio_mapped(
			oplus_filemap_fault_folio_activate, NULL);
	unregister_trace_android_vh_filemap_fault_pre_folio_locked(
			oplus_filemap_fault_folio_activate, NULL);
	unregister_trace_android_vh_folio_add_lru_folio_activate(
			oplus_folio_add_lru_folio_activate, NULL);
}

static int mglru_proc_stat_show(struct seq_file *s, void *v)
{
	struct mglru_opt_stats total = {};
	int cpu;

	for_each_possible_cpu(cpu) {
		struct mglru_opt_stats *stats = per_cpu_ptr(&mglru_stats, cpu);

		total.lru_activate_bypass += READ_ONCE(stats->lru_activate_bypass);
		total.fault_folio_activate += READ_ONCE(stats->fault_folio_activate);
		total.fault_cache_activate += READ_ONCE(stats->fault_cache_activate);
		total.unmap_deactivate += READ_ONCE(stats->unmap_deactivate);
	}

	seq_printf(s, "mglru_opt_enabled %d\n",
		   atomic_read(&mglru_opt_enable) && lru_gen_enabled());
	seq_printf(s, "lru_gen_enabled %d\n", lru_gen_enabled());
	seq_printf(s, "lru_activate_bypass %llu\n",
		   total.lru_activate_bypass);
	seq_printf(s, "fault_folio_activate %llu\n",
		   total.fault_folio_activate);
	seq_printf(s, "fault_cache_activate %llu\n",
		   total.fault_cache_activate);
	seq_printf(s, "unmap_file_deactivate %llu\n",
		   total.unmap_deactivate);
	return 0;
}

static int __init mglru_opt_init(void)
{
	struct proc_dir_entry *root;
	int ret;

	ret = register_mglru_opt_vendor_hooks();
	if (ret)
		return ret;

	root = oplus_mem_get_proc_root();
	if (root)
		proc_create_single("mglru_opt_debug", 0440, root, mglru_proc_stat_show);

	atomic_set(&mglru_opt_enable, 1);
	pr_info("initialized successfully (in-tree MGLRU)\n");
	return 0;
}

static void __exit mglru_opt_exit(void)
{
	unregister_mglru_opt_vendor_hooks();
	atomic_set(&mglru_opt_enable, 0);
}

module_init(mglru_opt_init);
module_exit(mglru_opt_exit);
MODULE_LICENSE("GPL v2");
