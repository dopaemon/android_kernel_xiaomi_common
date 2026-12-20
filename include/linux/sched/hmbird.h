/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_SCHED_HMBIRD_H
#define _LINUX_SCHED_HMBIRD_H

struct task_struct;

#ifdef CONFIG_OPLUS_FEATURE_GAME_OPT
void game_opt_hmbird_session(struct task_struct *leader);
#else
static inline void game_opt_hmbird_session(struct task_struct *leader) { }
#endif

#ifdef CONFIG_SCHED_HMBIRD
void hmbird_panel_refresh(unsigned int hz);
unsigned long hmbird_cpu_util(int cpu);
#else
static inline void hmbird_panel_refresh(unsigned int hz) { }
static inline unsigned long hmbird_cpu_util(int cpu) { return 0; }
#endif

#endif
