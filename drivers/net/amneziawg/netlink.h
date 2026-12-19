/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 */

#ifndef _AWG_NETLINK_H
#define _AWG_NETLINK_H

#include "peer.h"
#include "noise.h"

extern int bogus_endpoints;
extern char *bogus_endpoints_prefix;
extern char *bogus_endpoints_prefix6;

int awg_genl_mcast_peer_unknown(struct awg_device *wg, const u8 pubkey[NOISE_PUBLIC_KEY_LEN],
				struct endpoint *endpoint);
int awg_genetlink_init(void);
void awg_genetlink_uninit(void);

#endif /* _AWG_NETLINK_H */
