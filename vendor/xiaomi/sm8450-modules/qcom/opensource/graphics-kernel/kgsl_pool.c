// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (c) 2016-2021, The Linux Foundation. All rights reserved.
 * Copyright (c) Qualcomm Technologies, Inc. and/or its subsidiaries.
 */

#include <linux/debugfs.h>
#include <linux/highmem.h>
#include <linux/mm.h>
#include <linux/of.h>
#include <linux/scatterlist.h>
#include <linux/version.h>

#include "kgsl_debugfs.h"
#include "kgsl_device.h"
#include "kgsl_pool.h"
#include "kgsl_sharedmem.h"
#include "kgsl_trace.h"
#include "kgsl_util.h"

#define MAX_POOL_ORDER 8
static DECLARE_BITMAP(kgsl_dirty_pools, MAX_POOL_ORDER + 1);

static struct workqueue_struct *page_pool_workqueue;
static struct work_struct page_pool_work;

/* Return the index of the pool for the specified order */
static int kgsl_get_pool_index(int order)
{
	int i;

	for (i = 0; i < kgsl_num_pools; i++) {
		if (kgsl_pools[i].pool_order == order)
			return i;
	}

	return -EINVAL;
}

/* Returns KGSL pool corresponding to input page order*/
static struct kgsl_page_pool *
_kgsl_get_pool_from_order(int order)
{
	int index = kgsl_get_pool_index(order);

	return index >= 0 ? &kgsl_pools[index] : NULL;
}

#ifdef CONFIG_QCOM_KGSL_SORT_POOL

struct kgsl_pool_page_entry {
	phys_addr_t physaddr;
	struct page *page;
	struct rb_node node;
};

static struct kmem_cache *addr_page_cache;

static void *_pool_entry_alloc(gfp_t gfp_mask, void *arg)
{
	return kmem_cache_alloc(addr_page_cache, gfp_mask);
}

static void _pool_entry_free(void *element, void *arg)
{
	return kmem_cache_free(addr_page_cache, element);
}

static int
__kgsl_pool_add_clean_page(struct kgsl_page_pool *pool, struct page *p,
	 struct kgsl_pool_page_entry *clean_entry)
{
	struct rb_node **node, *parent = NULL;
	struct kgsl_pool_page_entry *new_page, *entry;

	spin_lock(&pool->list_lock);

	if (clean_entry) {
		new_page = clean_entry;
	} else {
		new_page = pool->mempool ? mempool_alloc(pool->mempool, GFP_ATOMIC) :
				kmem_cache_alloc(addr_page_cache, GFP_ATOMIC);
		if (new_page == NULL) {
			spin_unlock(&pool->list_lock);
			return -ENOMEM;
		}
	}

	node = &pool->clean_pool_rbtree.rb_node;
	new_page->physaddr = page_to_phys(p);
	new_page->page = p;

	while (*node != NULL) {
		parent = *node;
		entry = rb_entry(parent, struct kgsl_pool_page_entry, node);

		if (new_page->physaddr < entry->physaddr)
			node = &parent->rb_left;
		else
			node = &parent->rb_right;
	}

	rb_link_node(&new_page->node, parent, node);
	rb_insert_color(&new_page->node, &pool->clean_pool_rbtree);

	/*
	 * clean_page_count may be read without the list_lock held. Use
	 * WRITE_ONCE to avoid compiler optimizations that may break
	 * consistency.
	 */
	ASSERT_EXCLUSIVE_WRITER(pool->clean_page_count);
	WRITE_ONCE(pool->clean_page_count, pool->clean_page_count + 1);
	spin_unlock(&pool->list_lock);

	return 0;
}

static struct page *
__kgsl_pool_get_clean_page(struct kgsl_page_pool *pool)
{
	struct rb_node *node;
	struct kgsl_pool_page_entry *entry;
	struct page *p;

	node = rb_first(&pool->clean_pool_rbtree);
	if (!node)
		return NULL;

	entry = rb_entry(node, struct kgsl_pool_page_entry, node);
	p = entry->page;
	rb_erase(&entry->node, &pool->clean_pool_rbtree);
	if (pool->mempool)
		mempool_free(entry, pool->mempool);
	else
		kmem_cache_free(addr_page_cache, entry);

	/*
	 * clean_page_count may be read without the list_lock held. Use
	 * WRITE_ONCE to avoid compiler optimizations that may break
	 * consistency.
	 */
	ASSERT_EXCLUSIVE_WRITER(pool->clean_page_count);
	WRITE_ONCE(pool->clean_page_count, pool->clean_page_count - 1);
	return p;
}

/* Add a page to specified pool */
static void
_kgsl_pool_add_page(struct kgsl_page_pool *pool, struct page *p,
	struct kgsl_pool_page_entry *entry)
{
	if (!p)
		goto free_entry;

	/*
	 * Sanity check to make sure we don't re-pool a page that
	 * somebody else has a reference to.
	 */
	if (WARN_ON(unlikely(page_count(p) > 1)))
		goto free_pages;

	if (__kgsl_pool_add_clean_page(pool, p, entry)) {
		trace_kgsl_pool_free_page(pool->pool_order);
		goto free_pages;
	}

	/*
	 * Use READ_ONCE to read clean_page_count and dirty_page_count
	 * without holding list_lock.
	 */
	trace_kgsl_pool_add_page(pool->pool_order,
		READ_ONCE(pool->clean_page_count),
		READ_ONCE(pool->dirty_page_count), 0);
	mod_node_page_state(page_pgdat(p), NR_KERNEL_MISC_RECLAIMABLE,
				(1 << pool->pool_order));
	return;

free_pages:
	__free_pages(p, pool->pool_order);
free_entry:
	if (entry) {
		if (pool->mempool)
			mempool_free(entry, pool->mempool);
		else
			kmem_cache_free(addr_page_cache, entry);
	}
}

static struct kgsl_pool_page_entry *
__kgsl_pool_get_dirty_page_entry(struct kgsl_page_pool *pool)
{
	struct rb_node *node;
	struct kgsl_pool_page_entry *entry;

	node = rb_first(&pool->dirty_pool_rbtree);

	if (!node)
		return NULL;

	entry = rb_entry(node, struct kgsl_pool_page_entry, node);
	rb_erase(&entry->node, &pool->dirty_pool_rbtree);

	ASSERT_EXCLUSIVE_WRITER(pool->dirty_page_count);
	WRITE_ONCE(pool->dirty_page_count, pool->dirty_page_count - 1);

	if (!READ_ONCE(pool->dirty_page_count)) {
		if (!RB_EMPTY_ROOT(&pool->dirty_pool_rbtree)) {
			pr_err_ratelimited("kgsl: dirty pool tree is not empty for order %u\n",
				pool->pool_order);
		}
		clear_bit(pool->pool_order, kgsl_dirty_pools);
	}

	return entry;
}

static struct page *
__kgsl_pool_get_dirty_page(struct kgsl_page_pool *pool)
{
	struct kgsl_pool_page_entry *entry;
	struct page *p;

	entry = __kgsl_pool_get_dirty_page_entry(pool);
	if (!entry)
		return NULL;
	p = entry->page;

	if (pool->mempool)
		mempool_free(entry, pool->mempool);
	else
		kmem_cache_free(addr_page_cache, entry);

	return p;
}

static int __kgsl_pool_add_dirty_page(struct kgsl_page_pool *pool,
			struct page *p)
{
	struct rb_node **node, *parent = NULL;
	struct kgsl_pool_page_entry *new_page, *entry;
	bool was_empty;

	spin_lock(&pool->list_lock);
	new_page = pool->mempool ? mempool_alloc(pool->mempool, GFP_ATOMIC) :
			kmem_cache_alloc(addr_page_cache, GFP_ATOMIC);
	if (new_page == NULL) {
		spin_unlock(&pool->list_lock);
		return -ENOMEM;
	}

	node = &pool->dirty_pool_rbtree.rb_node;
	new_page->physaddr = page_to_phys(p);
	new_page->page = p;

	while (*node != NULL) {
		parent = *node;
		entry = rb_entry(parent, struct kgsl_pool_page_entry, node);

		if (new_page->physaddr < entry->physaddr)
			node = &parent->rb_left;
		else
			node = &parent->rb_right;
	}
	rb_link_node(&new_page->node, parent, node);
	rb_insert_color(&new_page->node, &pool->dirty_pool_rbtree);

	/*
	 * dirty_page_count may be read without the list_lock held. Use
	 * WRITE_ONCE to avoid compiler optimizations that may break
	 * consistency.
	 */
	ASSERT_EXCLUSIVE_WRITER(pool->dirty_page_count);
	was_empty = !pool->dirty_page_count;
	WRITE_ONCE(pool->dirty_page_count, pool->dirty_page_count + 1);

	if (was_empty)
		set_bit(pool->pool_order, kgsl_dirty_pools);

	spin_unlock(&pool->list_lock);

	if (was_empty) {
		/* Pairs with smp_store_release() in kgsl_probe_page_pools() */
		struct workqueue_struct *wq = smp_load_acquire(&page_pool_workqueue);

		if (wq)
			queue_work(wq, &page_pool_work);
	}

	return 0;
}

static void kgsl_pool_list_init(struct kgsl_page_pool *pool)
{
	pool->clean_pool_rbtree = RB_ROOT;
	pool->dirty_pool_rbtree = RB_ROOT;
}

static void kgsl_pool_cache_init(void)
{
	addr_page_cache =  KMEM_CACHE(kgsl_pool_page_entry, 0);
}

static void kgsl_pool_cache_destroy(void)
{
	kmem_cache_destroy(addr_page_cache);
}

static void kgsl_destroy_page_pool(struct kgsl_page_pool *pool)
{
	mempool_destroy(pool->mempool);
	pool->mempool = NULL;
}

static void kgsl_pool_zero_dirty_pages(u32 order)
{
	struct kgsl_page_pool *pool;
	struct kgsl_pool_page_entry *entry;

	pool = _kgsl_get_pool_from_order(order);
	if (!pool) {
		pr_err("kgsl: pool not found for order:%d\n", order);
		clear_bit(order, kgsl_dirty_pools);
		return;
	}

	for (;;) {
		struct page *page;

		spin_lock(&pool->list_lock);
		entry = __kgsl_pool_get_dirty_page_entry(pool);
		spin_unlock(&pool->list_lock);

		if (!entry)
			break;

		page = entry->page;

		/*
		 * Sanity check to make sure we don't re-pool a page that
		 * somebody else has a reference to. Check before zeroing to
		 * avoid wasting time zeroing a page we are about to free.
		 */
		if (WARN_ON(unlikely(page_count(page) > 1))) {
			mod_node_page_state(page_pgdat(page), NR_KERNEL_MISC_RECLAIMABLE,
					-(1 << order));
			__free_pages(page, order);
			trace_kgsl_pool_free_page(order);
			if (pool->mempool)
				mempool_free(entry, pool->mempool);
			else
				kmem_cache_free(addr_page_cache, entry);
			continue;
		}

		/* zero page outside lock */
		kgsl_zero_page(page, order, NULL);

		/* page_count already checked above, add unconditionally */
		__kgsl_pool_add_clean_page(pool, page, entry);
		trace_kgsl_pool_add_page(order,
			READ_ONCE(pool->clean_page_count),
			READ_ONCE(pool->dirty_page_count), 0);
	}
}

#else

static int
__kgsl_pool_add_clean_page(struct kgsl_page_pool *pool, struct page *p)
{
	spin_lock(&pool->list_lock);
	list_add_tail(&p->lru, &pool->clean_page_list);

	/*
	 * clean_page_count may be read without the list_lock held. Use
	 * WRITE_ONCE to avoid compiler optimizations that may break
	 * consistency.
	 */
	ASSERT_EXCLUSIVE_WRITER(pool->clean_page_count);
	WRITE_ONCE(pool->clean_page_count, pool->clean_page_count + 1);
	spin_unlock(&pool->list_lock);

	return 0;
}

/* Add a page to specified pool */
static void
_kgsl_pool_add_page(struct kgsl_page_pool *pool, struct page *p,
	void *entry)
{
	if (!p)
		return;

	/*
	 * Sanity check to make sure we don't re-pool a page that
	 * somebody else has a reference to.
	 */
	if (WARN_ON(unlikely(page_count(p) > 1))) {
		__free_pages(p, pool->pool_order);
		return;
	}

	if (__kgsl_pool_add_clean_page(pool, p)) {
		__free_pages(p, pool->pool_order);
		trace_kgsl_pool_free_page(pool->pool_order);
		return;
	}

	/*
	 * Use READ_ONCE to read clean_page_count and dirty_page_count
	 * without holding list_lock.
	 */
	trace_kgsl_pool_add_page(pool->pool_order,
		READ_ONCE(pool->clean_page_count),
		READ_ONCE(pool->dirty_page_count), 0);
	mod_node_page_state(page_pgdat(p), NR_KERNEL_MISC_RECLAIMABLE,
				(1 << pool->pool_order));
}

static struct page *
__kgsl_pool_get_clean_page(struct kgsl_page_pool *pool)
{
	struct page *p;

	p = list_first_entry_or_null(&pool->clean_page_list, struct page, lru);
	if (p) {
		/*
		 * clean_page_count may be read without the list_lock held.
		 * Use WRITE_ONCE to avoid compiler optimizations that may
		 * break consistency.
		 */
		ASSERT_EXCLUSIVE_WRITER(pool->clean_page_count);
		WRITE_ONCE(pool->clean_page_count, pool->clean_page_count - 1);
		list_del(&p->lru);
	}

	return p;
}

static struct page *
__kgsl_pool_get_dirty_page(struct kgsl_page_pool *pool)
{
	struct page *page;

	page = list_first_entry_or_null(&pool->dirty_page_list,
					struct page, lru);
	if (!page)
		return NULL;

	list_del(&page->lru);

	ASSERT_EXCLUSIVE_WRITER(pool->dirty_page_count);
	WRITE_ONCE(pool->dirty_page_count, pool->dirty_page_count - 1);

	if (!READ_ONCE(pool->dirty_page_count)) {
		if (!list_empty(&pool->dirty_page_list)) {
			pr_err_ratelimited("kgsl: dirty page list is not empty for order %u\n",
				pool->pool_order);
		}
		clear_bit(pool->pool_order, kgsl_dirty_pools);
	}

	return page;
}

static int __kgsl_pool_add_dirty_page(struct kgsl_page_pool *pool,
			struct page *page)
{
	bool was_empty;

	spin_lock(&pool->list_lock);
	list_add_tail(&page->lru, &pool->dirty_page_list);
	/*
	 * dirty_page_count may be read without the list_lock held. Use
	 * WRITE_ONCE to avoid compiler optimizations that may break
	 * consistency.
	 */
	ASSERT_EXCLUSIVE_WRITER(pool->dirty_page_count);
	was_empty = !pool->dirty_page_count;
	WRITE_ONCE(pool->dirty_page_count, pool->dirty_page_count + 1);

	if (was_empty)
		set_bit(pool->pool_order, kgsl_dirty_pools);

	spin_unlock(&pool->list_lock);

	if (was_empty) {
		/* Pairs with smp_store_release() in kgsl_probe_page_pools() */
		struct workqueue_struct *wq = smp_load_acquire(&page_pool_workqueue);

		if (wq)
			queue_work(wq, &page_pool_work);
	}

	return 0;
}

static void kgsl_pool_list_init(struct kgsl_page_pool *pool)
{
	INIT_LIST_HEAD(&pool->clean_page_list);
	INIT_LIST_HEAD(&pool->dirty_page_list);
}

static void kgsl_pool_cache_init(void)
{
}

static void kgsl_pool_cache_destroy(void)
{
}

static void kgsl_destroy_page_pool(struct kgsl_page_pool *pool)
{
}

static void kgsl_pool_zero_dirty_pages(u32 order)
{
	struct kgsl_page_pool *pool;

	pool = _kgsl_get_pool_from_order(order);
	if (!pool) {
		pr_err("kgsl: pool not found for order:%d\n", order);
		clear_bit(order, kgsl_dirty_pools);
		return;
	}

	for (;;) {
		struct page *page;

		spin_lock(&pool->list_lock);
		page = __kgsl_pool_get_dirty_page(pool);
		spin_unlock(&pool->list_lock);

		if (!page)
			break;

		/*
		 * Sanity check to make sure we don't re-pool a page that
		 * somebody else has a reference to. Check before zeroing to
		 * avoid wasting time zeroing a page we are about to free.
		 */
		if (WARN_ON(unlikely(page_count(page) > 1))) {
			mod_node_page_state(page_pgdat(page), NR_KERNEL_MISC_RECLAIMABLE,
					-(1 << order));
			__free_pages(page, order);
			trace_kgsl_pool_free_page(order);
			continue;
		}

		/* zero page outside lock */
		kgsl_zero_page(page, order, NULL);

		/* page_count already checked above, add unconditionally */
		__kgsl_pool_add_clean_page(pool, page);
		trace_kgsl_pool_add_page(order,
			READ_ONCE(pool->clean_page_count),
			READ_ONCE(pool->dirty_page_count), 0);
	}
}

#endif

struct kgsl_page_pool kgsl_pools[6];
int kgsl_num_pools;
static int kgsl_pool_max_pages;

static void _kgsl_pool_add_dirty_page(struct kgsl_page_pool *pool,
			struct page *p)
{
	if (!p)
		return;

	/*
	 * Sanity check to make sure we don't re-pool a page that
	 * somebody else has a reference to.
	 */
	if (WARN_ON(unlikely(page_count(p) > 1))) {
		__free_pages(p, pool->pool_order);
		return;
	}

	if (__kgsl_pool_add_dirty_page(pool, p)) {
		__free_pages(p, pool->pool_order);
		trace_kgsl_pool_free_page(pool->pool_order);
		return;
	}

	/*
	 * Use READ_ONCE to read clean_page_count and dirty_page_count
	 * without holding list_lock.
	 */
	trace_kgsl_pool_add_page(pool->pool_order,
		READ_ONCE(pool->clean_page_count),
		READ_ONCE(pool->dirty_page_count), 1);
	mod_node_page_state(page_pgdat(p),  NR_KERNEL_MISC_RECLAIMABLE,
				(1 << pool->pool_order));
}

/* Returns a page from specified pool */
static struct page *
_kgsl_pool_get_page(struct kgsl_page_pool *pool)
{
	struct page *p = NULL;
	bool dirty = false;

	spin_lock(&pool->list_lock);
	p = __kgsl_pool_get_clean_page(pool);
	if (!p) {
		/* No clean pages available, so get a dirty page and zero it inline */
		p = __kgsl_pool_get_dirty_page(pool);
		if (p)
			dirty = true;
	}
	spin_unlock(&pool->list_lock);

	/* Zero the page outside the lock */
	if (dirty)
		kgsl_zero_page(p, pool->pool_order, NULL);

	if (p != NULL) {
		/*
		 * Use READ_ONCE to read clean_page_count and dirty_page_count
		 * without holding list_lock.
		 */
		trace_kgsl_pool_get_page(pool->pool_order,
				READ_ONCE(pool->clean_page_count),
				READ_ONCE(pool->dirty_page_count), dirty);
		mod_node_page_state(page_pgdat(p), NR_KERNEL_MISC_RECLAIMABLE,
				-(1 << pool->pool_order));
	}
	return p;
}

/* Returns a page from specified pool without zeroing it */
static struct page *
_kgsl_pool_get_page_nozero(struct kgsl_page_pool *pool)
{
	struct page *p = NULL;
	bool dirty = true;

	spin_lock(&pool->list_lock);
	p = __kgsl_pool_get_dirty_page(pool);
	if (!p) {
		p = __kgsl_pool_get_clean_page(pool);
		dirty = false;
	}
	spin_unlock(&pool->list_lock);

	if (p != NULL) {
		/*
		 * Use READ_ONCE to read clean_page_count and dirty_page_count
		 * without holding list_lock.
		 */
		trace_kgsl_pool_get_page(pool->pool_order,
				READ_ONCE(pool->clean_page_count),
				READ_ONCE(pool->dirty_page_count), dirty);
		mod_node_page_state(page_pgdat(p), NR_KERNEL_MISC_RECLAIMABLE,
				-(1 << pool->pool_order));
	}
	return p;
}

int kgsl_pool_size_total(void)
{
	int i;
	int total = 0;

	for (i = 0; i < kgsl_num_pools; i++) {
		struct kgsl_page_pool *kgsl_pool = &kgsl_pools[i];

		spin_lock(&kgsl_pool->list_lock);
		total += (kgsl_pool->clean_page_count + kgsl_pool->dirty_page_count) *
			(1 << kgsl_pool->pool_order);
		spin_unlock(&kgsl_pool->list_lock);
	}

	return total;
}

/* Returns the total number of pages in all pools excluding reserved pages */
static unsigned long kgsl_pool_size_nonreserved(void)
{
	int i;
	unsigned long total = 0, total_pool_pages = 0;

	for (i = 0; i < kgsl_num_pools; i++) {
		struct kgsl_page_pool *pool = &kgsl_pools[i];

		spin_lock(&pool->list_lock);
		total_pool_pages = pool->clean_page_count + pool->dirty_page_count;
		if (total_pool_pages > pool->reserved_pages)
			total += (total_pool_pages - pool->reserved_pages) *
					(1 << pool->pool_order);
		spin_unlock(&pool->list_lock);
	}

	return total;
}

/*
 * Returns a page from specified pool only if pool
 * currently holds more number of pages than reserved
 * pages.
 */
static struct page *
_kgsl_pool_get_nonreserved_page(struct kgsl_page_pool *pool)
{
	struct page *p = NULL;
	int total_pages;
	bool dirty = true;

	spin_lock(&pool->list_lock);
	total_pages = pool->clean_page_count + pool->dirty_page_count;
	if (total_pages <= pool->reserved_pages) {
		spin_unlock(&pool->list_lock);
		return NULL;
	}

	/* Give the non-zeroed page to the shrinker first if possible */
	p = __kgsl_pool_get_dirty_page(pool);
	if (!p) {
		p = __kgsl_pool_get_clean_page(pool);
		dirty = false;
	}
	spin_unlock(&pool->list_lock);

	if (p != NULL) {
		/*
		 * Use READ_ONCE to read clean_page_count and dirty_page_count
		 * without holding list_lock.
		 */
		trace_kgsl_pool_get_page(pool->pool_order,
				READ_ONCE(pool->clean_page_count),
				READ_ONCE(pool->dirty_page_count), dirty);
		mod_node_page_state(page_pgdat(p), NR_KERNEL_MISC_RECLAIMABLE,
				-(1 << pool->pool_order));
	}
	return p;
}

/*
 * This will shrink the specified pool by num_pages or by
 * (page_count - reserved_pages), whichever is smaller.
 */
static unsigned int
_kgsl_pool_shrink(struct kgsl_page_pool *pool,
			unsigned int num_pages, bool exit)
{
	int j;
	unsigned int pcount = 0;
	struct page *(*get_page)(struct kgsl_page_pool *) =
		_kgsl_pool_get_nonreserved_page;

	if (pool == NULL || num_pages == 0)
		return pcount;

	num_pages = (num_pages + (1 << pool->pool_order) - 1) >>
				pool->pool_order;

	/* This is to ensure that we free reserved pages */
	if (exit)
		get_page = _kgsl_pool_get_page_nozero;

	for (j = 0; j < num_pages; j++) {
		struct page *page = get_page(pool);

		if (!page)
			break;

		__free_pages(page, pool->pool_order);
		pcount += (1 << pool->pool_order);
		trace_kgsl_pool_free_page(pool->pool_order);
	}

	return pcount;
}

/*
 * This function removes number of pages specified by
 * target_pages from the total pool size.
 *
 * Remove target_pages from the pool, starting from higher order pool.
 */
static unsigned long
kgsl_pool_reduce(int target_pages, bool exit)
{
	int i, ret;
	unsigned long pcount = 0;

	for (i = (kgsl_num_pools - 1); i >= 0; i--) {
		if (target_pages <= 0)
			return pcount;

		/* Remove target_pages pages from this pool */
		ret = _kgsl_pool_shrink(&kgsl_pools[i], target_pages, exit);
		target_pages -= ret;
		pcount += ret;
	}

	return pcount;
}

void kgsl_pool_free_pages(struct page **pages, unsigned int pcount)
{
	int i;

	if (!pages)
		return;

	for (i = 0; i < pcount;) {
		/*
		 * Free each page or compound page group individually.
		 */
		struct page *p = pages[i];

		i += 1 << compound_order(p);
		kgsl_pool_free_page(p);
	}
}

static int kgsl_pool_get_retry_order(unsigned int order)
{
	int i;

	for (i = kgsl_num_pools-1; i > 0; i--)
		if (order >= kgsl_pools[i].pool_order)
			return kgsl_pools[i].pool_order;

	return 0;
}

/*
 * Return true if the pool of specified page size is supported
 * or no pools are supported otherwise return false.
 */
static bool kgsl_pool_available(unsigned int page_size)
{
	int order = get_order(page_size);

	if (!kgsl_num_pools)
		return true;

	return (kgsl_get_pool_index(order) >= 0);
}

u32 kgsl_get_page_size(size_t size, unsigned int align)
{
	u32 pool;

	if (!size)
		return 0;

	for (pool = rounddown_pow_of_two(size); pool > PAGE_SIZE; pool >>= 1)
		if ((align >= ilog2(pool)) && (size >= pool) &&
			kgsl_pool_available(pool))
			return pool;

	return PAGE_SIZE;
}

int kgsl_pool_alloc_page(int *page_size, struct page **pages,
			unsigned int pages_len, unsigned int *align,
			struct device *dev)
{
	int j;
	int pcount = 0;
	struct kgsl_page_pool *pool;
	struct page *page = NULL;
	struct page *p = NULL;
	int order = get_order(*page_size);
	int pool_idx;
	size_t size = 0;
	gfp_t gfp_mask = (kgsl_gfp_mask(order) | __GFP_ZERO);

	if ((pages == NULL) || pages_len < (*page_size >> PAGE_SHIFT))
		return -EINVAL;

	/* If the pool is not configured get pages from the system */
	if (!kgsl_num_pools) {
		page = alloc_pages(gfp_mask, order);
		if (page == NULL) {
			/* Retry with lower order pages */
			if (order > 0) {
				size = PAGE_SIZE << --order;
				goto eagain;

			} else
				return -ENOMEM;
		}
		trace_kgsl_pool_alloc_page_system(order);
		goto done;
	}

	pool = _kgsl_get_pool_from_order(order);
	if (pool == NULL) {
		/* Retry with lower order pages */
		if (order > 0) {
			size = PAGE_SIZE << kgsl_pool_get_retry_order(order);
			goto eagain;
		} else {
			/*
			 * Fall back to direct allocation in case
			 * pool with zero order is not present
			 */
			page = alloc_pages(gfp_mask, order);
			if (page == NULL)
				return -ENOMEM;
			trace_kgsl_pool_alloc_page_system(order);
			goto done;
		}
	}

	pool_idx = kgsl_get_pool_index(order);
	page = _kgsl_pool_get_page(pool);

	/* Allocate a new page if not allocated from pool */
	if (page == NULL) {
		page = alloc_pages(gfp_mask, order);

		if (!page) {
			if (pool_idx > 0) {
				/* Retry with lower order pages */
				size = PAGE_SIZE <<
					kgsl_pools[pool_idx-1].pool_order;
				goto eagain;
			} else
				return -ENOMEM;
		}
		trace_kgsl_pool_alloc_page_system(order);
		goto done;
	}

done:
	for (j = 0; j < (1 << order); j++) {
		p = nth_page(page, j);
		pages[pcount] = p;
		pcount++;
	}

	kgsl_page_sync(dev, page, PAGE_SIZE << order, DMA_TO_DEVICE);

	return pcount;

eagain:
	trace_kgsl_pool_try_page_lower(get_order(*page_size));
	*page_size = kgsl_get_page_size(size, ilog2(size));
	*align = ilog2(*page_size);
	return -EAGAIN;
}

void kgsl_pool_free_page(struct page *page)
{
	struct kgsl_page_pool *pool;
	int page_order;

	if (page == NULL)
		return;

	page_order = compound_order(page);

	if (!kgsl_pool_max_pages ||
			(kgsl_pool_size_total() < kgsl_pool_max_pages)) {
		pool = _kgsl_get_pool_from_order(page_order);
		/*
		 * Use READ_ONCE to read clean_page_count and dirty_page_count
		 * without holding list_lock.
		 */
		if (pool && (READ_ONCE(pool->clean_page_count) + READ_ONCE(pool->dirty_page_count) <
			pool->max_pages)) {
			_kgsl_pool_add_dirty_page(pool, page);
			return;
		}
	}

	/* Give back to system as not added to pool */
	__free_pages(page, page_order);
	trace_kgsl_pool_free_page(page_order);
}

/* Functions for the shrinker */

static unsigned long
kgsl_pool_shrink_scan_objects(struct shrinker *shrinker,
					struct shrink_control *sc)
{
	/* sc->nr_to_scan represents number of pages to be removed*/
	unsigned long pcount = kgsl_pool_reduce(sc->nr_to_scan, false);

	/* If pools are exhausted return SHRINK_STOP */
	return pcount ? pcount : SHRINK_STOP;
}

static unsigned long
kgsl_pool_shrink_count_objects(struct shrinker *shrinker,
					struct shrink_control *sc)
{
	/*
	 * Return non-reserved pool size as we don't
	 * want shrinker to free reserved pages.
	 */
	return kgsl_pool_size_nonreserved();
}

int kgsl_pool_reserved_get(void *data, u64 *val)
{
	struct kgsl_page_pool *pool = data;

	*val = (u64) pool->reserved_pages;
	return 0;
}

int kgsl_pool_page_count_get(void *data, u64 *val)
{
	struct kgsl_page_pool *pool = data;

	/*
	 * Use READ_ONCE to read clean_page_count and dirty_page_count
	 * without holding list_lock.
	 */
	*val = (u64)(READ_ONCE(pool->clean_page_count) + READ_ONCE(pool->dirty_page_count));
	return 0;
}

static void kgsl_pool_reserve_pages(struct kgsl_page_pool *pool,
		struct device_node *node)
{
	u32 reserved = 0;
	int i;

	of_property_read_u32(node, "qcom,mempool-reserved", &reserved);

	reserved = min_t(u32, reserved, pool->max_pages);

	/* Limit the total number of reserved pages to 4096 */
	pool->reserved_pages = min_t(u32, reserved, 4096);

#if IS_ENABLED(CONFIG_QCOM_KGSL_SORT_POOL)
	/*
	 * Pre-allocate tracking structs for reserved_pages so that
	 * the pool can hold them even in low memory conditions
	 */
	pool->mempool = mempool_create(pool->reserved_pages,
			_pool_entry_alloc, _pool_entry_free, NULL);
#endif

	for (i = 0; i < pool->reserved_pages; i++) {
		gfp_t gfp_mask = (kgsl_gfp_mask(pool->pool_order) | __GFP_ZERO);
		struct page *page;

		page = alloc_pages(gfp_mask, pool->pool_order);
		_kgsl_pool_add_page(pool, page, NULL);
	}
}

static int kgsl_of_parse_mempool(struct kgsl_page_pool *pool,
		struct device_node *node)
{
	u32 size;
	int order;
	unsigned char name[8];

	if (of_property_read_u32(node, "qcom,mempool-page-size", &size))
		return -EINVAL;

	if (size < PAGE_SIZE)
		return -EINVAL;

	order = get_order(size);

	if (order > MAX_POOL_ORDER) {
		pr_err("kgsl: %pOF: pool order %d is too big\n", node, order);
		return -EINVAL;
	}

	pool->pool_order = order;

	if (of_property_read_u32(node, "qcom,mempool-max-pages", &pool->max_pages))
		pool->max_pages = UINT_MAX;

	spin_lock_init(&pool->list_lock);
	kgsl_pool_list_init(pool);

	kgsl_pool_reserve_pages(pool, node);

	snprintf(name, sizeof(name), "%d_order", (pool->pool_order));
	kgsl_pool_init_debugfs(pool->debug_root, name, (void *) pool);

	return 0;
}

#if (KERNEL_VERSION(6, 7, 0) <= LINUX_VERSION_CODE)
static void kgsl_pool_shrinker_init(void)
{
	kgsl_driver.pool_shrinker = shrinker_alloc(0, "kgsl_pool_shrinker");

	if (!kgsl_driver.pool_shrinker)
		return;

	kgsl_driver.pool_shrinker->count_objects = kgsl_pool_shrink_count_objects;
	kgsl_driver.pool_shrinker->scan_objects = kgsl_pool_shrink_scan_objects;
	kgsl_driver.pool_shrinker->seeks = DEFAULT_SEEKS;
	kgsl_driver.pool_shrinker->batch = 0;

	shrinker_register(kgsl_driver.pool_shrinker);
}

static void kgsl_pool_shrinker_close(void)
{
	if (kgsl_driver.pool_shrinker)
		shrinker_free(kgsl_driver.pool_shrinker);

	kgsl_driver.pool_shrinker = NULL;
}
#else
/* Shrinker callback data*/
static struct shrinker kgsl_pool_shrinker = {
	.count_objects = kgsl_pool_shrink_count_objects,
	.scan_objects = kgsl_pool_shrink_scan_objects,
	.seeks = DEFAULT_SEEKS,
	.batch = 0,
};

static void kgsl_pool_shrinker_init(void)
{
	kgsl_driver.pool_shrinker = &kgsl_pool_shrinker;
#if (KERNEL_VERSION(6, 0, 0) <= LINUX_VERSION_CODE)
	register_shrinker(kgsl_driver.pool_shrinker, "kgsl_pool_shrinker");
#else
	register_shrinker(kgsl_driver.pool_shrinker);
#endif
}

static void kgsl_pool_shrinker_close(void)
{
	unregister_shrinker(kgsl_driver.pool_shrinker);
}
#endif

static void kgsl_page_pool_work(struct work_struct *work)
{
	unsigned long bitmap;
	u32 order;

	for (;;) {
		bitmap = READ_ONCE(kgsl_dirty_pools[0]);
		if (!bitmap)
			break;

		for_each_set_bit(order, &bitmap, MAX_POOL_ORDER + 1) {
			kgsl_pool_zero_dirty_pages(order);
		}
	}
}

void kgsl_probe_page_pools(void)
{
	struct device_node *node, *child;
	struct workqueue_struct *wq;
	int index = 0;

	node = of_find_compatible_node(NULL, NULL, "qcom,gpu-mempools");
	if (!node)
		return;

	/* Get Max pages limit for mempool */
	of_property_read_u32(node, "qcom,mempool-max-pages",
			&kgsl_pool_max_pages);

	kgsl_pool_cache_init();
	bitmap_zero(kgsl_dirty_pools, MAX_POOL_ORDER + 1);

	INIT_WORK(&page_pool_work, kgsl_page_pool_work);

	wq = alloc_workqueue("kgsl-page-pool-work",
		WQ_UNBOUND | WQ_MEM_RECLAIM | WQ_FREEZABLE, 0);
	if (!wq)
		pr_err("kgsl: Failed to allocate page pool workqueue\n");

	/* Ensure wq is fully initialized before it is published to other CPUs */
	smp_store_release(&page_pool_workqueue, wq);

	for_each_child_of_node(node, child) {
		if (!kgsl_of_parse_mempool(&kgsl_pools[index], child))
			index++;

		if (index == ARRAY_SIZE(kgsl_pools)) {
			of_node_put(child);
			break;
		}
	}

	kgsl_num_pools = index;
	of_node_put(node);

	/* Initialize shrinker */
	kgsl_pool_shrinker_init();
}

void kgsl_exit_page_pools(void)
{
	int i;

	/* Drain any pending background zeroing before releasing pool pages */
	if (page_pool_workqueue)
		flush_workqueue(page_pool_workqueue);

	/* Release all pages in pools, if any.*/
	kgsl_pool_reduce(INT_MAX, true);

	/* Unregister shrinker */
	kgsl_pool_shrinker_close();

	if (page_pool_workqueue) {
		struct workqueue_struct *wq = page_pool_workqueue;

		WRITE_ONCE(page_pool_workqueue, NULL);
		destroy_workqueue(wq);
	}

	/* Destroy helper structures */
	for (i = 0; i < kgsl_num_pools; i++)
		kgsl_destroy_page_pool(&kgsl_pools[i]);

	/* Destroy the kmem cache */
	kgsl_pool_cache_destroy();
}

