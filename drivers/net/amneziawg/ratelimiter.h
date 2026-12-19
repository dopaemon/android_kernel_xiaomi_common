/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 */

#ifndef _AWG_RATELIMITER_H
#define _AWG_RATELIMITER_H

#include <linux/skbuff.h>

int awg_ratelimiter_init(void);
void awg_ratelimiter_uninit(void);
bool awg_ratelimiter_allow(struct sk_buff *skb, struct net *net);

#ifdef DEBUG
bool awg_ratelimiter_selftest(void);
#endif

#endif /* _AWG_RATELIMITER_H */
