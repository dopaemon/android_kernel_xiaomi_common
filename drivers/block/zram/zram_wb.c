// SPDX-License-Identifier: GPL-2.0-or-later

#define KMSG_COMPONENT "zram_wb"
#define pr_fmt(fmt) KMSG_COMPONENT ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/kthread.h>
#include <linux/wait.h>
#include <linux/freezer.h>
#include <linux/blkdev.h>

#include "zram_wb.h"

static struct task_struct *wb_thread;
static DECLARE_WAIT_QUEUE_HEAD(wb_wq);
static struct zram_wb_request_list wb_req_list;
static struct bio_set zram_wb_bs;

/* 
 * front_pad: 在 bio 结构之前预留空间存放 zram_wb_request
 * 需要对齐以保证 bio 结构的正确对齐
 */
#define ZRAM_WB_FRONT_PAD \
	roundup(sizeof(struct zram_wb_request), __alignof__(struct bio))

/*
 * 从 bio 指针获取其前面的 zram_wb_request 结构
 * bio 分配时在其前面预留了 ZRAM_WB_FRONT_PAD 字节
 */
#define bio_to_zram_wb_request(bio) \
	((struct zram_wb_request *)((char *)(bio) - ZRAM_WB_FRONT_PAD))

unsigned long alloc_block_bdev(struct zram *zram)
{
	unsigned long start = READ_ONCE(zram->bitmap_cursor);
	unsigned long blk_idx;

	/* Block zero is reserved for the empty handle. Wrap at most once. */
retry:
	blk_idx = find_next_zero_bit(zram->bitmap, zram->nr_pages, start);
	if (blk_idx == zram->nr_pages) {
		blk_idx = find_next_zero_bit(zram->bitmap, start, 1);
		if (blk_idx == start)
			return 0;
	}

	if (test_and_set_bit(blk_idx, zram->bitmap))
		goto retry;

	WRITE_ONCE(zram->bitmap_cursor, blk_idx + 1);
	atomic64_inc(&zram->stats.bd_count);
	return blk_idx;
}

void free_block_bdev(struct zram *zram, unsigned long blk_idx)
{
	int was_set;

	was_set = test_and_clear_bit(blk_idx, zram->bitmap);
	WARN_ON_ONCE(!was_set);
	atomic64_dec(&zram->stats.bd_count);
}

static void complete_wb_request(struct zram_wb_request *req)
{
	struct zram *zram = req->zram;
	struct zram_pp_slot *pps = req->pps;
	struct zram_pp_ctl *ctl = req->ppctl;
	unsigned long index;
	unsigned long blk_idx = req->blk_idx;
	struct bio *bio = req->bio;
	unsigned int done = 1;

#ifdef CONFIG_ZRAM_PACKED_WRITEBACK
	if (req->pack) {
		done = zram_finish_pack(req);
		goto end;
	}
#endif
	index = pps->index;
	if (bio->bi_status) {
		atomic_set(&ctl->error, blk_status_to_errno(bio->bi_status));
		goto out_err;
	}

	atomic64_inc(&zram->stats.bd_writes);
	zram_slot_lock(zram, index);

	/*
	 * We release slot lock during writeback so slot can change
	 * under us: slot_free() or slot_free() and reallocation
	 * (zram_write_page()). In both cases slot loses
	 * ZRAM_PP_SLOT flag. No concurrent post-processing can set
	 * ZRAM_PP_SLOT on such slots until current post-processing
	 * finishes.
	 */
	if (!zram_test_flag(zram, index, ZRAM_PP_SLOT)) {
		zram_slot_unlock(zram, index);
		goto out_err;
	}

	zram_free_page(zram, index);
	zram_set_flag(zram, index, ZRAM_WB);
	zram_set_handle(zram, index, blk_idx);
	atomic64_inc(&zram->stats.pages_stored);
	atomic64_inc(&zram->stats.bd_slots);
	zram_slot_unlock(zram, index);

	atomic_inc(&ctl->written);

	/* zram_free_page() already cleared PP_SLOT under the slot lock. */
	kfree(pps);
	goto end;

out_err:
	free_block_bdev(zram, blk_idx);
	free_pp_slot(zram, pps);
end:
	free_wb_request(req);

	if (atomic_sub_and_test(done, &ctl->num_pp_slots))
		complete(&ctl->all_done);
}

static int wb_thread_func(void *data)
{
	LIST_HEAD(done);

	set_freezable();

	for (;;) {
		struct zram_wb_request *req, *next;

		wait_event_freezable(wb_wq, kthread_should_stop() ||
				     !list_empty(&wb_req_list.head));

		/* Only the worker drains this FIFO. Complete outside the lock. */
		spin_lock_bh(&wb_req_list.lock);
		list_splice_init(&wb_req_list.head, &done);
		spin_unlock_bh(&wb_req_list.lock);

		list_for_each_entry_safe(req, next, &done, node) {
			list_del(&req->node);
			complete_wb_request(req);
		}
		if (kthread_should_stop())
			break;
	}
	return 0;
}

static void zram_writeback_end_io(struct bio *bio)
{
	struct zram_wb_request *req = bio_to_zram_wb_request(bio);
	bool wake;

	/* A nonempty queue already has a pending wakeup or a running worker. */
	spin_lock_bh(&wb_req_list.lock);
	wake = list_empty(&wb_req_list.head);
	list_add_tail(&req->node, &wb_req_list.head);
	spin_unlock_bh(&wb_req_list.lock);
	if (wake)
		wake_up(&wb_wq);
}

struct zram_wb_request *alloc_wb_request(struct zram *zram,
					 struct zram_pp_slot *pps,
					 struct zram_pp_ctl *ppctl,
					 unsigned long blk_idx)
{
	struct zram_wb_request *req;
	struct page *page;
	struct bio *bio;
	int err = 0;

	page = alloc_page(GFP_NOIO | __GFP_NOWARN);
	if (!page)
		return ERR_PTR(-ENOMEM);

	/*
	 * 使用 bioset 分配 bio,front_pad 空间会被自动分配在 bio 之前
	 * 需要 BIOSET_NEED_BVECS 标志,因为我们手动添加 page
	 */
	bio = bio_alloc_bioset(zram->bdev, 1, REQ_OP_WRITE, GFP_NOIO,
			       &zram_wb_bs);
	if (!bio) {
		err = -ENOMEM;
		goto out_free_page;
	}

	/* 通过宏访问 bio 前面的 zram_wb_request 结构 */
	req = bio_to_zram_wb_request(bio);
	req->zram = zram;
	req->pps = pps;
	req->ppctl = ppctl;
	req->blk_idx = blk_idx;
	req->bio = bio;
#ifdef CONFIG_ZRAM_PACKED_WRITEBACK
	req->pack = NULL;
#endif

	bio->bi_iter.bi_sector = blk_idx * (PAGE_SIZE >> 9);
	__bio_add_page(bio, page, PAGE_SIZE, 0);
	bio->bi_end_io = zram_writeback_end_io;
	return req;

out_free_page:
	__free_page(page);
	return ERR_PTR(err);
}

void free_wb_request(struct zram_wb_request *req)
{
	struct bio *bio = req->bio;
	struct page *page = bio_first_page_all(bio);

	if (page)
		__free_page(page);
	/*
	 * bio_put 会自动释放 bio 以及其 front_pad 空间
	 * 不需要单独释放 req
	 */
	bio_put(bio);
}

int setup_zram_writeback(void)
{
	int ret;

	/*
	 * 初始化 bioset:
	 * - pool_size: 64,预分配的 bio 数量,用于减少分配开销
	 * - front_pad: ZRAM_WB_FRONT_PAD,在每个 bio 之前预留空间
	 * - flags: BIOSET_NEED_BVECS,需要 bio vecs 支持
	 * 
	 * 参考 dm-table.c 的做法,使用 front_pad 可以:
	 * 1. 避免为 zram_wb_request 单独分配内存
	 * 2. 提高缓存局部性(request 和 bio 内存连续)
	 * 3. 简化内存管理(一起分配一起释放)
	 */
	ret = bioset_init(&zram_wb_bs, 64, ZRAM_WB_FRONT_PAD, BIOSET_NEED_BVECS);
	if (ret) {
		pr_err("Unable to init zram_wb_bs\n");
		return ret;
	}

	spin_lock_init(&wb_req_list.lock);
	INIT_LIST_HEAD(&wb_req_list.head);

	wb_thread = kthread_run(wb_thread_func, NULL, "zram_wb_thread");
	if (IS_ERR(wb_thread)) {
		pr_err("Unable to create zram_wb_thread\n");
		bioset_exit(&zram_wb_bs); 
		return PTR_ERR(wb_thread);
	}
	return 0;
}

void destroy_zram_writeback(void)
{
	kthread_stop(wb_thread);
	bioset_exit(&zram_wb_bs);
}
