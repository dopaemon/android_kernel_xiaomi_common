// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2023-2026 Oplus. All rights reserved.
 *
 * Hardened in-tree port of oplus_resctrl / iocost telemetry for Linux 6.6:
 * - Guards all div64_u64 denominators against zero.
 * - Uses mod_timer() with TIMER_DEFERRABLE so screen-off deep sleep is never woken.
 * - Defaults part_name to "userdata" (matching GPT volname or block device name)
 *   while honoring runtime overrides (e.g. "sda36").
 */

#include <linux/blkdev.h>
#include <linux/blk-mq.h>
#include <linux/math64.h>
#include <linux/part_stat.h>
#include <trace/events/block.h>

#include "oplus_resctrl.h"

#define IOC_DEF_MIN_IOPS 640
#define IOC_DEF_PPM_HIGH 80
#define IOC_DEF_PPM_MID  (IOC_DEF_PPM_HIGH >> 1)
#define IOC_DEF_PPM_LOW  (IOC_DEF_PPM_HIGH >> 2)

#define IOC_READ_PPM_MASK_LOW   0x01
#define IOC_READ_PPM_MASK_MID   0x02
#define IOC_READ_PPM_MASK_HIGH  0x04
#define IOC_WRITE_PPM_MASK_LOW  0x10
#define IOC_WRITE_PPM_MASK_MID  0x20
#define IOC_WRITE_PPM_MASK_HIGH 0x40

static unsigned int ioc_ppm_high;
struct iocost_config iocost_config;

static void ioc_dist_update_stat(int rw, u64 on_q_us, int segments)
{
	int i = 0, j = 0;

	while (segments > 0 && i < (IOC_DIST_SEGMENTS - 1)) {
		i++;
		segments >>= 1;
	}

	if (rw == RESCTRL_READ) {
		if (ioc_high_read(on_q_us))
			this_cpu_inc(iocost_config.ioc_dist_stat->rw[rw].high);
	} else {
		if (ioc_high_write(on_q_us))
			this_cpu_inc(iocost_config.ioc_dist_stat->rw[rw].high);
	}

	while (on_q_us > 0 && j < (IOC_DIST_TIMESTAT - 1)) {
		j++;
		on_q_us >>= 1;
	}

	this_cpu_inc(iocost_config.ioc_dist_stat->rw[rw].dist[i][j]);
}

void ioc_dist_clear_stat(void)
{
	int cpu;

	for_each_possible_cpu(cpu) {
		struct ioc_dist_stat *this = per_cpu_ptr(iocost_config.ioc_dist_stat, cpu);

		memset(this, 0, sizeof(*this));
	}
}

void ioc_dist_get_stat(int rw, u64 *request, int time_dist)
{
	int cpu, i;

	for_each_possible_cpu(cpu) {
		struct ioc_dist_stat *this = per_cpu_ptr(iocost_config.ioc_dist_stat, cpu);

		for (i = 0; i < IOC_DIST_SEGMENTS; i++)
			request[i] += this->rw[rw].dist[i][time_dist];
	}
}

static void oplus_block_rq_complete_handler(void *unused, struct request *rq,
					    blk_status_t error, unsigned int nr_bytes)
{
	unsigned int segments;
	int rw;
	u64 now_ns, on_q_ns;
	struct block_device *part;

	if (error || !nr_bytes || !READ_ONCE(iocost_config.module_init) ||
	    !READ_ONCE(iocost_config.feature_enable))
		return;

	part = READ_ONCE(iocost_config.part);
	if (rq->part && rq->part->bd_disk && part != rq->part) {
		char buffer[DISK_NAME_LEN];
		bool matched = false;

		if (!iocost_config.part_name[0])
			return;
		if (rq->part->bd_meta_info && rq->part->bd_meta_info->volname[0] &&
		    strcmp(rq->part->bd_meta_info->volname, iocost_config.part_name) == 0) {
			matched = true;
		} else {
			scnprintf(buffer, sizeof(buffer), "%s%u",
				  rq->part->bd_disk->disk_name, rq->part->bd_partno);
			if (strcmp(buffer, iocost_config.part_name) == 0)
				matched = true;
		}
		if (matched)
			WRITE_ONCE(iocost_config.part, rq->part);
		else
			return;
	} else if (!rq->part) {
		return;
	}

	switch (req_op(rq) & REQ_OP_MASK) {
	case REQ_OP_READ:
		rw = RESCTRL_READ;
		break;
	case REQ_OP_WRITE:
		rw = RESCTRL_WRITE;
		break;
	default:
		return;
	}

	now_ns = ktime_get_ns();
	on_q_ns = now_ns > rq->start_time_ns ? (now_ns - rq->start_time_ns) : 0;
	segments = (blk_rq_stats_sectors(rq) ? blk_rq_stats_sectors(rq) : blk_rq_sectors(rq)) >> 3;
	ioc_dist_update_stat(rw, on_q_ns / 1000, segments);
}

static void oplus_part_stat_read_all(struct block_device *part,
				     struct disk_stats *stat)
{
	int cpu;

	memset(stat, 0, sizeof(*stat));
	for_each_possible_cpu(cpu) {
		struct disk_stats *ptr = per_cpu_ptr(part->bd_stats, cpu);
		int group;

		for (group = 0; group < NR_STAT_GROUPS; group++) {
			stat->nsecs[group] += ptr->nsecs[group];
			stat->sectors[group] += ptr->sectors[group];
			stat->ios[group] += ptr->ios[group];
			stat->merges[group] += ptr->merges[group];
		}
		stat->io_ticks += ptr->io_ticks;
	}
}

static inline u64 safe_bps_from_sectors(u64 sectors, u64 nsecs)
{
	u64 ms = div_u64(nsecs, NSEC_PER_MSEC);

	if (!ms)
		return 0;
	return div64_u64(sectors * 512ULL, ms);
}

static void ioc_userdata_bps_calc(void)
{
	struct block_device *hd = READ_ONCE(iocost_config.part);
	struct disk_stats stat;
	u64 diff_sector, diff_nsecs, current_time_ns;
	u32 loop_xsecs;

	if (!hd || !hd->bd_stats)
		return;

	current_time_ns = ktime_get_ns();
	oplus_part_stat_read_all(hd, &stat);

	if (iocost_config.nsecs[RESCTRL_READ]) {
		diff_sector = stat.sectors[STAT_READ] - iocost_config.sectors[RESCTRL_READ];
		diff_nsecs = current_time_ns - iocost_config.nsecs[RESCTRL_READ];
		iocost_config.latest_bps[RESCTRL_READ] = safe_bps_from_sectors(diff_sector, diff_nsecs);
		if (iocost_config.max_bps[RESCTRL_READ] < iocost_config.latest_bps[RESCTRL_READ])
			iocost_config.max_bps[RESCTRL_READ] = iocost_config.latest_bps[RESCTRL_READ];
		iocost_config.avg_bps[RESCTRL_READ] =
			safe_bps_from_sectors(stat.sectors[STAT_READ], stat.nsecs[STAT_READ]);
	}

	if (iocost_config.nsecs[RESCTRL_WRITE]) {
		diff_sector = stat.sectors[STAT_WRITE] - iocost_config.sectors[RESCTRL_WRITE];
		diff_nsecs = current_time_ns - iocost_config.nsecs[RESCTRL_WRITE];
		iocost_config.latest_bps[RESCTRL_WRITE] = safe_bps_from_sectors(diff_sector, diff_nsecs);
		if (iocost_config.max_bps[RESCTRL_WRITE] < iocost_config.latest_bps[RESCTRL_WRITE])
			iocost_config.max_bps[RESCTRL_WRITE] = iocost_config.latest_bps[RESCTRL_WRITE];
		iocost_config.avg_bps[RESCTRL_WRITE] =
			safe_bps_from_sectors(stat.sectors[STAT_WRITE], stat.nsecs[STAT_WRITE]);
	}

	iocost_config.sectors[RESCTRL_READ] = stat.sectors[STAT_READ];
	iocost_config.sectors[RESCTRL_WRITE] = stat.sectors[STAT_WRITE];
	iocost_config.nsecs[RESCTRL_READ] = current_time_ns;
	iocost_config.nsecs[RESCTRL_WRITE] = current_time_ns;

	loop_xsecs = max_t(u32, READ_ONCE(iocost_config.ioc_loop_xsecs), 1);
	if (iocost_config.xsec_cnt == 0) {
		iocost_config.xsec_sectors[RESCTRL_READ] = stat.sectors[STAT_READ];
		iocost_config.xsec_sectors[RESCTRL_WRITE] = stat.sectors[STAT_WRITE];
		iocost_config.xsec_nsecs[RESCTRL_READ] = current_time_ns;
		iocost_config.xsec_nsecs[RESCTRL_WRITE] = current_time_ns;
	} else if (iocost_config.xsec_cnt >= loop_xsecs) {
		diff_sector = stat.sectors[STAT_READ] - iocost_config.xsec_sectors[RESCTRL_READ];
		diff_nsecs = current_time_ns - iocost_config.xsec_nsecs[RESCTRL_READ];
		iocost_config.xsec_avg_bps[RESCTRL_READ] = safe_bps_from_sectors(diff_sector, diff_nsecs);

		diff_sector = stat.sectors[STAT_WRITE] - iocost_config.xsec_sectors[RESCTRL_WRITE];
		diff_nsecs = current_time_ns - iocost_config.xsec_nsecs[RESCTRL_WRITE];
		iocost_config.xsec_avg_bps[RESCTRL_WRITE] = safe_bps_from_sectors(diff_sector, diff_nsecs);
	} else if (iocost_config.xsec_cnt == 1) {
		diff_sector = stat.sectors[STAT_READ] - iocost_config.xsec_sectors[RESCTRL_READ];
		diff_nsecs = current_time_ns - iocost_config.xsec_nsecs[RESCTRL_READ];
		iocost_config.xsec_max_bps[RESCTRL_READ] = safe_bps_from_sectors(diff_sector, diff_nsecs);

		diff_sector = stat.sectors[STAT_WRITE] - iocost_config.xsec_sectors[RESCTRL_WRITE];
		diff_nsecs = current_time_ns - iocost_config.xsec_nsecs[RESCTRL_WRITE];
		iocost_config.xsec_max_bps[RESCTRL_WRITE] = safe_bps_from_sectors(diff_sector, diff_nsecs);
	} else {
		if (iocost_config.xsec_max_bps[RESCTRL_READ] < iocost_config.latest_bps[RESCTRL_READ])
			iocost_config.xsec_max_bps[RESCTRL_READ] = iocost_config.latest_bps[RESCTRL_READ];
		if (iocost_config.xsec_max_bps[RESCTRL_WRITE] < iocost_config.latest_bps[RESCTRL_WRITE])
			iocost_config.xsec_max_bps[RESCTRL_WRITE] = iocost_config.latest_bps[RESCTRL_WRITE];
	}
}

static void ioc_lat_calc(u64 *nr_high, u64 *nr_all)
{
	int cpu, i, j, rw;

	for_each_possible_cpu(cpu) {
		struct ioc_dist_stat *this = per_cpu_ptr(iocost_config.ioc_dist_stat, cpu);

		for (rw = RESCTRL_READ; rw <= RESCTRL_WRITE; rw++) {
			u64 this_all = 0;
			u64 this_high = this->rw[rw].high;

			for (i = 0; i < IOC_DIST_SEGMENTS; i++)
				for (j = 0; j < IOC_DIST_TIMESTAT; j++)
					this_all += this->rw[rw].dist[i][j];

			nr_all[rw] += this_all - this->rw[rw].last_sum;
			nr_high[rw] += this_high - this->rw[rw].last_high;
			this->rw[rw].last_sum = this_all;
			this->rw[rw].last_high = this_high;
		}
	}
}

void ioc_timer_fn(struct timer_list *timer)
{
	u64 nr_high[RESCTRL_OP_MAX] = { 0 };
	u64 nr_all[RESCTRL_OP_MAX] = { 0 };
	u32 loop_xsecs;

	if (!READ_ONCE(iocost_config.feature_enable))
		return;

	ioc_userdata_bps_calc();
	ioc_lat_calc(nr_high, nr_all);

	if (nr_all[RESCTRL_READ] >= IOC_DEF_MIN_IOPS) {
		u64 pct = div64_u64(nr_high[RESCTRL_READ] * 100ULL, nr_all[RESCTRL_READ]);

		if (pct >= IOC_DEF_PPM_HIGH)
			ioc_ppm_high |= IOC_READ_PPM_MASK_HIGH;
		else if (pct >= IOC_DEF_PPM_MID)
			ioc_ppm_high |= IOC_READ_PPM_MASK_MID;
		else if (pct >= IOC_DEF_PPM_LOW)
			ioc_ppm_high |= IOC_READ_PPM_MASK_LOW;
		else
			ioc_ppm_high &= ~0x0F;
	} else {
		ioc_ppm_high &= ~0x0F;
	}

	if (nr_all[RESCTRL_WRITE] >= IOC_DEF_MIN_IOPS) {
		u64 pct = div64_u64(nr_high[RESCTRL_WRITE] * 100ULL, nr_all[RESCTRL_WRITE]);

		if (pct >= IOC_DEF_PPM_HIGH)
			ioc_ppm_high |= IOC_WRITE_PPM_MASK_HIGH;
		else if (pct >= IOC_DEF_PPM_MID)
			ioc_ppm_high |= IOC_WRITE_PPM_MASK_MID;
		else if (pct >= IOC_DEF_PPM_LOW)
			ioc_ppm_high |= IOC_WRITE_PPM_MASK_LOW;
		else
			ioc_ppm_high &= ~0xF0;
	} else {
		ioc_ppm_high &= ~0xF0;
	}

	if (READ_ONCE(iocost_config.ppm_start)) {
		loop_xsecs = max_t(u32, READ_ONCE(iocost_config.ioc_loop_xsecs), 1);
		if (iocost_config.xsec_cnt < loop_xsecs)
			iocost_config.xsec_cnt++;
		else
			iocost_config.xsec_cnt = 0;
		mod_timer(&iocost_config.timer, jiffies + HZ);
	}
}

int ioc_latest_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 iocost_config.latest_bps[RESCTRL_READ],
			 iocost_config.latest_bps[RESCTRL_WRITE]);
}

int ioc_max_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 iocost_config.max_bps[RESCTRL_READ],
			 iocost_config.max_bps[RESCTRL_WRITE]);
}

int ioc_avg_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 iocost_config.avg_bps[RESCTRL_READ],
			 iocost_config.avg_bps[RESCTRL_WRITE]);
}

int ioc_xsecs_max_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 iocost_config.xsec_max_bps[RESCTRL_READ],
			 iocost_config.xsec_max_bps[RESCTRL_WRITE]);
}

int ioc_xsecs_avg_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 iocost_config.xsec_avg_bps[RESCTRL_READ],
			 iocost_config.xsec_avg_bps[RESCTRL_WRITE]);
}

int ioc_iop_read(void)
{
	return READ_ONCE(ioc_ppm_high);
}

void ioc_register_tracepoint_probes(void)
{
	int ret = register_trace_block_rq_complete(oplus_block_rq_complete_handler, NULL);

	if (ret)
		pr_err("oplus_resctrl: register block_rq_complete failed: %d\n", ret);
}

void ioc_unregister_tracepoint_probes(void)
{
	unregister_trace_block_rq_complete(oplus_block_rq_complete_handler, NULL);
}
