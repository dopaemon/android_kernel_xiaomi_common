// SPDX-License-Identifier: GPL-2.0-only
/*
 * Shared /proc/oplus_mem directory provider for in-tree Oplus MM modules.
 */

#include <linux/mutex.h>
#include <linux/proc_fs.h>
#include "oplus_mem_proc.h"

static DEFINE_MUTEX(oplus_mem_proc_lock);
static struct proc_dir_entry *oplus_mem_proc_root;

struct proc_dir_entry *oplus_mem_get_proc_root(void)
{
	struct proc_dir_entry *dir;

	dir = READ_ONCE(oplus_mem_proc_root);
	if (likely(dir))
		return dir;

	mutex_lock(&oplus_mem_proc_lock);
	dir = oplus_mem_proc_root;
	if (!dir) {
		dir = proc_mkdir("oplus_mem", NULL);
		WRITE_ONCE(oplus_mem_proc_root, dir);
	}
	mutex_unlock(&oplus_mem_proc_lock);

	return dir;
}
