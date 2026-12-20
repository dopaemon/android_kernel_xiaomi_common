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
#include <linux/device.h>
#include <linux/math64.h>
#include <linux/part_stat.h>
#include <trace/events/block.h>

#include "oplus_resctrl.h"

#define IOC_DEF_MIN_IOPS 640
#define IOC_DEF_PPM_HIGH 80
#define IOC_DEF_PPM_MID  (IOC_DEF_PPM_HIGH >> 1)
#define IOC_DEF_PPM_LOW  (IOC_DEF_PPM_HIGH >> 2)

#define IOC_PPM_MASK_LOW   0x01
#define IOC_PPM_MASK_MID   0x02
#define IOC_PPM_MASK_HIGH  0x04

static unsigned int ioc_ppm_high;
struct iocost_config iocost_config;

/*
 * Class callbacks run before device release and also cover devices present
 * at registration. Completion only compares the pointer. Only the sampler
 * dereferences it, under the same lock as removal.
 */
static DEFINE_SPINLOCK(ioc_part_lock);
static DEFINE_MUTEX(ioc_dist_lock);

static int ioc_add_device(struct device *dev)
{
	struct block_device *part;
	const struct partition_meta_info *info;
	char legacy[DISK_NAME_LEN];
	const char *name = iocost_config.part_name;

	if (dev->type != &part_type && dev->type != &disk_type)
		return 0;

	part = dev_to_bdev(dev);
	info = part->bd_meta_info;
	/* Also accept the original disk name plus numeric partition suffix. */
	scnprintf(legacy, sizeof(legacy), "%s%u", part->bd_disk->disk_name, part->bd_partno);
	if ((!info || strncmp(info->volname, name, sizeof(info->volname))) &&
	    strcmp(dev_name(dev), name) && strcmp(legacy, name))
		return 0;

	spin_lock_bh(&ioc_part_lock);
	if (!iocost_config.part)
		WRITE_ONCE(iocost_config.part, part);
	spin_unlock_bh(&ioc_part_lock);
	return 0;
}

static void ioc_remove_device(struct device *dev)
{
	/* Class callbacks are serialized, including against re-registration. */
	spin_lock_bh(&ioc_part_lock);
	if (!iocost_config.part || &iocost_config.part->bd_device != dev) {
		spin_unlock_bh(&ioc_part_lock);
		return;
	}

	WRITE_ONCE(iocost_config.part, NULL);
	/* Do not subtract the previous device's counters from its replacement. */
	memset(iocost_config.nsecs, 0, sizeof(iocost_config.nsecs));
	memset(iocost_config.latest_bps, 0, sizeof(iocost_config.latest_bps));
	memset(iocost_config.max_bps, 0, sizeof(iocost_config.max_bps));
	memset(iocost_config.avg_bps, 0, sizeof(iocost_config.avg_bps));
	memset(iocost_config.xsec_avg_bps, 0, sizeof(iocost_config.xsec_avg_bps));
	memset(iocost_config.xsec_max_bps, 0, sizeof(iocost_config.xsec_max_bps));
	iocost_config.xsec_cnt = 0;
	spin_unlock_bh(&ioc_part_lock);

	/* Wait for tracepoint readers that observed the old device. */
	synchronize_rcu();
	ioc_dist_clear_stat();
}

static struct class_interface ioc_block_interface = {
	.class = &block_class,
	.add_dev = ioc_add_device,
	.remove_dev = ioc_remove_device,
};

/* The proc write mutex serializes changes to the interface and its name. */
int ioc_set_part_name(const char *name)
{
	static bool registered;
	int ret;

	if (registered) {
		if (!strcmp(iocost_config.part_name, name))
			return 0;
		class_interface_unregister(&ioc_block_interface);
	}
	strscpy(iocost_config.part_name, name, sizeof(iocost_config.part_name));
	ret = class_interface_register(&ioc_block_interface);
	registered = !ret;
	return ret;
}

static void ioc_dist_update_stat(int rw, u64 on_q_us, unsigned int segments)
{
	unsigned int i = min(fls(segments), IOC_DIST_SEGMENTS - 1);
	unsigned int j = min(fls64(on_q_us), IOC_DIST_TIMESTAT - 1);

	if (rw == RESCTRL_READ ? ioc_high_read(on_q_us) : ioc_high_write(on_q_us))
		this_cpu_inc(iocost_config.ioc_dist_stat->rw[rw].high);
	this_cpu_inc(iocost_config.ioc_dist_stat->rw[rw].dist[i][j]);
}

void ioc_dist_clear_stat(void)
{
	int cpu;

	guard(mutex)(&ioc_dist_lock);
	WRITE_ONCE(ioc_ppm_high, 0);

	for_each_possible_cpu(cpu) {
		struct ioc_dist_stat *this = per_cpu_ptr(iocost_config.ioc_dist_stat, cpu);

		memset(this, 0, sizeof(*this));
	}
}

void ioc_dist_get_stat(int rw, u64 *request, int time_dist)
{
	int cpu, i;

	guard(mutex)(&ioc_dist_lock);

	for_each_possible_cpu(cpu) {
		struct ioc_dist_stat *this = per_cpu_ptr(iocost_config.ioc_dist_stat, cpu);

		for (i = 0; i < IOC_DIST_SEGMENTS; i++)
			request[i] += READ_ONCE(this->rw[rw].dist[i][time_dist]);
	}
}

static void oplus_block_rq_complete_handler(void *unused, struct request *rq,
					    blk_status_t error, unsigned int nr_bytes)
{
	unsigned int segments;
	int rw;
	u64 now_ns, on_q_ns;

	if (error || !nr_bytes || !rq->part ||
	    rq->part != READ_ONCE(iocost_config.part) ||
	    !READ_ONCE(iocost_config.feature_enable))
		return;

	switch (req_op(rq)) {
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
	segments = (blk_rq_stats_sectors(rq) ?: blk_rq_sectors(rq)) >> 3;
	ioc_dist_update_stat(rw, on_q_ns / 1000, segments);
}

static void oplus_part_stat_read_all(struct block_device *part,
				     struct disk_stats *stat)
{
	int cpu;

	memset(stat, 0, sizeof(*stat));
	for_each_possible_cpu(cpu) {
		struct disk_stats *ptr = per_cpu_ptr(part->bd_stats, cpu);

		stat->nsecs[STAT_READ] += READ_ONCE(ptr->nsecs[STAT_READ]);
		stat->sectors[STAT_READ] += READ_ONCE(ptr->sectors[STAT_READ]);
		stat->nsecs[STAT_WRITE] += READ_ONCE(ptr->nsecs[STAT_WRITE]);
		stat->sectors[STAT_WRITE] += READ_ONCE(ptr->sectors[STAT_WRITE]);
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
	struct block_device *hd = iocost_config.part;
	struct disk_stats stat;
	u64 diff_sector, diff_nsecs, current_time_ns;
	u32 loop_xsecs;

	if (!hd->bd_stats)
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
			struct ioc_dist_rw *stat = &this->rw[rw];
			u64 high = READ_ONCE(stat->high);
			u64 all = 0;

			for (i = 0; i < IOC_DIST_SEGMENTS; i++)
				for (j = 0; j < IOC_DIST_TIMESTAT; j++)
					all += READ_ONCE(stat->dist[i][j]);
			nr_all[rw] += all - stat->last_sum;
			nr_high[rw] += high - stat->last_high;
			stat->last_sum = all;
			stat->last_high = high;
		}
	}
}

static unsigned int ioc_latency_level(u64 high, u64 all)
{
	if (all < IOC_DEF_MIN_IOPS)
		return 0;
	if (high * 100 >= all * IOC_DEF_PPM_HIGH)
		return IOC_PPM_MASK_HIGH;
	if (high * 100 >= all * IOC_DEF_PPM_MID)
		return IOC_PPM_MASK_MID;
	if (high * 100 >= all * IOC_DEF_PPM_LOW)
		return IOC_PPM_MASK_LOW;
	return 0;
}

void ioc_timer_fn(struct timer_list *timer)
{
	u64 high[RESCTRL_OP_MAX] = {};
	u64 all[RESCTRL_OP_MAX] = {};
	u32 loop_xsecs;

	if (!READ_ONCE(iocost_config.feature_enable) || !READ_ONCE(iocost_config.ppm_start))
		return;

	spin_lock(&ioc_part_lock);
	if (iocost_config.part) {
		ioc_userdata_bps_calc();
		ioc_lat_calc(high, all);
		WRITE_ONCE(ioc_ppm_high,
			   ioc_latency_level(high[RESCTRL_READ], all[RESCTRL_READ]) |
			   (ioc_latency_level(high[RESCTRL_WRITE], all[RESCTRL_WRITE]) << 4));
		loop_xsecs = max_t(u32, READ_ONCE(iocost_config.ioc_loop_xsecs), 1);
		if (iocost_config.xsec_cnt < loop_xsecs)
			iocost_config.xsec_cnt++;
		else
			iocost_config.xsec_cnt = 0;
	}
	spin_unlock(&ioc_part_lock);

	if (READ_ONCE(iocost_config.feature_enable) && READ_ONCE(iocost_config.ppm_start))
		mod_timer(&iocost_config.timer, jiffies + HZ);
}

int ioc_latest_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 READ_ONCE(iocost_config.latest_bps[RESCTRL_READ]),
			 READ_ONCE(iocost_config.latest_bps[RESCTRL_WRITE]));
}

int ioc_max_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 READ_ONCE(iocost_config.max_bps[RESCTRL_READ]),
			 READ_ONCE(iocost_config.max_bps[RESCTRL_WRITE]));
}

int ioc_avg_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 READ_ONCE(iocost_config.avg_bps[RESCTRL_READ]),
			 READ_ONCE(iocost_config.avg_bps[RESCTRL_WRITE]));
}

int ioc_xsecs_max_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 READ_ONCE(iocost_config.xsec_max_bps[RESCTRL_READ]),
			 READ_ONCE(iocost_config.xsec_max_bps[RESCTRL_WRITE]));
}

int ioc_xsecs_avg_bps_read(char *page, size_t size)
{
	return scnprintf(page, size, "%llu,%llu\n",
			 READ_ONCE(iocost_config.xsec_avg_bps[RESCTRL_READ]),
			 READ_ONCE(iocost_config.xsec_avg_bps[RESCTRL_WRITE]));
}

int ioc_iop_read(void)
{
	return READ_ONCE(ioc_ppm_high);
}

int ioc_register_tracepoint_probes(void)
{
	int ret = ioc_set_part_name("userdata");

	if (ret)
		return ret;
	ret = register_trace_block_rq_complete(oplus_block_rq_complete_handler, NULL);

	if (ret)
		class_interface_unregister(&ioc_block_interface);
	return ret;
}

void ioc_unregister_tracepoint_probes(void)
{
	unregister_trace_block_rq_complete(oplus_block_rq_complete_handler, NULL);
	tracepoint_synchronize_unregister();
	class_interface_unregister(&ioc_block_interface);
}
