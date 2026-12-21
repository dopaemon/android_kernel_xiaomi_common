/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _KERNEL_SCHED_ANDROID_PROFILES_H
#define _KERNEL_SCHED_ANDROID_PROFILES_H

struct task_struct;

enum android_profile {
	AP_UNKNOWN,
	AP_TOP_APP,
	AP_AUDIO_APP,
	AP_FOREGROUND,
	AP_CAMERA_DAEMON,
	AP_SYSTEM_BACKGROUND,
	AP_BACKGROUND,
	AP_RESTRICTED,
};

enum android_profile android_task_profile(struct task_struct *p);
#ifdef CONFIG_OPLUS_FEATURE_SCHED_ASSIST
enum android_profile oplus_task_profile(struct task_struct *p);
#endif

#endif
