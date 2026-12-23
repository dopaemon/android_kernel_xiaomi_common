/* SPDX-License-Identifier: GPL-2.0 */
/*
 * CAST -- what the rest of the kernel sees (mm/lru_cast/).
 */
#ifndef _LINUX_LRU_CAST_H
#define _LINUX_LRU_CAST_H

#include <linux/types.h>
#include <linux/mmzone.h>
#include <linux/jump_label.h>
#include <linux/ktime.h>
#include <linux/xarray.h>
#include <linux/sched.h>

struct folio;
struct page;
struct address_space;

/* lru_cast_pick(): what a reclaim call takes from */
#define LRU_CAST_ANON		0
#define LRU_CAST_FILE		1
#define LRU_CAST_NONE		(-1)
#define LRU_CAST_EQUAL		3	/* both, by size */
#define LRU_CAST_BOTH		4	/* both, each pressed by the weight handed back */

#ifdef CONFIG_LRU_CAST

#include <linux/workqueue.h>
#include <linux/sizes.h>

/*
 * CAST: the active part of an lruvec (M) is the active list, in no
 * order; reclaim finds its lowest by sweeping the node's state words and
 * keeping a few candidates, see mm/lru_cast/policy/ring.c. The inactive
 * list is the newcomers' FIFO window (W).
 */
#define LRU_CAST_BUCKETS	256	/* the controllers' simulated caches' ring */
#define LRU_CAST_CANDS		128
#define LRU_CAST_SAMPLES	128
#define LRU_CAST_BLOCKS	256
/* walks of the page tables a mapped newcomer waits through before it is weighed */
#define LRU_CAST_LOOKS	4
#define LRU_CAST_LIDS		512	/* an lruvec's number in its node's owner tags */

struct lru_cast_cand {
	unsigned long		pfn;
	long			key;
	u32			word;
};

struct lru_cast {
	/* the lowest keys of the last sweep, ascending; the next to take */
	struct lru_cast_cand	cand[LRU_CAST_CANDS];
	unsigned int		ncand, pos;
	/* the PFN the sweep reads next; keys read this pass, a sample of them */
	unsigned long		cursor, seen;
	long			sample[LRU_CAST_SAMPLES];
	/* a candidate is at or below this, a quantile of the last pass's keys */
	long			tau;
	bool			tau_ok;
	u32			rnd;
	/* ([0] only) CAST's number for the lruvec; its number in its node, 0 until given */
	u16			tag;
	u16			lid;
	/* the node in LRU_CAST_BLOCKS blocks of 2^block_shift PFNs: those M may have folios in */
	u8			block_shift;
	DECLARE_BITMAP(blocks, LRU_CAST_BLOCKS);
	/* the decay level the keys were computed under */
	int			ring_le;
	/* the bucket reclaim last took from: a folio found young is kept only above it */
	long			victim;
	/* pages that may come into W before its size is looked at again */
	long			w_room;
	/*
	 * ([1], the file LRU) W's unmapped folios: read once and no more as
	 * far as is known, and all of it is known. In the order they came, for
	 * reclaim to take (policy/reclaim.c). The inactive list holds the rest
	 * of W; both are counted as the inactive list is.
	 */
	struct list_head	cold;
	/*
	 * W's mapped newcomers the walker has yet to tell of, a list for the
	 * walks ended as each came in (modulo the lists); the walks ended when
	 * the lists were last turned; the pages put on each list, those put on
	 * any since the last walk, and how many of these ask for the next
	 * (policy/reclaim.c).
	 */
	struct list_head	wait[LRU_CAST_LOOKS + 1];
	unsigned long		wait_epoch;
	unsigned long		wait_nr[LRU_CAST_LOOKS + 1], wait_in, wait_goal;
	/* W's excess joins M by this, off the path folios come in by; its type */
	struct work_struct	admit_work;
	u8			admit_type;
};

/*
 * per node: the eviction clock and its tick, one for both types so that
 * the value of an anon page and of a file page are in the same time
 */
struct lru_cast_clock {
	/*
	 * C/4 pages taken in per tick, C what the node's LRUs can hold: read
	 * with every read recorded, written once a tick, on a line of its own
	 */
	unsigned long		tick ____cacheline_aligned_in_smp;
	/* pages taken in so far, added to once a CPU's batch */
	atomic_long_t		installed ____cacheline_aligned_in_smp;
	/* pages taken in at which the tick next advances */
	unsigned long		next;
	/* pages evicted so far, written with every eviction */
	unsigned long		evict;
	/*
	 * by type, pages evicted with a shadow and, of those, pages faulted
	 * back within the ghosts' window: aged by 1/4 a tick
	 */
	unsigned long		shadowed[ANON_AND_FILE], returned[ANON_AND_FILE];
	/* the lruvecs' numbers in the node's owner tags (lru_cast.lid) in use */
	DECLARE_BITMAP(lids, LRU_CAST_LIDS);
	/* ... of those, the numbers of lruvecs whose folios went to another's lists */
	DECLARE_BITMAP(lids_moved, LRU_CAST_LIDS);
	/* the PFN the marking of stale words reads next, and the tick it has read up to */
	unsigned long		stale_pfn, stale_tick;
};

struct lru_cast_vec {
	struct lruvec *owner;
	struct lru_cast types[ANON_AND_FILE];
};

extern struct lru_cast_clock lru_cast_clocks[MAX_NUMNODES];
#define lru_cast_clock_of(pgdat) (lru_cast_clocks[(pgdat)->node_id])

DECLARE_STATIC_KEY_TRUE(lru_cast_enabled_key);

/* CAST is on somewhere: for the hooks with no lruvec at hand */
static inline bool lru_cast_enabled(void)
{
	return static_branch_likely(&lru_cast_enabled_key);
}

/* CAST is on, as /sys/kernel/mm/lru_cast/enabled says */
bool lru_cast_is_enabled(void);
/* held across a switch of MGLRU (lru_gen_change_state()): never both on */
void lru_cast_switch_begin(void);
void lru_cast_switch_end(void);

#ifdef CONFIG_SWAP
/*
 * kcompressd (mm/page_io.c): kswapd hands its anon swap-outs to a thread
 * per node. /sys/kernel/mm/lru_cast/kcompressd, -100..100: 0 off; the
 * magnitude the queue's depth, at which kswapd writes a folio itself;
 * above 0 only while CAST is on, below 0 whatever runs: CAST, MGLRU or
 * legacy reclaim.
 */
DECLARE_STATIC_KEY_TRUE(kcompressd_enabled_key);
DECLARE_STATIC_KEY_FALSE(kcompressd_force_key);
extern int lru_cast_kcompressd;

static inline bool kcompressd_active(void)
{
	if (!static_branch_likely(&kcompressd_enabled_key))
		return false;
	if (static_branch_unlikely(&kcompressd_force_key))
		return true;
	return lru_cast_enabled();
}
#endif

/* CAST runs this lruvec (stable under its lru_lock) */
static inline bool lru_cast_on(struct lruvec *lruvec)
{
	return READ_ONCE(lruvec->lrugen.cast_on);
}

/*
 * too_many_isolated() (mm/vmscan.c) for a CAST lruvec: whether a direct
 * reclaimer waits instead of isolating more of @type. What is evicted and
 * faulted straight back frees nothing; it only trades pages between tasks.
 * So the rule weighs the pages in flight by r, the share of evictions that
 * came back within the ghosts' window (core/clock.c), and lets the pages
 * that will come back be at most a batch: with r near 1, a thrash, direct
 * reclaimers go one at a time and the tasks that fit keep the CPU; with r
 * near 0, a stream, they all reclaim, each page freed for good. Upstream
 * weighs the pages against the inactive list, for CAST W, whose size only
 * happened to follow r.
 */
bool lru_cast_too_many_isolated(struct pglist_data *pgdat, int type, unsigned long isolated,
				bool io_fs);

/* what mm/vmscan.c knows of a scan, and the counts handed back */
struct lru_cast_scan {
	int type;
	int reclaim_idx;
	bool may_unmap;
	unsigned long nr_to_scan;
	unsigned long nr_w, nr_m;	/* the lruvec's inactive and active pages of the type */
	unsigned long nr_scanned, nr_taken;
	unsigned long taken_w[MAX_NR_ZONES], taken_m[MAX_NR_ZONES];
	unsigned long skipped[MAX_NR_ZONES];
};

/* the node's clean file is at the floor: reclaim takes no file */
bool lru_cast_floor_holds(struct pglist_data *pgdat);
int lru_cast_pick(struct lruvec *lruvec, int swappiness, int priority, bool anon_ok,
		   bool file_ok, u64 *weight);
unsigned long lru_cast_floor_file_pages(struct pglist_data *pgdat);

bool __lru_cast_add_folio(struct lruvec *lruvec, struct folio *folio, bool tail);
unsigned long lru_cast_isolate(struct lruvec *lruvec, struct lru_cast_scan *s,
				struct list_head *dst);
bool lru_cast_still_victim(struct folio *folio);
void lru_cast_access(struct folio *folio);
void lru_cast_access_young(struct folio *folio);
void lru_cast_access_kept(struct folio *folio);
bool lru_cast_protfault(struct folio *folio);
void lru_cast_swapin(struct folio *folio);
void __lru_cast_wait_begin(int type, bool refault, u64 dev);
void __lru_cast_wait_queued(u64 dev);
void __lru_cast_wait_begin_file(bool refault, struct address_space *mapping);
void __lru_cast_wait_end(bool done);
void __lru_cast_evict_cpu(u64 t0, unsigned long nr);
void __lru_cast_evict_io_begin(u64 dev);
void __lru_cast_evict_io_end(u64 dev, unsigned long nr);

/*
 * Writing out @nr pages of anon (tune/cost.c): done by the CPU since @t0
 * (lru_cast_evict_start()), or queued on device @dev from submission to
 * completion.
 */
static inline u64 lru_cast_evict_start(void)
{
	return lru_cast_enabled() ? ktime_get_ns() : 0;
}

static inline void lru_cast_evict_cpu(u64 t0, unsigned long nr)
{
	if (t0)
		__lru_cast_evict_cpu(t0, nr);
}

static inline void lru_cast_evict_io_begin(u64 dev)
{
	if (lru_cast_enabled())
		__lru_cast_evict_io_begin(dev);
}

static inline void lru_cast_evict_io_end(u64 dev, unsigned long nr)
{
	if (lru_cast_enabled())
		__lru_cast_evict_io_end(dev, nr);
}
bool lru_cast_refaulted(struct folio *folio);

/*
 * A task's wait for a page of @type to come in (tune/cost.c), timed on the
 * queue that does the work: a device's -- @dev, the id of its
 * backing_dev_info (0: none known) -- or the CPU the task is on, when the
 * task does it itself (LRU_CAST_DEV_CPU): a swap-in from zram, a zswap
 * hit, a page that was all zeroes. Begun inside, where the task is known
 * to wait for a page not in; its refault told when known; ended by the
 * caller that every return of the inside passes through -- @done, unless
 * the task gave up or was told not to wait.
 *
 * A swap-in: the fault names the entry it waits for, swap_read_folio()
 * begins the wait when it reads that entry -- not for the pages read ahead
 * with it -- on the CPU, and moves it to the device's queue if the page is
 * read from one.
 */
#define LRU_CAST_DEV_CPU	U64_MAX
#define LRU_CAST_WAIT_TYPE	0x03	/* 1 + its type */
#define LRU_CAST_WAIT_CPU	0x40	/* on the CPU's queue, not a device's */
#define LRU_CAST_WAIT_REFAULT	0x80

static inline void lru_cast_wait_begin(int type, bool refault, u64 dev)
{
	if (lru_cast_enabled())
		__lru_cast_wait_begin(type, refault, dev);
}

/* a wait for a page of @mapping, on the device it is read from */
static inline void lru_cast_wait_begin_file(bool refault, struct address_space *mapping)
{
	if (lru_cast_enabled())
		__lru_cast_wait_begin_file(refault, mapping);
}

/* a fault about to read swap entry @val */
static inline void lru_cast_wait_swapin(unsigned long val)
{
	if (lru_cast_enabled())
		current->rt.lru_cast_wait_swap = val;
}

/* swap_read_folio() of the entries @first.. (@nr): the fault's own? */
static inline bool lru_cast_wait_swap_mine(unsigned long first, unsigned long nr)
{
	unsigned long want = current->rt.lru_cast_wait_swap;

	return unlikely(want) && want - first < nr;
}

/* the fault's own entry read: its wait begins, on the CPU */
static inline void lru_cast_wait_swap_read(unsigned long first, unsigned long nr)
{
	if (lru_cast_wait_swap_mine(first, nr) && !current->rt.lru_cast_wait)
		__lru_cast_wait_begin(LRU_CAST_ANON, true, LRU_CAST_DEV_CPU);
}

/* ... and read from device @dev: it queues there (asked once it is the fault's own) */
static inline void lru_cast_wait_swap_queued(u64 dev)
{
	if (current->rt.lru_cast_wait & LRU_CAST_WAIT_CPU)
		__lru_cast_wait_queued(dev);
}

static inline void lru_cast_wait_refault(bool refault)
{
	if (current->rt.lru_cast_wait && refault)
		current->rt.lru_cast_wait |= LRU_CAST_WAIT_REFAULT;
}

static inline void lru_cast_wait_end(bool done)
{
	if (unlikely(current->rt.lru_cast_wait || current->rt.lru_cast_wait_swap))
		__lru_cast_wait_end(done);
}
void lru_cast_access_seen(struct folio *folio, bool referenced);
void lru_cast_enter(struct folio *folio);
void *lru_cast_eviction(struct folio *folio);
bool lru_cast_test_recent(void *shadow, bool file, bool *workingset);
void lru_cast_refault(struct folio *folio, void *shadow);
void __lru_cast_reset(struct page *page, unsigned int order);
void __lru_cast_copy(struct folio *dst, struct folio *src);
/* a walk of the page tables is asked for (mm/lru_cast/walk/walk.c) */
void lru_cast_walk_ask(void);
void __lru_cast_migrate(struct folio *dst, struct folio *src);
void lru_cast_evicted(struct pglist_data *pgdat, int type, unsigned long nr);
void lru_cast_init_lruvec(struct lruvec *lruvec, struct lru_cast_vec *vec);
void lru_cast_exit_lruvec(struct lruvec *lruvec);
void lru_cast_reparent(struct lruvec *child, struct lruvec *parent);
bool lru_cast_folio_on(struct folio *folio);

/* a page freed: its reads are no one's; off, CAST lets the words go stale */
static inline void lru_cast_reset(struct page *page, unsigned int order)
{
	if (lru_cast_enabled())
		__lru_cast_reset(page, order);
}

/* the state words, by PFN (mm/lru_cast/core/store.c): for mm/page_alloc.c to prefetch one */
extern u32 *lru_cast_states;

/* migration, and the folios a split leaves: they carry the history */
static inline void lru_cast_copy(struct folio *dst, struct folio *src)
{
	if (lru_cast_enabled())
		__lru_cast_copy(dst, src);
}

/* migration: the history goes with the folio to its new place */
static inline void lru_cast_migrate(struct folio *dst, struct folio *src)
{
	if (lru_cast_enabled())
		__lru_cast_migrate(dst, src);
}

static inline bool lru_cast_add_folio(struct lruvec *lruvec, struct folio *folio, bool tail)
{
	if (!lru_cast_on(lruvec))
		return false;
	return __lru_cast_add_folio(lruvec, folio, tail);
}

struct page_vma_mapped_walk;
/* folio_referenced_one(): the folio's young bit, and its neighbours' (walk/lookaround.c) */
bool lru_cast_look_around(struct page_vma_mapped_walk *pvmw);

/*
 * Bit 0 of a shadow entry says whose it is: set, CAST's (ghost.c); clear,
 * legacy's (mm/workingset.c), whose fields sit above it. Across a switch
 * each side takes the other's as no history.
 */
#define LRU_CAST_SHADOW_KIND	1

static inline bool lru_cast_shadow(void *shadow)
{
	return xa_to_value(shadow) & 1;
}

#else /* !CONFIG_LRU_CAST */

#define LRU_CAST_SHADOW_KIND	0

static inline bool lru_cast_is_enabled(void)
{
	return false;
}

static inline void lru_cast_switch_begin(void)
{
}

static inline void lru_cast_switch_end(void)
{
}

static inline bool lru_cast_shadow(void *shadow)
{
	return false;
}

struct page_vma_mapped_walk;
static inline bool lru_cast_look_around(struct page_vma_mapped_walk *pvmw)
{
	return false;
}

static inline bool lru_cast_enabled(void)
{
	return false;
}

static inline bool lru_cast_on(struct lruvec *lruvec)
{
	return false;
}

static inline bool lru_cast_too_many_isolated(struct pglist_data *pgdat, int type,
					      unsigned long isolated, bool io_fs)
{
	return false;
}

static inline bool lru_cast_add_folio(struct lruvec *lruvec, struct folio *folio, bool tail)
{
	return false;
}

static inline bool lru_cast_still_victim(struct folio *folio)
{
	return false;
}

static inline unsigned long lru_cast_floor_file_pages(struct pglist_data *pgdat)
{
	return 0;
}

static inline bool lru_cast_floor_holds(struct pglist_data *pgdat)
{
	return false;
}

static inline int lru_cast_pick(struct lruvec *lruvec, int swappiness, int priority,
				 bool anon_ok, bool file_ok, u64 *weight)
{
	return -1;
}

static inline void lru_cast_access(struct folio *folio)
{
}

static inline void lru_cast_access_young(struct folio *folio)
{
}

static inline void lru_cast_access_kept(struct folio *folio)
{
}

static inline bool lru_cast_protfault(struct folio *folio)
{
	return false;
}

static inline void lru_cast_swapin(struct folio *folio)
{
}


static inline void lru_cast_wait_begin(int type, bool refault, u64 dev)
{
}

static inline void lru_cast_wait_begin_file(bool refault, struct address_space *mapping)
{
}

static inline u64 lru_cast_evict_start(void)
{
	return 0;
}

static inline void lru_cast_evict_cpu(u64 t0, unsigned long nr)
{
}

static inline void lru_cast_evict_io_begin(u64 dev)
{
}

static inline void lru_cast_evict_io_end(u64 dev, unsigned long nr)
{
}

static inline void lru_cast_wait_swapin(unsigned long val)
{
}

static inline bool lru_cast_wait_swap_mine(unsigned long first, unsigned long nr)
{
	return false;
}

static inline void lru_cast_wait_swap_read(unsigned long first, unsigned long nr)
{
}

static inline void lru_cast_wait_swap_queued(u64 dev)
{
}

static inline void lru_cast_wait_refault(bool refault)
{
}

static inline void lru_cast_wait_end(bool done)
{
}

static inline bool lru_cast_refaulted(struct folio *folio)
{
	return false;
}

static inline void lru_cast_access_seen(struct folio *folio, bool referenced)
{
}

static inline void lru_cast_enter(struct folio *folio)
{
}

static inline void *lru_cast_eviction(struct folio *folio)
{
	return NULL;
}

static inline bool lru_cast_test_recent(void *shadow, bool file, bool *workingset)
{
	return false;
}

static inline void lru_cast_refault(struct folio *folio, void *shadow)
{
}

static inline void lru_cast_reset(struct page *page, unsigned int order)
{
}

static inline void lru_cast_walk_ask(void)
{
}

static inline void lru_cast_copy(struct folio *dst, struct folio *src)
{
}

static inline void lru_cast_migrate(struct folio *dst, struct folio *src)
{
}

static inline void lru_cast_exit_lruvec(struct lruvec *lruvec)
{
}

static inline void lru_cast_reparent(struct lruvec *child, struct lruvec *parent)
{
}

static inline bool lru_cast_folio_on(struct folio *folio)
{
	return false;
}

#endif /* CONFIG_LRU_CAST */

#endif /* _LINUX_LRU_CAST_H */
