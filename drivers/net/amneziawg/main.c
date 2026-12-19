// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 * Copyright (C) 2024 AmneziaVPN <admin@amnezia.org>. All Rights Reserved.
 */

#include "version.h"
#include "device.h"
#include "noise.h"
#include "queueing.h"
#include "ratelimiter.h"
#include "netlink.h"
#include <uapi/linux/amneziawg.h>

#include <linux/init.h>
#include <linux/module.h>
#include <net/genetlink.h>
#include <net/rtnetlink.h>

static int __init awg_mod_init(void)
{
	int ret;

	ret = awg_allowedips_slab_init();
	if (ret < 0)
		goto err_allowedips;

#ifdef DEBUG
	ret = -ENOTRECOVERABLE;
	if (!awg_allowedips_selftest() || !awg_packet_counter_selftest() ||
	    !awg_ratelimiter_selftest())
		goto err_peer;
#endif
	awg_noise_init();

	ret = awg_peer_init();
	if (ret < 0)
		goto err_peer;

	ret = awg_device_init();
	if (ret < 0)
		goto err_device;

	ret = awg_genetlink_init();
	if (ret < 0)
		goto err_netlink;

	pr_info("AmneziaWG " AMNEZIAWG_VERSION " loaded. See amnezia.org for information.\n");
	pr_info("Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.\n");
	pr_info("Copyright (C) 2024-2025 AmneziaVPN <admin@amnezia.org>. All Rights Reserved.\n");

	return 0;

err_netlink:
	awg_device_uninit();
err_device:
	awg_peer_uninit();
err_peer:
	awg_allowedips_slab_uninit();
err_allowedips:
	return ret;
}

static void __exit awg_mod_exit(void)
{
	awg_genetlink_uninit();
	awg_device_uninit();
	awg_peer_uninit();
	awg_allowedips_slab_uninit();
}

module_param(bogus_endpoints, int, 0600);
module_param(bogus_endpoints_prefix, charp, 0600);
module_param(bogus_endpoints_prefix6, charp, 0600);
module_init(awg_mod_init);
module_exit(awg_mod_exit);
MODULE_LICENSE("GPL v2");
MODULE_DESCRIPTION("AmneziaWG secure network tunnel");
MODULE_AUTHOR("Jason A. Donenfeld <Jason@zx2c4.com>, AmneziaVPN <admin@amnezia.org>");
MODULE_VERSION(AMNEZIAWG_VERSION);
MODULE_ALIAS_RTNL_LINK(KBUILD_MODNAME);
MODULE_ALIAS_GENL_FAMILY(AWG_GENL_NAME);
