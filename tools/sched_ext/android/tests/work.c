// SPDX-License-Identifier: GPL-2.0-only
/* Check the guest task's scheduler class before and after a fork workload. */
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

static int active(void)
{
	char line[256];
	int enabled = -1;
	FILE *file = fopen("/proc/self/sched", "r");

	if (!file)
		return -1;
	while (fgets(line, sizeof(line), file))
		if (sscanf(line, "ext.enabled : %d", &enabled) == 1)
			break;
	fclose(file);
	return enabled;
}

static int work(int expected)
{
	if (active() != expected)
		return 1;
	for (int i = 0; i < 1800; i++) {
		for (volatile int j = 0; j < 12000; j++)
			;
		if (!(i % 32))
			usleep(250);
		sched_yield();
	}
	return active() != expected;
}

int main(int argc, char **argv)
{
	struct sched_param param = { 0 };
	int expected, mode;

	/* Debian BusyBox omits flock. Support the one form used by the app. */
	if (argc == 3 && !strcmp(argv[1], "-n") && !strcmp(argv[2], "9"))
		return flock(9, LOCK_EX | LOCK_NB) < 0;
	if (argc != 3)
		return 2;
	expected = atoi(argv[1]);
	mode = atoi(argv[2]);
	if (mode && syscall(SYS_sched_setscheduler, 0, mode, &param) < 0) {
		perror("sched_setscheduler");
		return 1;
	}
	printf("policy=%d ext.enabled=%d expected=%d\n", mode, active(), expected);
	if (syscall(SYS_sched_getscheduler, 0) != mode || active() != expected)
		return 1;
	for (int i = 0; i < 6; i++) {
		pid_t pid = fork();

		if (pid < 0)
			return 1;
		if (!pid)
			_exit(work(expected));
	}
	for (int i = 0; i < 6; i++) {
		int status;

		if (wait(&status) < 0 || !WIFEXITED(status) || WEXITSTATUS(status))
			return 1;
	}
	return active() != expected;
}
