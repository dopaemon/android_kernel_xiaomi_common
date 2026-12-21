// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the HMBIRD policy on an otherwise idle sched_ext instance. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <sched.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../kselftest.h"

#ifndef SCHED_EXT
#define SCHED_EXT 7
#endif

#define HB "/proc/hmbird_sched/"
#define ENABLE HB "scx_enable"
#define PARTIAL HB "partial_ctrl"
#define GAME HB "game_pid"
#define POWER HB "power_mode"
#define WORKERS 8

static int old_partial;
static bool owned;

static int number(const char *path)
{
	FILE *file = fopen(path, "r");
	int value = -1;

	if (file) {
		if (fscanf(file, "%d", &value) != 1)
			value = -1;
		fclose(file);
	}
	return value;
}

static int set_value(const char *path, int value)
{
	char buf[32];
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	int len, ret;

	if (fd < 0)
		return -errno;
	len = snprintf(buf, sizeof(buf), "%d\n", value);
	ret = write(fd, buf, len);
	ret = ret < 0 ? -errno : ret == len ? 0 : -EIO;
	close(fd);
	return ret;
}

static void restore(void)
{
	if (owned) {
		set_value(ENABLE, 0);
		set_value(GAME, 0);
	}
	set_value(PARTIAL, old_partial);
}

static int on_scx(void)
{
	char line[256];
	FILE *file = fopen("/proc/self/sched", "r");
	int enabled = -1;

	if (!file)
		return -1;
	while (fgets(line, sizeof(line), file))
		if (sscanf(line, "ext.enabled : %d", &enabled) == 1)
			break;
	fclose(file);
	return enabled;
}

static bool policy(int which, int expected)
{
	struct sched_param param = {};
	int status;
	pid_t pid = fork();

	if (!pid) {
		if (syscall(SYS_sched_setscheduler, 0, which, &param) < 0)
			_exit(1);
		sched_yield();
		_exit(syscall(SYS_sched_getscheduler, 0) != which || on_scx() != expected);
	}
	return pid > 0 && waitpid(pid, &status, 0) == pid &&
		WIFEXITED(status) && !WEXITSTATUS(status);
}

struct progress {
	int start;
	int stop;
	unsigned long count[WORKERS];
};

static void worker(struct progress *p, int id, int cpu, const cpu_set_t *mask)
{
	struct sched_param param = {};
	unsigned long n = 0;

	if (sched_setaffinity(0, sizeof(*mask), mask))
		_exit(1);
	if (id == WORKERS - 1 && syscall(SYS_sched_setscheduler, 0, SCHED_IDLE, &param))
		_exit(1);
	if (id % 2 && id != WORKERS - 1 && nice(10) == -1)
		_exit(1);
	while (!__atomic_load_n(&p->start, __ATOMIC_ACQUIRE))
		sched_yield();
	do {
		if (sched_getcpu() != cpu)
			_exit(1);
		n++;
	} while (!__atomic_load_n(&p->stop, __ATOMIC_ACQUIRE));
	p->count[id] = n;
	_exit(on_scx() != 1);
}

static bool contention(void)
{
	struct progress *p;
	cpu_set_t mask;
	pid_t kids[WORKERS];
	int cpu, i, n, status;
	bool ok = true;

	if (sched_getaffinity(0, sizeof(mask), &mask))
		return false;
	for (cpu = 0; cpu < CPU_SETSIZE; cpu++)
		if (CPU_ISSET(cpu, &mask))
			break;
	if (cpu == CPU_SETSIZE)
		return false;
	CPU_ZERO(&mask);
	CPU_SET(cpu, &mask);
	p = mmap(NULL, sizeof(*p), PROT_READ | PROT_WRITE,
		 MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (p == MAP_FAILED)
		return false;

	for (n = 0; n < WORKERS; n++) {
		kids[n] = fork();
		if (kids[n] < 0)
			break;
		if (!kids[n])
			worker(p, n, cpu, &mask);
	}
	if (n < WORKERS || set_value(GAME, kids[0]) || number(GAME) != kids[0])
		ok = false;
	__atomic_store_n(&p->start, 1, __ATOMIC_RELEASE);
	sleep(2);
	__atomic_store_n(&p->stop, 1, __ATOMIC_RELEASE);
	for (i = 0; i < n; i++) {
		if (waitpid(kids[i], &status, 0) != kids[i] ||
		    !WIFEXITED(status) || WEXITSTATUS(status) || !p->count[i])
			ok = false;
	}
	munmap(p, sizeof(*p));
	if (number(GAME))
		ok = false;
	if (set_value(GAME, 0))
		ok = false;
	return ok;
}

static void start_policy(int partial)
{
	if (set_value(PARTIAL, partial) || set_value(ENABLE, 1))
		ksft_exit_fail_msg("Cannot start HMBIRD (partial=%d)\n", partial);
	owned = true;
	if (number(ENABLE) != 1)
		ksft_exit_fail_msg("HMBIRD exited unexpectedly\n");
}

static void stop_policy(void)
{
	if (set_value(ENABLE, 0) || number(ENABLE) != 0)
		ksft_exit_fail_msg("HMBIRD did not stop\n");
	owned = false;
}

/* The open descriptor, not the numeric TGID, owns a game session. */
static bool session_close(void)
{
	char text[32];
	int fd, len;
	bool ok;

	if (set_value(PARTIAL, 1))
		return false;
	fd = open(HB "session", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	len = snprintf(text, sizeof(text), "%d\n", getpid());
	ok = write(fd, text, len) == len && number(ENABLE) == 1 &&
	     !number(PARTIAL) && number(GAME) == getpid() &&
	     !set_value(POWER, 0) && number(ENABLE) == 1 &&
	     number(HB "heartbeat_enable") == 1 &&
	     set_value(HB "heartbeat_enable", 0) == -EBUSY &&
	     set_value(GAME, 0) == -EBUSY && write(fd, text, len) == len;
	close(fd);
	return ok && !number(ENABLE) && !number(GAME) && number(PARTIAL) == 1;
}

static bool stale_session(void)
{
	char text[32];
	int fd, len;
	bool ok;

	fd = open(HB "session", O_WRONLY | O_CLOEXEC);
	if (fd < 0)
		return false;
	len = snprintf(text, sizeof(text), "%d\n", getpid());
	if (write(fd, text, len) != len || set_value(ENABLE, 0)) {
		close(fd);
		return false;
	}
	start_policy(0);
	ok = write(fd, text, len) == -1 && errno == ENODEV;
	close(fd);
	ok = ok && number(ENABLE) == 1;
	stop_policy();
	return ok;
}

static bool power_mode(void)
{
	bool ok;

	if (set_value(PARTIAL, 1) || set_value(POWER, 1))
		return false;
	owned = true;
	ok = number(POWER) == 1 && !number(PARTIAL) && number(ENABLE) == 1 &&
	     !number(GAME) && set_value(GAME, getpid()) == -EBUSY &&
	     set_value(HB "heartbeat_enable", 1) == -EBUSY && !set_value(POWER, 1);
	if (set_value(POWER, 0) || number(ENABLE)) {
		stop_policy();
		return false;
	}
	owned = false;
	if (number(POWER) || number(PARTIAL) != 1)
		return false;

	start_policy(1);
	ok = ok && set_value(POWER, 1) == -EBUSY && !set_value(POWER, 0) &&
	     number(ENABLE) == 1 && number(PARTIAL) == 1;
	stop_policy();
	return ok;
}

static bool thresholds(void)
{
	static const struct {
		const char *low;
		const char *high;
	} pairs[] = {
		{ HB "cpuctrl_low", HB "cpuctrl_high" },
		{ HB "parctrl_low_ratio", HB "parctrl_high_ratio" },
		{ HB "parctrl_low_ratio_l", HB "parctrl_high_ratio_l" },
		{ HB "isoctrl_low_ratio", HB "isoctrl_high_ratio" },
	};
	size_t i;

	for (i = 0; i < sizeof(pairs) / sizeof(*pairs); i++) {
		int low = number(pairs[i].low);
		int high = number(pairs[i].high);

		if (low < 0 || high > 100 || low >= high ||
		    set_value(pairs[i].low, high) != -ERANGE ||
		    set_value(pairs[i].high, low) != -ERANGE ||
		    number(pairs[i].low) != low || number(pairs[i].high) != high)
			return false;
	}
	return true;
}

static bool load_history(void)
{
	const char *path = HB "slim_walt/slim_walt_policy";
	int saved = number(path), i;
	bool ok = true;

	if (saved < 0 || saved > 3)
		return false;
	for (i = 0; i < 4; i++) {
		FILE *file;
		int enabled, policy;
		unsigned long long window;

		if (set_value(path, i)) {
			ok = false;
			break;
		}
		file = fopen(HB "slim_walt/slim_walt_dump", "r");
		if (!file) {
			ok = false;
			break;
		}
		if (fscanf(file, "tracking %d policy %d window_ns %llu",
			   &enabled, &policy, &window) != 3 ||
		    (enabled != 0 && enabled != 1) || policy != i ||
		    window < 1000000000 / 240 || window > 1000000000 / 30)
			ok = false;
		fclose(file);
	}
	return !set_value(path, saved) && number(path) == saved && ok;
}

static bool diagnostics(void)
{
	const char *path = HB "hmbirdcore_debug";
	int saved = number(path);
	char line[192];
	FILE *file;
	int events = 0;

	if (saved < 0 || set_value(path, 1))
		return false;
	file = fopen(HB "hmbird_stats", "r");
	if (file) {
		while (fgets(line, sizeof(line), file)) {
			if (!strncmp(line, "switch ", 7))
				events++;
		}
		fclose(file);
	}
	return !set_value(path, saved) && events > 0 && events <= 5;
}

int main(void)
{
	FILE *file;
	char state[32];

	ksft_print_header();
	if (!getenv("HMBIRD_TEST") || strcmp(getenv("HMBIRD_TEST"), "1"))
		ksft_exit_skip("Set HMBIRD_TEST=1 on an isolated test kernel\n");
	old_partial = number(PARTIAL);
	if (old_partial < 0 || access(ENABLE, W_OK) || on_scx() < 0)
		ksft_exit_skip("HMBIRD, SCHED_DEBUG and administrative rights required\n");
	file = fopen("/sys/kernel/sched_ext/state", "r");
	if (!file || fscanf(file, "%31s", state) != 1 || strcmp(state, "disabled") ||
	    number(GAME) != 0)
		ksft_exit_skip("A scheduler or game profile is already in use\n");
	fclose(file);
	atexit(restore);
	ksft_set_plan(13);
	ksft_test_result(set_value(ENABLE, 2) == -ERANGE &&
			 set_value(HB "slim_walt/frame_per_sec", 0) == -ERANGE &&
			 set_value(HB "misfit_ds", 101) == -ERANGE &&
			 set_value(HB "cpu7_tl", 0) == -ERANGE &&
			 set_value(HB "slim_walt/slim_walt_policy", 4) == -ERANGE &&
			 number(HB "watchdog_enable") == 1,
			 "Reject out-of-range settings\n");
	start_policy(1);
	ksft_test_result(policy(SCHED_OTHER, 0) && policy(SCHED_EXT, 1),
			 "Partial policy only handles SCHED_EXT\n");
	ksft_test_result(set_value(PARTIAL, 0) == -EBUSY && number(PARTIAL) == 1,
			 "No live switch between partial and full\n");
	stop_policy();
	start_policy(0);
	ksft_test_result(policy(SCHED_OTHER, 1) && policy(SCHED_EXT, 1),
			 "Full policy schedules ordinary tasks\n");
	ksft_test_result(contention(), "Pinned game, ordinary, nice and idle tasks run\n");
	ksft_test_result(number(ENABLE) == 1 && !set_value(HB "heartbeat_enable", 1) &&
			 !set_value(HB "heartbeat", 123) && number(HB "heartbeat") == 123 &&
			 !set_value(HB "heartbeat_enable", 0),
			 "Policy survived and accepts a heartbeat\n");
	stop_policy();
	ksft_test_result(!on_scx() && !number(ENABLE), "Back to the original scheduler\n");
	ksft_test_result(session_close(), "Close restores mode and clears the session\n");
	ksft_test_result(stale_session(), "Stale session leaves the next policy alone\n");
	ksft_test_result(thresholds(), "Pressure thresholds reject crossed limits\n");
	ksft_test_result(load_history(), "All frame policies report a bounded window\n");
	ksft_test_result(diagnostics(), "Recent SCX transitions are bounded\n");
	ksft_test_result(power_mode(), "Power hints release only their own scheduler\n");
	ksft_finished();
}
