/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _OPLUS_HMBIRD_HINTS_H
#define _OPLUS_HMBIRD_HINTS_H

#include <linux/ktime.h>
#include <linux/oplus_ux.h>

struct proc_dir_entry;

#if defined(CONFIG_OPLUS_FEATURE_SCHED_ASSIST) && defined(CONFIG_SCHED_HMBIRD)
extern bool oplus_ddl_enabled;
int oplus_pipeline_hint(struct task_struct *task);
int oplus_hmbird_hints_init(struct proc_dir_entry *dir);

static inline unsigned int oplus_ddl_ms(struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	if (ots && READ_ONCE(oplus_ddl_enabled) && READ_ONCE(global_sched_assist_enabled))
		return READ_ONCE(ots->ddl_ms);
	return 0;
}

static inline void oplus_ddl_stamp(struct task_struct *p, u64 deadline)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	if (ots && unlikely(deadline || ots->ddl_end))
		ots->ddl_end = deadline;
}

static inline void oplus_ddl_running(struct task_struct *p)
{
	struct oplus_task_struct *ots = get_oplus_task_struct(p);

	/* Enqueue and execution are serialized by the task's rq lock. */
	if (ots && ots->ddl_end) {
		if (oplus_ddl_ms(p) && time_after64(ktime_get_ns(), ots->ddl_end))
			WRITE_ONCE(ots->ddl_misses, ots->ddl_misses + 1);
		ots->ddl_end = 0;
	}
}
#else
static inline int oplus_pipeline_hint(struct task_struct *task) { return 0; }
static inline int oplus_hmbird_hints_init(struct proc_dir_entry *dir) { return 0; }
static inline unsigned int oplus_ddl_ms(struct task_struct *p) { return 0; }
static inline void oplus_ddl_stamp(struct task_struct *p, u64 deadline) { }
static inline void oplus_ddl_running(struct task_struct *p) { }
#endif

#define PIPELINE_UI	200
#define PIPELINE_TOP	300

static inline int oplus_pipeline_cpu(int code)
{
	if (code <= 0)
		return -1;
	if (code >= PIPELINE_TOP)
		return code - PIPELINE_TOP;
	if (code >= PIPELINE_UI)
		return code - PIPELINE_UI;
	return code;
}

static inline int oplus_pipeline_level(int code)
{
	return code == -2 || code == -3 || code >= PIPELINE_UI ? 2 : 1;
}

#endif
