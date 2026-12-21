// SPDX-License-Identifier: GPL-2.0-only
/* Run on an isolated Mayfly kernel with a full HMBIRD instance. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "../kselftest.h"

#define SA "/proc/oplus_scheduler/sched_assist/"
#define HB "/proc/hmbird_sched/"
#define DDL SA "ddl_task"
#define DDL_ON SA "sched_ddl_enabled"
#define CHECK(x) do { \
	if (!(x)) \
		ksft_exit_fail_msg("line %d: %s, errno %d\n", __LINE__, #x, errno); \
} while (0)

struct ddl_request {
	int32_t tid;
	_Alignas(8) uint64_t ms;
};

static atomic_int tid;

static void *worker(void *arg)
{
	(void)arg;
	atomic_store(&tid, syscall(SYS_gettid));
	while (atomic_load(&tid))
		usleep(1000);
	return NULL;
}

static int put(const char *path, const char *text)
{
	int fd, ret;

	fd = open(path, O_WRONLY);
	if (fd < 0)
		return -errno;
	ret = write(fd, text, strlen(text));
	ret = ret < 0 ? -errno : ret == (int)strlen(text) ? 0 : -EIO;
	close(fd);
	return ret;
}

static void get(const char *path, char *buf, int size)
{
	int fd = open(path, O_RDONLY);
	int n;

	CHECK(fd >= 0);
	n = read(fd, buf, size - 1);
	CHECK(n >= 0);
	buf[n] = 0;
	close(fd);
}

static void expect(int target, int ms)
{
	int actual, value;
	char buf[80];

	snprintf(buf, sizeof(buf), "r %d", target);
	CHECK(!put(DDL, buf));
	get(DDL, buf, sizeof(buf));
	CHECK(sscanf(buf, "%d ddl = %d", &actual, &value) == 2);
	CHECK(actual == target && value == ms);
}

static unsigned long long queue_count(int level)
{
	FILE *fp = fopen(HB "hmbird_stats", "r");
	char line[256];
	unsigned long long count;
	int value;

	CHECK(fp);
	while (fgets(line, sizeof(line), fp)) {
		if (sscanf(line, "level %d target_ns %*u queued %llu",
			   &value, &count) == 2 && value == level) {
			fclose(fp);
			return count;
		}
	}
	fclose(fp);
	return 0;
}

/* clear_child_tid can wake pthread_join() before the final PID detach. */
static void wait_for_exit(int thread_id)
{
	int i;

	for (i = 0; i < 1000; i++) {
		if (syscall(SYS_tgkill, getpid(), thread_id, 0) < 0) {
			CHECK(errno == ESRCH);
			return;
		}
		usleep(1000);
	}
	ksft_exit_fail_msg("Thread %d still registered after join\n", thread_id);
}

static void test_deadline(void)
{
	struct ddl_request req = { .tid = getpid(), .ms = 18 };
	unsigned long set_one = _IOW(0xdd, 0, struct ddl_request);
	unsigned long set_all = _IOW(0xdd, 1, struct ddl_request);
	unsigned long long before;
	pthread_t t;
	char line[100];
	int i, old_tid, fd = open(DDL, O_RDWR);

	CHECK(fd >= 0);
	CHECK(!pthread_create(&t, NULL, worker, NULL));
	while (!atomic_load(&tid))
		usleep(100);
	CHECK(put(DDL, "p 0 1") == -EINVAL);
	CHECK(put(DDL, "p -1 1") == -EINVAL);
	CHECK(put(DDL, "p 1 5001") == -EINVAL);
	CHECK(put(DDL, "r 0 0") == -EINVAL);
	CHECK(put(DDL, "bogus") == -EINVAL);
	CHECK(put(DDL_ON, "2") == -EINVAL);
	CHECK(ioctl(fd, _IO(0xdd, 1), &req) < 0 && errno == ENOTTY);
	CHECK(!ioctl(fd, set_all, &req));
	expect(getpid(), 18);
	expect(atomic_load(&tid), 18);
	req.ms = 1;
	CHECK(!ioctl(fd, set_one, &req));
	expect(atomic_load(&tid), 18);
	expect(getpid(), 1);
	CHECK(!put(DDL_ON, "1"));
	before = queue_count(1);
	for (i = 0; i < 100; i++)
		usleep(1000);
	CHECK(queue_count(1) > before);
	get(SA "ddl_sinfo", line, sizeof(line));
	CHECK(strstr(line, " misses = "));
	ksft_print_msg("%s", line);
	CHECK(!put(DDL_ON, "0"));
	before = queue_count(1);
	for (i = 0; i < 20; i++)
		usleep(1000);
	CHECK(queue_count(1) == before);
	CHECK(!put(DDL_ON, "1"));
	snprintf(line, sizeof(line), "p %d 0", getpid());
	CHECK(!put(DDL, line));
	expect(getpid(), 0);
	expect(atomic_load(&tid), 18);
	old_tid = atomic_exchange(&tid, 0);
	CHECK(!pthread_join(t, NULL));
	wait_for_exit(old_tid);
	get(DDL, line, sizeof(line));
	CHECK(!*line);
	CHECK(!put(DDL, "r 0"));
	close(fd);
	ksft_test_result_pass("Soft latency targets, per-thread override and disable\n");
}

#define PIPE_NODE SA "pipeline_pids_cpus"

static void test_pipeline(void)
{
	unsigned long long start;
	cpu_set_t mask, old;
	pthread_t thread;
	int i, t, code, other, other_code, old_tid;
	char line[256], pair[128];

	CHECK(!pthread_create(&thread, NULL, worker, NULL));
	while (!atomic_load(&tid))
		usleep(100);
	snprintf(pair, sizeof(pair), "%d -1   %d 202", getpid(), atomic_load(&tid));
	CHECK(!put(PIPE_NODE, pair));
	CHECK(put(PIPE_NODE, "0 1") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 0") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 200") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 300") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 -4") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 1 1 2") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 -2 -1 -1 1") == -EINVAL);
	CHECK(put(PIPE_NODE, "1 -1 -1 -1 -1 -1 -1 -1 -1 -1 -1 -1 -1 -1") == -EINVAL);
	get(PIPE_NODE, line, sizeof(line));
	CHECK(sscanf(line, "%d %d %d %d", &t, &code, &other, &other_code) == 4);
	CHECK(t == getpid() && code == -1 && other == atomic_load(&tid) && other_code == 202);
	CHECK(!sched_getaffinity(0, sizeof(old), &old));
	CPU_ZERO(&mask);
	CPU_SET(0, &mask);
	CHECK(!sched_setaffinity(0, sizeof(mask), &mask));
	snprintf(pair, sizeof(pair), "%d 2 %d -3", getpid(), atomic_load(&tid));
	CHECK(!put(PIPE_NODE, pair));
	start = queue_count(1);
	for (i = 0; i < 20; i++) {
		usleep(1000);
		CHECK(sched_getcpu() == 0);
	}
	CHECK(queue_count(1) > start);
	CHECK(!sched_setaffinity(0, sizeof(old), &old));
	snprintf(pair, sizeof(pair), "%d 301 %d -2", getpid(), atomic_load(&tid));
	start = queue_count(2);
	for (i = 0; i < 512; i++) {
		CHECK(!put(PIPE_NODE, pair));
		if (!(i % 4)) {
			usleep(200);
			CHECK(!put(PIPE_NODE, "-1"));
		}
	}
	CHECK(queue_count(2) > start);
	old_tid = atomic_exchange(&tid, 0);
	CHECK(!pthread_join(thread, NULL));
	wait_for_exit(old_tid);
	get(PIPE_NODE, line, sizeof(line));
	CHECK(sscanf(line, "%d %d %d %d", &t, &code, &other, &other_code) == 4);
	CHECK(t == getpid() && code == 301 && other == -1 && other_code == -1);
	CHECK(!put(PIPE_NODE, "-1 -1"));
	ksft_test_result_pass("Pipeline replacement, affinity and thread exit\n");
}

#define PEERS 3

struct busy_peer {
	atomic_int tid;
	atomic_uint progress;
};

static void *compute(void *arg)
{
	struct busy_peer *peer = arg;
	unsigned int n = 0;

	atomic_store(&peer->tid, syscall(SYS_gettid));
	while (atomic_load_explicit(&peer->tid, memory_order_relaxed)) {
		if (!(++n % 4096))
			atomic_fetch_add_explicit(&peer->progress, 1, memory_order_relaxed);
	}
	return NULL;
}

struct top_counts {
	unsigned long long leads;
	unsigned long long pulls;
};

static struct top_counts top_counts(void)
{
	struct top_counts counts = {};
	FILE *fp = fopen(HB "hmbird_stats", "r");
	char line[256];
	int found = 0;

	CHECK(fp);
	while (fgets(line, sizeof(line), fp)) {
		if (sscanf(line, "top_wakeups %llu", &counts.leads) == 1)
			found++;
		if (sscanf(line, "level 2 target_ns %*u queued %*u served %llu",
			   &counts.pulls) == 1)
			found++;
	}
	fclose(fp);
	CHECK(found == 2);
	return counts;
}

/* Reproduce a top-app periodic client sharing one CPU with busy peers. */
static void test_sleepers(void)
{
	struct busy_peer peers[PEERS] = {};
	struct top_counts before, after;
	unsigned int progress[PEERS];
	pthread_t threads[PEERS];
	cpu_set_t old, mask;
	char hints[128];
	int len, i;

	CHECK(!sched_getaffinity(0, sizeof(old), &old));
	CPU_ZERO(&mask);
	CPU_SET(2, &mask);
	CHECK(!sched_setaffinity(0, sizeof(mask), &mask));
	len = snprintf(hints, sizeof(hints), "%d -2", getpid());
	for (i = 0; i < PEERS; i++) {
		CHECK(!pthread_create(&threads[i], NULL, compute, &peers[i]));
		while (!atomic_load(&peers[i].tid))
			usleep(1000);
		len += snprintf(hints + len, sizeof(hints) - len, " %d -2",
				atomic_load(&peers[i].tid));
		CHECK(len > 0 && len < (int)sizeof(hints));
	}
	CHECK(!put(PIPE_NODE, hints));
	usleep(100000);
	for (i = 0; i < PEERS; i++)
		progress[i] = atomic_load(&peers[i].progress);
	before = top_counts();
	for (i = 0; i < 60; i++) {
		usleep(9000);
		CHECK(sched_getcpu() == 2);
	}
	after = top_counts();
	for (i = 0; i < PEERS; i++)
		atomic_store(&peers[i].tid, 0);
	for (i = 0; i < PEERS; i++) {
		CHECK(!pthread_join(threads[i], NULL));
		CHECK(atomic_load(&peers[i].progress) != progress[i]);
	}
	CHECK(!put(PIPE_NODE, "-1"));
	CHECK(!sched_setaffinity(0, sizeof(old), &old));
	CHECK(after.leads > before.leads && after.pulls > before.pulls);
	CHECK((after.leads - before.leads) * 2 <= after.pulls - before.pulls + 2);
	ksft_test_result_pass("Bounded light wakes and level 2 worker progress\n");
}

static void restore(void)
{
	put(PIPE_NODE, "-1");
	put(DDL, "r 0");
	put(DDL_ON, "1");
}

int main(void)
{
	char line[256];
	cpu_set_t mask;
	int i, target, cpu, used;
	char *next = line;

	ksft_print_header();
	if (!getenv("HMBIRD_TEST") || strcmp(getenv("HMBIRD_TEST"), "1"))
		ksft_exit_skip("Set HMBIRD_TEST=1 on an isolated test kernel\n");
	if (access(DDL, W_OK) || access(PIPE_NODE, W_OK) ||
	    sched_getaffinity(0, sizeof(mask), &mask) ||
	    !CPU_ISSET(0, &mask) || !CPU_ISSET(1, &mask) || !CPU_ISSET(2, &mask))
		ksft_exit_skip("Need Oplus hints, an admin shell and CPUs 0-2\n");
	get(HB "scx_enable", line, sizeof(line));
	if (atoi(line) != 1)
		ksft_exit_skip("Start full HMBIRD first\n");
	get(HB "partial_ctrl", line, sizeof(line));
	if (atoi(line))
		ksft_exit_skip("Partial HMBIRD does not handle normal threads\n");
	get(HB "game_pid", line, sizeof(line));
	if (atoi(line))
		ksft_exit_skip("A game profile is active\n");
	get(DDL_ON, line, sizeof(line));
	if (atoi(line) != 1)
		ksft_exit_skip("Deadline hints are disabled\n");
	get(DDL, line, sizeof(line));
	if (*line)
		ksft_exit_skip("A thread is already selected\n");
	get(PIPE_NODE, line, sizeof(line));
	for (i = 0; i < 6; i++) {
		if (sscanf(next, "%d %d%n", &target, &cpu, &used) != 2 ||
		    target != -1 || cpu != -1)
			ksft_exit_skip("Pipeline is in use\n");
		next += used;
	}
	atexit(restore);
	ksft_set_plan(3);
	test_deadline();
	test_pipeline();
	test_sleepers();
	ksft_finished();
}
