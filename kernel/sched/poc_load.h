/* SPDX-License-Identifier: GPL-2.0 */
/* Piece-Of-Cake load encoding, based on Masahito Suzuki's POC Selector. */
#ifndef _KERNEL_SCHED_POC_LOAD_H
#define _KERNEL_SCHED_POC_LOAD_H

#include <linux/bitops.h>
#include <linux/math.h>
#include <linux/minmax.h>
#include <asm/byteorder.h>

#define POC_LOAD_FP	2
#define POC_LOAD_MAX	127U

/* Bit length and two fractional bits. Reserve bit 7 for comparisons. */
static __always_inline u8 poc_load_level(u64 weight)
{
	unsigned int shift, level;

	if (!weight)
		return 0;
	shift = __builtin_clzll(weight);
	level = (64 - shift) << POC_LOAD_FP;
	level |= (weight << shift) << 1 >> (64 - POC_LOAD_FP);
	return min(level, POC_LOAD_MAX);
}

static inline u64 poc_load_weight(u8 level)
{
	u64 frac = level & ((1 << POC_LOAD_FP) - 1);

	return (((1 << POC_LOAD_FP) + frac) << (level >> POC_LOAD_FP)) >>
	       (POC_LOAD_FP + 1);
}

/*
 * Find the exclusive upper bound on a candidate's current load. Add the
 * wakee to the target first, then subtract it from the first disallowed
 * bucket. Rounding the cutoff down keeps the comparison conservative.
 */
static inline u8 poc_load_limit(u8 target, u64 weight, unsigned int margin)
{
	u8 projected = poc_load_level(poc_load_weight(target) + weight);
	u64 limit;

	if (!margin || projected < margin)
		return 0;
	limit = poc_load_weight(projected - margin + 1);
	if (limit <= weight)
		return 0;
	return poc_load_level(limit - weight);
}

#define POC_BYTES_LSB	0x0101010101010101ULL
#define POC_BYTES_MSB	0x8080808080808080ULL
#define POC_BYTES_PACK	0x0102040810204080ULL

/* Each byte is at most 127. Setting bit 7 prevents inter-byte borrows. */
static inline u64 poc_load_below(const __le64 *words, u64 members, u8 limit)
{
	int nr = DIV_ROUND_UP(fls64(members), 8);
	u64 limits = limit * POC_BYTES_LSB;
	u64 mask = 0;
	int i;

	for (i = 0; i < nr; i++) {
		u64 loads = le64_to_cpu(READ_ONCE(words[i]));
		u64 below = ~((loads | POC_BYTES_MSB) - limits) & POC_BYTES_MSB;

		mask |= (((below >> 7) * POC_BYTES_PACK) >> 56) << (i * 8);
	}
	return mask & members;
}

#endif /* _KERNEL_SCHED_POC_LOAD_H */
