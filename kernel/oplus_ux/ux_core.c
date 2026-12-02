// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * KMI-safe OnePlus UX Task Assist Core (zero android_rvh_* hooks).
 */

#define pr_fmt(fmt) "oplus_ux: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/cputime.h>
#include <linux/sched/task.h>
#include <linux/sched/signal.h>
#include <linux/slab.h>
#include <linux/cgroup.h>
#include <linux/kernfs.h>
#include <linux/jiffies.h>
#include <linux/string.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/sched.h>
#include <trace/hooks/signal.h>
#include "../sched/sched.h"

#define INHERIT_UX_SEC_WIDTH		8
#define INHERIT_UX_MASK_BASE		0x00000000ffULL
#define inherit_ux_offset_of(type)	((type) * INHERIT_UX_SEC_WIDTH)
#define inherit_ux_mask_of(type)	(INHERIT_UX_MASK_BASE << inherit_ux_offset_of(type))
#define inherit_ux_get_bits(val, type)	(((u64)(val) & inherit_ux_mask_of(type)) >> inherit_ux_offset_of(type))
#define inherit_ux_value(type, val)	((u64)(val) << inherit_ux_offset_of(type))

static struct kmem_cache *oplus_task_struct_cachep;

static int ux_state_to_priority(int ux_state)
{
	int prio = (ux_state & SCHED_ASSIST_UX_PRIORITY_MASK) >> SCHED_ASSIST_UX_PRIORITY_SHIFT;

	if (prio > 0)
		return prio;
	if (ux_state & SA_TYPE_SWIFT)
		return 10;
	if (ux_state & SA_TYPE_ANIMATOR)
		return 8;
	if (ux_state & SA_TYPE_LIGHT)
		return 6;
	if (ux_state & SA_TYPE_HEAVY)
		return 4;
	if (ux_state & SA_TYPE_LISTPICK)
		return 2;
	return -1;
}

static int ux_type_to_nice(int ux_state)
{
	if (ux_state & SA_TYPE_SWIFT)
		return -20;
	if (ux_state & SA_TYPE_ANIMATOR)
		return -16;
	if (ux_state & SA_TYPE_LIGHT)
		return -12;
	if (ux_state & SA_TYPE_HEAVY)
		return -8;
	if (ux_state & SA_TYPE_LISTPICK)
		return -4;
	return -1;
}

bool im_mali(const char *comm)
{
	return comm && strstr(comm, "mali-cmar-backe") != NULL;
}

static bool task_in_cgroup_name(struct task_struct *p, const char *target)
{
	struct cgroup_subsys_state *css;
	const char *name;
	bool match = false;

	if (!p || !target)
		return false;

	rcu_read_lock();
#ifdef CONFIG_CGROUP_SCHED
	css = task_css(p, cpu_cgrp_id);
#elif defined(CONFIG_CPUSETS)
	css = task_css(p, cpuset_cgrp_id);
#else
	css = NULL;
#endif
	if (css && css->cgroup && css->cgroup->kn) {
		name = css->cgroup->kn->name;
		if (name && !strcmp(name, target))
			match = true;
	}
	rcu_read_unlock();

	return match;
}

bool ta_task(struct task_struct *p)
{
	if (!p)
		return false;
	if (save_top_app_tgid > 0 && p->tgid == save_top_app_tgid)
		return true;
	return task_in_cgroup_name(p, "top-app");
}

bool fg_task(struct task_struct *p)
{
	return task_in_cgroup_name(p, "foreground");
}

bool bg_task(struct task_struct *p)
{
	return task_in_cgroup_name(p, "background");
}

void set_im_flag_with_bit(int im_flag, struct task_struct *task)
{
	struct oplus_task_struct *ots;

	if (im_flag < 0 || !task)
		return;

	ots = get_oplus_task_struct(task);
	if (IS_ERR_OR_NULL(ots))
		return;

	if (im_flag < IM_FLAG_CLEAR) {
		if (im_flag < BITS_PER_LONG)
			set_bit(im_flag, &ots->im_flag);
	} else {
		int bit = im_flag - IM_FLAG_CLEAR;

		if (bit >= 0 && bit < BITS_PER_LONG)
			clear_bit(bit, &ots->im_flag);
	}
}

void oplus_set_ux_state_lock(struct task_struct *t, int ux_state,
			     int inherit_type, bool need_lock_rq)
{
	struct rq *rq;
	struct rq_flags flags;
	struct oplus_task_struct *ots;
	bool need_lock_pi = (inherit_type != INHERIT_UX_PIFUTEX);

	if (!t)
		return;

	if (need_lock_rq && need_lock_pi)
		rq = task_rq_lock(t, &flags);
	else if (need_lock_rq && !need_lock_pi)
		rq = __task_rq_lock(t, &flags);
	else
		rq = task_rq(t);

	ots = get_oplus_task_struct(t);
	if (IS_ERR_OR_NULL(ots))
		goto out;

	if (inherit_type == -1) {
		if (ux_state & SCHED_ASSIST_UX_MASK) {
			if (ots->ux_state & SA_TYPE_INHERIT)
				ots->sub_ux_state = ots->ux_state;
		} else {
			if (ots->ux_state & SA_TYPE_INHERIT) {
				goto out;
			} else if (ots->sub_ux_state & SCHED_ASSIST_UX_MASK) {
				ux_state = ots->sub_ux_state;
				ots->sub_ux_state = 0;
			}
		}
	} else {
		if (ux_state & SCHED_ASSIST_UX_MASK) {
			if ((ots->ux_state & SCHED_ASSIST_UX_MASK) &&
			    !(ots->ux_state & SA_TYPE_INHERIT)) {
				ots->sub_ux_state = ux_state;
				goto out;
			}
		} else {
			if (!(ots->ux_state & SA_TYPE_INHERIT)) {
				if (ots->sub_ux_state & SCHED_ASSIST_UX_MASK)
					ots->sub_ux_state = ux_state;
				goto out;
			}
		}
	}

	if (ux_state == ots->ux_state)
		goto out;

	WRITE_ONCE(ots->ux_state, ux_state);
	ots->ux_priority = ux_state_to_priority(ux_state);
	ots->ux_nice = ux_type_to_nice(ux_state);

out:
	if (need_lock_rq && need_lock_pi)
		task_rq_unlock(rq, t, &flags);
	else if (need_lock_rq && !need_lock_pi)
		__task_rq_unlock(rq, &flags);
}

bool test_task_ux(struct task_struct *task)
{
	if (unlikely(!global_sched_assist_enabled))
		return false;

	if (!task || !test_task_is_fair(task))
		return false;

	return (oplus_get_ux_state(task) & SCHED_ASSIST_UX_MASK) != 0;
}

int get_ux_state_type(struct task_struct *task)
{
	struct oplus_task_struct *ots;

	if (!task || !test_task_is_fair(task))
		return UX_STATE_INVALID;

	ots = get_oplus_task_struct(task);
	if (IS_ERR_OR_NULL(ots))
		return UX_STATE_NONE;

	if ((READ_ONCE(ots->ux_state) & SCHED_ASSIST_UX_MASK) &&
	    (READ_ONCE(ots->sub_ux_state) & SCHED_ASSIST_UX_MASK))
		return UX_STATE_COMBINED;

	if (READ_ONCE(ots->ux_state) & SCHED_ASSIST_UX_MASK)
		return (READ_ONCE(ots->ux_state) & SA_TYPE_INHERIT) ?
			UX_STATE_INHERIT : UX_STATE_STATIC;

	return UX_STATE_NONE;
}

bool test_inherit_ux(struct task_struct *task, int type)
{
	s64 inherit_ux;

	if (!task || type < 0 || type >= INHERIT_UX_MAX)
		return false;

	inherit_ux = oplus_get_inherit_ux(task);
	return inherit_ux_get_bits(inherit_ux, type) > 0;
}

static inline void inherit_ux_inc(struct task_struct *task, int type)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(task);

	if (IS_ERR_OR_NULL(ots))
		return;

	atomic64_add(inherit_ux_value(type, 1), &ots->inherit_ux);
}

static inline void inherit_ux_sub(struct task_struct *task, int type, int value)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(task);

	if (IS_ERR_OR_NULL(ots))
		return;

	atomic64_sub(inherit_ux_value(type, value), &ots->inherit_ux);
}

void inc_inherit_ux_refs(struct task_struct *task, int type)
{
	if (!task || type < 0 || type >= INHERIT_UX_MAX)
		return;
	inherit_ux_inc(task, type);
}

bool test_set_inherit_ux(struct task_struct *tsk)
{
	return tsk && test_task_ux(tsk) && (oplus_get_ux_depth(tsk) < UX_DEPTH_MAX);
}

void set_inherit_ux(struct task_struct *task, int type, int depth, int inherit_val)
{
	struct oplus_task_struct *ots;

	if (!task || type < 0 || type >= INHERIT_UX_MAX)
		return;

	ots = get_oplus_task_struct(task);
	if (IS_ERR_OR_NULL(ots))
		return;

	if (type != INHERIT_UX_PIFUTEX && !test_task_is_fair(task))
		return;

	inherit_ux_inc(task, type);
	oplus_set_ux_depth(task, depth + 1);
	oplus_set_ux_state_lock(task,
		(inherit_val & (SCHED_ASSIST_UX_PRIORITY_MASK | SCHED_ASSIST_UX_MASK)) | SA_TYPE_INHERIT,
		type, true);
	oplus_set_inherit_ux_start(task, jiffies_to_nsecs(jiffies));
}

void reset_inherit_ux(struct task_struct *inherit_task, struct task_struct *ux_task,
		      int reset_type)
{
	int reset_depth, reset_inherit, ux_state;

	if (!inherit_task || !ux_task || reset_type < 0 || reset_type >= INHERIT_UX_MAX)
		return;

	reset_inherit = oplus_get_ux_state(ux_task);
	reset_depth = oplus_get_ux_depth(ux_task);

	if (!test_inherit_ux(inherit_task, reset_type) || !(reset_inherit & SA_TYPE_ANIMATOR))
		return;

	ux_state = (oplus_get_inherited_ux_state(inherit_task) & ~SCHED_ASSIST_UX_MASK) |
		   reset_inherit | SA_TYPE_INHERIT;
	oplus_set_ux_depth(inherit_task, reset_depth + 1);
	oplus_set_ux_state_lock(inherit_task, ux_state, reset_type, true);
}

void unset_inherit_ux_value(struct task_struct *task, int type, int value)
{
	s64 inherit_ux;
	struct oplus_task_struct *ots;

	if (!task || type < 0 || type >= INHERIT_UX_MAX)
		return;

	inherit_ux_sub(task, type, value);
	inherit_ux = oplus_get_inherit_ux(task);
	if (inherit_ux > 0)
		return;

	if (inherit_ux < 0)
		oplus_set_inherit_ux(task, 0);

	ots = get_oplus_task_struct(task);
	if (IS_ERR_OR_NULL(ots))
		return;

	ots->ux_depth = 0;
	oplus_set_ux_state_lock(task, 0, type, true);
}

void unset_inherit_ux(struct task_struct *task, int type)
{
	unset_inherit_ux_value(task, type, 1);
}

void clear_all_inherit_type(struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	if (IS_ERR_OR_NULL(ots))
		return;

	atomic64_set(&ots->inherit_ux, 0);
	ots->ux_depth = 0;
	oplus_set_ux_state_lock(p, 0, INHERIT_UX_MAX, true);
}

static void init_oplus_task_struct_ctor(void *ptr)
{
	struct oplus_task_struct *ots = ptr;

	memset(ots, 0, sizeof(*ots));
	atomic64_set(&ots->inherit_ux, 0);
	ots->ux_priority = -1;
	ots->ux_nice = -1;
	INIT_LIST_HEAD(&ots->lkinfo.node);
}

static void oplus_ux_dup_task_struct_handler(void *unused,
					     struct task_struct *tsk,
					     struct task_struct *orig)
{
	struct oplus_task_struct *ots, *orig_ots;

	if (!tsk || !orig)
		return;

	if (!IS_ERR_OR_NULL((void *)(uintptr_t)READ_ONCE(tsk->android_oem_data1[OTS_IDX])))
		return;

	ots = kmem_cache_alloc(oplus_task_struct_cachep, GFP_ATOMIC);
	if (!ots)
		return;

	init_oplus_task_struct_ctor(ots);
	ots->task = tsk;

	orig_ots = get_oplus_task_struct(orig);
	if (!IS_ERR_OR_NULL(orig_ots) &&
	    test_bit(IM_FLAG_RENDER_THREAD, &orig_ots->im_flag) &&
	    !strcmp(orig->comm, "RenderThread")) {
		set_bit(IM_FLAG_RENDER_THREAD, &ots->im_flag);
	}

	smp_wmb();
	WRITE_ONCE(tsk->android_oem_data1[OTS_IDX], (u64)(uintptr_t)ots);
}

static void oplus_ux_free_task_handler(void *unused, struct task_struct *tsk)
{
	struct oplus_task_struct *ots;

	if (!tsk)
		return;

	ots = (struct oplus_task_struct *)(uintptr_t)READ_ONCE(tsk->android_oem_data1[OTS_IDX]);
	if (IS_ERR_OR_NULL(ots))
		return;

	WRITE_ONCE(tsk->android_oem_data1[OTS_IDX], 0);
	smp_mb();

	ots->task = NULL;
	ots->im_flag = 0;
	kmem_cache_free(oplus_task_struct_cachep, ots);
}

static void oplus_ux_exit_signal_handler(void *unused, struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	if (IS_ERR_OR_NULL(ots))
		return;

	WRITE_ONCE(ots->ux_state, 0);
	WRITE_ONCE(ots->sub_ux_state, 0);
	atomic64_set(&ots->inherit_ux, 0);
	ots->ux_depth = 0;
}

static void alloc_ots_for_existing_threads(void)
{
	struct task_struct *g, *p;
	int cpu;

	read_lock(&tasklist_lock);
	for_each_process_thread(g, p) {
		if (!READ_ONCE(p->android_oem_data1[OTS_IDX])) {
			struct oplus_task_struct *ots =
				kmem_cache_alloc(oplus_task_struct_cachep, GFP_ATOMIC);
			if (ots) {
				init_oplus_task_struct_ctor(ots);
				ots->task = p;
				smp_wmb();
				WRITE_ONCE(p->android_oem_data1[OTS_IDX], (u64)(uintptr_t)ots);
			}
		}
	}
	read_unlock(&tasklist_lock);

	for_each_possible_cpu(cpu) {
		struct rq *rq = cpu_rq(cpu);
		struct task_struct *idle = rq->idle;

		if (idle && !READ_ONCE(idle->android_oem_data1[OTS_IDX])) {
			struct oplus_task_struct *ots =
				kmem_cache_alloc(oplus_task_struct_cachep, GFP_ATOMIC);
			if (ots) {
				init_oplus_task_struct_ctor(ots);
				ots->task = idle;
				smp_wmb();
				WRITE_ONCE(idle->android_oem_data1[OTS_IDX], (u64)(uintptr_t)ots);
			}
		}
	}
}

static int __init oplus_ux_core_init(void)
{
	int ret;

	BUILD_BUG_ON(sizeof(((struct task_struct *)0)->android_oem_data1) < sizeof(u64));

	oplus_task_struct_cachep = kmem_cache_create("oplus_task_struct",
			sizeof(struct oplus_task_struct), 0,
			SLAB_PANIC | SLAB_ACCOUNT, init_oplus_task_struct_ctor);

	ret = register_trace_android_vh_dup_task_struct(oplus_ux_dup_task_struct_handler, NULL);
	if (ret) {
		pr_err("register android_vh_dup_task_struct failed: %d\n", ret);
		return ret;
	}

	ret = register_trace_android_vh_free_task(oplus_ux_free_task_handler, NULL);
	if (ret) {
		pr_err("register android_vh_free_task failed: %d\n", ret);
		unregister_trace_android_vh_dup_task_struct(oplus_ux_dup_task_struct_handler, NULL);
		return ret;
	}

	register_trace_android_vh_exit_signal(oplus_ux_exit_signal_handler, NULL);

	alloc_ots_for_existing_threads();
	oplus_ux_sysfs_init();

	pr_info("initialized successfully (KMI-safe, zero RVH hooks)\n");
	return 0;
}
subsys_initcall(oplus_ux_core_init);
