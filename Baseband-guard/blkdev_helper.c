// SPDX-License-Identifier: GPL-2.0-only
#include <linux/init.h>
#include <linux/version.h>
#include <linux/blkdev.h>


/* BBG 6.18 compat: blkdev_get_no_open declaration/arity (added by GKI_KernelSU_SUSFS) */
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
extern struct block_device *blkdev_get_no_open(dev_t dev, bool autoload);
#else
extern struct block_device *blkdev_get_no_open(dev_t dev);
#endif
extern void blkdev_put_no_open(struct block_device *bdev);

static inline struct block_device *bbg_bdev_get_no_open(dev_t dev)
{
#if LINUX_VERSION_CODE >= KERNEL_VERSION(6, 15, 0)
    return blkdev_get_no_open(dev, true);   /* true = legacy autoload behaviour */
#else
    return blkdev_get_no_open(dev);
#endif
}
#include <linux/err.h>
#include <linux/string.h>

#include "baseband_guard.h"
#include "blkdev_helper.h"

static const char *slot_suffix __ro_after_init;

void __init bbg_init_slot_suffix(void)
{
	const char *p = strstr(saved_command_line, "androidboot.slot_suffix=");

	if (!p)
		return;
	p += strlen("androidboot.slot_suffix=");
	if (p[0] == '_' && (p[1] == 'a' || p[1] == 'b'))
		slot_suffix = p[1] == 'a' ? "_a" : "_b";
}

static bool partition_name_in_allowlist(const char *name, size_t max_len)
{
	size_t len = strnlen(name, max_len);
	size_t i;

	if (!len || len == max_len)
		return false;

	/* Normalize a valid slot once, before walking the unsuffixed names. */
	if (len > 2 && name[len - 2] == '_' &&
	    (name[len - 1] == 'a' || name[len - 1] == 'b')) {
		if (slot_suffix && name[len - 1] != slot_suffix[1])
			return false;
		len -= 2;
	}

	for (i = 0; i < allowlist_cnt; i++) {
		const char *allowed = allowlist_names[i];

		if (strlen(allowed) == len && !memcmp(name, allowed, len))
			return true;
	}
	return false;
}

#if LINUX_VERSION_CODE >= KERNEL_VERSION(5, 11, 0) || defined(BBG_COMPAT_HAS_BLOCK_DEVICE_API)

bool bbg_allowed_bdev(struct block_device *bdev)
{
	const struct partition_meta_info *info;

	if (bdev->bd_disk && str_has_prefix(bdev->bd_disk->disk_name, "zram"))
		return true;
	info = READ_ONCE(bdev->bd_meta_info);
	return info && partition_name_in_allowlist(info->volname, sizeof(info->volname));
}

bool is_allowed_partition_dev_resolve(dev_t dev)
{
	struct block_device *bdev = bbg_bdev_get_no_open(dev);
	bool allowed;

	if (IS_ERR_OR_NULL(bdev))
		return false;

	allowed = bbg_allowed_bdev(bdev);
	blkdev_put_no_open(bdev);
	return allowed;
}

#else
#include <linux/genhd.h>

/*
 * Linux 3.18～5.10：
 *
 * dev_t
 *   -> struct gendisk + partno
 *   -> struct hd_struct
 *   -> info
 *   -> volname
 */
bool is_allowed_partition_dev_resolve(dev_t dev)
{
	struct gendisk *disk;
	struct hd_struct *part;
	const struct partition_meta_info *info;
	bool allowed = false;
	int partno = 0;

	if (!dev)
		return false;

	disk = get_gendisk(dev, &partno);
	if (!disk)
		return false;

	if (partno <= 0)
		goto out_put_disk;

	part = disk_get_part(disk, partno);
	if (!part)
		goto out_put_disk;

	info = READ_ONCE(part->info);
	if (info) {
		allowed = partition_name_in_allowlist(
			(const char *)info->volname,
			sizeof(info->volname));
	}

	disk_put_part(part);

out_put_disk:
	put_disk(disk);
	return allowed;
}

#endif