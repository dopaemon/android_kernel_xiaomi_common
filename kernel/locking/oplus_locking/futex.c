// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/cputime.h>
#include <linux/sched/task.h>
#include <linux/hrtimer.h>
#include <linux/futex.h>
#include <linux/pid.h>
#include <linux/preempt.h>
#include <linux/uaccess.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/futex.h>
#include "../../sched/sched.h"
#include "../../futex/futex.h"
#include "locking_main.h"

#define oplus_preempt_enable_no_resched()	\
do {						\
	barrier();				\
	preempt_count_dec();			\
} while (0)

#define FUTEX_WAIT_NOTIFY_WAITER		15
#define FUTEX_WAITER_TOLERATE_THRESHOLD		200000000ULL /* 200ms */

#define INHERIT_SET				1
#define INHERIT_INC				2

#define NOTIFY_WAITER_SHIFT			16
#define NOTIFY_OWNER_MASK			((1UL << NOTIFY_WAITER_SHIFT) - 1)
#define FLAGS_OWNER_SHIFT			8

static atomic_long_t futex_ux_set_cnt = ATOMIC_LONG_INIT(0);
static atomic_long_t futex_ux_unset_cnt = ATOMIC_LONG_INIT(0);
static atomic_long_t futex_set_blocked_ux_cnt = ATOMIC_LONG_INIT(0);

static int futex_set_inherit_ux_refs(struct task_struct *holder,
				     struct task_struct *p, int waittype)
{
	bool set_ux, is_rt;
	int type;
	struct oplus_task_struct *ots;

	if (unlikely(!holder || !p))
		return 0;

	is_rt = test_task_is_rt(p);
	set_ux = test_set_inherit_ux(p) || is_rt;
	if (!set_ux)
		return 0;

	type = get_ux_state_type(holder);
	ots = get_oplus_task_struct(p);
	if (unlikely(IS_ERR_OR_NULL(ots)))
		return 0;

	if (type == UX_STATE_NONE || type == UX_STATE_STATIC) {
		if (READ_ONCE(holder->__state) & TASK_NORMAL)
			atomic_long_inc(&futex_set_blocked_ux_cnt);

		if (waittype & LOCK_GC_COND)
			set_inherit_ux(holder, INHERIT_UX_FUTEX, ots->ux_depth, SA_TYPE_HEAVY);
		else if (is_rt)
			set_inherit_ux(holder, INHERIT_UX_FUTEX, ots->ux_depth, SA_TYPE_LIGHT);
		else
			set_inherit_ux(holder, INHERIT_UX_FUTEX, ots->ux_depth, ots->ux_state);

		atomic_long_inc(&futex_ux_set_cnt);
		return INHERIT_SET;
	} else if (type == UX_STATE_INHERIT || type == UX_STATE_COMBINED) {
		if (READ_ONCE(holder->__state) & TASK_NORMAL)
			atomic_long_inc(&futex_set_blocked_ux_cnt);

		inc_inherit_ux_refs(holder, INHERIT_UX_FUTEX);
		atomic_long_inc(&futex_ux_set_cnt);
		return INHERIT_INC;
	}

	return 0;
}

static void futex_unset_inherit_ux_refs(struct task_struct *p, int value)
{
	if (test_inherit_ux(p, INHERIT_UX_FUTEX))
		unset_inherit_ux_value(p, INHERIT_UX_FUTEX, value);

	atomic_long_sub(value, &futex_ux_unset_cnt);
}

static inline bool curr_is_ux_thread(void)
{
	return test_task_ux(current);
}

static inline bool curr_is_rt_thread(void)
{
	return test_task_is_rt(current);
}

static inline bool curr_is_inherit_futex(void)
{
	return test_inherit_ux(current, INHERIT_UX_FUTEX);
}

static inline bool curr_is_ux_thread_nolimit(void)
{
	int state = get_ux_state_type(current);

	return state == UX_STATE_INHERIT ||
	       state == UX_STATE_STATIC ||
	       state == UX_STATE_COMBINED;
}

static bool boost_holder(struct task_struct *holder, struct task_struct *waiter,
			 int waittype)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(waiter);

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return false;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE)))
		return false;

	if (ots->lkinfo.ux_contrib)
		return true;

	if (futex_set_inherit_ux_refs(holder, waiter, waittype)) {
		ots->lkinfo.ux_contrib = true;
		return true;
	}

	return false;
}

static inline int oplus_match_futex(union futex_key *key1, union futex_key *key2)
{
	return key1 && key2 &&
	       key1->both.word == key2->both.word &&
	       key1->both.ptr == key2->both.ptr &&
	       key1->both.offset == key2->both.offset;
}

static struct task_struct *futex_find_task_by_pid(unsigned int pid)
{
	struct task_struct *p;

	if (pid == 0 || pid > PID_MAX_DEFAULT)
		return NULL;

	rcu_read_lock();
	p = find_task_by_vpid(pid);
	if (p)
		get_task_struct(p);
	rcu_read_unlock();

	return p;
}

static bool set_holder(struct task_struct *waiter, struct task_struct *holder,
		       int waittype)
{
	struct oplus_task_struct *ots;

	if (waiter->tgid == holder->tgid) {
		ots = get_oplus_task_struct(waiter);
		if (likely(!IS_ERR_OR_NULL(ots))) {
			ots->lkinfo.holder = holder;
			if (waittype != 0)
				ots->lkinfo.waittype = waittype;
			return true;
		}
	}

	put_task_struct(holder);
	return false;
}

static void futex_notify_waiter(unsigned long pid)
{
	struct task_struct *waiter, *holder = current;
	bool is_target;

	waiter = futex_find_task_by_pid(pid);
	if (!waiter)
		return;

	is_target = (test_task_ux(waiter) || test_task_is_rt(waiter)) && !curr_is_ux_thread();
	if (is_target) {
		get_task_struct(holder);
		if (set_holder(waiter, holder, 0))
			boost_holder(holder, waiter, 0);
	}

	put_task_struct(waiter);
}

static int get_lock_stats_grp_idx(struct task_struct *task)
{
	if (ta_task(task))
		return U_GRP_TOP_APP;
	if (fg_task(task))
		return U_GRP_FOREGROUND;
	if (bg_task(task))
		return U_GRP_BACKGROUND;
	return U_GRP_OTHER;
}

static void android_vh_do_futex_handler(void *unused, int cmd,
					unsigned int *flags, u32 __user *uaddr2)
{
	unsigned long waiter_pid;
	struct futex_uinfo info;
	struct task_struct *leader;
	int grp_idx, copy_result;
	unsigned long im_flag;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE)))
		return;

	switch (cmd) {
	case FUTEX_WAIT:
	case FUTEX_WAIT_BITSET:
		if (uaddr2 && (oplus_locking_thread_info_ctrl || curr_is_ux_thread_nolimit())) {
			oplus_preempt_enable_no_resched();
			copy_result = copy_from_user(&info, uaddr2, sizeof(info));
			preempt_disable();
			if (copy_result)
				return;

			info.inform_user = 0;
			if ((info.cmd & MAGIC_MASK) == MAGIC_NUM) {
				if ((info.cmd & OWNER_BIT) &&
				    info.owner_tid > 0 && info.owner_tid <= PID_MAX_LIMIT)
					*flags += info.owner_tid << FLAGS_OWNER_SHIFT;

				if (info.cmd & THREAD_INFO_BIT) {
					if (curr_is_ux_thread_nolimit())
						info.inform_user |= UX_FLAG_BIT;

					rcu_read_lock();
					leader = current->group_leader;
					im_flag = leader ? oplus_get_im_flag(leader) : IM_FLAG_NONE;
					if (im_flag && test_bit(IM_FLAG_SYSTEMSERVER_PID, &im_flag))
						info.inform_user |= SS_FLAG_BIT;
					rcu_read_unlock();

					grp_idx = get_lock_stats_grp_idx(current);
					info.inform_user |= grp_idx;

					oplus_preempt_enable_no_resched();
					copy_result = copy_to_user(uaddr2, &info, sizeof(info));
					preempt_disable();
					if (copy_result)
						return;
				}

				if ((info.cmd & TYPE_BIT) &&
				    (info.type & (LOCK_ART | LOCK_JUC | LOCK_GC_COND)))
					*flags |= info.type << LOCK_TYPE_SHIFT;
			}
		}
		break;
	case FUTEX_WAIT_NOTIFY_WAITER:
		waiter_pid = (unsigned long)uaddr2 >> NOTIFY_WAITER_SHIFT;
		futex_notify_waiter(waiter_pid);
		break;
	default:
		break;
	}
}

static void android_vh_futex_wait_start_handler(void *unused, unsigned int flags,
						u32 bitset)
{
	struct task_struct *holder;
	unsigned int owner_tid;
	int waittype;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE)) ||
	    (!curr_is_ux_thread() && !curr_is_rt_thread()))
		return;

	owner_tid = (flags & ~(-1U << LOCK_TYPE_SHIFT)) >> FLAGS_OWNER_SHIFT;
	holder = futex_find_task_by_pid(owner_tid);
	if (!holder)
		return;

	waittype = (flags & (-1U << LOCK_TYPE_SHIFT)) >> LOCK_TYPE_SHIFT;
	set_holder(current, holder, waittype);
}

static void android_vh_futex_wait_end_handler(void *unused, unsigned int flags,
					      u32 bitset)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(current);

	if (IS_ERR_OR_NULL(ots))
		return;

	if (ots->lkinfo.holder) {
		if (unlikely(ots->lkinfo.ux_contrib)) {
			futex_unset_inherit_ux_refs(ots->lkinfo.holder, 1);
			ots->lkinfo.ux_contrib = false;
		}
		put_task_struct(ots->lkinfo.holder);
		ots->lkinfo.holder = NULL;
	}

	if (ots->lkinfo.waittype != 0)
		ots->lkinfo.waittype = 0;
}

static void android_vh_alter_futex_plist_add_handler(void *unused,
						     struct plist_node *node,
						     struct plist_head *head,
						     bool *already_on_hb)
{
	struct futex_q *this, *next, *cur;
	struct task_struct *first_normal_waiter = NULL;
	struct oplus_task_struct *ots;
	int prio;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE) || *already_on_hb))
		return;

	if (!curr_is_ux_thread() && !curr_is_rt_thread())
		return;

	ots = get_oplus_task_struct(current);
	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	if (ots->lkinfo.holder)
		boost_holder(ots->lkinfo.holder, current, ots->lkinfo.waittype);

	cur = container_of(node, struct futex_q, list);
	plist_for_each_entry_safe(this, next, head, list) {
		if (oplus_match_futex(&this->key, &cur->key)) {
			if (this->list.prio == MAX_RT_PRIO) {
				first_normal_waiter = this->task;
				break;
			}
		}
	}

#ifdef CONFIG_SCHEDSTATS
	if (first_normal_waiter) {
		struct rq *rq;
		struct rq_flags rf;
		struct sched_statistics *se_stst;
		u64 sleep_start, delta;

		rq = task_rq_lock(first_normal_waiter, &rf);
		se_stst = __schedstats_from_se(&first_normal_waiter->se);
		sleep_start = se_stst->sleep_start;
		if (sleep_start) {
			update_rq_clock(rq);
			delta = rq_clock(rq) - sleep_start;
			if ((s64)delta > (s64)FUTEX_WAITER_TOLERATE_THRESHOLD) {
				task_rq_unlock(rq, first_normal_waiter, &rf);
				return;
			}
		}
		task_rq_unlock(rq, first_normal_waiter, &rf);
	}
#endif

	prio = min(current->normal_prio, MAX_RT_PRIO - 1);
	plist_node_init(node, prio);
}

static void android_vh_futex_wake_traverse_plist_handler(void *unused,
							 struct plist_head *chain,
							 int *target_nr,
							 union futex_key key,
							 u32 bitset)
{
	struct futex_q *this, *next;
	struct oplus_task_struct *ots;

	*target_nr = 0;
	if (likely(!curr_is_inherit_futex()))
		return;

	plist_for_each_entry_safe(this, next, chain, list) {
		if (oplus_match_futex(&this->key, &key)) {
			ots = get_oplus_task_struct(this->task);
			if (unlikely(IS_ERR_OR_NULL(ots)))
				continue;

			if (ots->lkinfo.holder == current && ots->lkinfo.ux_contrib) {
				*target_nr += 1;
				ots->lkinfo.ux_contrib = false;
			}
		}
	}
}

static void android_vh_futex_wake_this_handler(void *unused, int ret, int nr_wake,
					       int target_nr, struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	if (ots->lkinfo.ux_contrib && ots->lkinfo.holder) {
		futex_unset_inherit_ux_refs(ots->lkinfo.holder, 1);
		ots->lkinfo.ux_contrib = false;
	}
}

static void android_vh_futex_wake_up_q_finish_handler(void *unused, int nr_wake,
						      int target_nr)
{
	if (likely(!curr_is_inherit_futex()))
		return;

	if (target_nr)
		futex_unset_inherit_ux_refs(current, target_nr);
}

void register_futex_vendor_hooks(void)
{
	register_trace_android_vh_do_futex(
			android_vh_do_futex_handler, NULL);
	register_trace_android_vh_futex_wait_start(
			android_vh_futex_wait_start_handler, NULL);
	register_trace_android_vh_futex_wait_end(
			android_vh_futex_wait_end_handler, NULL);
	register_trace_android_vh_alter_futex_plist_add(
			android_vh_alter_futex_plist_add_handler, NULL);
	register_trace_android_vh_futex_wake_traverse_plist(
			android_vh_futex_wake_traverse_plist_handler, NULL);
	register_trace_android_vh_futex_wake_this(
			android_vh_futex_wake_this_handler, NULL);
	register_trace_android_vh_futex_wake_up_q_finish(
			android_vh_futex_wake_up_q_finish_handler, NULL);
}

void unregister_futex_vendor_hooks(void)
{
	unregister_trace_android_vh_do_futex(
			android_vh_do_futex_handler, NULL);
	unregister_trace_android_vh_futex_wait_start(
			android_vh_futex_wait_start_handler, NULL);
	unregister_trace_android_vh_futex_wait_end(
			android_vh_futex_wait_end_handler, NULL);
	unregister_trace_android_vh_alter_futex_plist_add(
			android_vh_alter_futex_plist_add_handler, NULL);
	unregister_trace_android_vh_futex_wake_traverse_plist(
			android_vh_futex_wake_traverse_plist_handler, NULL);
	unregister_trace_android_vh_futex_wake_this(
			android_vh_futex_wake_this_handler, NULL);
	unregister_trace_android_vh_futex_wake_up_q_finish(
			android_vh_futex_wake_up_q_finish_handler, NULL);
}
