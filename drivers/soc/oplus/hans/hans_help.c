// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2019-2025 Oplus. All rights reserved.
 * Oplus HANS Binder & Signal freeze hooks.
 */

#define pr_fmt(fmt) "oplus_hans: " fmt

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/netlink.h>
#include <linux/skbuff.h>
#include <net/sock.h>
#include <linux/mutex.h>
#include <linux/list.h>
#include <linux/uaccess.h>
#include <linux/ktime.h>
#include "hans.h"

static struct hlist_head *hans_binder_procs;
static struct mutex *hans_binder_procs_lock;

#define hans_binder_inner_proc_lock(proc) spin_lock(&(proc)->inner_lock)
#define hans_binder_inner_proc_unlock(proc) spin_unlock(&(proc)->inner_lock)

static long hans_copy_from_user_nofault(void *dst, const void __user *src, size_t size)
{
	long ret = -EFAULT;

	if (access_ok(src, size)) {
		pagefault_disable();
		ret = __copy_from_user_inatomic(dst, src, size);
		pagefault_enable();
	}
	return ret ? -EFAULT : 0;
}

void hans_binder_preset_handler(void *data, struct hlist_head *hhead,
				struct mutex *lock, struct binder_proc *proc)
{
	if (!hans_binder_procs)
		hans_binder_procs = hhead;

	if (!hans_binder_procs_lock)
		hans_binder_procs_lock = lock;
}

void hans_binder_trans_handler(void *data, struct binder_proc *target_proc,
			       struct binder_proc *proc,
			       struct binder_thread *thread,
			       struct binder_transaction_data *tr)
{
	char buf_data[INTERFACETOKEN_BUFF_SIZE];
	size_t buf_data_size;
	char buf[INTERFACETOKEN_BUFF_SIZE] = {0};
	int i = 0;
	int j = 0;

	if (unlikely(!hans_is_ready()))
		return;

	if (!(tr->flags & TF_ONE_WAY) &&
	    target_proc && target_proc->tsk && proc && proc->tsk &&
	    (task_uid(target_proc->tsk).val >= MIN_USERAPP_UID) &&
	    (proc->pid != target_proc->pid) &&
	    is_frozen_tg(target_proc->tsk)) {
		hans_report(SYNC_BINDER,
			    task_tgid_nr(proc->tsk), task_uid(proc->tsk).val,
			    task_tgid_nr(target_proc->tsk), task_uid(target_proc->tsk).val,
			    "SYNC_BINDER", -1);
	}

#if defined(CONFIG_CFS_BANDWIDTH)
	if (!(tr->flags & TF_ONE_WAY) &&
	    target_proc && target_proc->tsk && proc && proc->tsk &&
	    (task_uid(target_proc->tsk).val >= MIN_USERAPP_UID ||
	     task_uid(target_proc->tsk).val == HANS_SYSTEM_UID) &&
	    is_belong_cpugrp(target_proc->tsk)) {
		hans_report(SYNC_BINDER_CPUCTL,
			    task_tgid_nr(proc->tsk), task_uid(proc->tsk).val,
			    task_tgid_nr(target_proc->tsk), task_uid(target_proc->tsk).val,
			    "SYNC_BINDER_CPUCTL", -1);
	}
#endif

	if ((tr->flags & TF_ONE_WAY) &&
	    target_proc && target_proc->tsk && proc && proc->tsk &&
	    (task_uid(target_proc->tsk).val >= MIN_USERAPP_UID) &&
	    (proc->pid != target_proc->pid) &&
	    is_frozen_tg(target_proc->tsk)) {
		buf_data_size = min_t(size_t, tr->data_size, INTERFACETOKEN_BUFF_SIZE);
		if (!hans_copy_from_user_nofault(buf_data,
						 (const void __user *)(uintptr_t)tr->data.ptr.buffer,
						 buf_data_size)) {
			if (buf_data_size > PARCEL_OFFSET) {
				char *p = buf_data + PARCEL_OFFSET;

				j = PARCEL_OFFSET + 1;
				while (i < INTERFACETOKEN_BUFF_SIZE - 1 &&
				       j < buf_data_size && *p != '\0') {
					buf[i++] = *p;
					j += 2;
					p += 2;
				}
				buf[i] = '\0';
			}
			hans_report(ASYNC_BINDER,
				    task_tgid_nr(proc->tsk), task_uid(proc->tsk).val,
				    task_tgid_nr(target_proc->tsk), task_uid(target_proc->tsk).val,
				    buf, tr->code);
		}
	}
}

void hans_binder_reply_handler(void *data, struct binder_proc *target_proc,
			       struct binder_proc *proc,
			       struct binder_thread *thread,
			       struct binder_transaction_data *tr)
{
	if (unlikely(!hans_is_ready()))
		return;

	if (target_proc && target_proc->tsk && proc && proc->tsk &&
	    (task_uid(target_proc->tsk).val <= MAX_SYSTEM_UID) &&
	    (proc->pid != target_proc->pid) &&
	    is_frozen_tg(target_proc->tsk)) {
		hans_report(SYNC_BINDER,
			    task_tgid_nr(proc->tsk), task_uid(proc->tsk).val,
			    task_tgid_nr(target_proc->tsk), task_uid(target_proc->tsk).val,
			    "SYNC_BINDER_REPLY", -1);
	}
}

void hans_binder_alloc_handler(void *data, size_t size, size_t *free_async_space,
			       int is_async, bool *should_fail)
{
	struct task_struct *p;
	struct binder_alloc *alloc;
	bool should_report = false;
	int target_pid = -1;
	int target_uid = -1;

	if (unlikely(!hans_is_ready()) || !free_async_space)
		return;

	alloc = container_of(free_async_space, struct binder_alloc, free_async_space);

	if (is_async &&
	    (alloc->free_async_space < 3 * (size + sizeof(struct binder_buffer)) ||
	     alloc->free_async_space < 100 * 1024)) {
		rcu_read_lock();
		p = find_task_by_vpid(alloc->pid);
		if (p && is_frozen_tg(p)) {
			should_report = true;
			target_pid = task_tgid_nr(p);
			target_uid = task_uid(p).val;
		}
		rcu_read_unlock();

		if (should_report) {
			hans_report(ASYNC_BINDER,
				    task_tgid_nr(current), task_uid(current).val,
				    target_pid, target_uid,
				    "free_buffer_full", -1);
		}
	}
}

void hans_send_signal_handler(void *data, int sig, struct task_struct *killer,
			      struct task_struct *dst)
{
	if (unlikely(!hans_is_ready()) || !dst || !killer)
		return;

	if (is_frozen_tg(dst) &&
	    (sig == SIGKILL || sig == SIGTERM || sig == SIGABRT || sig == SIGQUIT)) {
		if (hans_report(SIGNAL,
				task_tgid_nr(killer), task_uid(killer).val,
				task_tgid_nr(dst), task_uid(dst).val,
				"signal", sig) == HANS_ERROR) {
			pr_debug("report signal-freeze failed, sig=%d caller=%d target_uid=%d\n",
				 sig, task_tgid_nr(killer), task_uid(dst).val);
		}
	}

#if defined(CONFIG_CFS_BANDWIDTH)
	if (is_belong_cpugrp(dst) &&
	    (sig == SIGKILL || sig == SIGTERM || sig == SIGABRT ||
	     sig == SIGQUIT || sig == SIGIO)) {
		if (hans_report(SIGNAL,
				task_tgid_nr(killer), task_uid(killer).val,
				task_tgid_nr(dst), task_uid(dst).val,
				"signal", sig) == HANS_ERROR) {
			pr_debug("report signal-cpuctl failed, sig=%d caller=%d target_uid=%d\n",
				 sig, task_tgid_nr(killer), task_uid(dst).val);
		}
	}
#endif
}

static inline struct list_head *get_proc_fg_todo_list(struct binder_proc *proc)
{
	struct hans_oplus_binder_proc *obp;

	if (IS_ERR_OR_NULL(proc))
		return NULL;

	obp = (struct hans_oplus_binder_proc *)(uintptr_t)proc->android_oem_data1;
	if (IS_ERR_OR_NULL(obp))
		return NULL;

	return obp->fg_inited ? &obp->fg_todo : NULL;
}

static void get_uid_pid(int *from_pid, int *from_uid, int *to_pid,
			struct binder_transaction *tr)
{
	*from_pid = -1;
	*from_uid = tr->sender_euid.val;
	if (tr->from && tr->from->task)
		*from_pid = task_tgid_nr(tr->from->task);
	else if (tr->from && tr->from->proc && tr->from->proc->tsk)
		*from_pid = task_tgid_nr(tr->from->proc->tsk);
	else if (tr->from && tr->from->proc)
		*from_pid = tr->from->proc->pid;
	else if (tr->from)
		*from_pid = tr->from->pid;

	*to_pid = -1;
	if (tr->to_thread && tr->to_thread->task)
		*to_pid = task_tgid_nr(tr->to_thread->task);
	else if (tr->to_thread && tr->to_thread->proc && tr->to_thread->proc->tsk)
		*to_pid = task_tgid_nr(tr->to_thread->proc->tsk);
	else if (tr->to_proc && tr->to_proc->tsk)
		*to_pid = task_tgid_nr(tr->to_proc->tsk);
}

static bool is_need_check_incoming_transaction(ktime_t current_time, ktime_t start_time)
{
	ktime_t delta;

	if (current_time < start_time)
		return true;

	delta = ktime_ms_delta(current_time, start_time);
	if (delta < INCOMING_TRANSACTION_IGNORE_TIME)
		return true;

	pr_debug("incoming transaction delta time %lldms\n", delta);
	return false;
}

static void hans_check_uid_proc_status_detail(struct binder_proc *proc,
					      enum message_type type, int to_uid)
{
	struct rb_node *n;
	struct binder_thread *thread;
	struct binder_transaction *btrans;
	struct binder_work *w;
	struct list_head *fg_todo;
	int from_uid = -1, from_pid = -1, to_pid = -1;
	int need_reply;
	ktime_t current_time = ktime_get();

	hans_binder_inner_proc_lock(proc);

	for (n = rb_first(&proc->threads); n != NULL; n = rb_next(n)) {
		thread = rb_entry(n, struct binder_thread, rb_node);
		if (!thread->task)
			continue;

		if (!list_empty(&thread->todo)) {
			list_for_each_entry(w, &thread->todo, entry) {
				if (w->type == BINDER_WORK_TRANSACTION) {
					btrans = container_of(w, struct binder_transaction, work);
					spin_lock(&btrans->lock);
					get_uid_pid(&from_pid, &from_uid, &to_pid, btrans);
					need_reply = !(btrans->flags & TF_ONE_WAY);
					if (btrans->to_thread == thread && need_reply) {
						spin_unlock(&btrans->lock);
						if (from_uid != to_uid) {
							hans_binder_inner_proc_unlock(proc);
							hans_report(type, from_pid, from_uid,
								    to_pid, to_uid,
								    "FROZEN_TRANS_THREAD1",
								    need_reply);
							return;
						}
					} else if (need_reply) {
						spin_unlock(&btrans->lock);
						hans_binder_inner_proc_unlock(proc);
						hans_report(type, -1, -1, -1, to_uid,
							    "FROZEN_TRANS_THREAD2", 1);
						return;
					} else {
						spin_unlock(&btrans->lock);
					}
				} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
					   w->type != BINDER_WORK_NODE) {
					hans_binder_inner_proc_unlock(proc);
					hans_report(type, -1, -1, -1, to_uid,
						    "FROZEN_TRANS_THREAD3", 1);
					return;
				}
			}
		}

		btrans = thread->transaction_stack;
		if (btrans) {
			spin_lock(&btrans->lock);
			if (btrans->to_thread == thread &&
			    is_need_check_incoming_transaction(current_time,
							       btrans->start_time)) {
				need_reply = !(btrans->flags & TF_ONE_WAY);
				get_uid_pid(&from_pid, &from_uid, &to_pid, btrans);
				spin_unlock(&btrans->lock);
				if (from_uid != to_uid) {
					hans_binder_inner_proc_unlock(proc);
					hans_report(type, from_pid, from_uid, to_pid, to_uid,
						    "FROZEN_TRANS_STACK", need_reply);
					return;
				}
			} else {
				spin_unlock(&btrans->lock);
			}
		}
	}

	if (proc->tsk && !list_empty(&proc->todo)) {
		list_for_each_entry(w, &proc->todo, entry) {
			if (w->type == BINDER_WORK_TRANSACTION) {
				btrans = container_of(w, struct binder_transaction, work);
				spin_lock(&btrans->lock);
				get_uid_pid(&from_pid, &from_uid, &to_pid, btrans);
				need_reply = !(btrans->flags & TF_ONE_WAY);
				if (btrans->to_thread && need_reply) {
					spin_unlock(&btrans->lock);
					if (from_uid != to_uid) {
						hans_binder_inner_proc_unlock(proc);
						hans_report(type, from_pid, from_uid,
							    to_pid, to_uid,
							    "FROZEN_TRANS_PROC1", need_reply);
						return;
					}
				} else if (need_reply) {
					spin_unlock(&btrans->lock);
					hans_binder_inner_proc_unlock(proc);
					hans_report(type, -1, -1, -1, to_uid,
						    "FROZEN_TRANS_PROC2", 1);
					return;
				} else {
					spin_unlock(&btrans->lock);
				}
			} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
				   w->type != BINDER_WORK_NODE) {
				hans_binder_inner_proc_unlock(proc);
				hans_report(type, -1, -1, -1, to_uid,
					    "FROZEN_TRANS_PROC3", 1);
				return;
			}
		}
	}

	fg_todo = get_proc_fg_todo_list(proc);
	if (proc->tsk && fg_todo && !list_empty(fg_todo)) {
		list_for_each_entry(w, fg_todo, entry) {
			if (w->type == BINDER_WORK_TRANSACTION) {
				btrans = container_of(w, struct binder_transaction, work);
				spin_lock(&btrans->lock);
				get_uid_pid(&from_pid, &from_uid, &to_pid, btrans);
				need_reply = !(btrans->flags & TF_ONE_WAY);
				if (btrans->to_thread && need_reply) {
					spin_unlock(&btrans->lock);
					if (from_uid != to_uid) {
						hans_binder_inner_proc_unlock(proc);
						hans_report(type, from_pid, from_uid,
							    to_pid, to_uid,
							    "FROZEN_TRANS_FG_PROC1", need_reply);
						return;
					}
				} else if (need_reply) {
					spin_unlock(&btrans->lock);
					hans_binder_inner_proc_unlock(proc);
					hans_report(type, -1, -1, -1, to_uid,
						    "FROZEN_TRANS_FG_PROC2", 1);
					return;
				} else {
					spin_unlock(&btrans->lock);
				}
			} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
				   w->type != BINDER_WORK_NODE) {
				hans_binder_inner_proc_unlock(proc);
				hans_report(type, -1, -1, -1, to_uid,
					    "FROZEN_TRANS_FG_PROC3", 1);
				return;
			}
		}
	}

	hans_binder_inner_proc_unlock(proc);
}

static void hans_check_uid_proc_status(struct binder_proc *proc,
				       enum message_type type, int uid)
{
	struct rb_node *n;
	struct binder_thread *thread;
	struct binder_transaction *btrans;
	struct binder_work *w;
	struct list_head *fg_todo;
	bool found = false;
	ktime_t current_time = ktime_get();

	hans_binder_inner_proc_lock(proc);

	for (n = rb_first(&proc->threads); n != NULL; n = rb_next(n)) {
		thread = rb_entry(n, struct binder_thread, rb_node);

		if (!list_empty(&thread->todo)) {
			list_for_each_entry(w, &thread->todo, entry) {
				if (w->type == BINDER_WORK_TRANSACTION) {
					btrans = container_of(w, struct binder_transaction, work);
					if (!(btrans->flags & TF_ONE_WAY)) {
						found = true;
						break;
					}
				} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
					   w->type != BINDER_WORK_NODE) {
					found = true;
					break;
				}
			}

			if (found) {
				hans_binder_inner_proc_unlock(proc);
				hans_report(type, -1, -1, -1, uid, "FROZEN_TRANS_THREAD", 1);
				return;
			}
		}

		btrans = thread->transaction_stack;
		if (btrans) {
			spin_lock(&btrans->lock);
			if (btrans->to_thread == thread &&
			    is_need_check_incoming_transaction(current_time,
							       btrans->start_time)) {
				spin_unlock(&btrans->lock);
				hans_binder_inner_proc_unlock(proc);
				hans_report(type, -1, -1, -1, uid, "FROZEN_TRANS_STACK", 1);
				return;
			}
			spin_unlock(&btrans->lock);
		}
	}

	if (!list_empty(&proc->todo)) {
		list_for_each_entry(w, &proc->todo, entry) {
			if (w->type == BINDER_WORK_TRANSACTION) {
				btrans = container_of(w, struct binder_transaction, work);
				if (!(btrans->flags & TF_ONE_WAY)) {
					found = true;
					break;
				}
			} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
				   w->type != BINDER_WORK_NODE) {
				found = true;
				break;
			}
		}

		if (found) {
			hans_binder_inner_proc_unlock(proc);
			hans_report(type, -1, -1, -1, uid, "FROZEN_TRANS_PROC", 1);
			return;
		}
	}

	fg_todo = get_proc_fg_todo_list(proc);
	if (fg_todo && !list_empty(fg_todo)) {
		list_for_each_entry(w, fg_todo, entry) {
			if (w->type == BINDER_WORK_TRANSACTION) {
				btrans = container_of(w, struct binder_transaction, work);
				if (!(btrans->flags & TF_ONE_WAY)) {
					found = true;
					break;
				}
			} else if (w->type != BINDER_WORK_TRANSACTION_COMPLETE &&
				   w->type != BINDER_WORK_NODE) {
				found = true;
				break;
			}
		}

		if (found) {
			hans_binder_inner_proc_unlock(proc);
			hans_report(type, -1, -1, -1, uid, "FROZEN_TRANS_FG_PROC", 1);
			return;
		}
	}

	hans_binder_inner_proc_unlock(proc);
}

void hans_check_frozen_transcation(uid_t uid, enum message_type type, int check_type)
{
	struct binder_proc *proc;

	if (!hans_binder_procs || !hans_binder_procs_lock)
		return;

	mutex_lock(hans_binder_procs_lock);
	hlist_for_each_entry(proc, hans_binder_procs, proc_node) {
		if (proc->tsk && task_uid(proc->tsk).val == uid) {
			if (check_type == FROZEN_BINDER_ALL)
				hans_check_uid_proc_status_detail(proc, type, uid);
			else
				hans_check_uid_proc_status(proc, type, uid);
		}
	}
	mutex_unlock(hans_binder_procs_lock);
}
