// SPDX-License-Identifier: GPL-2.0
/* neon implementation: 4-lane vectors (flags set in the Makefile). */
#define NAP_VL 4
#define NAP_SYM(n) nap_neon_##n
#include "nap_fpu_impl.h"

const struct nap_fpu_ops nap_fpu_neon = {
	.name = "neon",
	.init = nap_neon_init,
	.learn = nap_neon_learn,
	.plan = nap_neon_plan,
};
