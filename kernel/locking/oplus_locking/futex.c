// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2022-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/sched.h>
#include <linux/sched/clock.h>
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
#include "../../sched/android_profiles.h"
#include "../../futex/futex.h"
#include "locking_main.h"

#define FUTEX_WAIT_NOTIFY_WAITER		15
#define FUTEX_WAITER_TOLERATE_THRESHOLD		200000000ULL /* 200ms */

#define INHERIT_SET				1
#define INHERIT_INC				2

#define NOTIFY_WAITER_SHIFT			16
#define NOTIFY_OWNER_MASK			((1UL << NOTIFY_WAITER_SHIFT) - 1)
#define FLAGS_OWNER_SHIFT			8
#define FLAGS_OWNER_BITS			(LOCK_TYPE_SHIFT - FLAGS_OWNER_SHIFT)
#define FLAGS_OWNER_MAX				((1U << FLAGS_OWNER_BITS) - 1)
#define FLAGS_OWNER_MASK			(FLAGS_OWNER_MAX << FLAGS_OWNER_SHIFT)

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

	atomic_long_add(value, &futex_ux_unset_cnt);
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
	unsigned long lock_flags;
	bool already_or_stale;

	if (unlikely(IS_ERR_OR_NULL(ots) || !holder))
		return false;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE)))
		return false;

	raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
	already_or_stale = (ots->lkinfo.holder != holder) || ots->lkinfo.ux_contrib;
	raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);
	if (already_or_stale)
		return ots->lkinfo.ux_contrib;

	if (!futex_set_inherit_ux_refs(holder, waiter, waittype))
		return false;

	raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
	if (ots->lkinfo.holder == holder && !ots->lkinfo.ux_contrib) {
		ots->lkinfo.ux_contrib = true;
		raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);
		return true;
	}
	raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);

	/* Lost race with wait_end/set_holder/concurrent boost: roll back extra ref */
	futex_unset_inherit_ux_refs(holder, 1);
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
	struct task_struct *old_holder = NULL;
	bool old_contrib = false;
	unsigned long lock_flags;

	if (waiter->tgid == holder->tgid) {
		ots = get_oplus_task_struct(waiter);
		if (likely(!IS_ERR_OR_NULL(ots))) {
			raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
			if (ots->lkinfo.holder == holder) {
				if (waittype != 0)
					ots->lkinfo.waittype = waittype;
				raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);
				put_task_struct(holder);
				return true;
			}
			old_holder = ots->lkinfo.holder;
			old_contrib = ots->lkinfo.ux_contrib;
			ots->lkinfo.holder = holder;
			ots->lkinfo.ux_contrib = false;
			if (waittype != 0)
				ots->lkinfo.waittype = waittype;
			raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);

			if (old_holder) {
				if (unlikely(old_contrib))
					futex_unset_inherit_ux_refs(old_holder, 1);
				put_task_struct(old_holder);
			}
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
	switch (oplus_task_profile(task)) {
	case AP_TOP_APP:
		return U_GRP_TOP_APP;
	case AP_FOREGROUND:
		return U_GRP_FOREGROUND;
	case AP_BACKGROUND:
		return U_GRP_BACKGROUND;
	default:
		return U_GRP_OTHER;
	}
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
			/*
			 * Called inside trace_android_vh_do_futex (RCU-sched atomic context).
			 * Never touch preempt_count or sleep/page-fault on arbitrary uaddr2.
			 */
			copy_result = copy_from_user_nofault(&info, uaddr2, sizeof(info));
			if (copy_result)
				return;

			info.inform_user = 0;
			if ((info.cmd & MAGIC_MASK) == MAGIC_NUM) {
				if ((info.cmd & OWNER_BIT) &&
				    info.owner_tid > 0 &&
				    info.owner_tid <= min_t(u32, PID_MAX_DEFAULT, FLAGS_OWNER_MAX))
					*flags = (*flags & ~FLAGS_OWNER_MASK) |
						 (info.owner_tid << FLAGS_OWNER_SHIFT);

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

					copy_result = copy_to_user_nofault(uaddr2, &info, sizeof(info));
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

	owner_tid = (flags & FLAGS_OWNER_MASK) >> FLAGS_OWNER_SHIFT;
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
	struct task_struct *holder = NULL;
	bool was_contrib = false;
	unsigned long lock_flags;

	if (IS_ERR_OR_NULL(ots))
		return;

	raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
	holder = ots->lkinfo.holder;
	was_contrib = ots->lkinfo.ux_contrib;
	ots->lkinfo.holder = NULL;
	ots->lkinfo.ux_contrib = false;
	ots->lkinfo.waittype = 0;
	raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);

	if (holder) {
		if (unlikely(was_contrib))
			futex_unset_inherit_ux_refs(holder, 1);
		put_task_struct(holder);
	}
}

static void android_vh_alter_futex_plist_add_handler(void *unused,
						     struct plist_node *node,
						     struct plist_head *head,
						     bool *already_on_hb)
{
	struct futex_q *this, *next, *cur;
	struct task_struct *first_normal_waiter = NULL;
	struct task_struct *holder = NULL;
	struct oplus_task_struct *ots;
	unsigned long lock_flags;
	int waittype = 0;
	int prio;

	if (unlikely(!locking_opt_enable(LK_FUTEX_ENABLE) ||
		     !already_on_hb || *already_on_hb))
		return;

	if (!curr_is_ux_thread() && !curr_is_rt_thread())
		return;

	ots = get_oplus_task_struct(current);
	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
	if (ots->lkinfo.holder && !ots->lkinfo.ux_contrib) {
		holder = ots->lkinfo.holder;
		get_task_struct(holder);
		waittype = ots->lkinfo.waittype;
	}
	raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);

	if (holder) {
		boost_holder(holder, current, waittype);
		put_task_struct(holder);
	}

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
		struct sched_statistics *se_stst = __schedstats_from_se(&first_normal_waiter->se);
		u64 sleep_start = READ_ONCE(se_stst->sleep_start);

		/*
		 * Called with hb->lock held: read sleep_start locklessly instead of
		 * taking task_rq_lock() to avoid hb->lock <-> pi_lock/rq_lock inversion.
		 */
		if (sleep_start) {
			u64 now = sched_clock();

			if (now > sleep_start &&
			    (now - sleep_start) > FUTEX_WAITER_TOLERATE_THRESHOLD)
				return;
		}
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
	unsigned long lock_flags;

	*target_nr = 0;
	if (likely(!curr_is_inherit_futex()))
		return;

	plist_for_each_entry_safe(this, next, chain, list) {
		if (oplus_match_futex(&this->key, &key)) {
			ots = get_oplus_task_struct(this->task);
			if (unlikely(IS_ERR_OR_NULL(ots)))
				continue;

			raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
			if (ots->lkinfo.holder == current && ots->lkinfo.ux_contrib) {
				*target_nr += 1;
				ots->lkinfo.ux_contrib = false;
			}
			raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);
		}
	}
}

static void android_vh_futex_wake_this_handler(void *unused, int ret, int nr_wake,
					       int target_nr, struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);
	struct task_struct *holder = NULL;
	unsigned long lock_flags;

	if (unlikely(IS_ERR_OR_NULL(ots)))
		return;

	raw_spin_lock_irqsave(&ots->ux_lock, lock_flags);
	if (ots->lkinfo.ux_contrib && ots->lkinfo.holder) {
		holder = ots->lkinfo.holder;
		get_task_struct(holder);
		ots->lkinfo.ux_contrib = false;
	}
	raw_spin_unlock_irqrestore(&ots->ux_lock, lock_flags);

	if (holder) {
		futex_unset_inherit_ux_refs(holder, 1);
		put_task_struct(holder);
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
