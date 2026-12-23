/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _LINUX_CPUIDLE_NAP_H
#define _LINUX_CPUIDLE_NAP_H

#include <linux/percpu.h>

#ifdef CONFIG_CPU_IDLE_GOV_NAP
DECLARE_PER_CPU(bool, nap_cpu_enabled);
void nap_prepare_idle(void);

static inline void cpuidle_nap_prepare(void)
{
	if (unlikely(this_cpu_read(nap_cpu_enabled)))
		nap_prepare_idle();
}
#else
static inline void cpuidle_nap_prepare(void) { }
#endif
#endif
