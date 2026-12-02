// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 */

#define pr_fmt(fmt) "oplus_locking: " fmt

#include <linux/sched.h>
#include <linux/module.h>
#include <linux/of.h>
#include "locking_main.h"

#define FEATURE_ENABLE	0xFFFFFFFFU

unsigned int g_opt_enable;
unsigned int g_opt_debug;
static unsigned int dynamic_switch = FEATURE_ENABLE;

static void parse_dts_switch(void)
{
	struct device_node *np;
	u32 val;

	np = of_find_node_by_name(NULL, "oplus_sync_ipc");
	if (np) {
		if (!of_property_read_u32(np, "disable", &val))
			dynamic_switch = val;
		of_node_put(np);
	}
}

static int __init locking_opt_init(void)
{
	parse_dts_switch();

	g_opt_enable |= LK_MUTEX_ENABLE;
	g_opt_enable |= LK_RWSEM_ENABLE;
	g_opt_enable |= LK_FUTEX_ENABLE;
#ifdef CONFIG_OPLUS_LOCKING_OSQ
	g_opt_enable |= LK_OSQ_ENABLE;
#endif
	g_opt_enable &= dynamic_switch;

	lk_sysfs_init();
	register_rwsem_vendor_hooks();
	register_mutex_vendor_hooks();
	register_futex_vendor_hooks();

	pr_info("initialized successfully (g_opt_enable=0x%x)\n", g_opt_enable);
	return 0;
}

static void __exit locking_opt_exit(void)
{
	g_opt_enable = 0;
	unregister_rwsem_vendor_hooks();
	unregister_mutex_vendor_hooks();
	unregister_futex_vendor_hooks();
	lk_sysfs_exit();
}

module_init(locking_opt_init);
module_exit(locking_opt_exit);
module_param_named(locking_enable, g_opt_enable, uint, 0660);
module_param_named(locking_debug, g_opt_debug, uint, 0660);
MODULE_DESCRIPTION("Oplus Locking Strategy Vendor Hooks Driver");
MODULE_LICENSE("GPL v2");
