// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2020-2025 Oplus. All rights reserved.
 * Clean in-tree port of OnePlus 13 UX emergency page pool (zero kprobes,
 * RAM-scaled pool sizing, cpufreq refcount-leak fixed).
 */

#define pr_fmt(fmt) "uxmem_opt: " fmt

#include <linux/module.h>
#include <linux/mm.h>
#include <linux/mm_inline.h>
#include <linux/mmzone.h>
#include <linux/swap.h>
#include <linux/proc_fs.h>
#include <linux/gfp.h>
#include <linux/types.h>
#include <linux/sched.h>
#include <linux/sched/rt.h>
#include <linux/spinlock.h>
#include <linux/cpufreq.h>
#include <linux/kthread.h>
#include <linux/delay.h>
#include <linux/hardirq.h>
#include <linux/irq_work.h>
#include <linux/kasan.h>
#include <linux/page_ref.h>
#include <linux/vmstat.h>
#include <linux/uaccess.h>
#include <linux/oplus_ux.h>
#include <trace/hooks/mm.h>
#include "../internal.h"
#include "oplus_mem_proc.h"

#define UX_PAGE_POOL_NAME		"ux_page_pool_fillthread"
#define MAX_FILL_CONSECUTIVE_FAILS	4
#define PARA_BUF_LEN			512
#define KMALLOC_MAX_PAGES		8
#define UXMEM_POOL_MAX_PAGES		2
#define UX_POOL_MAX_ORDER0_PAGES	(SZ_128M >> PAGE_SHIFT)
#define UX_POOL_MAX_ORDER1_PAGES	(SZ_16M >> (PAGE_SHIFT + 1))

enum ux_pool_migratetype {
	UX_POOL_MIGRATE_UNMOVABLE = 0,
	UX_POOL_MIGRATE_MOVABLE,
	UX_POOL_MIGRATE_TYPES_SIZE
};

struct ux_page_pool {
	int low[UX_POOL_MIGRATE_TYPES_SIZE];
	int high[UX_POOL_MIGRATE_TYPES_SIZE];
	int count[UX_POOL_MIGRATE_TYPES_SIZE];
	struct list_head items[UX_POOL_MIGRATE_TYPES_SIZE];
	spinlock_t lock;
	unsigned int order;
	gfp_t gfp_mask;
};

static const unsigned int orders[] = {0, 1};
#define NUM_ORDERS ARRAY_SIZE(orders)

static unsigned int page_pool_nr_pages[NUM_ORDERS];
static struct ux_page_pool *pools[NUM_ORDERS];
static struct task_struct *ux_page_pool_tsk;
static wait_queue_head_t kworkthread_waitq;
static struct irq_work ux_pool_wakeup_work;
static unsigned int kworkthread_wait_flag;
static bool ux_page_pool_enabled;
static bool fillthread_enabled;
static struct per_cpu_pages __percpu *dma32_pcp_base;
static unsigned long ux_pool_alloc_fail;
static struct proc_dir_entry *ux_page_pool_entry;

static bool uxmem_opt_enable = true;
module_param_named(enable, uxmem_opt_enable, bool, 0644);

static int page_pool_fill(struct ux_page_pool *pool, int migratetype);

static int order_to_index(unsigned int order)
{
	int i;

	for (i = 0; i < NUM_ORDERS; i++) {
		if (order == orders[i])
			return i;
	}
	return -1;
}

static void ux_pool_wakeup_work_fn(struct irq_work *work)
{
	wake_up_interruptible(&kworkthread_waitq);
}

static void page_pool_wakeup_process(struct ux_page_pool *pool)
{
	if (unlikely(!ux_page_pool_enabled || !pool))
		return;

	/*
	 * Defer wake_up_interruptible via irq_work: fill_pcplist_from_uxmempool()
	 * runs under pcp_spin_trylock, so calling try_to_wake_up() directly would
	 * create a pcp->lock <-> rq->__lock AB-BA deadlock.
	 */
	if (READ_ONCE(fillthread_enabled) && !READ_ONCE(kworkthread_wait_flag)) {
		WRITE_ONCE(kworkthread_wait_flag, 1);
		irq_work_queue(&ux_pool_wakeup_work);
	}
}

static void set_ux_page_pool_fillthread_cpus(void)
{
	struct cpumask cpumask, max_cpus;
	pg_data_t *pgdat = NODE_DATA(0);
	unsigned int cpu, cpufreq_max_tmp = 0;
	bool has_max = false;

	cpumask_clear(&max_cpus);
	for_each_possible_cpu(cpu) {
		struct cpufreq_policy *policy = cpufreq_cpu_get(cpu);

		if (!policy)
			continue;

		if (policy->cpuinfo.max_freq >= cpufreq_max_tmp) {
			cpufreq_max_tmp = policy->cpuinfo.max_freq;
			cpumask_copy(&max_cpus, policy->related_cpus);
			has_max = true;
		}
		cpufreq_cpu_put(policy);
	}

	cpumask_copy(&cpumask, cpumask_of_node(pgdat->node_id));
	if (has_max)
		cpumask_andnot(&cpumask, &cpumask, &max_cpus);

	if (!cpumask_empty(&cpumask))
		set_cpus_allowed_ptr(current, &cpumask);
}

static int ux_page_pool_fillthread(void *p)
{
	struct ux_page_pool *pool;
	int i, j, ret;

	if (unlikely(!ux_page_pool_enabled))
		return -1;

	set_ux_page_pool_fillthread_cpus();

	while (!kthread_should_stop()) {
		ret = wait_event_interruptible(kworkthread_waitq,
					       READ_ONCE(kworkthread_wait_flag) == 1 ||
					       kthread_should_stop());
		if (ret < 0 || kthread_should_stop())
			continue;

		WRITE_ONCE(kworkthread_wait_flag, 0);

		for (i = 0; i < NUM_ORDERS; i++) {
			pool = pools[i];
			if (!pool)
				continue;
			for (j = 0; j < UX_POOL_MIGRATE_TYPES_SIZE; j++) {
				int fail_cnt = 0;

				while (READ_ONCE(pool->count[j]) < READ_ONCE(pool->high[j]) &&
				       READ_ONCE(fillthread_enabled) &&
				       !kthread_should_stop()) {
					if (page_pool_fill(pool, j) < 0) {
						if (++fail_cnt >= MAX_FILL_CONSECUTIVE_FAILS)
							break;
						msleep_interruptible(50);
					} else {
						fail_cnt = 0;
					}
				}
			}
		}
	}
	return 0;
}

static struct ux_page_pool *ux_page_pool_create(gfp_t gfp_mask,
						unsigned int order,
						unsigned int nr_pages)
{
	struct ux_page_pool *pool;
	int i;

	pool = kmalloc(sizeof(*pool), GFP_KERNEL);
	if (!pool)
		return ERR_PTR(-ENOMEM);

	pool->gfp_mask = gfp_mask;
	pool->order = order;
	for (i = 0; i < UX_POOL_MIGRATE_TYPES_SIZE; i++) {
		pool->count[i] = 0;
		pool->high[i] = (nr_pages / UX_POOL_MIGRATE_TYPES_SIZE) >> order;
		pool->low[i] = pool->high[i] / 2;
		INIT_LIST_HEAD(&pool->items[i]);
	}

	spin_lock_init(&pool->lock);
	return pool;
}

static void page_pool_add(struct ux_page_pool *pool, struct page *page, int migratetype)
{
	unsigned long flags;

	spin_lock_irqsave(&pool->lock, flags);
	list_add_tail(&page->lru, &pool->items[migratetype]);
	pool->count[migratetype]++;
	spin_unlock_irqrestore(&pool->lock, flags);
}

static struct page *page_pool_remove(struct ux_page_pool *pool, int migratetype)
{
	struct page *page;
	unsigned long flags;
	bool need_wakeup;

	spin_lock_irqsave(&pool->lock, flags);
	page = list_first_entry_or_null(&pool->items[migratetype], struct page, lru);
	/*
	 * Never hand a MOVABLE page to an UNMOVABLE caller (risks pinning
	 * movable/CMA pageblocks). Only MOVABLE may fall back to UNMOVABLE.
	 */
	if (!page && migratetype == UX_POOL_MIGRATE_MOVABLE) {
		migratetype = UX_POOL_MIGRATE_UNMOVABLE;
		page = list_first_entry_or_null(&pool->items[migratetype], struct page, lru);
	}
	if (page) {
		pool->count[migratetype]--;
		list_del(&page->lru);
	}
	need_wakeup = (pool->count[migratetype] < pool->low[migratetype]);
	spin_unlock_irqrestore(&pool->lock, flags);

	if (need_wakeup)
		page_pool_wakeup_process(pool);

	return page;
}

static int page_pool_fill(struct ux_page_pool *pool, int migratetype)
{
	struct page *page;
	gfp_t gfp;

	if (!pool)
		return -1;

	/* Match pageblock mobility to bucket; never pull CMA into the UX pool */
	if (migratetype == UX_POOL_MIGRATE_UNMOVABLE)
		gfp = (GFP_KERNEL | __GFP_ZERO | __GFP_NOWARN | __GFP_NORETRY) &
		      ~__GFP_RECLAIM;
	else
		gfp = (GFP_HIGHUSER_MOVABLE | __GFP_ZERO | __GFP_NOWARN | __GFP_NORETRY) &
		      ~__GFP_RECLAIM;

	page = alloc_pages(gfp, pool->order);
	if (!page)
		return -1;

	if (is_migrate_cma_page(page)) {
		__free_pages(page, pool->order);
		return -1;
	}

	page_pool_add(pool, page, migratetype);
	return 1;
}

static struct page *ux_page_pool_alloc_pages(unsigned int order, int migratetype)
{
	struct page *page;
	struct ux_page_pool *pool;
	int order_ind = order_to_index(order);

	if (unlikely(!ux_page_pool_enabled) || order_ind == -1)
		return NULL;

	if (migratetype < 0 || migratetype >= UX_POOL_MIGRATE_TYPES_SIZE)
		return NULL;

	pool = pools[order_ind];
	if (!pool)
		return NULL;

	page = page_pool_remove(pool, migratetype);
	if (!page)
		ux_pool_alloc_fail++;

	return page;
}

static bool ux_page_pool_refill(struct page *page, unsigned int order, int migratetype)
{
	struct ux_page_pool *pool;
	int order_ind = order_to_index(order);

	if (unlikely(!ux_page_pool_enabled) || order_ind == -1)
		return false;

	if (migratetype < 0 || migratetype >= UX_POOL_MIGRATE_TYPES_SIZE)
		return false;

	pool = pools[order_ind];
	if (!pool)
		return false;

	if (READ_ONCE(pool->count[migratetype]) >= READ_ONCE(pool->high[migratetype]))
		return false;

	page_pool_add(pool, page, migratetype);
	return true;
}

static ssize_t ux_page_pool_write(struct file *file,
				  const char __user *buff,
				  size_t len, loff_t *ppos)
{
	char kbuf[PARA_BUF_LEN] = {0};
	char *str;
	int high_0, high_1, i, ret;
	struct ux_page_pool *pool;
	unsigned long flags;

	if (len == 0 || len > PARA_BUF_LEN - 1)
		return -EINVAL;

	if (copy_from_user(kbuf, buff, len))
		return -EFAULT;

	str = strstrip(kbuf);
	if (!str || !*str)
		return -EINVAL;

	ret = sscanf(str, "%d %d", &high_0, &high_1);
	if (ret == 2 && high_0 >= 0 && high_1 >= 0) {
		unsigned long max_combined = totalram_pages() / 20;

		if ((unsigned long)high_0 > UX_POOL_MAX_ORDER0_PAGES ||
		    (unsigned long)high_1 > UX_POOL_MAX_ORDER1_PAGES ||
		    (unsigned long)high_0 + ((unsigned long)high_1 << 1) > max_combined)
			return -EINVAL;

		for (i = 0; i < UX_POOL_MIGRATE_TYPES_SIZE; i++) {
			pool = pools[0];
			spin_lock_irqsave(&pool->lock, flags);
			pool->high[i] = high_0 / UX_POOL_MIGRATE_TYPES_SIZE;
			pool->low[i] = pool->high[i] / 2;
			spin_unlock_irqrestore(&pool->lock, flags);

			pool = pools[1];
			spin_lock_irqsave(&pool->lock, flags);
			pool->high[i] = high_1 / UX_POOL_MIGRATE_TYPES_SIZE;
			pool->low[i] = pool->high[i] / 2;
			spin_unlock_irqrestore(&pool->lock, flags);
		}
		return len;
	}

	if (strstr(str, "fillthread_pause")) {
		WRITE_ONCE(fillthread_enabled, false);
		return len;
	}

	if (strstr(str, "fillthread_resume")) {
		WRITE_ONCE(fillthread_enabled, true);
		return len;
	}

	return -EINVAL;
}

static ssize_t ux_page_pool_read(struct file *file,
				 char __user *buffer,
				 size_t count, loff_t *off)
{
	char kbuf[PARA_BUF_LEN];
	int len = 0, i, j;

	for (i = 0; i < NUM_ORDERS; i++) {
		struct ux_page_pool *pool = pools[i];

		for (j = 0; j < UX_POOL_MIGRATE_TYPES_SIZE; j++) {
			len += scnprintf(kbuf + len, sizeof(kbuf) - len,
					 "order:%u migratetype:%d low:%d high:%d count:%d\n",
					 pool->order, j,
					 pool->low[j], pool->high[j], pool->count[j]);
		}
	}

	len += scnprintf(kbuf + len, sizeof(kbuf) - len,
			 "page_pool alloc fail count:%lu\n", ux_pool_alloc_fail);
	len += scnprintf(kbuf + len, sizeof(kbuf) - len,
			 "page_pool fillthread status:%s\n",
			 fillthread_enabled ? "running" : "not running");

	return simple_read_from_buffer(buffer, count, off, kbuf, len);
}

static const struct proc_ops ux_page_pool_fops = {
	.proc_write = ux_page_pool_write,
	.proc_read  = ux_page_pool_read,
	.proc_lseek = default_llseek,
};

static inline void ux_prep_new_page(struct page *page, unsigned int order,
				    gfp_t gfp_flags)
{
	post_alloc_hook(page, order, gfp_flags);
	if (order && (gfp_flags & __GFP_COMP))
		prep_compound_page(page, order);
}

static inline bool current_is_key_task(void)
{
	unsigned long im_flag = oplus_get_im_flag(current);

	/* Strict O(1) check only: never take cgroup/RCU/strcmp on page-alloc hotpath */
	return test_task_ux(current) ||
	       rt_task(current) ||
	       test_bit(IM_FLAG_SURFACEFLINGER, &im_flag) ||
	       test_bit(IM_FLAG_SYSTEMSERVER_PID, &im_flag);
}

static void get_page_from_uxmempool(void *data, gfp_t gfp_mask, int order,
				    int alloc_flags, int migratetype,
				    struct page **p_page)
{
	struct page *page = NULL;

	if (current_is_key_task() && !(gfp_mask & __GFP_DMA32)) {
		page = ux_page_pool_alloc_pages(order, migratetype);
		if (page) {
			if (!page_count(page)) {
				/* Clear __GFP_DIRECT_RECLAIM since preempt is disabled in vh */
				ux_prep_new_page(page, order,
						 gfp_mask & ~__GFP_DIRECT_RECLAIM);
			} else {
				if (gfp_mask & __GFP_SKIP_KASAN) {
					int i;

					for (i = 0; i < (1 << order); i++)
						page_kasan_tag_reset(page + i);
				}
				if (order && (gfp_mask & __GFP_COMP))
					prep_compound_page(page, order);
			}
		}
	}
	*p_page = page;
}

static void uxmempool_refill(void *data, struct page *page, int order,
			     int migratetype, bool *bypass)
{
	struct zone *zone = page_zone(page);
	unsigned long mark = zone->_watermark[WMARK_LOW];
	long free_pages = zone_page_state(zone, NR_FREE_PAGES) -
			  zone->nr_reserved_highatomic;

	if (migratetype <= MIGRATE_MOVABLE &&
	    zone_idx(zone) == ZONE_NORMAL &&
	    !is_migrate_cma_page(page) &&
	    free_pages > (long)mark) {
		if (ux_page_pool_refill(page, order, migratetype))
			*bypass = true;
	}
}

static void kvmalloc_check_use_vmalloc(void *data, size_t size,
				       gfp_t *kmalloc_flags, bool *use_vmalloc)
{
	if (test_task_ux(current) && size > UXMEM_POOL_MAX_PAGES * PAGE_SIZE) {
		*kmalloc_flags &= ~__GFP_DIRECT_RECLAIM;
		*use_vmalloc = false;
	} else if (!test_task_ux(current) &&
		   size >= KMALLOC_MAX_PAGES * PAGE_SIZE &&
		   gfpflags_allow_blocking(*kmalloc_flags)) {
		*use_vmalloc = true;
	}
}

static void should_alloc_pages_retry(void *data, gfp_t gfp_mask,
				     int order, int *alloc_flags, int migratetype,
				     struct zone *preferred_zone,
				     struct page **p_page, bool *should_alloc_retry)
{
	if (unlikely(test_task_ux(current)) && !in_interrupt() &&
	    preferred_zone->nr_reserved_highatomic >= (SZ_8M >> PAGE_SHIFT) &&
	    !(*alloc_flags & ALLOC_RESERVES) && !(gfp_mask & __GFP_NORETRY)) {
		*alloc_flags |= ALLOC_NON_BLOCK;
		*should_alloc_retry = true;
	} else {
		*should_alloc_retry = false;
	}
}

static void unreserve_highatomic_bypass(void *data, bool force,
					struct zone *zone,
					bool *skip_unreserve_highatomic)
{
	*skip_unreserve_highatomic =
		(!force && zone->nr_reserved_highatomic <= (SZ_16M >> PAGE_SHIFT));
}

static bool in_dma32_zone(struct per_cpu_pages *pcp)
{
	if (dma32_pcp_base)
		return pcp == this_cpu_ptr(dma32_pcp_base);
	return false;
}

static void fill_pcplist_from_uxmempool(void *data, unsigned int order,
					struct per_cpu_pages *pcp,
					int migratetype, struct list_head *list)
{
	struct page *page = NULL;

	if (in_interrupt() || irqs_disabled())
		return;

	if (current_is_key_task() && !in_dma32_zone(pcp))
		page = ux_page_pool_alloc_pages(order, migratetype);

	if (page) {
		set_page_count(page, 0);
		list_add_tail(&page->pcp_list, list);
		pcp->count += 1 << order;
	}
}

static unsigned long total_pool_pages(void)
{
	unsigned long total = 0;
	int i, j;

	for (i = 0; i < NUM_ORDERS; i++) {
		struct ux_page_pool *pool = pools[i];

		if (!pool)
			continue;
		for (j = 0; j < UX_POOL_MIGRATE_TYPES_SIZE; j++)
			total += (unsigned long)READ_ONCE(pool->count[j]) << orders[i];
	}

	return total;
}

static void meminfo_adjust(void *data, unsigned long *totalram, unsigned long *freeram)
{
	if (unlikely(!ux_page_pool_enabled))
		return;

	if (totalram && *totalram > PAGE_SIZE)
		*freeram += total_pool_pages();
}

static void mem_available_adjust(void *data, unsigned long *available)
{
	if (unlikely(!ux_page_pool_enabled))
		return;

	*available += total_pool_pages();
}

static int register_uxmem_opt_vendor_hooks(void)
{
	int ret;

	ret = register_trace_android_vh_alloc_pages_reclaim_bypass(
			get_page_from_uxmempool, NULL);
	if (ret)
		return ret;

	ret = register_trace_android_vh_free_unref_page_bypass(
			uxmempool_refill, NULL);
	if (ret)
		goto err_free;

	ret = register_trace_android_vh_kvmalloc_node_use_vmalloc(
			kvmalloc_check_use_vmalloc, NULL);
	if (ret)
		goto err_kvmalloc;

	ret = register_trace_android_vh_should_alloc_pages_retry(
			should_alloc_pages_retry, NULL);
	if (ret)
		goto err_retry;

	ret = register_trace_android_vh_unreserve_highatomic_bypass(
			unreserve_highatomic_bypass, NULL);
	if (ret)
		goto err_highatomic;

	ret = register_trace_android_vh_rmqueue_bulk_bypass(
			fill_pcplist_from_uxmempool, NULL);
	if (ret)
		goto err_rmqueue;

	ret = register_trace_android_vh_si_meminfo_adjust(meminfo_adjust, NULL);
	if (ret)
		goto err_meminfo;

	ret = register_trace_android_vh_si_mem_available_adjust(
			mem_available_adjust, NULL);
	if (ret)
		goto err_avail;

	return 0;

err_avail:
	unregister_trace_android_vh_si_meminfo_adjust(meminfo_adjust, NULL);
err_meminfo:
	unregister_trace_android_vh_rmqueue_bulk_bypass(fill_pcplist_from_uxmempool, NULL);
err_rmqueue:
	unregister_trace_android_vh_unreserve_highatomic_bypass(unreserve_highatomic_bypass, NULL);
err_highatomic:
	unregister_trace_android_vh_should_alloc_pages_retry(should_alloc_pages_retry, NULL);
err_retry:
	unregister_trace_android_vh_kvmalloc_node_use_vmalloc(kvmalloc_check_use_vmalloc, NULL);
err_kvmalloc:
	unregister_trace_android_vh_free_unref_page_bypass(uxmempool_refill, NULL);
err_free:
	unregister_trace_android_vh_alloc_pages_reclaim_bypass(get_page_from_uxmempool, NULL);
	return ret;
}

static void unregister_uxmem_opt_vendor_hooks(void)
{
	unregister_trace_android_vh_si_mem_available_adjust(mem_available_adjust, NULL);
	unregister_trace_android_vh_si_meminfo_adjust(meminfo_adjust, NULL);
	unregister_trace_android_vh_rmqueue_bulk_bypass(fill_pcplist_from_uxmempool, NULL);
	unregister_trace_android_vh_unreserve_highatomic_bypass(unreserve_highatomic_bypass, NULL);
	unregister_trace_android_vh_should_alloc_pages_retry(should_alloc_pages_retry, NULL);
	unregister_trace_android_vh_kvmalloc_node_use_vmalloc(kvmalloc_check_use_vmalloc, NULL);
	unregister_trace_android_vh_free_unref_page_bypass(uxmempool_refill, NULL);
	unregister_trace_android_vh_alloc_pages_reclaim_bypass(get_page_from_uxmempool, NULL);
}

static int ux_page_pool_init(void)
{
	struct proc_dir_entry *root = oplus_mem_get_proc_root();
	unsigned long total_mb = (totalram_pages() << PAGE_SHIFT) >> 20;
	struct zone *zone;
	int i;

	if (total_mb >= 11264) {
		page_pool_nr_pages[0] = (SZ_64M + SZ_32M) >> PAGE_SHIFT;
		page_pool_nr_pages[1] = SZ_8M >> PAGE_SHIFT;
	} else if (total_mb >= 6656) {
		page_pool_nr_pages[0] = (SZ_32M + SZ_16M) >> PAGE_SHIFT;
		page_pool_nr_pages[1] = SZ_8M >> PAGE_SHIFT;
	} else {
		page_pool_nr_pages[0] = SZ_32M >> PAGE_SHIFT;
		page_pool_nr_pages[1] = SZ_4M >> PAGE_SHIFT;
	}

	for (i = 0; i < NUM_ORDERS; i++) {
		pools[i] = ux_page_pool_create(
			(GFP_HIGHUSER | __GFP_ZERO | __GFP_NOWARN | __GFP_NORETRY) &
			~__GFP_RECLAIM, orders[i], page_pool_nr_pages[i]);
		if (IS_ERR(pools[i])) {
			int err = PTR_ERR(pools[i]);

			pools[i] = NULL;
			while (--i >= 0) {
				kfree(pools[i]);
				pools[i] = NULL;
			}
			return err;
		}
	}

	ux_page_pool_enabled = true;
	init_waitqueue_head(&kworkthread_waitq);
	init_irq_work(&ux_pool_wakeup_work, ux_pool_wakeup_work_fn);
	ux_page_pool_tsk = kthread_run(ux_page_pool_fillthread, NULL, UX_PAGE_POOL_NAME);
	if (IS_ERR_OR_NULL(ux_page_pool_tsk)) {
		pr_err("failed to start %s\n", UX_PAGE_POOL_NAME);
		ux_page_pool_tsk = NULL;
	} else {
		WRITE_ONCE(fillthread_enabled, true);
		page_pool_wakeup_process(pools[0]);
	}

	if (root) {
		ux_page_pool_entry = proc_create("ux_page_pool", 0660, root,
						 &ux_page_pool_fops);
		if (ux_page_pool_entry)
			proc_set_user(ux_page_pool_entry,
				      KUIDT_INIT(ROOT_UID), KGIDT_INIT(SYSTEM_UID));
	}

	for_each_zone(zone) {
		if (!strcmp(zone->name, "DMA32") && populated_zone(zone))
			dma32_pcp_base = zone->per_cpu_pageset;
	}

	pr_info("pool sized for %luMB RAM: order0=%uMB order1=%uMB\n",
		total_mb,
		(page_pool_nr_pages[0] << PAGE_SHIFT) >> 20,
		(page_pool_nr_pages[1] << PAGE_SHIFT) >> 20);
	return 0;
}

static int __init uxmem_opt_init(void)
{
	int ret;

	if (!uxmem_opt_enable) {
		pr_info("disabled by module param\n");
		return 0;
	}

	if (IS_ENABLED(CONFIG_PAGE_POISONING)) {
		pr_warn("disabled due to CONFIG_PAGE_POISONING\n");
		return 0;
	}

	ret = ux_page_pool_init();
	if (ret)
		return ret;

	ret = register_uxmem_opt_vendor_hooks();
	if (ret) {
		pr_err("register vendor hooks failed: %d\n", ret);
		return ret;
	}

	pr_info("initialized successfully (in-tree)\n");
	return 0;
}

static void __exit uxmem_opt_exit(void)
{
	unregister_uxmem_opt_vendor_hooks();
	ux_page_pool_enabled = false;
	WRITE_ONCE(fillthread_enabled, false);
	irq_work_sync(&ux_pool_wakeup_work);
	if (ux_page_pool_tsk)
		kthread_stop(ux_page_pool_tsk);
	proc_remove(ux_page_pool_entry);
}

module_init(uxmem_opt_init);
module_exit(uxmem_opt_exit);
MODULE_LICENSE("GPL v2");
