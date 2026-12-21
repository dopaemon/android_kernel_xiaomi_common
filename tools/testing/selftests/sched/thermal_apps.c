// SPDX-License-Identifier: GPL-2.0-only
/* Run only in a disposable VM with an empty /data and no Android services. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../kselftest.h"

#define DEVICE "/dev/thermal_apps"
#define USERS "/data/user_de"
#define PRIMARY USERS "/0/"
#define SECONDARY USERS "/10/"
#define PKG "org.example.test"
#define CHECK(x) do { \
	if (!(x)) \
		ksft_exit_fail_msg("line %d: %s, errno %d\n", __LINE__, #x, errno); \
} while (0)

static int send_command(const char *cmd, size_t size)
{
	int fd = open(DEVICE, O_WRONLY);
	ssize_t n;

	if (fd < 0)
		return -errno;
	n = write(fd, cmd, size);
	if (n < 0)
		n = -errno;
	close(fd);
	return n == (ssize_t)size ? 0 : n < 0 ? n : -EIO;
}

static int put(const char *cmd)
{
	return send_command(cmd, strlen(cmd));
}

static int has(const char *line)
{
	FILE *fp = fopen(DEVICE, "r");
	char buf[320];
	int found = 0;

	CHECK(fp);
	while (fgets(buf, sizeof(buf), fp))
		if (!line || !strcmp(buf, line))
			found++;
	CHECK(!ferror(fp));
	fclose(fp);
	return found;
}

static void cleanup(void)
{
	put("clear");
	unlink(PRIMARY "org.alias");
	rmdir(PRIMARY "org.renamed");
	rmdir(PRIMARY "org.sibling");
	rmdir(PRIMARY PKG);
	rmdir(SECONDARY PKG);
	rmdir(PRIMARY);
	rmdir(SECONDARY);
	rmdir(USERS);
}

static void inherited_fd(void)
{
	int fd = open(DEVICE, O_RDWR);
	int status;
	char c;
	pid_t pid;

	/* Leave part of the seq_file output buffered before dropping privilege. */
	CHECK(fd >= 0 && read(fd, &c, 1) == 1);
	pid = fork();
	CHECK(pid >= 0);
	if (!pid) {
		if (setuid(10123) || put("clear") == 0 ||
		    read(fd, &c, 1) != -1 || errno != EPERM ||
		    write(fd, "clear", 5) != -1 || errno != EPERM)
			_exit(1);
		_exit(0);
	}
	close(fd);
	CHECK(waitpid(pid, &status, 0) == pid && WIFEXITED(status) && !WEXITSTATUS(status));
}

int main(void)
{
	const char *opt = getenv("THERMAL_APPS_TEST");
	static const char * const bad[] = {
		"../data", "org..example", "org.1", ":org.example", "0:", "org.example:svc",
		PKG " 60", PKG " 100", PKG " 1 2", "-" PKG " 50", PKG "\norg.sibling",
		"default 70", "default 100", "+" PKG, "99999999999:" PKG,
	};
	unsigned int i;

	ksft_print_header();
	if (!opt || strcmp(opt, "1") || geteuid() || access(DEVICE, R_OK | W_OK))
		ksft_exit_skip("requires root, %s and THERMAL_APPS_TEST=1 in a test VM\n",
			       DEVICE);
	if (has(NULL) || mkdir(USERS, 0700))
		ksft_exit_skip("requires unused policy and a writable /data without user_de\n");
	CHECK(!atexit(cleanup));
	ksft_set_plan(5);
	CHECK(!mkdir(PRIMARY, 0700) && !mkdir(SECONDARY, 0700));
	CHECK(!mkdir(PRIMARY PKG, 0700) && !mkdir(SECONDARY PKG, 0700));
	CHECK(!chown(PRIMARY PKG, 10123, 10123));
	CHECK(!chown(SECONDARY PKG, 1010123, 1010123));
	CHECK(!put(PKG "\n") && !put(PKG) && !put("0:" PKG));
	CHECK(has(PKG "\n") == 1 && has(NULL) == 1);
	CHECK(!put("10:" PKG) && has(NULL) == 2);
	CHECK(has(PKG "\n") && has("10:" PKG "\n"));
	CHECK(!put("-10:" PKG) && !has("10:" PKG "\n"));
	CHECK(!put("-" PKG "\n") && !has(NULL));
	CHECK(!put(PKG));
	ksft_test_result_pass("Add, list and remove across Android users\n");

	for (i = 0; i < ARRAY_SIZE(bad); i++)
		CHECK(put(bad[i]) == -EINVAL);
	CHECK(send_command(PKG "\0x", sizeof(PKG) + 1) == -EINVAL);
	CHECK(put("org.missing") == -ENOENT);
	CHECK(!symlink(PRIMARY PKG, PRIMARY "org.alias") && put("org.alias") < 0);
	CHECK(!mkdir(PRIMARY "org.sibling", 0700) && put("org.sibling") == -EINVAL);
	CHECK(!chown(PRIMARY "org.sibling", 1010123, 1010123));
	CHECK(put("org.sibling") == -EINVAL);
	CHECK(!chown(PRIMARY "org.sibling", 10123, 10123));
	CHECK(put("org.sibling") == -EEXIST && has(NULL) == 1 && has(PKG "\n"));
	ksft_test_result_pass("Reject bad commands, links, wrong user and shared UID aliases\n");

	inherited_fd();
	ksft_test_result_pass("Recheck credentials for inherited descriptors\n");

	CHECK(!rename(PRIMARY PKG, PRIMARY "org.renamed"));
	CHECK(!has(PKG "\n") && !put("org.sibling"));
	CHECK(!mkdir(PRIMARY PKG, 0700) && !chown(PRIMARY PKG, 10500, 10500));
	CHECK(!put(PKG) && has(PKG "\n"));
	CHECK(!chown(PRIMARY PKG, 10501, 10501));
	CHECK(!has(PKG "\n"));
	CHECK(!put(PKG) && !rmdir(PRIMARY PKG));
	CHECK(!has(PKG "\n") && has("org.sibling\n"));
	ksft_test_result_pass("Remove on rename, ownership change and deletion\n");

	CHECK(!put("clear") && !has(NULL));
	ksft_test_result_pass("Clear restores an empty list\n");
	ksft_finished();
}
