// SPDX-License-Identifier: GPL-2.0-only
/* Test relative CPU service without changing the machine's scheduler. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "../kselftest.h"

#define WORKERS 5
#define HB "/proc/hmbird_sched/"
#define CG "/sys/fs/cgroup"

static int cpu;
static pid_t children[WORKERS];
static char base[] = CG "/hb-weights-XXXXXX";
static int parent = -1, group[2] = { -1, -1 };

static bool write_knob(int dir, const char *file, const char *value)
{
	size_t len = strlen(value);
	int fd = openat(dir, file, O_WRONLY | O_CLOEXEC);
	bool ok;

	if (fd < 0)
		return false;
	ok = write(fd, value, len) == (ssize_t)len;
	close(fd);
	return ok;
}

static int read_knob(const char *path)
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

static bool full_mode(void)
{
	return read_knob(HB "scx_enable") == 1 && read_knob(HB "partial_ctrl") == 0;
}

static void stop_workers(void)
{
	int i;

	for (i = 0; i < WORKERS; i++) {
		if (children[i] <= 0)
			continue;
		kill(children[i], SIGKILL);
		while (waitpid(children[i], NULL, 0) == -1 && errno == EINTR)
			;
		children[i] = 0;
	}
}

static void cleanup(void)
{
	int i;

	stop_workers();
	for (i = 0; i < 2; i++) {
		if (group[i] >= 0)
			close(group[i]);
		if (parent >= 0)
			unlinkat(parent, i ? "peers" : "leader", AT_REMOVEDIR);
	}
	if (parent >= 0)
		close(parent);
	rmdir(base);
}

static bool setup_groups(void)
{
	int i;

	if (!mkdtemp(base))
		return false;
	atexit(cleanup);
	parent = open(base, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
	if (parent < 0 || !write_knob(parent, "cgroup.subtree_control", "+cpu"))
		return false;
	for (i = 0; i < 2; i++) {
		const char *name = i ? "peers" : "leader";

		if (mkdirat(parent, name, 0755))
			return false;
		group[i] = openat(parent, name, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (group[i] < 0 || !write_knob(group[i], "cpu.weight", "100"))
			return false;
	}
	return true;
}

enum workload { EQUAL, IDLE, NICE, GROUPS };

static void worker(pid_t owner, int index, enum workload mode, int ready)
{
	struct sched_param param = {};
	cpu_set_t mask;

	if (prctl(PR_SET_PDEATHSIG, SIGKILL) || getppid() != owner)
		_exit(1);
	CPU_ZERO(&mask);
	CPU_SET(cpu, &mask);
	if (sched_setaffinity(0, sizeof(mask), &mask))
		_exit(1);
	if (index && mode == IDLE &&
	    syscall(SYS_sched_setscheduler, 0, SCHED_IDLE, &param))
		_exit(1);
	if (index && mode == NICE && setpriority(PRIO_PROCESS, 0, 19))
		_exit(1);
	if (mode == GROUPS && !write_knob(group[!!index], "cgroup.procs", "0"))
		_exit(1);
	if (write(ready, "1", 1) != 1)
		_exit(1);
	close(ready);
	for (;;)
		asm volatile("" ::: "memory");
}

static bool start_workers(enum workload mode)
{
	pid_t owner = getpid();
	int i, ready[2];
	char token;

	for (i = 0; i < WORKERS; i++) {
		if (pipe(ready))
			return false;
		children[i] = fork();
		if (!children[i]) {
			close(ready[0]);
			worker(owner, i, mode, ready[1]);
		}
		close(ready[1]);
		if (read(ready[0], &token, 1) != 1) {
			close(ready[0]);
			return false;
		}
		close(ready[0]);
	}
	return true;
}

static int64_t runtime(pid_t child)
{
	struct timespec ts;
	clockid_t clk;

	if (clock_getcpuclockid(child, &clk) || clock_gettime(clk, &ts))
		return -1;
	return (int64_t)ts.tv_sec * 1000000000 + ts.tv_nsec;
}

static void measure(const char *name, int low, int high)
{
	int64_t start[WORKERS], total = 0, leader = 0;
	bool progress = true;
	int i, percent;

	usleep(250000);
	for (i = 0; i < WORKERS; i++)
		start[i] = runtime(children[i]);
	usleep(1500000);
	for (i = 0; i < WORKERS; i++) {
		int64_t delta = runtime(children[i]) - start[i];

		if (start[i] < 0 || delta <= 0)
			progress = false;
		if (!i)
			leader = delta;
		total += delta;
	}
	percent = total > 0 ? (leader * 100 + total / 2) / total : 0;
	ksft_test_result(progress && total > 500000000 && full_mode() &&
			 percent >= low && percent <= high,
			 "%s on CPU %d, leader received %d%%, expected %d..%d%%\n",
			 name, cpu, percent, low, high);
}

int main(void)
{
	const char *test = getenv("HMBIRD_WEIGHT_TEST");
	cpu_set_t allowed;
	bool groups;

	ksft_print_header();
	if (!test || strcmp(test, "1"))
		ksft_exit_skip("Set HMBIRD_WEIGHT_TEST=1 on an isolated test kernel\n");
	if (!full_mode() || syscall(SYS_sched_getscheduler, 0) != SCHED_OTHER ||
	    getpriority(PRIO_PROCESS, 0) != 0)
		ksft_exit_skip("Requires full HMBIRD and a normal nice 0 parent\n");
	if (sched_getaffinity(0, sizeof(allowed), &allowed))
		ksft_exit_skip("Cannot read the current CPU mask\n");
	for (cpu = CPU_SETSIZE - 1; cpu >= 0 && !CPU_ISSET(cpu, &allowed); cpu--)
		;
	if (cpu < 0)
		ksft_exit_skip("No available CPU\n");

	groups = setup_groups();
	ksft_set_plan(7);
	if (!start_workers(EQUAL))
		ksft_exit_fail_msg("Could not start ordinary workers\n");
	measure("Equal nice", 14, 26);
	stop_workers();
	if (!start_workers(IDLE))
		ksft_exit_fail_msg("Could not start idle workers\n");
	measure("SCHED_IDLE peers", 80, 100);
	stop_workers();
	if (!start_workers(NICE))
		ksft_exit_fail_msg("Could not start nice +19 workers\n");
	measure("Nice +19 peers", 65, 100);
	stop_workers();

	if (!groups) {
		for (int i = 0; i < 4; i++)
			ksft_test_result_skip("Requires delegated cgroup v2 CPU controller\n");
	} else {
		if (!start_workers(GROUPS))
			ksft_exit_fail_msg("Could not start cgroup workers\n");
		measure("One worker versus four in equal groups", 40, 60);
		if (!write_knob(group[0], "cpu.weight", "25"))
			ksft_exit_fail_msg("Cannot lower cpu.weight\n");
		measure("Live group weight 25:100", 12, 29);
		if (!write_knob(group[0], "cpu.weight", "400"))
			ksft_exit_fail_msg("Cannot raise cpu.weight\n");
		measure("Live group weight 400:100", 70, 88);
		if (!write_knob(group[0], "cpu.weight", "100"))
			ksft_exit_fail_msg("Cannot restore cpu.weight\n");
		if (write_knob(group[1], "cpu.idle", "1"))
			measure("Idle group", 80, 100);
		else
			ksft_test_result_skip("cpu.idle unavailable\n");
		stop_workers();
	}
	ksft_finished();
}
