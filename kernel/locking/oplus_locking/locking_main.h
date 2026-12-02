/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 */

#ifndef _OPLUS_LOCKING_MAIN_H_
#define _OPLUS_LOCKING_MAIN_H_

#include <linux/types.h>
#include <linux/list.h>
#include <linux/sched.h>
#include <linux/oplus_ux.h>

#define cond_trace_printk(cond, fmt, ...)	\
do {						\
	if (cond)				\
		trace_printk(fmt, ##__VA_ARGS__); \
} while (0)

#define MAGIC_NUM		(0xdead0000)
#define MAGIC_MASK		(0xffff0000)
#define MAGIC_SHIFT		(16)
#define OWNER_BIT		(1 << 0)
#define THREAD_INFO_BIT		(1 << 1)
#define TYPE_BIT		(1 << 2)

#define UX_FLAG_BIT		(1 << 0)
#define SS_FLAG_BIT		(1 << 1)
#define GRP_SHIFT		(2)
#define GRP_FLAG_MASK		(7 << GRP_SHIFT)
#define U_GRP_OTHER		(1 << GRP_SHIFT)
#define U_GRP_BACKGROUND	(2 << GRP_SHIFT)
#define U_GRP_FOREGROUND	(3 << GRP_SHIFT)
#define U_GRP_TOP_APP		(4 << GRP_SHIFT)

#define LOCK_TYPE_SHIFT		(24)
#define INVALID_TYPE		(0)
#define LOCK_ART		(1)
#define LOCK_JUC		(2)
#define LOCK_GC_COND		(4)

struct futex_uinfo {
	u32 cmd;
	u32 owner_tid;
	u32 type;
	u64 inform_user;
};

/* Must match kernel/locking/rwsem.c struct rwsem_waiter verbatim */
enum oplus_rwsem_waiter_type {
	RWSEM_WAITING_FOR_WRITE,
	RWSEM_WAITING_FOR_READ
};

struct rwsem_waiter {
	struct list_head list;
	struct task_struct *task;
	enum oplus_rwsem_waiter_type type;
	unsigned long timeout;
	bool handoff_set;
};

#define LK_MUTEX_ENABLE		(1 << 0)
#define LK_RWSEM_ENABLE		(1 << 1)
#define LK_FUTEX_ENABLE		(1 << 2)
#define LK_OSQ_ENABLE		(1 << 3)

#define LK_DEBUG_PRINTK		(1 << 0)
#define LK_DEBUG_FTRACE		(1 << 1)

extern unsigned int g_opt_enable;
extern unsigned int g_opt_debug;
extern int oplus_locking_thread_info_ctrl;

static inline bool locking_opt_enable(unsigned int enable)
{
	return (g_opt_enable & enable) != 0;
}

static inline bool locking_opt_debug(int debug)
{
	return (g_opt_debug & debug) != 0;
}

void register_rwsem_vendor_hooks(void);
void register_mutex_vendor_hooks(void);
void register_futex_vendor_hooks(void);
void unregister_rwsem_vendor_hooks(void);
void unregister_mutex_vendor_hooks(void);
void unregister_futex_vendor_hooks(void);
void lk_sysfs_init(void);
void lk_sysfs_exit(void);

#endif /* _OPLUS_LOCKING_MAIN_H_ */
