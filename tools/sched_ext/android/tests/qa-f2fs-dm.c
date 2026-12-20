// SPDX-License-Identifier: GPL-2.0-only
/* Map the disposable guest's scratch loop device for /qa-f2fs. */
#include <fcntl.h>
#include <linux/dm-ioctl.h>
#include <linux/fs.h>
#include <linux/major.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#define LOOP "/dev/loop2"
#define SECTOR_SIZE 512

int main(void)
{
	const struct dm_ioctl header = {
		.version = { DM_VERSION_MAJOR },
		.data_size = sizeof(header),
		.data_start = sizeof(header),
		.name = "qa-f2fs",
	};
	struct dm_ioctl dm = header;
	struct {
		struct dm_ioctl io;
		struct dm_target_spec target;
		char params[sizeof(LOOP " 0")];
	} table = {
		.io = header,
		.target.target_type = "linear",
		.target.next = sizeof(table) - sizeof(header),
		.params = LOOP " 0",
	};
	struct stat st;
	uint64_t bytes;
	int loop, fd;

	if (getppid() != 1 || access("/qa-init", X_OK) || access("/qa-f2fs", R_OK))
		return 1;
	loop = open(LOOP, O_RDONLY | O_NOFOLLOW);
	if (loop < 0 || fstat(loop, &st) || ioctl(loop, BLKGETSIZE64, &bytes)) {
		perror(LOOP);
		return 1;
	}
	if (!S_ISBLK(st.st_mode) || major(st.st_rdev) != LOOP_MAJOR ||
	    !bytes || bytes > INT64_MAX || bytes % SECTOR_SIZE) {
		fprintf(stderr, "Invalid scratch loop device or size\n");
		return 1;
	}
	table.io.data_size = sizeof(table);
	table.io.target_count = 1;
	table.target.length = bytes / SECTOR_SIZE;

	fd = open("/dev/mapper/control", O_RDWR);
	if (fd < 0)
		fd = open("/dev/device-mapper", O_RDWR);
	if (fd < 0) {
		perror("device-mapper control");
		return 1;
	}
	if (ioctl(fd, DM_DEV_CREATE, &dm)) {
		perror("DM_DEV_CREATE");
		return 1;
	}
	if (ioctl(fd, DM_TABLE_LOAD, &table)) {
		perror("DM_TABLE_LOAD");
		goto remove;
	}
	close(loop);
	/* DM_DEV_SUSPEND without DM_SUSPEND_FLAG activates the loaded table. */
	dm = header;
	if (ioctl(fd, DM_DEV_SUSPEND, &dm)) {
		perror("DM_DEV_SUSPEND (resume)");
		goto remove;
	}
	close(fd);
	printf("/dev/dm-%u\n", minor(dm.dev));
	return 0;

remove:
	dm = header;
	if (ioctl(fd, DM_DEV_REMOVE, &dm))
		perror("DM_DEV_REMOVE");
	return 1;
}
