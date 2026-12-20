/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * Copyright (C) 2023-2026 Oplus. All rights reserved.
 */
#ifndef _OPLUS_RESCTRL_H_
#define _OPLUS_RESCTRL_H_

#include <linux/blkdev.h>
#include <linux/compiler_types.h>
#include <linux/kernel.h>
#include <linux/part_stat.h>
#include <linux/seq_file.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/version.h>

enum {
	RESCTRL_LOG_LEVEL_ERROR,
	RESCTRL_LOG_LEVEL_WARN,
	RESCTRL_LOG_LEVEL_NOTICE,
	RESCTRL_LOG_LEVEL_INFO,
	RESCTRL_LOG_LEVEL_DEBUG,
};

#define IOC_DIST_TIMESTAT 21
#define IOC_DIST_SEGMENTS 10

#define RESCTRL_READ  0
#define RESCTRL_WRITE 1
#define RESCTRL_OP_MAX 2

struct ioc_dist_rw {
	u64 dist[IOC_DIST_SEGMENTS][IOC_DIST_TIMESTAT];
	u64 high;
	u64 last_sum;
	u64 last_high;
};

struct ioc_dist_stat {
	struct ioc_dist_rw rw[RESCTRL_OP_MAX];
};

#define IOC_LOOP_XSECS_WINDOW 10

struct iocost_config {
	bool feature_enable;
	bool debug_enable;
	struct timer_list timer;
	u32 read_lat;
	u32 write_lat;
	u32 ppm_start;
	struct block_device *part;
	unsigned long sectors[RESCTRL_OP_MAX];
	u64 nsecs[RESCTRL_OP_MAX];
	u64 latest_bps[RESCTRL_OP_MAX];
	u64 max_bps[RESCTRL_OP_MAX];
	u64 avg_bps[RESCTRL_OP_MAX];
	u32 xsec_cnt;
	unsigned long xsec_sectors[RESCTRL_OP_MAX];
	u64 xsec_nsecs[RESCTRL_OP_MAX];
	u64 xsec_avg_bps[RESCTRL_OP_MAX];
	u64 xsec_max_bps[RESCTRL_OP_MAX];
	char part_name[DISK_NAME_LEN];
	u32 ioc_loop_xsecs;
	struct ioc_dist_stat __percpu *ioc_dist_stat;
};

extern struct iocost_config iocost_config;

int  ioc_iop_read(void);
void ioc_dist_clear_stat(void);
void ioc_dist_get_stat(int rw, u64 *request, int time_dist);
void ioc_timer_fn(struct timer_list *timer);
int  ioc_latest_bps_read(char *page, size_t size);
int  ioc_max_bps_read(char *page, size_t size);
int  ioc_avg_bps_read(char *page, size_t size);
int  ioc_xsecs_max_bps_read(char *page, size_t size);
int  ioc_xsecs_avg_bps_read(char *page, size_t size);
int ioc_register_tracepoint_probes(void);
int ioc_set_part_name(const char *name);
void ioc_unregister_tracepoint_probes(void);

static inline bool ioc_high_read(u64 value)
{
	u32 thresh = READ_ONCE(iocost_config.read_lat);

	return thresh != 0 && value > thresh;
}

static inline bool ioc_high_write(u64 value)
{
	u32 thresh = READ_ONCE(iocost_config.write_lat);

	return thresh != 0 && value > thresh;
}

#endif /* _OPLUS_RESCTRL_H_ */
