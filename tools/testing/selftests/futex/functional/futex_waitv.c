// SPDX-License-Identifier: GPL-2.0-or-later
/*
 * futex_waitv() test by André Almeida <andrealmeid@collabora.com>
 *
 * Copyright 2021 Collabora Ltd.
 */

#include <errno.h>
#include <libgen.h>
#include <sys/mman.h>
#include <unistd.h>
#include <getopt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <stdint.h>
#include "futextest.h"
#include "futex2test.h"
#include "logging.h"

#define TEST_NAME "futex-wait"
#define NR_FUTEXES 30
static struct futex_waitv waitv[NR_FUTEXES];
static uint32_t futexes[NR_FUTEXES];

void usage(char *prog)
{
	printf("Usage: %s\n", prog);
	printf("  -c	Use color\n");
	printf("  -h	Display this help message\n");
	printf("  -v L	Verbosity level: %d=QUIET %d=CRITICAL %d=INFO\n",
	       VQUIET, VCRITICAL, VINFO);
}

static void *waiterfn(void *arg)
{
	struct timespec to;
	int *result = arg;

	if (clock_gettime(CLOCK_MONOTONIC, &to))
		ksft_exit_fail_msg("clock_gettime: %s\n", strerror(errno));
	to.tv_sec += 3;
	*result = futex_waitv(waitv, NR_FUTEXES, 0, &to, CLOCK_MONOTONIC);
	if (*result < 0)
		*result = -errno;
	return NULL;
}

static void check_wake(unsigned int flags)
{
	const int last = NR_FUTEXES - 1;
	pthread_t waiter;
	int i, res, result;

	res = pthread_create(&waiter, NULL, waiterfn, &result);
	if (res)
		ksft_exit_fail_msg("pthread_create: %s\n", strerror(res));

	/* A fixed sleep cannot guarantee that the waiter is queued under load. */
	for (i = 0; i < 1000; i++) {
		usleep(1000);
		res = futex_wake(u64_to_ptr(waitv[last].uaddr), 1, flags);
		if (res)
			break;
	}
	if (pthread_join(waiter, NULL))
		ksft_exit_fail_msg("pthread_join failed\n");
	ksft_test_result(res == 1 && result == last,
			 "futex_waitv %s: woken=%d index=%d\n",
			 flags ? "private" : "shared", res, result);
}

static void check_error(struct futex_waitv *v, clockid_t clock, int expected,
			const char *name)
{
	struct timespec to;
	int res, err;

	if (clock_gettime(CLOCK_MONOTONIC, &to))
		ksft_exit_fail_msg("clock_gettime: %s\n", strerror(errno));
	to.tv_sec++;
	res = futex_waitv(v, NR_FUTEXES, 0, &to, clock);
	err = errno;
	ksft_test_result(res == -1 && err == expected,
			 "%s: result=%d errno=%d (expected %d)\n",
			 name, res, err, expected);
}

int main(int argc, char *argv[])
{
	uint32_t *shared;
	int c, i;

	while ((c = getopt(argc, argv, "cht:v:")) != -1) {
		switch (c) {
		case 'c':
			log_color(1);
			break;
		case 'h':
			usage(basename(argv[0]));
			exit(0);
		case 'v':
			log_verbosity(atoi(optarg));
			break;
		default:
			usage(basename(argv[0]));
			exit(1);
		}
	}

	ksft_print_header();
	ksft_set_plan(7);
	ksft_print_msg("%s: Test FUTEX_WAITV\n",
		       basename(argv[0]));

	for (i = 0; i < NR_FUTEXES; i++) {
		waitv[i].uaddr = (uintptr_t)&futexes[i];
		waitv[i].flags = FUTEX_32 | FUTEX_PRIVATE_FLAG;
		waitv[i].val = 0;
		waitv[i].__reserved = 0;
	}

	check_wake(FUTEX_PRIVATE_FLAG);

	/* Anonymous shared memory also works on Android without SysV IPC. */
	shared = mmap(NULL, sizeof(futexes), PROT_READ | PROT_WRITE,
		      MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (shared == MAP_FAILED)
		ksft_exit_fail_msg("mmap: %s\n", strerror(errno));
	for (i = 0; i < NR_FUTEXES; i++) {
		waitv[i].uaddr = (uintptr_t)&shared[i];
		waitv[i].flags = FUTEX_32;
	}
	check_wake(0);

	waitv[0].flags = FUTEX_PRIVATE_FLAG;
	check_error(waitv, CLOCK_MONOTONIC, EINVAL, "missing FUTEX_32");
	waitv[0].flags |= FUTEX_32;
	waitv[0].uaddr = (uintptr_t)shared + 1;
	check_error(waitv, CLOCK_MONOTONIC, EINVAL, "unaligned address");
	waitv[0].uaddr = 0;
	check_error(waitv, CLOCK_MONOTONIC, EFAULT, "NULL futex address");
	waitv[0].uaddr = (uintptr_t)shared;
	check_error(NULL, CLOCK_MONOTONIC, EINVAL, "NULL vector");
	check_error(waitv, CLOCK_TAI, EINVAL, "invalid clockid");
	munmap(shared, sizeof(futexes));
	ksft_finished();
}
