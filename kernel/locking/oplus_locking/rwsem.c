// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/rcupdate.h>
#include <linux/sched.h>
#include <linux/sched/clock.h>
#include <linux/sched/rt.h>
#include <linux/list.h>
#include <linux/rwsem.h>
#include <linux/jiffies.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/rwsem.h>
#include <trace/hooks/dtask.h>
#include "locking_main.h"
#ifdef CONFIG_OPLUS_LOCKING_OSQ
#include "rwsem.h"
#endif

#define RWSEM_READER_OWNED	(1UL << 0)
#define RWSEM_RD_NONSPINNABLE	(1UL << 1)
#define RWSEM_WR_NONSPINNABLE	(1UL << 2)
#define RWSEM_NONSPINNABLE	(RWSEM_RD_NONSPINNABLE | RWSEM_WR_NONSPINNABLE)
#define RWSEM_OWNER_FLAGS_MASK	(RWSEM_READER_OWNED | RWSEM_NONSPINNABLE)

#define RWSEM_WRITER_LOCKED	(1UL << 0)
#define RWSEM_WRITER_MASK	RWSEM_WRITER_LOCKED
#define RWSEM_FLAG_WAITERS	(1UL << 1)
#define RWSEM_FLAG_HANDOFF	(1UL << 2)

#define WAIT_TIMEOUT_MS		5000

#define rwsem_first_waiter(sem) \
	list_first_entry(&(sem)->wait_list, struct rwsem_waiter, list)

static inline bool rwsem_test_oflags(struct rw_semaphore *sem, long flags)
{
	return (atomic_long_read(&sem->owner) & flags) != 0;
}

static inline bool is_rwsem_reader_owned(struct rw_semaphore *sem)
{
#if IS_ENABLED(CONFIG_DEBUG_RWSEMS)
	long count = atomic_long_read(&sem->count);

	if (count & RWSEM_WRITER_MASK)
		return false;
#endif
	return rwsem_test_oflags(sem, RWSEM_READER_OWNED);
}

static inline struct task_struct *
rwsem_owner_flags(struct rw_semaphore *sem, unsigned long *pflags)
{
	unsigned long owner = atomic_long_read(&sem->owner);

	*pflags = owner & RWSEM_OWNER_FLAGS_MASK;
	return (struct task_struct *)(owner & ~RWSEM_OWNER_FLAGS_MASK);
}

static bool rwsem_list_add_ux(struct list_head *entry, struct list_head *head,
			      bool skip_first)
{
	struct list_head *pos, *n;
	struct rwsem_waiter *waiter, *ux_waiter;

	if (!entry || !head)
		return false;

	ux_waiter = list_entry(entry, struct rwsem_waiter, list);
	pos = (skip_first && !list_empty(head)) ? head->next->next : head->next;

	for (; pos != head; pos = n) {
		n = pos->next;
		waiter = list_entry(pos, struct rwsem_waiter, list);
		if (!waiter->task)
			continue;

		if (waiter->task->prio > MAX_RT_PRIO && !test_task_ux(waiter->task)) {
			list_add(entry, waiter->list.prev);
			ux_waiter->timeout = waiter->timeout;
			return true;
		}
	}

	list_add_tail(entry, head);
	return true;
}

static void rwsem_set_inherit_ux(struct rw_semaphore *sem)
{
	bool is_ux = test_set_inherit_ux(current);
	bool is_rt = rt_prio(current->prio);
	int inherit_type;
	unsigned long flags = 0;
	struct task_struct *owner;

	rcu_read_lock();
	if (is_rwsem_reader_owned(sem))
		goto out;
	owner = rwsem_owner_flags(sem, &flags);

	if ((is_ux || is_rt) && owner && !(owner->flags & PF_EXITING) &&
	    !test_inherit_ux(owner, INHERIT_UX_RWSEM)) {
		inherit_type = is_ux ? oplus_get_ux_state(current) : SA_TYPE_LIGHT;
		cond_trace_printk(locking_opt_debug(LK_DEBUG_FTRACE),
			"task:%s pid:%d rt:%d set rwsem owner ux type=%d\n",
			current->comm, current->pid, is_rt, inherit_type);
		set_inherit_ux(owner, INHERIT_UX_RWSEM,
			       oplus_get_ux_depth(current), inherit_type);
	}
out:
	rcu_read_unlock();
}

static void rwsem_unset_inherit_ux(struct rw_semaphore *sem)
{
	if (test_inherit_ux(current, INHERIT_UX_RWSEM))
		unset_inherit_ux(current, INHERIT_UX_RWSEM);
}

static bool test_wait_timeout(struct rw_semaphore *sem)
{
	struct rwsem_waiter *waiter;
	long count;

	if (!sem)
		return false;

	count = atomic_long_read(&sem->count);
	if (!(count & RWSEM_FLAG_WAITERS) || list_empty(&sem->wait_list))
		return false;

	waiter = rwsem_first_waiter(sem);
	if (!waiter || !waiter->task)
		return false;

	return time_is_before_jiffies(waiter->timeout + msecs_to_jiffies(WAIT_TIMEOUT_MS));
}

static void __android_vh_alter_rwsem_list_add_handler(struct rwsem_waiter *waiter,
						      struct rw_semaphore *sem,
						      bool *already_on_list)
{
	bool ret = false;
	bool handoff_set = false;

	if (unlikely(!locking_opt_enable(LK_RWSEM_ENABLE)))
		return;

	if (!waiter || !sem || !already_on_list || *already_on_list)
		return;

	/* Avoid moving read-waiter ahead of write-waiter */
	if (waiter->type == RWSEM_WAITING_FOR_READ)
		return;

	if (!test_task_ux(waiter->task))
		return;

	if (test_wait_timeout(sem))
		return;

	if (atomic_long_read(&sem->count) & RWSEM_FLAG_HANDOFF)
		handoff_set = true;

	if (!handoff_set && !list_empty(&sem->wait_list))
		handoff_set = rwsem_first_waiter(sem)->handoff_set;

	ret = rwsem_list_add_ux(&waiter->list, &sem->wait_list, handoff_set);

	if (ret)
		*already_on_list = true;
}

#ifdef CONFIG_OPLUS_LOCKING_OSQ
static void rwsem_update_ux_cnt_when_add(struct rw_semaphore *sem)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_rw_semaphore *osem = get_oplus_rw_semaphore(sem);

	if (unlikely(!ots))
		return;

	ots->lkinfo.is_block_ux =
		(ots->ux_state & SCHED_ASSIST_UX_MASK) || (current->prio < MAX_RT_PRIO);
	if (ots->lkinfo.is_block_ux)
		atomic_long_inc(&osem->count);
}

static void rwsem_update_ux_cnt_when_remove(struct rw_semaphore *sem)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_rw_semaphore *osem = get_oplus_rw_semaphore(sem);

	if (unlikely(!ots))
		return;

	if (ots->lkinfo.is_block_ux) {
		atomic_long_dec_if_positive(&osem->count);
		ots->lkinfo.is_block_ux = false;
	}
}
#endif

static void android_vh_alter_rwsem_list_add_handler(void *unused,
						    struct rwsem_waiter *waiter,
						    struct rw_semaphore *sem,
						    bool *already_on_list)
{
	if (likely(locking_opt_enable(LK_RWSEM_ENABLE)))
		__android_vh_alter_rwsem_list_add_handler(waiter, sem, already_on_list);

#ifdef CONFIG_OPLUS_LOCKING_OSQ
	if (likely(locking_opt_enable(LK_OSQ_ENABLE)))
		rwsem_update_ux_cnt_when_add(sem);
#endif
}

static void android_vh_rwsem_wake_handler(void *unused, struct rw_semaphore *sem)
{
	if (unlikely(!locking_opt_enable(LK_RWSEM_ENABLE)))
		return;

	rwsem_set_inherit_ux(sem);
}

static void android_vh_rwsem_wake_finish_handler(void *unused, struct rw_semaphore *sem)
{
	rwsem_unset_inherit_ux(sem);
}

static void android_vh_rwsem_downgrade_wake_finish_handler(void *unused,
							   struct rw_semaphore *sem)
{
	rwsem_unset_inherit_ux(sem);
}

#ifdef CONFIG_OPLUS_LOCKING_OSQ
static int rwsem_opt_spin_time_threshold = NSEC_PER_USEC * 15;
static int rwsem_ux_opt_spin_time_threshold = NSEC_PER_USEC * 40;
static atomic_long_t rwsem_opt_spin_total_cnt = ATOMIC_LONG_INIT(0);
static atomic_long_t rwsem_opt_spin_timeout_exit_cnt = ATOMIC_LONG_INIT(0);
module_param(rwsem_opt_spin_time_threshold, int, 0644);
module_param(rwsem_ux_opt_spin_time_threshold, int, 0644);

static void android_vh_rwsem_opt_spin_start_handler(void *unused,
						    struct rw_semaphore *sem,
						    bool *time_out, int *cnt,
						    bool chk_only)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	u64 delta;

	if (unlikely(!locking_opt_enable(LK_OSQ_ENABLE) || IS_ERR_OR_NULL(ots)))
		return;

	if (!ots->lkinfo.opt_spin_start_time) {
		if (chk_only)
			return;
		atomic_long_inc(&rwsem_opt_spin_total_cnt);
		ots->lkinfo.opt_spin_start_time = sched_clock();
		return;
	}

	++(*cnt);
	if ((*cnt) & 0xf)
		return;

	delta = sched_clock() - ots->lkinfo.opt_spin_start_time;
	if (((ots->ux_state & SCHED_ASSIST_UX_MASK) && delta > rwsem_ux_opt_spin_time_threshold) ||
	    (!(ots->ux_state & SCHED_ASSIST_UX_MASK) && delta > rwsem_opt_spin_time_threshold)) {
		atomic_long_inc(&rwsem_opt_spin_timeout_exit_cnt);
		*time_out = true;
	}
}

static void android_vh_rwsem_opt_spin_finish_handler(void *unused,
						     struct rw_semaphore *sem,
						     bool taken)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	if (likely(ots->lkinfo.opt_spin_start_time))
		ots->lkinfo.opt_spin_start_time = 0;
}

#define MAX_VALID_COUNT		1000
static void android_vh_rwsem_can_spin_on_owner_handler(void *unused,
						       struct rw_semaphore *sem,
						       bool *ret)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);
	struct oplus_rw_semaphore *osem = get_oplus_rw_semaphore(sem);
	long block_ux_cnt;

	if (unlikely(!locking_opt_enable(LK_OSQ_ENABLE) || !ots))
		return;

	if ((ots->ux_state & SCHED_ASSIST_UX_MASK) || current->prio < MAX_RT_PRIO)
		return;

	block_ux_cnt = atomic_long_read(&osem->count);
	if (block_ux_cnt > 0 && block_ux_cnt < MAX_VALID_COUNT)
		*ret = false;
}
#endif

static void android_vh_rwsem_read_wait_finish_handler(void *unused, struct rw_semaphore *sem)
{
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	rwsem_update_ux_cnt_when_remove(sem);
#endif
}

static void android_vh_rwsem_write_wait_finish_handler(void *unused, struct rw_semaphore *sem)
{
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	rwsem_update_ux_cnt_when_remove(sem);
#endif
}

void register_rwsem_vendor_hooks(void)
{
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	BUILD_BUG_ON(sizeof(struct oplus_rw_semaphore) >
		     sizeof(((struct rw_semaphore *)0)->android_oem_data1));
#endif
	register_trace_android_vh_alter_rwsem_list_add(
			android_vh_alter_rwsem_list_add_handler, NULL);
	register_trace_android_vh_rwsem_wake(
			android_vh_rwsem_wake_handler, NULL);
	register_trace_android_vh_rwsem_wake_finish(
			android_vh_rwsem_wake_finish_handler, NULL);
	register_trace_android_vh_rwsem_downgrade_wake_finish(
			android_vh_rwsem_downgrade_wake_finish_handler, NULL);
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	register_trace_android_vh_rwsem_opt_spin_start(
			android_vh_rwsem_opt_spin_start_handler, NULL);
	register_trace_android_vh_rwsem_opt_spin_finish(
			android_vh_rwsem_opt_spin_finish_handler, NULL);
	register_trace_android_vh_rwsem_can_spin_on_owner(
			android_vh_rwsem_can_spin_on_owner_handler, NULL);
#endif
	register_trace_android_vh_rwsem_read_wait_finish(
			android_vh_rwsem_read_wait_finish_handler, NULL);
	register_trace_android_vh_rwsem_write_wait_finish(
			android_vh_rwsem_write_wait_finish_handler, NULL);
}

void unregister_rwsem_vendor_hooks(void)
{
	unregister_trace_android_vh_alter_rwsem_list_add(
			android_vh_alter_rwsem_list_add_handler, NULL);
	unregister_trace_android_vh_rwsem_wake(
			android_vh_rwsem_wake_handler, NULL);
	unregister_trace_android_vh_rwsem_wake_finish(
			android_vh_rwsem_wake_finish_handler, NULL);
	unregister_trace_android_vh_rwsem_downgrade_wake_finish(
			android_vh_rwsem_downgrade_wake_finish_handler, NULL);
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	unregister_trace_android_vh_rwsem_opt_spin_start(
			android_vh_rwsem_opt_spin_start_handler, NULL);
	unregister_trace_android_vh_rwsem_opt_spin_finish(
			android_vh_rwsem_opt_spin_finish_handler, NULL);
	unregister_trace_android_vh_rwsem_can_spin_on_owner(
			android_vh_rwsem_can_spin_on_owner_handler, NULL);
#endif
	unregister_trace_android_vh_rwsem_read_wait_finish(
			android_vh_rwsem_read_wait_finish_handler, NULL);
	unregister_trace_android_vh_rwsem_write_wait_finish(
			android_vh_rwsem_write_wait_finish_handler, NULL);
}
