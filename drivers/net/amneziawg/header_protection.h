/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _AWG_HEADER_PROTECTION
#define _AWG_HEADER_PROTECTION

#include "messages.h"

#include <linux/types.h>
#include <linux/spinlock.h>
#include <crypto/chacha.h>

struct awg_device;

enum header_protection_lengths {
	HEADER_PROTECTION_KEY_SIZE = CHACHA_KEY_SIZE,
	HEADER_PROTECTION_NONCE_SIZE = 12,
};

struct header_protection {
	u32 key[CHACHA_KEY_SIZE / sizeof(u32)];
	/* RX may run in softirq context. */
	rwlock_t lock;
	bool has_protection;
};

bool awg_header_protection_init(u32 *state, struct awg_device *dev, u8 *nonce);
void awg_header_protection_set_key(struct header_protection *p,
				   u8 key[HEADER_PROTECTION_KEY_SIZE]);
bool awg_header_protection_get_key(struct header_protection *p,
				   u8 key[HEADER_PROTECTION_KEY_SIZE]);

#endif
