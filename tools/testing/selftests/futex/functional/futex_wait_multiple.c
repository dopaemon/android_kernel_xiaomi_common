// SPDX-License-Identifier: GPL-2.0-or-later
/* Exercise the native and compat layouts of the legacy Fsync syscall. */
#include <errno.h>
#include <linux/futex.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include "kselftest.h"

static uint32_t words[FUTEX_WAITV_MAX];
static struct futex_wait_block blocks[FUTEX_WAITV_MAX];

static int wait_multiple(void *v, unsigned int count, int flags,
			 const struct timespec *timeout)
{
	return syscall(SYS_futex, v, FUTEX_WAIT_MULTIPLE | flags, count,
		       timeout, NULL, 0);
}

struct wake_args {
	int index;
	int flags;
};

static void *wake_one(void *data)
{
	struct wake_args *a = data;
	int i, ret;

	for (i = 0; i < 1000; i++) {
		usleep(1000);
		ret = syscall(SYS_futex, &words[a->index],
			      FUTEX_WAKE_BITSET | a->flags, 1, NULL, NULL, 2);
		if (ret)
			return (void *)(intptr_t)ret;
	}
	return NULL;
}

static void check_wake(int count, int flags)
{
	struct wake_args args = { .index = count - 1, .flags = flags };
	const struct timespec timeout = { .tv_sec = 3 };
	pthread_t tid;
	void *woken;
	int ret;

	if (pthread_create(&tid, NULL, wake_one, &args))
		ksft_exit_fail_msg("pthread_create failed\n");
	ret = wait_multiple(blocks, count, flags, &timeout);
	if (pthread_join(tid, &woken))
		ksft_exit_fail_msg("pthread_join failed\n");
	ksft_test_result(ret == args.index && (intptr_t)woken == 1,
			 "%s wake index %d of %d\n",
			 flags ? "private" : "shared", args.index, count);
}

int main(void)
{
	struct timespec timeout = { .tv_nsec = 2000000 };
	int i, ret;

	ksft_print_header();
	if (wait_multiple(blocks, 0, 0, NULL) == -1 && errno == ENOSYS)
		ksft_exit_skip("FUTEX_WAIT_MULTIPLE unavailable\n");
	ksft_set_plan(10);
	for (i = 0; i < FUTEX_WAITV_MAX; i++) {
		blocks[i].uaddr = &words[i];
		blocks[i].bitset = 2;
	}
	ret = wait_multiple(blocks, 0, 0, NULL);
	ksft_test_result(ret == -1 && errno == EINVAL, "empty vector\n");
	ret = wait_multiple(blocks, FUTEX_WAITV_MAX + 1, 0, NULL);
	ksft_test_result(ret == -1 && errno == EINVAL, "oversized vector\n");
	ret = wait_multiple(NULL, 3, 0, &timeout);
	ksft_test_result(ret == -1 && errno == EFAULT, "bad vector\n");
	blocks[1].val = 1;
	ret = wait_multiple(blocks, 2, 0, &timeout);
	ksft_test_result(ret == -1 && errno == EAGAIN, "value mismatch\n");
	blocks[1].val = 0;
	ret = wait_multiple(blocks, 2, 0, &timeout);
	ksft_test_result(ret == -1 && errno == ETIMEDOUT, "relative timeout\n");
	timeout.tv_nsec = 1000000000;
	ret = wait_multiple(blocks, 1, 0, &timeout);
	ksft_test_result(ret == -1 && errno == EINVAL, "bad timeout\n");
	blocks[0].bitset = 0;
	check_wake(1, 0);
	check_wake(2, FUTEX_PRIVATE_FLAG);
	check_wake(3, 0);
	check_wake(FUTEX_WAITV_MAX, FUTEX_PRIVATE_FLAG);
	ksft_finished();
}
