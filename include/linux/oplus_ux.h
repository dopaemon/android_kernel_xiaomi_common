/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * KMI-safe OnePlus UX task framework (uses task_struct->android_oem_data1[0],
 * zero android_rvh_* hooks to preserve full WALT + BORE coexistence).
 */

#ifndef _LINUX_OPLUS_UX_H
#define _LINUX_OPLUS_UX_H

#include <linux/sched.h>
#include <linux/sched/rt.h>
#include <linux/list.h>
#include <linux/types.h>
#include <linux/atomic.h>
#include <linux/bitops.h>
#include <linux/err.h>
#include <linux/slab.h>
#include <linux/spinlock_types.h>

#define OTS_IDX				0
#define UX_DEPTH_MAX			5

/* Debug flags */
#define DEBUG_SYSTRACE			(1 << 0)
#define DEBUG_FTRACE			(1 << 1)
#define DEBUG_KMSG			(1 << 2)
#define DEBUG_VERBOSE			(1 << 10)

/* Sched assist thread UX types (ABI-matched with ColorOS libSchedAssistExtImpl) */
#define SA_OPT_CLEAR			(0)
#define SA_TYPE_LIGHT			(1 << 0)
#define SA_TYPE_HEAVY			(1 << 1)
#define SA_TYPE_ANIMATOR		(1 << 2)
#define SA_TYPE_LISTPICK		(1 << 3)
#define SA_TYPE_MQ_VIP			(1 << 4)
#define SA_OPT_SET			(1 << 7)
#define SA_OPT_RESET			(1 << 8)
#define SA_OPT_SET_PRIORITY		(1 << 9)

/* Kernel-internal UX bits */
#define SA_TYPE_SWIFT			(1 << 14)
#define SA_TYPE_ONCE			(1 << 15)
#define SA_TYPE_INHERIT			(1 << 16)
#define SA_TYPE_COMBINED		(1 << 17)

#define SA_TYPE_URGENT_MASK		(SA_TYPE_LIGHT | SA_TYPE_ANIMATOR | SA_TYPE_SWIFT)
#define SCHED_ASSIST_UX_MASK		(SA_TYPE_LIGHT | SA_TYPE_HEAVY | SA_TYPE_ANIMATOR | \
					 SA_TYPE_LISTPICK | SA_TYPE_SWIFT)
#define SCHED_ASSIST_UX_PRIORITY_MASK	(0xFF000000)
#define SCHED_ASSIST_UX_PRIORITY_SHIFT	24

#define UX_PRIORITY_PROTECT		0x06000000
#define UX_PRIORITY_TOP_APP		0x0A000000
#define UX_PRIORITY_AUDIO		0x0A000000

/* Scene flags */
#define SA_SCENE_OPT_CLEAR		(0)
#define SA_LAUNCH			(1 << 0)
#define SA_SLIDE			(1 << 1)
#define SA_CAMERA			(1 << 2)
#define SA_ANIM_START			(1 << 3)
#define SA_ANIM				(1 << 4)
#define SA_INPUT			(1 << 5)
#define SA_LAUNCHER_SI			(1 << 6)
#define SA_SCENE_OPT_SET		(1 << 7)

#define ROOT_UID			0
#define SYSTEM_UID			1000
#define FIRST_APPLICATION_UID		10000
#define LAST_APPLICATION_UID		19999
#define PER_USER_RANGE			100000
#define IM_FLAG_CLEAR			64

enum UX_STATE_TYPE {
	UX_STATE_INVALID = 0,
	UX_STATE_NONE,
	UX_STATE_STATIC,
	UX_STATE_INHERIT,
	UX_STATE_COMBINED,
	MAX_UX_STATE_TYPE,
};

enum INHERIT_UX_TYPE {
	INHERIT_UX_BINDER = 0,
	INHERIT_UX_RWSEM,
	INHERIT_UX_MUTEX,
	INHERIT_UX_FUTEX,
	INHERIT_UX_PIFUTEX,
	INHERIT_UX_MAX,
};

enum IM_FLAG_TYPE {
	IM_FLAG_NONE = 0,
	IM_FLAG_SURFACEFLINGER,
	IM_FLAG_HWC,
	IM_FLAG_RENDERENGINE,
	IM_FLAG_WEBVIEW,
	IM_FLAG_CAMERA_HAL,
	IM_FLAG_AUDIO,
	IM_FLAG_HWBINDER,
	IM_FLAG_LAUNCHER,
	IM_FLAG_LAUNCHER_NON_UX_RENDER,
	IM_FLAG_SS_LOCK_OWNER,
	IM_FLAG_FORBID_SET_CPU_AFFINITY = 11,
	IM_FLAG_SYSTEMSERVER_PID,
	IM_FLAG_MIDASD,
	IM_FLAG_AUDIO_CAMERA_HAL,
	IM_FLAG_AFFINITY_THREAD,
	IM_FLAG_TPD_SET_CPU_AFFINITY = 16,
	IM_FLAG_COMPRESS_THREAD = 17,
	IM_FLAG_RENDER_THREAD = 18,
	MAX_IM_FLAG_TYPE,
};

struct binder_node;

struct oplus_locking_info {
	u64 waittime_stamp;
	u64 holdtime_stamp;
	u64 opt_spin_start_time;
	struct task_struct *holder;
	u32 waittype;
	bool ux_contrib;
	bool is_block_ux;
	struct list_head node;
};

struct oplus_task_struct {
	struct task_struct *task;
	raw_spinlock_t ux_lock;
	atomic64_t inherit_ux;
	u64 inherit_ux_start;
	int ux_state;
	int sub_ux_state;
	u8 ux_depth;
	s8 ux_priority;
	s8 ux_nice;
	unsigned long im_flag;

	/* Locking optimization state */
	struct oplus_locking_info lkinfo;

	/* Binder UX state */
	int binder_async_ux_enable;
	bool binder_async_ux_sts;
	int binder_thread_mode;
	struct binder_node *binder_thread_node;

#ifdef CONFIG_SCHED_HMBIRD
	/* In the tail padding of the 64-bit Oplus task extension. */
	u64 ddl_end;
	u64 ddl_misses;
	u16 ddl_ms;
#endif
} ____cacheline_aligned;

#if IS_ENABLED(CONFIG_OPLUS_FEATURE_SCHED_ASSIST)

extern int global_debug_enabled;
extern int global_sched_assist_enabled;
extern int global_sched_assist_scene;
extern pid_t save_audio_tgid;
extern pid_t save_top_app_tgid;
extern unsigned int top_app_type;

static inline bool test_task_is_fair(struct task_struct *task)
{
	if (!task)
		return false;
	return task->prio >= MAX_RT_PRIO && task->prio <= MAX_PRIO - 1;
}

static inline bool test_task_is_rt(struct task_struct *task)
{
	if (!task)
		return false;
	return rt_prio(task->prio);
}

static inline struct oplus_task_struct *get_oplus_task_struct(struct task_struct *t)
{
	struct oplus_task_struct *ots;

	if (!t)
		return NULL;

	ots = (struct oplus_task_struct *)(uintptr_t)READ_ONCE(t->android_oem_data1[OTS_IDX]);
	if (IS_ERR_OR_NULL(ots))
		return NULL;

	return ots;
}

static inline unsigned long oplus_get_im_flag(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return IM_FLAG_NONE;

	return READ_ONCE(ots->im_flag);
}

static inline void oplus_set_im_flag(struct task_struct *t, int im_flag)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots) || im_flag < 0 || im_flag >= BITS_PER_LONG)
		return;

	set_bit(im_flag, &ots->im_flag);
}

static inline int get_ots_ux_state(struct oplus_task_struct *ots)
{
	int ux_state, sub_ux_state, ux_prio, ret;

	ux_prio = READ_ONCE(ots->ux_state) & SCHED_ASSIST_UX_PRIORITY_MASK;
	ux_state = READ_ONCE(ots->ux_state) & (SCHED_ASSIST_UX_MASK | SA_TYPE_INHERIT);
	sub_ux_state = READ_ONCE(ots->sub_ux_state) & (SCHED_ASSIST_UX_MASK | SA_TYPE_INHERIT);

	if (sub_ux_state)
		ret = ux_state | (sub_ux_state & ~SA_TYPE_INHERIT) | SA_TYPE_COMBINED;
	else
		ret = ux_state;

	if (ret & SCHED_ASSIST_UX_MASK)
		return ux_prio | ret;

	return 0;
}

static inline int oplus_get_ux_state(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	return get_ots_ux_state(ots);
}

static inline int oplus_get_static_ux_state(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	if (READ_ONCE(ots->ux_state) & SA_TYPE_INHERIT)
		return 0;

	return READ_ONCE(ots->ux_state);
}

static inline int oplus_get_sub_ux_state(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	return READ_ONCE(ots->sub_ux_state);
}

static inline int oplus_get_inherited_ux_state(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	if (READ_ONCE(ots->ux_state) & SA_TYPE_INHERIT)
		return READ_ONCE(ots->ux_state);

	return READ_ONCE(ots->sub_ux_state);
}

static inline s64 oplus_get_inherit_ux(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	return atomic64_read(&ots->inherit_ux);
}

static inline void oplus_set_inherit_ux(struct task_struct *t, s64 inherit_ux)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return;

	atomic64_set(&ots->inherit_ux, inherit_ux);
}

static inline int oplus_get_ux_depth(struct task_struct *t)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return 0;

	return READ_ONCE(ots->ux_depth);
}

static inline void oplus_set_ux_depth(struct task_struct *t, int ux_depth)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return;

	WRITE_ONCE(ots->ux_depth, (u8)ux_depth);
}

static inline void oplus_set_inherit_ux_start(struct task_struct *t, u64 start_time)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(t);

	if (IS_ERR_OR_NULL(ots))
		return;

	ots->inherit_ux_start = t->se.sum_exec_runtime;
}

static inline bool test_ux_type(struct task_struct *task, int ux_type)
{
	return (oplus_get_ux_state(task) & ux_type) != 0;
}

static inline bool is_heavy_ux_task(struct task_struct *t)
{
	return (oplus_get_ux_state(t) & SA_TYPE_HEAVY) != 0;
}

static inline bool sched_assist_scene(unsigned int scene)
{
	if (unlikely(!global_sched_assist_enabled))
		return false;

	return (global_sched_assist_scene & scene) != 0;
}

void oplus_set_ux_state_lock(struct task_struct *t, int ux_state,
			     int inherit_type, bool need_lock_rq);
void set_im_flag_with_bit(int im_flag, struct task_struct *task);
bool test_task_ux(struct task_struct *task);
int get_ux_state_type(struct task_struct *task);
bool test_inherit_ux(struct task_struct *task, int type);
bool test_set_inherit_ux(struct task_struct *tsk);
void inc_inherit_ux_refs(struct task_struct *task, int type);
void set_inherit_ux(struct task_struct *task, int type, int depth, int inherit_val);
void reset_inherit_ux(struct task_struct *inherit_task, struct task_struct *ux_task,
		      int reset_type);
void unset_inherit_ux_value(struct task_struct *task, int type, int value);
void unset_inherit_ux(struct task_struct *task, int type);
void clear_all_inherit_type(struct task_struct *p);
bool im_mali(const char *comm);

bool ta_task(struct task_struct *p);
bool fg_task(struct task_struct *p);
bool oplus_fg_or_top_task(struct task_struct *p);
bool bg_task(struct task_struct *p);

int oplus_ux_sysfs_init(void);
void oplus_ux_sysfs_deinit(void);

#else /* !CONFIG_OPLUS_FEATURE_SCHED_ASSIST */

static inline bool test_task_is_fair(struct task_struct *task)
{
	return task && task->prio >= MAX_RT_PRIO && task->prio <= MAX_PRIO - 1;
}

static inline bool test_task_is_rt(struct task_struct *task)
{
	return task && rt_prio(task->prio);
}

static inline struct oplus_task_struct *get_oplus_task_struct(struct task_struct *t) { return NULL; }
static inline unsigned long oplus_get_im_flag(struct task_struct *t) { return IM_FLAG_NONE; }
static inline int oplus_get_ux_state(struct task_struct *t) { return 0; }
static inline int oplus_get_ux_depth(struct task_struct *t) { return 0; }
static inline s64 oplus_get_inherit_ux(struct task_struct *t) { return 0; }
static inline bool test_task_ux(struct task_struct *task) { return false; }
static inline int get_ux_state_type(struct task_struct *task) { return UX_STATE_NONE; }
static inline bool test_inherit_ux(struct task_struct *task, int type) { return false; }
static inline bool test_set_inherit_ux(struct task_struct *tsk) { return false; }
static inline void inc_inherit_ux_refs(struct task_struct *task, int type) {}
static inline void set_inherit_ux(struct task_struct *task, int type, int depth, int inherit_val) {}
static inline void reset_inherit_ux(struct task_struct *inherit_task, struct task_struct *ux_task, int reset_type) {}
static inline void unset_inherit_ux_value(struct task_struct *task, int type, int value) {}
static inline void unset_inherit_ux(struct task_struct *task, int type) {}
static inline void oplus_set_ux_state_lock(struct task_struct *t, int ux_state, int inherit_type, bool need_lock_rq) {}
static inline bool ta_task(struct task_struct *p) { return false; }
static inline bool fg_task(struct task_struct *p) { return false; }
static inline bool oplus_fg_or_top_task(struct task_struct *p) { return false; }
static inline bool bg_task(struct task_struct *p) { return false; }

#endif /* CONFIG_OPLUS_FEATURE_SCHED_ASSIST */

#endif /* _LINUX_OPLUS_UX_H */
