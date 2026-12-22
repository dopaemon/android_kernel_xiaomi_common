// SPDX-License-Identifier: GPL-2.0-only
/* Run only on a disposable Mayfly test VM. This exercises a CPU halt. */
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "../kselftest.h"

#define CTL "/sys/devices/system/cpu/cpu4/core_ctl/"
#define HB "/proc/hmbird_sched/"
#define TARGET 5
#define WORKERS 16

static atomic_bool done;
static atomic_ulong progress[WORKERS];
static atomic_bool bad_cpu;

static bool read_line(const char *path, char *line, size_t size)
{
	FILE *file = fopen(path, "r");
	bool ok;

	if (!file)
		return false;
	ok = fgets(line, size, file) != NULL;
	fclose(file);
	if (ok)
		line[strcspn(line, "\n")] = 0;
	return ok;
}

static bool matches(const char *path, const char *want)
{
	char buf[64];

	return read_line(path, buf, sizeof(buf)) && !strcmp(buf, want);
}

static bool write_ctl(const char *path, const char *value)
{
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	ssize_t len = strlen(value);
	bool ok;

	if (fd < 0)
		return false;
	ok = write(fd, value, len) == len;
	close(fd);
	return ok;
}

static bool wait_paused(int expected)
{
	char line[160];
	int retry, cpu, paused;
	FILE *file;

	for (retry = 0; retry < 200; retry++) {
		file = fopen(CTL "global_state", "r");
		if (!file)
			return false;
		cpu = -1;
		paused = -1;
		while (fgets(line, sizeof(line), file)) {
			if (sscanf(line, "CPU%d", &cpu) == 1)
				continue;
			if (cpu == TARGET && sscanf(line, " Paused: %d", &paused) == 1)
				break;
		}
		fclose(file);
		if (paused == expected)
			return true;
		usleep(10000);
	}
	return false;
}

static void *worker(void *arg)
{
	atomic_ulong *count = arg;
	cpu_set_t mask;

	CPU_ZERO(&mask);
	CPU_SET(TARGET, &mask);
	if (sched_setaffinity(0, sizeof(mask), &mask)) {
		atomic_store(&bad_cpu, true);
		return NULL;
	}
	while (!atomic_load(&done)) {
		if (sched_getcpu() != TARGET)
			atomic_store(&bad_cpu, true);
		atomic_fetch_add_explicit(count, 1, memory_order_relaxed);
	}
	return NULL;
}

static bool all_advanced(void)
{
	unsigned long before[WORKERS];
	int i, retry;

	for (i = 0; i < WORKERS; i++)
		before[i] = atomic_load(&progress[i]);
	for (retry = 0; retry < 200; retry++) {
		usleep(10000);
		for (i = 0; i < WORKERS; i++)
			if (atomic_load(&progress[i]) == before[i])
				break;
		if (i == WORKERS)
			return !atomic_load(&bad_cpu);
	}
	return false;
}

int main(void)
{
	const char *opt = getenv("HMBIRD_WALT_TEST");
	pthread_t threads[WORKERS];
	char pref[64], delay[32];
	cpu_set_t mask;
	bool ok, restored;
	int n, i;

	ksft_print_header();
	if (!opt || strcmp(opt, "1") || geteuid() ||
	    !matches("/sys/kernel/sched_ext/root/ops", "hmbird") ||
	    !matches(HB "partial_ctrl", "0") || !matches(CTL "enable", "0") ||
	    !matches(CTL "max_cpus", "3") || !matches(CTL "active_cpus", "3") ||
	    !matches(CTL "min_partial_cpus", "0") ||
	    !read_line(CTL "not_preferred", pref, sizeof(pref)) ||
	    !read_line(CTL "offline_delay_ms", delay, sizeof(delay)))
		ksft_exit_skip("Requires HMBIRD_WALT_TEST=1 and idle Waipio core_ctl\n");

	CPU_ZERO(&mask);
	CPU_SET(0, &mask);
	if (sched_setaffinity(0, sizeof(mask), &mask))
		ksft_exit_skip("CPU0 unavailable\n");

	ksft_set_plan(1);
	for (n = 0; n < WORKERS; n++)
		if (pthread_create(&threads[n], NULL, worker, &progress[n]))
			break;

	ok = n == WORKERS && all_advanced() &&
	     write_ctl(CTL "not_preferred", "0 1 0") &&
	     write_ctl(CTL "offline_delay_ms", "0") &&
	     write_ctl(CTL "max_cpus", "2");
	for (i = 0; ok && i < 4; i++)
		ok = write_ctl(CTL "enable", "1") && wait_paused(1) &&
		     all_advanced() && write_ctl(CTL "enable", "0") &&
		     wait_paused(0) && all_advanced();

	restored = write_ctl(CTL "enable", "0");
	restored &= write_ctl(CTL "max_cpus", "3");
	restored &= write_ctl(CTL "offline_delay_ms", delay);
	restored &= write_ctl(CTL "not_preferred", pref);
	atomic_store(&done, true);
	while (n > 0)
		pthread_join(threads[--n], NULL);
	ksft_test_result(ok && restored && !atomic_load(&bad_cpu) &&
			 matches("/sys/kernel/sched_ext/root/ops", "hmbird"),
			 "WALT drains CPU5 with pinned HMBIRD workers\n");
	ksft_finished();
}
