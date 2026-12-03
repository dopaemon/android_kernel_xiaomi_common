// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/rcupdate.h>
#include <linux/sched/clock.h>
#include <linux/sched/rt.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/dtask.h>
#include "../mutex.h"
#include "locking_main.h"
#ifdef CONFIG_OPLUS_LOCKING_OSQ
#include "mutex.h"
#endif

#define MUTEX_FLAG_WAITERS	0x01
#define MUTEX_FLAG_HANDOFF	0x02
#define MUTEX_FLAG_PICKUP	0x04
#define MUTEX_FLAGS		0x07

static inline struct task_struct *oplus_mutex_owner(struct mutex *lock)
{
	return (struct task_struct *)(atomic_long_read(&lock->owner) & ~MUTEX_FLAGS);
}

static void mutex_list_add_ux(struct list_head *entry, struct list_head *head)
{
	struct list_head *pos = NULL, *n = NULL;
	struct mutex_waiter *waiter;

	list_for_each_safe(pos, n, head) {
		waiter = list_entry(pos, struct mutex_waiter, list);
		if (!rt_prio(waiter->task->prio) && !test_task_ux(waiter->task)) {
			list_add(entry, waiter->list.prev);
			return;
		}
	}

	if (pos == head)
		list_add_tail(entry, head);
}

static bool mutex_list_add(struct task_struct *task, struct mutex_waiter *waiter,
			   struct list_head *head, struct mutex *lock)
{
	if (!waiter || !head || !lock)
		return false;

	/* Never reorder ww_mutex wait lists or cut ahead of a HANDOFF/PICKUP waiter */
	if (head != &lock->wait_list || waiter->ww_ctx != NULL)
		return false;

	if (atomic_long_read(&lock->owner) & (MUTEX_FLAG_HANDOFF | MUTEX_FLAG_PICKUP))
		return false;

	if (test_task_ux(task)) {
		mutex_list_add_ux(&waiter->list, head);
		return true;
	}

	return false;
}

static void mutex_set_inherit_ux(struct mutex *lock, struct task_struct *task)
{
	bool is_ux, is_rt;
	struct task_struct *owner;

	if (!lock)
		return;

	is_ux = test_set_inherit_ux(task);
	is_rt = rt_prio(task->prio);

	rcu_read_lock();
	owner = oplus_mutex_owner(lock);

	if ((is_ux || is_rt) && owner && !(owner->flags & PF_EXITING) &&
	    !test_inherit_ux(owner, INHERIT_UX_MUTEX)) {
		if (is_ux)
			set_inherit_ux(owner, INHERIT_UX_MUTEX,
				       oplus_get_ux_depth(task),
				       oplus_get_ux_state(task));
		else
			set_inherit_ux(owner, INHERIT_UX_MUTEX,
				       oplus_get_ux_depth(task), SA_TYPE_LIGHT);
	}
	rcu_read_unlock();
}

static void mutex_unset_inherit_ux(struct mutex *lock, struct task_struct *task)
{
	if (test_inherit_ux(task, INHERIT_UX_MUTEX))
		unset_inherit_ux(task, INHERIT_UX_MUTEX);
}

#ifdef CONFIG_OPLUS_LOCKING_OSQ
static void mutex_update_ux_cnt_when_add(struct mutex *lock)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_mutex *om = get_oplus_mutex(lock);

	if (unlikely(!ots))
		return;

	ots->lkinfo.is_block_ux =
		(ots->ux_state & SCHED_ASSIST_UX_MASK) || (current->prio < MAX_RT_PRIO);
	if (ots->lkinfo.is_block_ux)
		atomic_long_inc(&om->count);
}

static void mutex_update_ux_cnt_when_remove(struct mutex *lock)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_mutex *om = get_oplus_mutex(lock);

	if (unlikely(!ots))
		return;

	if (ots->lkinfo.is_block_ux) {
		atomic_long_dec_if_positive(&om->count);
		ots->lkinfo.is_block_ux = false;
	}
}
#endif

static void android_vh_alter_mutex_list_add_handler(void *unused, struct mutex *lock,
						    struct mutex_waiter *waiter,
						    struct list_head *list,
						    bool *already_on_list)
{
	if (likely(locking_opt_enable(LK_MUTEX_ENABLE)) &&
	    already_on_list && !*already_on_list) {
		if (mutex_list_add(current, waiter, list, lock))
			*already_on_list = true;
	}

#ifdef CONFIG_OPLUS_LOCKING_OSQ
	if (likely(locking_opt_enable(LK_OSQ_ENABLE)))
		mutex_update_ux_cnt_when_add(lock);
#endif
}

static void android_vh_mutex_wait_start_handler(void *unused, struct mutex *lock)
{
	if (unlikely(!locking_opt_enable(LK_MUTEX_ENABLE)))
		return;

	mutex_set_inherit_ux(lock, current);
}

static void android_vh_mutex_wait_finish_handler(void *unused, struct mutex *lock)
{
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	mutex_update_ux_cnt_when_remove(lock);
#endif
}

static void android_vh_mutex_unlock_slowpath_handler(void *unused, struct mutex *lock)
{
	mutex_unset_inherit_ux(lock, current);
}

#ifdef CONFIG_OPLUS_LOCKING_OSQ
static int mutex_opt_spin_time_threshold = NSEC_PER_USEC * 60;
static int mutex_ux_opt_spin_time_threshold = NSEC_PER_USEC * 100;
static atomic_long_t mutex_opt_spin_total_cnt = ATOMIC_LONG_INIT(0);
static atomic_long_t mutex_opt_spin_timeout_exit_cnt = ATOMIC_LONG_INIT(0);
module_param(mutex_opt_spin_time_threshold, int, 0644);
module_param(mutex_ux_opt_spin_time_threshold, int, 0644);

static void android_vh_mutex_opt_spin_start_handler(void *unused, struct mutex *lock,
						    bool *time_out, int *cnt)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	u64 delta;

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	if (unlikely(!locking_opt_enable(LK_OSQ_ENABLE)))
		return;

	if (!ots->lkinfo.opt_spin_start_time) {
		atomic_long_inc(&mutex_opt_spin_total_cnt);
		ots->lkinfo.opt_spin_start_time = sched_clock();
		return;
	}

	++(*cnt);
	if ((*cnt) & 0xf)
		return;

	delta = sched_clock() - ots->lkinfo.opt_spin_start_time;
	if (((ots->ux_state & SCHED_ASSIST_UX_MASK) && delta > mutex_ux_opt_spin_time_threshold) ||
	    (!(ots->ux_state & SCHED_ASSIST_UX_MASK) && delta > mutex_opt_spin_time_threshold)) {
		atomic_long_inc(&mutex_opt_spin_timeout_exit_cnt);
		*time_out = true;
	}
}

static void android_vh_mutex_opt_spin_finish_handler(void *unused, struct mutex *lock,
						     bool taken)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	if (likely(ots->lkinfo.opt_spin_start_time))
		ots->lkinfo.opt_spin_start_time = 0;
}

#define MAX_VALID_COUNT		1000
static void android_vh_mutex_can_spin_on_owner_handler(void *unused, struct mutex *lock,
						       int *retval)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_mutex *om = get_oplus_mutex(lock);
	long block_ux_cnt;

	if (unlikely(!locking_opt_enable(LK_OSQ_ENABLE) || !ots))
		return;

	if ((ots->ux_state & SCHED_ASSIST_UX_MASK) || current->prio < MAX_RT_PRIO)
		return;

	block_ux_cnt = atomic_long_read(&om->count);
	if (block_ux_cnt > 0 && block_ux_cnt < MAX_VALID_COUNT)
		*retval = 0;
}
#endif

void register_mutex_vendor_hooks(void)
{
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	BUILD_BUG_ON(sizeof(struct oplus_mutex) > sizeof(((struct mutex *)0)->android_oem_data1));
#endif
	register_trace_android_vh_alter_mutex_list_add(
			android_vh_alter_mutex_list_add_handler, NULL);
	register_trace_android_vh_mutex_wait_start(
			android_vh_mutex_wait_start_handler, NULL);
	register_trace_android_vh_mutex_wait_finish(
			android_vh_mutex_wait_finish_handler, NULL);
	register_trace_android_vh_mutex_unlock_slowpath(
			android_vh_mutex_unlock_slowpath_handler, NULL);
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	register_trace_android_vh_mutex_opt_spin_start(
			android_vh_mutex_opt_spin_start_handler, NULL);
	register_trace_android_vh_mutex_opt_spin_finish(
			android_vh_mutex_opt_spin_finish_handler, NULL);
	register_trace_android_vh_mutex_can_spin_on_owner(
			android_vh_mutex_can_spin_on_owner_handler, NULL);
#endif
}

void unregister_mutex_vendor_hooks(void)
{
	unregister_trace_android_vh_alter_mutex_list_add(
			android_vh_alter_mutex_list_add_handler, NULL);
	unregister_trace_android_vh_mutex_wait_start(
			android_vh_mutex_wait_start_handler, NULL);
	unregister_trace_android_vh_mutex_wait_finish(
			android_vh_mutex_wait_finish_handler, NULL);
	unregister_trace_android_vh_mutex_unlock_slowpath(
			android_vh_mutex_unlock_slowpath_handler, NULL);
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	unregister_trace_android_vh_mutex_opt_spin_start(
			android_vh_mutex_opt_spin_start_handler, NULL);
	unregister_trace_android_vh_mutex_opt_spin_finish(
			android_vh_mutex_opt_spin_finish_handler, NULL);
	unregister_trace_android_vh_mutex_can_spin_on_owner(
			android_vh_mutex_can_spin_on_owner_handler, NULL);
#endif
}
