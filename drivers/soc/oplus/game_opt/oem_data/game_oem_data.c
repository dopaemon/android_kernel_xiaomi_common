// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2025-2026 Oplus. All rights reserved.
 *
 * Hardened in-tree port of game_oem_data for DoraCore 6.6:
 * - Uses task_struct->android_oem_data1[GTS_IDX=3] (disjoint from oplus_ux OTS_IDX=0).
 * - Clears inherited parent pointer on dup_task_struct before allocating child gts
 *   (fixes upstream UAF/double-free when dup_task_struct copies orig->android_oem_data1[]).
 * - Zero-initializes every allocated gts cleanly via kmem_cache_zalloc + init_game_task_struct.
 * - Populates gts for already-running threads on init.
 */

#include <linux/kernel.h>
#include <linux/slab.h>
#include <linux/sched.h>
#include <linux/sched/signal.h>
#include <linux/sched/task.h>
#include <linux/rcupdate.h>
#include <trace/hooks/sched.h>

#include "oem_data/gts_common.h"
#include "oem_data/game_oem_data.h"

static struct kmem_cache *game_task_struct_cachep;

static struct game_task_struct *alloc_init_gts(struct task_struct *tsk)
{
	struct game_task_struct *gts;

	if (!game_task_struct_cachep)
		return NULL;

	gts = kmem_cache_zalloc(game_task_struct_cachep, GFP_ATOMIC);
	if (!gts)
		return NULL;

	init_game_task_struct(gts);
	gts->task = tsk;
	return gts;
}

static void android_vh_dup_task_struct_hook(void *unused,
				struct task_struct *tsk, struct task_struct *orig)
{
	struct game_task_struct *gts;
	u64 cur_val, orig_val;

	if (!tsk || !orig)
		return;

	/*
	 * dup_task_struct() shallow-copies *orig into *tsk, so tsk initially
	 * inherits orig->android_oem_data1[GTS_IDX]. Clear it unconditionally
	 * when it matches orig before allocating a fresh per-task object.
	 */
	cur_val = READ_ONCE(tsk->android_oem_data1[GTS_IDX]);
	orig_val = READ_ONCE(orig->android_oem_data1[GTS_IDX]);
	if (cur_val == orig_val)
		WRITE_ONCE(tsk->android_oem_data1[GTS_IDX], 0);
	else if (!IS_ERR_OR_NULL((void *)(uintptr_t)cur_val))
		return;

	gts = alloc_init_gts(tsk);
	if (!gts)
		return;

	smp_wmb();
	WRITE_ONCE(tsk->android_oem_data1[GTS_IDX], (u64)(uintptr_t)gts);
}

static void android_vh_free_task_hook(void *unused, struct task_struct *tsk)
{
	struct game_task_struct *gts;

	if (!tsk)
		return;

	gts = (struct game_task_struct *)(uintptr_t)READ_ONCE(tsk->android_oem_data1[GTS_IDX]);
	if (IS_ERR_OR_NULL(gts))
		return;

	WRITE_ONCE(tsk->android_oem_data1[GTS_IDX], 0);
	smp_mb();

	if (gts->task == tsk) {
		gts->task = NULL;
		kmem_cache_free(game_task_struct_cachep, gts);
	}
}

static void alloc_gts_for_existing_threads(void)
{
	struct task_struct *g, *p;

	rcu_read_lock();
	for_each_process_thread(g, p) {
		if (!READ_ONCE(p->android_oem_data1[GTS_IDX])) {
			struct game_task_struct *gts = alloc_init_gts(p);

			if (gts) {
				smp_wmb();
				WRITE_ONCE(p->android_oem_data1[GTS_IDX], (u64)(uintptr_t)gts);
			}
		}
	}
	rcu_read_unlock();
}

int game_oem_data_init(void)
{
	int ret;

	BUILD_BUG_ON(ARRAY_SIZE(((struct task_struct *)0)->android_oem_data1) <= GTS_IDX);

	game_task_struct_cachep = kmem_cache_create("game_task_struct",
			sizeof(struct game_task_struct), 0,
			SLAB_ACCOUNT, NULL);
	if (!game_task_struct_cachep)
		return -ENOMEM;

	ret = register_trace_android_vh_dup_task_struct(android_vh_dup_task_struct_hook, NULL);
	if (ret)
		return ret;

	ret = register_trace_android_vh_free_task(android_vh_free_task_hook, NULL);
	if (ret) {
		unregister_trace_android_vh_dup_task_struct(android_vh_dup_task_struct_hook, NULL);
		return ret;
	}

	alloc_gts_for_existing_threads();
	return 0;
}

void game_oem_data_exit(void)
{
	unregister_trace_android_vh_dup_task_struct(android_vh_dup_task_struct_hook, NULL);
	unregister_trace_android_vh_free_task(android_vh_free_task_hook, NULL);
}
