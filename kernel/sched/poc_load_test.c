// SPDX-License-Identifier: GPL-2.0
#include <kunit/test.h>
#include <linux/module.h>

#include "poc_load.h"

static void poc_load_encoding_test(struct kunit *test)
{
	unsigned int level;

	KUNIT_EXPECT_EQ(test, poc_load_level(0), 0);
	KUNIT_EXPECT_EQ(test, poc_load_level(1), 4);
	KUNIT_EXPECT_EQ(test, poc_load_level(3), 10);
	KUNIT_EXPECT_EQ(test, poc_load_level(U64_MAX), POC_LOAD_MAX);

	/* All four fractional steps are representable from weight 4 on. */
	for (level = 12; level <= POC_LOAD_MAX; level++) {
		u64 weight = poc_load_weight(level);

		KUNIT_EXPECT_EQ(test, poc_load_level(weight), level);
		KUNIT_EXPECT_LT(test, poc_load_level(weight - 1), level);
	}
}

static void poc_load_limit_test(struct kunit *test)
{
	u8 target = poc_load_level(1024);

	/*
	 * Adding 1024 makes the target 2048. With a four-step margin
	 * a candidate must end below 1280, so it must start below 256.
	 */
	KUNIT_EXPECT_EQ(test, poc_load_limit(target, 1024, 4), poc_load_level(256));
	KUNIT_EXPECT_EQ(test, poc_load_limit(target, 1024, 5), 0);
	KUNIT_EXPECT_EQ(test, poc_load_limit(target, 1024, POC_LOAD_MAX), 0);
	KUNIT_EXPECT_EQ(test, poc_load_limit(0, 1024, 1), 0);
}

static void poc_load_mask_test(struct kunit *test)
{
	static const u64 members[] = {
		0, BIT_ULL(0), GENMASK_ULL(8, 0), BIT_ULL(63) | BIT_ULL(7), U64_MAX,
	};
	union {
		u8 load[64];
		__le64 words[8];
	} cpus;
	unsigned int i, limit, cpu;

	for (cpu = 0; cpu < ARRAY_SIZE(cpus.load); cpu++)
		cpus.load[cpu] = (cpu * 33) & POC_LOAD_MAX;

	/* Compare the packed result to a scalar scan, including strict ties. */
	for (limit = 0; limit <= POC_LOAD_MAX; limit++) {
		u64 expected = 0;

		for (cpu = 0; cpu < ARRAY_SIZE(cpus.load); cpu++)
			if (cpus.load[cpu] < limit)
				expected |= BIT_ULL(cpu);
		for (i = 0; i < ARRAY_SIZE(members); i++)
			KUNIT_ASSERT_EQ(test, poc_load_below(cpus.words, members[i], limit),
					expected & members[i]);
	}
}

static struct kunit_case poc_load_cases[] = {
	KUNIT_CASE(poc_load_encoding_test),
	KUNIT_CASE(poc_load_limit_test),
	KUNIT_CASE(poc_load_mask_test),
	{}
};

static struct kunit_suite poc_load_suite = {
	.name = "sched-poc-load",
	.test_cases = poc_load_cases,
};

kunit_test_suite(poc_load_suite);
MODULE_LICENSE("GPL");
