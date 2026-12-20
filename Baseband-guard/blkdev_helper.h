/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef _BBG_BLKDEV_HELPER_H
#define _BBG_BLKDEV_HELPER_H

#include <linux/blkdev.h>
#include <linux/init.h>

void __init bbg_init_slot_suffix(void);
bool bbg_allowed_bdev(struct block_device *bdev);
bool is_allowed_partition_dev_resolve(dev_t dev);

#endif
