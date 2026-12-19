/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Copyright (C) 2015-2019 Jason A. Donenfeld <Jason@zx2c4.com>. All Rights Reserved.
 */

#ifndef _AWG_TIMERS_H
#define _AWG_TIMERS_H

#include <linux/ktime.h>

struct awg_peer;

void awg_timers_init(struct awg_peer *peer);
void awg_timers_stop(struct awg_peer *peer);
void awg_timers_data_sent(struct awg_peer *peer);
void awg_timers_data_received(struct awg_peer *peer);
void awg_timers_any_authenticated_packet_sent(struct awg_peer *peer);
void awg_timers_any_authenticated_packet_received(struct awg_peer *peer);
void awg_timers_handshake_initiated(struct awg_peer *peer);
void awg_timers_handshake_complete(struct awg_peer *peer);
void awg_timers_session_derived(struct awg_peer *peer);
void awg_timers_any_authenticated_packet_traversal(struct awg_peer *peer);

static inline bool awg_birthdate_has_expired(u64 birthday_nanoseconds,
					    u64 expiration_seconds)
{
	return (s64)(birthday_nanoseconds + expiration_seconds * NSEC_PER_SEC)
		<= (s64)ktime_get_coarse_boottime_ns();
}

#endif /* _AWG_TIMERS_H */
