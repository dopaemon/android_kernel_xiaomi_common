// SPDX-License-Identifier: GPL-2.0-only
/* Android CPU profiles shared by HMBIRD and Oplus UX consumers. */
#include <linux/cgroup.h>
#include <linux/hash.h>
#include <linux/jiffies.h>
#include <linux/percpu.h>
#include <linux/sched.h>
#include <linux/string.h>

#include "android_profiles.h"

#if defined(CONFIG_CPUSETS) || defined(CONFIG_CGROUP_SCHED)
struct profile_entry {
	u64 serial;
	unsigned long expires;
	enum android_profile profile;
};

static DEFINE_PER_CPU(struct profile_entry[32], profile_cache);

static enum android_profile find_profile(struct cgroup *group)
{
	char name[32];
	int depth;

	/* Android may put a task below both uid_<uid> and pid_<pid>. */
	for (depth = 0; group && group->level && depth < 4; depth++) {
		if (cgroup_name(group, name, sizeof(name)) > 0) {
			if (!strcmp(name, "top-app"))
				return AP_TOP_APP;
			if (!strcmp(name, "audio-app"))
				return AP_AUDIO_APP;
			if (!strcmp(name, "foreground"))
				return AP_FOREGROUND;
			if (!strcmp(name, "camera-daemon"))
				return AP_CAMERA_DAEMON;
			if (!strcmp(name, "system-background"))
				return AP_SYSTEM_BACKGROUND;
			if (!strcmp(name, "background"))
				return AP_BACKGROUND;
			if (!strcmp(name, "restricted"))
				return AP_RESTRICTED;
		}
		group = cgroup_parent(group);
	}
	return AP_UNKNOWN;
}

static enum android_profile group_profile(struct cgroup *group)
{
	struct profile_entry *cache, *entry;
	u64 serial;

	if (!group || !group->level)
		return AP_UNKNOWN;

	/*
	 * A kernfs ID can occur in both the cpuset and cpu v1 hierarchies.
	 * Use the globally unique CSS serial, without retaining a group
	 * pointer. Renames expire after a quarter second.
	 */
	serial = group->self.serial_nr;
	cache = *this_cpu_ptr(&profile_cache);
	entry = &cache[hash_64(serial, ilog2(ARRAY_SIZE(profile_cache)))];
	if (entry->serial != serial || time_after_eq(jiffies, entry->expires)) {
		entry->profile = find_profile(group);
		entry->serial = serial;
		entry->expires = jiffies + HZ / 4;
	}
	return entry->profile;
}

enum android_profile android_task_profile(struct task_struct *p)
{
	enum android_profile profile = AP_UNKNOWN;
	struct css_set *set;
	unsigned long flags;

	if (!p)
		return AP_UNKNOWN;

	/* A single snapshot also covers a task moving between groups. */
	rcu_read_lock();
	set = task_css_set(p);
	local_irq_save(flags);
#ifdef CONFIG_CPUSETS
	profile = group_profile(set->subsys[cpuset_cgrp_id]->cgroup);
#endif
#ifdef CONFIG_CGROUP_SCHED
	if (profile == AP_UNKNOWN)
		profile = group_profile(set->subsys[cpu_cgrp_id]->cgroup);
#endif
	local_irq_restore(flags);
	rcu_read_unlock();
	return profile;
}
#else
enum android_profile android_task_profile(struct task_struct *p)
{
	return AP_UNKNOWN;
}
#endif
