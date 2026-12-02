/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2019-2025 Oplus. All rights reserved.
 * Ported from OnePlus 13 (SM8750, 6.6) for Xiaomi 12S (mayfly, DoraCore 6.6).
 */

#ifndef _OPLUS_HANS_H
#define _OPLUS_HANS_H

#include <linux/freezer.h>
#include <linux/cgroup.h>
#include <linux/version.h>
#include <linux/sched/cputime.h>
#include <uapi/linux/android/binder.h>
#include <trace/hooks/binder.h>
#include <trace/hooks/signal.h>
#include "../../../../kernel/sched/sched.h"
#include "../../../android/binder_internal.h"
#include "../../../android/binder_alloc.h"

#define HANS_NOERROR             (0)
#define HANS_ERROR               (-1)
#define MIN_USERAPP_UID          (10000)
#define MAX_SYSTEM_UID           (2000)
#define HANS_SYSTEM_UID          (1000)
#define INTERFACETOKEN_BUFF_SIZE (140)
#define PARCEL_OFFSET            (16) /* sync with writeInterfaceToken */
#define CPUCTL_VERSION           (2)
#define HANS_USE_CGRPV2          (-99)
#define CHECK_KERN_SUPPORT_CGRPV2 (-8000)

/* FROZEN BINDER CHECK POLICY */
#define FROZEN_BINDER_UID        (0)
#define FROZEN_BINDER_ALL        (2)

/* Filter out synchronous Binder transactions older than 30 minutes */
#define INCOMING_TRANSACTION_IGNORE_TIME (1800000)

#define HANS_FAMILY_VERSION      1
#define HANS_FAMILY              "oplus_hans"
#define GENL_ID_GENERATE         0
#define NLA_DATA(na)             ((char *)((char *)(na) + NLA_HDRLEN))
#define NLA_PAYLOAD(len)         ((len) - NLA_HDRLEN)

/* attribute type */
enum {
	HANS_ATTR_MSG_UNDEFINE = 0,
	HANS_ATTR_MSG_GENL,
	__HANS_ATTR_MSG_MAX
};
#define HANS_ATTR_MSG_MAX (__HANS_ATTR_MSG_MAX - 1)

/* cmd type */
enum {
	HANS_CMD_UNDEFINE = 0,
	HANS_CMD_GENL,
	__HANS_CMD_MAX,
};
#define HANS_CMD_MAX (__HANS_CMD_MAX - 1)

struct hans_message {
	int type;
	int port;  /* pid */

	int caller_uid;  /* caller -> unfreeze UID */
	int caller_pid;  /* caller -> unfreeze UID */
	int target_pid;  /* unfreeze UID, pkg add/remove UID */
	int target_uid;  /* unfreeze UID, pkg add/remove UID */

	int pkg_cmd;     /* Add/remove monitored uid */

	int code;
	char rpc_name[INTERFACETOKEN_BUFF_SIZE];

	int persistent;
};

/* hans message type definition */
enum message_type {
	/* kernel --> native daemon */
	ASYNC_BINDER,
	SYNC_BINDER,
	FROZEN_TRANS,
	SIGNAL,
	PKG,

	/* For cpuctl solution */
	SYNC_BINDER_CPUCTL,
	SIGNAL_CPUCTL,
	CPUCTL_TRANS,

	/* kernel <--> native daemon */
	LOOP_BACK,
	TYPE_MAX
};

/* pkg cmd type */
enum pkg_cmd {
	ADD_ONE_UID,
	DEL_ONE_UID,
	DEL_ALL_UID,

	PKG_CMD_MAX
};

/*
 * Must stay ABI-identical to struct oplus_binder_proc in
 * drivers/android/oplus_binder/binder_sched.h (stored in binder_proc->android_oem_data1).
 */
struct hans_oplus_binder_proc {
	struct list_head fg_todo;
	bool fg_inited;
	int fg_count;
	int continuous_fg;
};

static inline bool is_jobctl_frozen(struct task_struct *task)
{
	return ((task->jobctl & JOBCTL_TRAP_FREEZE) != 0);
}

static inline bool is_frozen_state_compatible(struct task_struct *task)
{
	return (READ_ONCE(task->__state) & TASK_FROZEN) != 0;
}

/* Check if the thread group is frozen */
static inline bool is_frozen_tg(struct task_struct *task)
{
	if (cgroup_task_frozen(task) || is_jobctl_frozen(task))
		return true;

	if (!task->group_leader)
		return true;

	return is_frozen_state_compatible(task->group_leader) ||
	       freezing(task->group_leader);
}

bool hans_is_ready(void);
int hans_report(enum message_type type, int caller_pid, int caller_uid,
		int target_pid, int target_uid, const char *rpc_name, int code);
void hans_network_cmd_parse(uid_t uid, int persistent, enum pkg_cmd cmd);
void hans_check_frozen_transcation(uid_t uid, enum message_type type, int check_type);
int hans_netfilter_init(void);
void hans_netfilter_deinit(void);
void hans_binder_preset_handler(void *data, struct hlist_head *hhead,
				struct mutex *lock, struct binder_proc *proc);
void hans_binder_trans_handler(void *data, struct binder_proc *target_proc,
			       struct binder_proc *proc,
			       struct binder_thread *thread,
			       struct binder_transaction_data *tr);
void hans_binder_reply_handler(void *data, struct binder_proc *target_proc,
			       struct binder_proc *proc,
			       struct binder_thread *thread,
			       struct binder_transaction_data *tr);
void hans_binder_alloc_handler(void *data, size_t size, size_t *free_async_space,
			       int is_async, bool *should_fail);
void hans_send_signal_handler(void *data, int sig, struct task_struct *killer,
			      struct task_struct *dst);

#if defined(CONFIG_CFS_BANDWIDTH)
static inline bool is_belong_cpugrp(struct task_struct *task)
{
	if (task->sched_task_group) {
		struct cfs_bandwidth *cfs_b = &task->sched_task_group->cfs_bandwidth;

		return cfs_b->quota != RUNTIME_INF && cfs_b->quota != -1;
	}

	return false;
}
#else
static inline bool is_belong_cpugrp(struct task_struct *task)
{
	return false;
}
#endif /* CONFIG_CFS_BANDWIDTH */

#endif /* _OPLUS_HANS_H */
