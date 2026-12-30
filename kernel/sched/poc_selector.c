// SPDX-License-Identifier: GPL-2.0
/*
 * Piece-Of-Cake (POC) CPU Selector
 *
 * Fast idle CPU selector inspired by RitzDaCat's scx_cake scheduler
 * "Piece of Cake" - making idle CPU search a piece of cake!
 *
 * Tracks idle state in per-LLC atomic64_t bitmaps with lock-free
 * atomic64_read/or/andnot for O(1) idle CPU lookup.
 * Supports up to 64 CPUs per LLC (single 64-bit word).
 * Includes affinity-aware filtering via cpumask intersection.
 *
 * When the fast path is not eligible (LLC exceeds 64 CPUs),
 * returns -1 to let CFS standard select_idle_cpu handle it.
 *
 * Copyright (C) 2026 Masahito Suzuki
 *
 * Acknowledgements:
 *   This work is heavily inspired by RitzDaCat's scx_cake scheduler.
 *
 *   The select_idle_sibling() restructuring on which the POC fast
 *   path depends (is_idle_core() helper, @sync parameter, hoisting
 *   the recent_used_cpu check to the function top, switching the
 *   target fast-return to is_idle_core()) is adapted from:
 *
 *     Andrea Righi, Mario Roy, and Eric Naim
 *     ("sched/fair: Prefer the previous cpu for wakeup")
 *
 *       - Andrea Righi: is_idle_core() helper and idle-core
 *         target selection in select_idle_sibling()
 *       - Mario Roy: prev-cpu preference and recent_used_cpu
 *         hoisting with idle-core check
 *
 *   Special thanks to the algorithm inventors whose research enabled
 *   the O(1) techniques used in this implementation:
 *
 *     - Prashant Pandey, Michael A. Bender, Rob Johnson
 *       ("A Fast x86 Implementation of Select")
 *
 *     - Daniel Lemire
 *       ("Fast Random Integer Generation in an Interval")
 */

#include <linux/prefetch.h>

#ifdef CONFIG_SCHED_POC_SELECTOR

/**************************************************************
 * Version Information:
 */

#define SCHED_POC_SELECTOR_AUTHOR   "Masahito Suzuki"
#define SCHED_POC_SELECTOR_PROGNAME "Piece-Of-Cake (POC) CPU Selector"

#define SCHED_POC_SELECTOR_VERSION  "3.1.0"

/**************************************************************
 * Static keys:
 */

/* Runtime control covers the fair, CASS and HMBIRD consumers. */
DEFINE_STATIC_KEY_TRUE(poc_selector_active);
static bool __maybe_unused sched_poc_selector = true;
static bool __maybe_unused sched_poc_busy_steer = true;
static unsigned int sched_poc_busy_steer_margin __read_mostly = 3;
static DEFINE_PER_CPU(u8, poc_steer_cursor);

/*
 * On arm64 a coregroup with no shared LLC may be pruned entirely,
 * including a single prime CPU. Keep a separate, absolute-CPU bitmap
 * for those CPUs only. A hint never overrides affinity or capacity.
 */
static struct poc_domain poc_uncached;

static struct poc_domain *poc_cpu_domain(int cpu)
{
	struct sched_domain_shared *sds;

	sds = rcu_dereference(per_cpu(sd_llc_shared, cpu));
	if (sds)
		return poc_domain(sds);
	/* Pair with publication of the fallback mask at early init. */
	if (IS_ENABLED(CONFIG_ARM64) && !IS_ENABLED(CONFIG_SCHED_SMT) &&
	    nr_cpu_ids <= 64 && smp_load_acquire(&poc_uncached.poc_fast_eligible))
		return &poc_uncached;
	return NULL;
}



/*
 * SMT fallback control: sched_poc_smt_fallback
 * (sysctl kernel.sched_poc_smt_fallback)
 *
 * When enabled, POC bails out to CFS when no idle
 * cores exist (has_idle_cores == false).  CFS then handles
 * SMT sibling selection via select_idle_smt(prev) and
 * nr_idle_scan-limited select_idle_cpu().
 *
 * When disabled (default), POC handles SMT sibling selection
 * itself, trying prev's SMT sibling for cache locality, then
 * LLC-wide RR search for remaining idle CPUs.  With
 * greedy_search=0, Level 5/6 is gated by nr_idle_scan (SIS_UTIL):
 * when LLC utilization exceeds ~85%, broader SMT search is skipped.
 */
DEFINE_STATIC_KEY_FALSE(sched_poc_smt_fallback);

/*
 * SMT consecutive layout: sched_poc_smt_consecutive
 *
 * When true (default), SMT siblings occupy consecutive LLC-relative
 * positions (e.g., CPU 0,1 / 2,3 / ...).  The idle core mask is
 * derived from the idle CPU mask via bit-parallel operations:
 *   core_mask = cpu_mask & (cpu_mask >> 1) & 0x5555555555555555ULL
 *
 * Disabled at boot if non-consecutive 2-way SMT or >2-way SMT
 * is detected on any LLC.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_smt_consecutive);

/*
 * SMT uniform 2-way layout: sched_poc_smt_uniform
 *
 * When true (default), all cores in every LLC have uniform 2-way SMT
 * with a constant stride between siblings.  The idle core mask is
 * derived at read time via:
 *   core_mask = cpu_mask & (cpu_mask >> poc_smt_shift) & poc_primary_mask
 *
 * This covers both consecutive (stride=1) and stride-N (e.g., Intel
 * Xeon) layouts without write-path overhead.
 *
 * When false (>2-way SMT or non-uniform topology), falls back to the
 * tier-3 read-time derivation from the per-CPU SMT sibling masks.
 *
 * Disabled at boot if any LLC contains non-2-way or non-uniform SMT.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_smt_uniform);

/*
 * Target CPU sticky: sched_poc_target_sticky
 * (sysctl kernel.sched_poc_target_sticky)
 *
 * When enabled, if the target CPU is idle in the bitmap, return it
 * immediately — regardless of whether its core is fully idle.
 * Target is the CPU select_task_rq_fair() chose: prev, or the waker's
 * CPU for a wakeup wake_affine() pulled.  Taking it even with a busy
 * SMT sibling keeps that CPU's warm TLB/L1/L2 state.
 *
 * SMT only (without SMT an idle target CPU is an idle core, Level 1t).
 * Checked after Level 0s (saturation) and the idle core mask, before
 * Level 1p.  An idle target core was already taken by Level 1t.
 * Default: disabled.
 */
DEFINE_STATIC_KEY_FALSE(sched_poc_target_sticky);

/*
 * Greedy search: sched_poc_greedy_search
 * (sysctl kernel.sched_poc_greedy_search)
 *
 * When enabled, POC always attempts Level 5/6 (LLC-wide SMT sibling
 * search) regardless of utilization, ignoring the SIS_UTIL overload
 * gate (nr_idle_scan == 0).  This may benefit latency-sensitive
 * workloads that want to find any idle CPU at all costs.
 *
 * When disabled, POC skips Level 5/6 under overload,
 * returning -2 to also skip CFS fallback search.
 *
 * Default: enabled.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_greedy_search);

/*
 * sched_poc_aligned: true when all LLCs have poc_cpu_base aligned to 64
 *
 * When true, cpumask-to-POC conversion is a simple word load (zero shift).
 * When false (e.g., Threadripper CCDs at CPU 8, 16, ...), bit shifting
 * is needed to align cpumask bits with POC's LLC-relative positions.
 * Defaults to true; disabled at boot if any LLC has non-aligned base.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_aligned);

/*
 * Packed priority search: sched_poc_packed
 *
 * When true (default), per-LLC CPU count is ≤ 32, enabling packed
 * priority search.  Cluster candidates (Level 2) and LLC-wide
 * candidates (Level 3) are packed into a single 64-bit word:
 *
 *   bits [31:0]:  cluster idle candidates (high priority)
 *   bits [63:32]: all LLC idle candidates (low priority)
 *
 * A single TZCNT resolves both levels simultaneously.
 * ror32-based rotation distributes selections across idle CPUs.
 *
 * When false (LLC > 32 CPUs), falls back to separate cluster
 * search + PTSELECT-based RR.
 *
 * Disabled at boot if any LLC has > 32 CPUs.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_packed);

/*
 * Improved RR strategy: sched_poc_rr_improved
 * (sysctl kernel.sched_poc_rr_improved)
 *
 * When enabled (default), idle CPU selection in poc_select_rr,
 * poc_cluster_search, and the packed priority search uses an
 * improved RR strategy combining two techniques:
 *   1. total size case-split (1/2/>=3): direct / interleave / full
 *   2. golden-ratio scrambling (Lemire fastrange)
 *
 * When disabled, the current strategy is used unchanged:
 *   - poc_select_rr:   poc_rr_step[] table (perfect RR)
 *   - poc_cluster_search: ctz lowest-bit selection (no RR)
 *   - packed search:   ror32(counter & 31)
 *
 * The current path is preserved as the A/B-testing baseline;
 * once the improved path is validated, the legacy code will
 * be removed in a follow-up.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_rr_improved);

/*
 * Waker-yield handoff static key (sysctl kernel.sched_poc_waker_yield).
 *
 * WF_SYNC promises that the waker blocks right after the wake, freeing
 * its CPU within microseconds.  When enabled, a sync wakeup that
 * wake_affine() pulled to the waker's CPU is placed on that CPU itself
 * (Level 0w): zero follow-on migration, warm L1/L2/TLB.  Many wakers
 * break the promise, so each waker's recent sync wakes are learned, and
 * only one whose lies cost less than its kept promises gain gets the
 * handoff (poc_sync_waker_trusted() in fair.c).
 *
 * When disabled, every wakeup is placed as for a dishonest waker; the
 * history is still learned.  Default on: kept as the A/B baseline.
 */
DEFINE_STATIC_KEY_TRUE(sched_poc_waker_yield);
/**************************************************************
 * Debug counters (sysctl kernel.sched_poc_count):
 *
 * Per-CPU counters for each selection level hit.
 * Guarded by static key — zero overhead when disabled (default).
 * Aggregated across all CPUs and exposed via sysfs.
 */
enum poc_level {
	POC_LV0W = 0,	/* waker-yield: the sync waker's own CPU */
	POC_LV1S,		/* target CPU sticky (L1/TLB affinity) */
	POC_LV1T,		/* target core idle */
	POC_LV1P,		/* prev core idle */
	POC_LV1R,		/* recent core idle */
	POC_LV2,		/* idle core in L2 cluster */
	POC_LV3,		/* idle core across LLC (RR) */
	POC_LV4P,		/* prev's SMT sibling (cache locality) */
	POC_LV4R,		/* recent's SMT sibling (warm cache) */
	POC_LV4T,		/* target's SMT sibling */
	POC_LV5,		/* idle CPU in L2 cluster */
	POC_LV6,		/* idle CPU across LLC (RR) */
	POC_STEER,
	POC_STEER_PUB,
	POC_FALLBACK,	/* POC returned -1, CFS fallback */
	POC_HINT,
	POC_PLACED,
	POC_NR_LEVELS
};

#define POC_SMT_LEVEL_OFFSET (POC_LV5 - POC_LV2)

DEFINE_STATIC_KEY_FALSE(sched_poc_count_enabled);

static DEFINE_PER_CPU(unsigned long[POC_NR_LEVELS], poc_debug_cnt);

static __always_inline void poc_count(enum poc_level lv)
{
	if (static_branch_unlikely(&sched_poc_count_enabled))
		__this_cpu_inc(poc_debug_cnt[lv]);
}

/* The CPU's rq lock serializes the cache and the shared load byte. */
static void poc_publish_load(int cpu, u8 load)
{
	struct poc_domain *domain;
	int bit;

	per_cpu(poc_last_load, cpu) = load;
	guard(rcu)();
	domain = poc_cpu_domain(cpu);
	if (!domain || !domain->poc_fast_eligible)
		return;

	bit = cpu - domain->poc_cpu_base;
	if ((unsigned int)bit >= ARRAY_SIZE(domain->poc_load))
		return;
	WRITE_ONCE(domain->poc_load[bit], load);
	poc_count(POC_STEER_PUB);
}

void poc_refresh_load(int cpu)
{
	struct rq *rq = cpu_rq(cpu);

	if (!static_branch_likely(&poc_busy_steer_active))
		return;
	guard(rq_lock_irqsave)(rq);
	poc_publish_load(cpu, poc_load_level(rq->cfs.load.weight));
}

/* Project the wakee's share of each scheduling group onto the root rq. */
static unsigned long poc_task_weight(struct task_struct *p)
{
	struct sched_entity *se = &p->se, *parent;
	unsigned long weight = READ_ONCE(se->load.weight);

	while ((parent = parent_entity(se))) {
		unsigned long load = READ_ONCE(group_cfs_rq(parent)->load.weight);
		unsigned long entity = READ_ONCE(se->load.weight);

		if (!READ_ONCE(se->on_rq))
			load += entity;
		load = max(load, entity);
		if (unlikely(!load))
			return 0;
		weight = div64_ul((u64)weight * READ_ONCE(parent->load.weight), load);
		se = parent;
	}
	return weight;
}

/**************************************************************
 * Per-CPU round-robin counter and division-free mapping:
 */

/*
 * POC_HASH_MULT / POC_SCRAMBLE — Golden-ratio scrambling
 *
 * Multiplying a 32-bit counter by ⌊2^32 / φ⌋ = 0x9E3779B9 scatters
 * consecutive values across the 32-bit output space with good
 * avalanche properties (Knuth's multiplicative hash, TAOCP Vol. 3).
 * The scrambled value feeds POC_FASTRANGE for uniform [0, range)
 * mapping in the improved RR path, or is used directly with a bit
 * shift to derive an uncorrelated rotation amount in packed search.
 */
#define POC_HASH_MULT 0x9E3779B9U  /* golden ratio * 2^32 */
#define POC_SCRAMBLE(counter) ((u32)(counter) * POC_HASH_MULT)

/*
 * Per-CPU round-robin counter for idle CPU selection.
 * Each CPU starts at a different offset to reduce cross-CPU
 * collision probability.  Combined with poc_rr_step[] and
 * POC_FIXED_MOD16, consecutive calls on the same CPU produce
 * perfect round-robin: each call picks a different idle CPU
 * until all candidates have been visited.
 */
static DEFINE_PER_CPU(u32, poc_rr_counter);

/*
 * Division-free modulo via 16-bit fixed-point reciprocal multiplication
 *
 * The multiply-and-shift technique is inspired by:
 *   D. Lemire, "Fast Random Integer Generation in an Interval",
 *   ACM Trans. Model. Comput. Simul. 29, 1, Article 3, 2019.
 *
 * Combined with poc_rr_step[], this replaces modulo with two
 * multiplications and a shift:
 *   phase = (u16)(counter * poc_rr_step[total - 1])
 *   pick  = POC_FIXED_MOD16(phase, total)
 *
 * Proof that pick == counter % total (for total ≤ 64):
 *   Let S = ceil(2^16 / N).  For k in [0, N):
 *     k*S*N / 2^16 ∈ [k, k + kN/2^16)
 *   Since kN < N² ≤ 64² = 4096 ≪ 2^16, floor(kN/2^16) = 0,
 *   so floor(k*S*N / 2^16) = k.  QED.
 */
#define POC_FIXED_MOD16(phase, range) ((u32)(((u32)(phase) * (u32)(range)) >> 16))

/*
 * POC_FASTRANGE — Map a 32-bit scrambled value to [0, range)
 *
 * Implements Lemire's fastrange technique:
 *   D. Lemire, "Fast Random Integer Generation in an Interval",
 *   ACM Trans. Model. Comput. Simul. 29, 1, Article 3, 2019.
 *
 * Computes (seed * range) >> 32, giving a uniform mapping of
 * a 32-bit seed into [0, range) using only one 64-bit multiply
 * and a shift.  Used with golden-ratio hashing for pseudo-random
 * RR distribution in the improved RR path.
 */
#define POC_FASTRANGE(seed, range) ((u32)(((u64)(seed) * (u32)(range)) >> 32))

/*
 * RR step table: poc_rr_step[n-1] = ceil(2^16 / n) for n = 1..64
 *
 * Indexed by (total - 1) where total = popcount(idle mask).
 * total == 0 is unreachable (caller guarantees mask != 0).
 * 64 entries × 2 bytes = 128 bytes = exactly 2 cache lines.
 */
static const u16 poc_rr_step[64] = {
	     0, 0x8000, 0x5556, 0x4000,	0x3334, 0x2AAB, 0x2493, 0x2000,	/*  1.. 8 */
	0x1C72, 0x199A, 0x1746, 0x1556,	0x13B2, 0x124A, 0x1112, 0x1000,	/*  9..16 */
	0x0F10, 0x0E39, 0x0D7A, 0x0CCD,	0x0C31, 0x0BA3, 0x0B22, 0x0AAB,	/* 17..24 */
	0x0A3E, 0x09D9, 0x097C, 0x0925,	0x08D4, 0x0889, 0x0843, 0x0800,	/* 25..32 */
	0x07C2, 0x0788, 0x0751, 0x071D,	0x06EC, 0x06BD, 0x0691, 0x0667,	/* 33..40 */
	0x063F, 0x0619, 0x05F5, 0x05D2,	0x05B1, 0x0591, 0x0573, 0x0556,	/* 41..48 */
	0x053A, 0x051F, 0x0506, 0x04ED,	0x04D5, 0x04BE, 0x04A8, 0x0493,	/* 49..56 */
	0x047E, 0x046A, 0x0457, 0x0445,	0x0433, 0x0422, 0x0411, 0x0400,	/* 57..64 */
};

/**************************************************************
 * Bit manipulation primitives:
 */

/*
 * POC_CTZ64 — Portable Count Trailing Zeros (64-bit)
 *
 * Three-tier architecture detection:
 *
 *   Tier 1: Native hardware CTZ with well-defined zero semantics
 *     x86-64 + BMI1 (__BMI__): TZCNT — returns 64 for input 0
 *     ARM64:                   RBIT + CLZ
 *     RISC-V Zbb:              CTZ instruction
 *
 *   Tier 2: x86-64 without BMI1 (Bulldozer, pre-Haswell, etc.)
 *     BSF is fast (~3 cyc) but UNDEFINED for input 0.
 *     On AMD Bulldozer: BSF(0) leaves dest register unchanged (stale value).
 *     On Intel pre-Haswell: BSF(0) is architecturally undefined.
 *     Wrap with explicit zero check to guarantee returning 64.
 *
 *   Tier 3: De Bruijn fallback (BPF, unknown architectures)
 *     Software multiply + 64-entry table lookup, branchless O(1).
 */

/*
 * POC_CTZ64 is defined in sched.h for use by load balancer functions.
 * Here we only define POC_CTZ64_NAME for sysfs hardware info display.
 */
#if defined(__x86_64__) && defined(__BMI__)
#define POC_CTZ64_NAME "HW (TZCNT)"
#elif defined(__aarch64__)
#define POC_CTZ64_NAME "HW (RBIT+CLZ)"
#elif defined(__riscv) && defined(__riscv_zbb)
#define POC_CTZ64_NAME "HW (ctz)"
#elif defined(__x86_64__)
#define POC_CTZ64_NAME "HW (BSF)"
#else
#define POC_CTZ64_NAME "SW (De Bruijn)"
#endif

/*
 * POC_PTSELECT — Select position of the j-th set bit in a 64-bit word
 *
 * Based on the algorithm described in:
 *   P. Pandey, M. A. Bender, R. Johnson,
 *   "A Fast x86 Implementation of Select", arXiv:1706.00990, 2017.
 *
 * Returns the bit position (0-indexed) of the j-th set bit in v.
 * Undefined behavior if j >= popcount(v).
 *
 *   Tier 1 (x86-64 + BMI2, excluding AMD Zen 1/2 slow microcode PDEP):
 *     PDEP + TZCNT — 4 instructions total.
 *     PDEP deposits the j-th source bit at the j-th mask position.
 *
 *   Tier 2 (fallback): Iterative bit-clear — O(j) iterations
 *     Clears the lowest set bit j times, then CTZ on remainder.
 */

#if defined(__x86_64__) && defined(__BMI2__) && \
	!defined(__znver1) && !defined(__znver2)
static __always_inline int poc_ptselect(u64 v, int j)
{
	u64 deposited;

	asm("pdep %2, %1, %0" : "=r"(deposited) : "r"(1ULL << j), "rm"(v));
	return POC_CTZ64(deposited);
}
#define POC_PTSELECT(v, j) poc_ptselect(v, j)
#define POC_PTSELECT_NAME "HW (PDEP)"

/*
 * Tier 2 (fallback): Iterative bit-clear — O(j) iterations.
 *   Clears the lowest set bit j times, then returns its position via CTZ.
 */
#else
static __always_inline int poc_ptselect_sw(u64 v, int j)
{
	int k;

	for (k = 0; k < j; k++)
		v &= v - 1;	/* clear lowest set bit */
	return POC_CTZ64(v);
}
#define POC_PTSELECT(v, j) poc_ptselect_sw(v, j)
#define POC_PTSELECT_NAME "SW (loop)"

#endif /* POC_PTSELECT */

/**************************************************************
 * Idle mask accessors:
 */

/*
 * poc_idle_cpu_mask - Get idle CPU bitmask filtered by LLC and affinity
 * @affinity: task's allowed CPU mask (poc-relative, from poc_cpumask_to_u64)
 * @sd_share: per-LLC shared data
 *
 * Returns a snapshot of idle CPUs within this LLC, masked by
 * llc_members (valid CPUs) and @affinity (task placement).
 *
 * Lazy commit: one atomic64_read of the shared busy mask; the idle
 * CPU set is the complement of the busy mask.
 */
static __always_inline u64 poc_idle_cpu_mask(u64 affinity,
	struct poc_domain *sd_share)
{
	/* lazy commit: idle = ~busy (busy mask re-derived at select time) */
	u64 cpus = ~(u64)atomic64_read(&sd_share->poc_busy_mask);

	return cpus & sd_share->poc_llc_members & affinity;
}


#ifdef CONFIG_SCHED_SMT
/*
 * poc_idle_core_mask - Get idle core bitmask
 * @cpu_mask: snapshot of idle CPUs (already masked by llc_members & affinity)
 * @sd_share: per-LLC shared data
 *
 * Returns a bitmask with bits set at core representative positions
 * (lowest-numbered sibling) for cores where ALL SMT siblings are idle.
 *
 * Three-tier derivation:
 *
 *   Tier 1 (consecutive 2-way SMT): 3 register ops with compile-time
 *   constants — AND, SHR 1, AND 0x5555...  No memory loads.
 *
 *   Tier 2 (uniform stride-N 2-way SMT): 3 register ops with
 *   precomputed per-LLC shift and primary mask — AND, SHR N, AND.
 *   Two extra loads (poc_smt_shift, poc_primary_mask) from sd_share,
 *   but no write-path overhead.
 *
 *   Tier 3 (exotic: >2-way SMT or non-uniform topology): derives the
 *   idle-core mask at read time from the per-CPU SMT sibling masks
 *   (poc_smt_mask[]), testing each idle CPU for a fully idle core.
 */
static __always_inline u64 poc_idle_core_mask(u64 cpu_mask,
	struct poc_domain *sd_share)
{
	/* Tier 1: consecutive — constants only, zero loads */
	if (static_branch_likely(&sched_poc_smt_consecutive))
		return cpu_mask & (cpu_mask >> 1) & 0x5555555555555555ULL;

	/* Tier 2: uniform stride-N — precomputed shift + mask */
	if (static_branch_likely(&sched_poc_smt_uniform))
		return cpu_mask & (cpu_mask >> sd_share->poc_smt_shift)
				& sd_share->poc_primary_mask;

	/* Tier 3: exotic - derive idle cores from the per-CPU SMT sibling masks */
	u64 cores = 0;
	u64 t = cpu_mask;

	while (t) {
		int b = POC_CTZ64(t);

		if ((cpu_mask & sd_share->poc_smt_mask[b]) ==
				sd_share->poc_smt_mask[b])
			cores |= 1ULL << b;
		t &= t - 1;
	}
	return cores;
}
#endif /* CONFIG_SCHED_SMT */

/*
 * poc_aggregate - Re-derive the shared busy mask at select time
 *
 * Every CPU whose pending bit is set has changed state since the last
 * aggregation; for each, pull the CPU-local busy bit (a pre-shifted u64,
 * plain load) into the busy mask.  CPUs with a clear pending bit are
 * unchanged since the last aggregation and are skipped.  The result is
 * written back with a plain atomic64_set (idempotent under concurrent
 * aggregators).
 *
 * Each pending chunk is taken and cleared with one atomic_xchg() before
 * its CPUs are read, so a transition from then on sets its bit again and
 * is pulled by the next aggregation instead of being cleared unseen.
 *
 * The pulls are streamed: a CPU's busy bit is prefetched as its pending
 * bit is found and read poc_pull_budget pulls later, so that no more than
 * poc_pull_budget remote cache lines are in flight at a time and every
 * pending CPU is pulled in one aggregation.
 *
 * Writer ordering: local store, then the atomic_or on the pending chunk
 * (full barrier); on the reader side the value-returning atomic_xchg()
 * is fully ordered, so the stores of the CPUs it takes are visible.
 */
/*
 * Pull budget: the prefetch distance of the aggregation pulls.
 *
 * Each pull is one remote cache-line read (cpu_rq->poc_busy_bit), brought
 * in by prefetch(), which on x86 is PREFETCHT0: it takes an L1 miss slot
 * (AMD's miss address buffers, Intel's line fill buffers) until the line
 * arrives.  A pull is issued this many pulls ahead of its read, so that
 * the pulls keep every slot of the pulling core busy but no more; nothing
 * else is in flight on that CPU in the middle of a wakeup.  Set once from
 * the boot CPU (poc_pull_budget_x86()); 8, the smallest count known for
 * an out-of-order x86 core, elsewhere.
 */
unsigned int poc_pull_budget __read_mostly = 8;

#ifdef CONFIG_X86
/*
 * L1 misses the boot CPU's core can track:
 *   AMD Zen 5: 124, capped at the 64 CPUs of an LLC POC can pull
 *   AMD Zen 3/4: 24, Zen 1/2 (and Hygon Dhyana): 22
 *     (AMD Software Optimization Guides 55723/56305, 56665, 57647, 58455)
 *   Intel Golden Cove and later: 16 (Intel Optimization Reference Manual)
 *   Intel Skylake family: 12, Nehalem to Broadwell: 10
 *     (Sandy Bridge's 10 from the Intel manual, the rest measured by
 *      Travis Downs)
 * Golden Cove and later cores are told apart by the hybrid flag (client)
 * or AMX (server); a P-core-only Alder Lake then counts as Skylake, which
 * only shortens its distance.
 */
static unsigned int poc_pull_budget_x86(void)
{
	switch (boot_cpu_data.x86_vendor) {
	case X86_VENDOR_AMD:
	case X86_VENDOR_HYGON:
		if (boot_cpu_data.x86 >= 0x1a)
			return 64;
		if (boot_cpu_data.x86 == 0x19)
			return 24;
		if (boot_cpu_data.x86 == 0x17 || boot_cpu_data.x86 == 0x18)
			return 22;
		break;
	case X86_VENDOR_INTEL:
		if (boot_cpu_data.x86 != 6)
			break;
		if (boot_cpu_has(X86_FEATURE_HYBRID_CPU) ||
		    boot_cpu_has(X86_FEATURE_AMX_TILE))
			return 16;
		if (boot_cpu_has(X86_FEATURE_CLFLUSHOPT))
			return 12;
		if (boot_cpu_has(X86_FEATURE_XMM4_2))
			return 10;
		break;
	}
	return 8;
}
#endif

static noinline void poc_aggregate_pull(struct poc_domain *sd_share)
{
	int base = sd_share->poc_cpu_base;
	unsigned int budget = poc_pull_budget;
	unsigned int head = 0, tail = 0;
	u8 ring[64];
	u64 busy = 0, s, changed;
	s64 old;

	s = (u64)atomic64_xchg(&sd_share->poc_pending, 0);
	changed = s;
	while (s) {
		int b = __ffs64(s);
		int cpu = base + b;

		s &= s - 1;
		if (cpu >= nr_cpu_ids || !cpu_online(cpu) || poc_cpu_domain(cpu) != sd_share)
			continue;
		prefetch(&cpu_rq(cpu)->poc_busy_bit);
		ring[head++] = b;
		if (head - tail > budget) {
			b = ring[tail++];
			busy &= ~(1ULL << b);
			busy |= READ_ONCE(cpu_rq(base + b)->poc_busy_bit);
		}
	}
	if (!head)
		return;
	while (tail < head) {
		int b = ring[tail++];

		busy &= ~(1ULL << b);
		busy |= READ_ONCE(cpu_rq(base + b)->poc_busy_bit);
	}
	/* A concurrent picker may commit other CPUs after our xchg. */
	busy &= changed & sd_share->poc_llc_members;
	old = atomic64_read(&sd_share->poc_busy_mask);
	while (!atomic64_try_cmpxchg(&sd_share->poc_busy_mask, &old,
				     (old & ~changed) | busy))
		cpu_relax();
}

/* nothing pending is the common case: check without a stack frame */
void poc_aggregate(struct poc_domain *sd_share)
{
	if (atomic64_read(&sd_share->poc_pending))
		poc_aggregate_pull(sd_share);
}
/*
 * __set_cpu_idle_state_poc - Publish an idle-state transition (lazy commit)
 * @cpu: CPU number
 * @state: 0=busy, 1=idle
 *
 * The CPU-local busy bit (rq->poc_busy_bit) is updated first, then the
 * transition is published through the per-LLC pending mask; the shared
 * busy mask is re-derived at select time by poc_aggregate().  If a waker
 * already committed this CPU as busy at select time, the state is
 * published and the pending RMW is skipped.
 *
 * Caller (inline wrapper in sched.h) ensures poc_selector_active is on
 * and the final placement policy validates the candidate before use.
 */
void __set_cpu_idle_state_poc(int cpu, int state)
{
	struct rq *rq = cpu_rq(cpu);
	/* Lazy commit path: local busy bit + pending publish (commit-skip) */
	u64 bm = 0;
	int bit = 0;
	struct poc_domain *sd_share;

	guard(rcu)();
	sd_share = poc_cpu_domain(cpu);
	if (sd_share && sd_share->poc_fast_eligible)
		bit = cpu - sd_share->poc_cpu_base;
	if (bit >= 0 && bit < 64)
		bm = 1ULL << bit;
	WRITE_ONCE(rq->poc_busy_bit, state > 0 ? 0 : bm);
	if (!sd_share || !sd_share->poc_fast_eligible || !bm)
		return;
	/*
	 * Skip the pending RMW only when the shared busy mask already
	 * shows the new state (e.g. a waker committed this CPU as busy
	 * at select time).  Idle transitions must be published too, or
	 * a bit set by poc_commit_selection()/poc_aggregate() is never
	 * cleared and the CPU stays busy in the shared mask forever.
	 */
	if (!!((u64)atomic64_read(&sd_share->poc_busy_mask) & bm) == !state)
		return;
	/*
	 * poc_aggregate_pull() reads rq->poc_busy_bit after its fully
	 * ordered xchg took this bit, but atomic64_or() alone is not ordered
	 * after the store above: on a weakly ordered CPU the bit could be
	 * seen first and the stale state be pulled into the busy mask.
	 * Costs nothing on x86.
	 */
	smp_wmb();
	atomic64_or(1ULL << (bit & 63), &sd_share->poc_pending);
}
/**************************************************************
 * Idle CPU selection helpers:
 */

/* Test whether a single CPU is idle in a POC bitmap snapshot. */
#define POC_IDLE_CPU(bit)	(cpu_mask & (1ULL << (bit)))
/* Scope-free validity checks — usable in any function. */
#define POC_CPU_VALID(cpu)	((cpu) >= 0)
#define POC_CPU_IN_LLC(bit)	((unsigned int)(bit) < 64)

/* Without an LLC, the absolute bitmap spans multiple arm64 clusters. */
static inline u64 poc_allowed_mask(const struct cpumask *allowed, int target,
				   struct poc_domain *domain)
{
	u64 mask = poc_cpumask_to_u64(allowed, domain);

	if (domain == &poc_uncached) {
		mask &= cpumask_bits(cpu_active_mask)[0];
#ifdef CONFIG_ARM64
		mask &= cpumask_bits(topology_cluster_cpumask(target))[0];
#endif
	}
	return mask;
}

/*
 * Compare projected loads after adding the wakee on either CPU.
 * The caller holds RCU and validates placement against its own policy.
 */
static noinline int poc_busy_steer(struct task_struct *p, int target,
				  struct poc_domain *domain)
{
	int base = domain->poc_cpu_base;
	int bit = target - base;
	u8 load = READ_ONCE(domain->poc_load[bit]);
	unsigned int margin = READ_ONCE(sched_poc_busy_steer_margin);
	u64 mask;
	u8 limit;
	unsigned int cursor;
	struct task_struct *curr;
	int cpu;

	if (!load || !cpu_active(target))
		return -1;

	limit = poc_load_limit(load, poc_task_weight(p), margin);
	if (!limit)
		return -1;

	mask = poc_load_below(domain->poc_load_word, domain->poc_llc_members, limit);
	mask &= ~BIT_ULL(bit) & poc_allowed_mask(p->cpus_ptr, target, domain);
	if (!mask)
		return -1;

	cursor = __this_cpu_read(poc_steer_cursor);
	bit = (POC_CTZ64(ror64(mask, cursor)) + cursor) & 63;
	__this_cpu_write(poc_steer_cursor, (bit + 1) & 63);
	cpu = base + bit;
	if (cpu >= nr_cpu_ids || !cpu_active(cpu) ||
	    domain != poc_cpu_domain(cpu) || !cpumask_test_cpu(cpu, p->cpus_ptr))
		return -1;

	/* Never steer a fair wake behind RT, deadline or sched_ext work. */
	curr = rcu_dereference(cpu_rq(cpu)->curr);
	if (READ_ONCE(curr->sched_class) != &fair_sched_class)
		return -1;
	return cpu;
}

/*
 * poc_select_rr_improved - Improved round-robin idle CPU selection
 * @base: poc_cpu_base (smallest CPU ID in this LLC)
 * @mask: idle bitmask (snapshot, caller guarantees non-zero)
 * @counter: per-CPU round-robin counter value
 *
 * Improved RR with two techniques:
 *   1. Case-split by total:
 *      total=1: direct ctz
 *      total=2: interleave by counter LSB (guarantees non-repeat),
 *               single CTZ via cmov-selected source mask
 *      total>=3: golden-ratio scramble + Lemire fastrange
 *   2. Golden-ratio scrambling (counter * 0x9E3779B9) mapped via
 *      Lemire fastrange for pseudo-random uniform distribution.
 *
 * poc_commit_selection() already prevents burst wake-ups from
 * re-selecting the same CPU by marking it busy at selection time,
 * so no previous-pick exclusion state is needed here.
 *
 * Returns: selected CPU number.
 */
static __always_inline int poc_select_rr_improved(
	int base, u64 mask, unsigned int counter)
{
	int total = hweight64(mask);

	if (total <= 2) {
		/*
		 * Pick the lower or upper set bit via counter LSB if total == 2.
		 * Select the mask first (cmov), then one CTZ — halves the
		 * cost on archs where CTZ64 is a SW fallback (De Bruijn).
		 */
		if ((total == 2) && (counter & 1))
			mask &= mask - 1;

		return base + POC_CTZ64(mask);
	}

	/* total >= 3: golden-ratio scramble + Lemire fastrange */
	{
		u32 scrambled = POC_SCRAMBLE(counter);
		int pick = POC_FASTRANGE(scrambled, total);

		return base + POC_PTSELECT(mask, pick);
	}
}

/*
 * poc_select_rr - Round-robin idle CPU selection from a single-word mask
 * @base: poc_cpu_base (smallest CPU ID in this LLC)
 * @mask: idle bitmask (snapshot)
 * @counter: per-CPU round-robin counter value
 *
 * Division-free perfect round-robin via FASTRANGE16 + PTSELECT.
 * Consecutive calls on the same CPU never repeat an idle CPU
 * until all candidates have been visited.
 * Caller must ensure at least one bit is set in mask.
 * Returns: selected CPU number.
 */
static __always_inline int poc_select_rr(int base, u64 mask, unsigned int counter)
{
	if (static_branch_likely(&sched_poc_rr_improved))
		return poc_select_rr_improved(base, mask, counter);

	/* Current strategy: poc_rr_step[] table (perfect RR), unchanged */
	{
		int total = hweight64(mask);
		u16 phase = (u16)(counter * (u32)poc_rr_step[total - 1]);
		int pick  = POC_FIXED_MOD16(phase, total);

		return POC_PTSELECT(mask, pick) + base;
	}
}

/*
 * poc_cluster_search - Search for an idle CPU within the target's L2 cluster
 * @base: poc_cpu_base (smallest CPU ID in this LLC)
 * @tgt_bit: target CPU's POC-relative bit position
 * @sd_share: per-LLC shared data containing cluster geometry
 * @mask: snapshot of idle bitmask (cores or cpus, caller decides)
 *
 * Uses pre-computed cluster mask for O(1) lookup via CTZ.
 * Returns: idle CPU number if found within cluster, -1 otherwise.
 */
static __always_inline int poc_cluster_search(int base, int tgt_bit,
	struct poc_domain *sd_share, u64 mask)
{
	u64 cls_idle = mask & sd_share->poc_cluster_mask[tgt_bit];

	if (!cls_idle)
		return -1;

	if (static_branch_likely(&sched_poc_rr_improved)) {
		/* Improved path: inc counter here so LV3 fallback sees fresh value */
		unsigned int counter = __this_cpu_inc_return(poc_rr_counter);

		return poc_select_rr_improved(base, cls_idle, counter);
	}

	/* Current strategy: ctz lowest-bit (no RR), unchanged */
	return base + POC_CTZ64(cls_idle);
}

#ifdef CONFIG_SCHED_SMT
/*
 * poc_smt_sibling_mask - Get SMT sibling bitmask for a given CPU
 * @bit: POC-relative bit position
 * @sd_share: per-LLC shared data
 *
 * Three-tier computation matching poc_idle_core_mask():
 *
 *   Tier 1 (consecutive): 3ULL << (bit & ~1) — shift only, zero loads.
 *
 *   Tier 2 (uniform stride-N): determine sibling via poc_smt_shift
 *   and poc_primary_mask.  Avoids poc_smt_mask[] array lookup.
 *
 *   Tier 3 (exotic): loads from pre-computed poc_smt_mask[] table.
 */
static __always_inline u64 poc_smt_sibling_mask(int bit,
	struct poc_domain *sd_share)
{
	if (static_branch_likely(&sched_poc_smt_consecutive))
		return 3ULL << (bit & ~1);

	if (static_branch_likely(&sched_poc_smt_uniform)) {
		u8 shift = sd_share->poc_smt_shift;
		int sib = (sd_share->poc_primary_mask & (1ULL << bit))
				? bit + shift : bit - shift;
		if (unlikely(sib < 0 || sib >= 64))
			return 1ULL << bit;
		return (1ULL << bit) | (1ULL << sib);
	}

	return sd_share->poc_smt_mask[bit];
}

/*
 * poc_find_idle_smt_sibling - Find an idle CPU among target and its SMT siblings
 * @base: poc_cpu_base (smallest CPU ID in this LLC)
 * @tgt_bit: target CPU's POC-relative bit position
 * @cpu_mask: snapshot of idle CPU bitmask
 * @smt_mask: pre-computed SMT sibling mask for target (includes self)
 *
 * Searches target itself and its SMT siblings for an idle CPU.
 * Target is checked first for cache locality.
 * Returns: idle CPU number if found, -1 otherwise
 */
static __always_inline int poc_find_idle_smt_sibling(
	int base, int tgt_bit, u64 cpu_mask, u64 smt_mask)
{
	/* Check target first for cache locality */
	if (POC_IDLE_CPU(tgt_bit))
		return base + tgt_bit;

	u64 idle_sibs = cpu_mask & smt_mask;

	if (idle_sibs)
		return base + POC_CTZ64(idle_sibs);

	return -1;
}
/*
 * poc_try_idle_smt - Find an idle CPU among a CPU and its SMT siblings
 * @base: poc_cpu_base (smallest CPU ID in this LLC)
 * @cpu: the CPU to check (and its SMT siblings)
 * @cpu_mask: snapshot of idle CPU bitmask
 * @sd_share: per-LLC shared data
 *
 * Checks if the given CPU or any of its SMT siblings is idle.
 * Caller is responsible for poc_count() and poc_commit_selection().
 * Returns: idle CPU number if found, -1 otherwise
 */
static __always_inline int poc_try_idle_smt(int base, int cpu,
	u64 cpu_mask, struct poc_domain *sd_share)
{
	int bit = cpu - base;

	if (sd_share->poc_llc_members & (1ULL << bit)) {
		int smt_cpu = poc_find_idle_smt_sibling(base, bit,
			cpu_mask, poc_smt_sibling_mask(bit, sd_share));
		if (POC_CPU_VALID(smt_cpu))
			return smt_cpu;
	}
	return -1;
}

#endif /* CONFIG_SCHED_SMT */

/*
 * poc_commit_selection - Atomically clear selected CPU from idle bitmap
 * @cpu: the CPU number selected by POC
 * @sd_share: per-LLC shared data
 *
 * Marks the selected CPU as taken in the shared state at selection
 * time to close the race window where multiple waker CPUs read the
 * same stale bitmap and select the same idle CPU.  The do_idle()
 * exit path performs an idempotent clear as a safety net for
 * non-POC wakeups; the local busy bit gates that path so the atomic
 * fires at most once per selection.
 */
static __always_inline void poc_commit_selection(int cpu,
	struct poc_domain *sd_share)
{
	if (READ_ONCE(cpu_rq(cpu)->nr_running) <= 2) {
		int bit = cpu - sd_share->poc_cpu_base;

		/* lazy commit: mark the selected CPU busy in the busy mask */
		atomic64_or(1ULL << bit, &sd_share->poc_busy_mask);
		/*
		 * The commit is newer than any pending idle transition of
		 * this CPU: consume it, or the next poc_aggregate() pulls the
		 * still-idle local bit and undoes the commit before the wakee
		 * gets to run, letting the rest of the burst stack on it.
		 */
		if (atomic64_read(&sd_share->poc_pending) & (1ULL << bit))
			atomic64_andnot(1ULL << bit, &sd_share->poc_pending);
	}
}

/*
 * poc_commit_cpu - Commit a CPU picked outside select_idle_cpu_poc()
 * @cpu: CPU that select_idle_sibling() is about to return
 *
 * The early-select returns in select_idle_sibling() place a wakee on an
 * idle core found by is_idle_core() without going through POC.  Until
 * that CPU leaves its idle loop it still reads as idle here, so the
 * next wakee of the same burst can be sent to the same CPU and queue
 * behind the first one.  Commit it the same way a POC pick is committed.
 */
void poc_commit_cpu(int cpu)
{
	struct poc_domain *sd_share;

	sd_share = poc_cpu_domain(cpu);
	if (sd_share && sd_share->poc_fast_eligible &&
	    (unsigned int)(cpu - sd_share->poc_cpu_base) < 64)
		poc_commit_selection(cpu, sd_share);
}

/*
 * POC_IDLE_CORE  - Test whether a CPU's core is fully idle.
 * POC_IDLE_SMT   - Find an idle CPU among @cpu and its SMT siblings.
 *
 * POC_RETURN     - Record hit counter, clear bitmap, return selected CPU.
 * POC_RETURN_IF  - Same, but only if @cpu >= 0 (used after POC_IDLE_SMT).
 *
 * These assume core_mask, base, sd_share are in scope
 * (only used inside select_idle_cpu_poc).
 */
#define POC_IDLE_CORE(bit)	(core_mask & poc_smt_sibling_mask((bit), sd_share))
#define POC_IDLE_SMT(cpu)	poc_try_idle_smt(base, (cpu), cpu_mask, sd_share)

#define POC_RETURN(cpu, level) do { \
	poc_count(level); \
	return cpu; \
} while (0)

#define POC_RETURN_IF(cpu, level) do { \
	if ((cpu) >= 0) \
		POC_RETURN(cpu, level); \
} while (0)

/**************************************************************
 * Fast path dispatcher:
 */

/*
 * select_idle_cpu_poc - Fast idle CPU selector (atomic64 bitmap path)
 * @target: CPU chosen by wake_affine (Level 1 preferred CPU;
 *          search origin for L2/L3/L5/L6)
 * @prev: task's previous CPU (Level 4 cache locality preference)
 * @recent: task's recent_used_cpu (-1 if none; pre-filtered by caller)
 * @sd_share: per-LLC shared data (caller provides; never NULL)
 * @allowed: task's cpumask (p->cpus_ptr) for affinity filtering
 *
 * Two operating modes (sysctl kernel.sched_poc_smt_fallback):
 *
 *   smt_fallback=0 (default): POC handles all idle CPU
 *   selection itself, including SMT siblings.  Prioritizes
 *   prev's SMT sibling for cache locality.  With greedy_search=0,
 *   uses CFS's nr_idle_scan (SIS_UTIL) to gate Level 5/6 under
 *   overload.
 *
 *   smt_fallback=1: Bails out to CFS when has_idle_cores is
 *   false.  CFS handles SMT sibling selection via
 *   select_idle_smt(prev) and nr_idle_scan-limited
 *   select_idle_cpu().
 *
 * Selection levels (Level 1r, recent's idle core, and Level 1t, target's
 * idle core, are taken in select_idle_sibling() before POC is entered):
 *
 *   Level 0w:  Waker-yield: the sync waker's own CPU, if wake_affine()
 *              chose it and the waker's learned honesty allows
 *              (checked first, before Level 0s)
 *   Level 0s:  Saturation check -- no idle CPUs → return -1
 *              (smt_fallback: also when has_idle_cores == false)
 *   Level 1s:  Target CPU idle in bitmap → return target (L1/TLB affinity;
 *              target_sticky=1, SMT only)
 *   Level 1p:  Prev's core is fully idle → return prev (prev != target)
 *   --- core_mask != 0: search idle-core bitmap ---
 *   Level 2:   Idle core in L2 cluster (CTZ)
 *   Level 3:   Idle core across LLC (RR PTSELECT)
 *   --- core_mask == 0: search idle-CPU bitmap ---
 *   Level 4p:  Prev's SMT sibling (cache locality)
 *   Level 4t:  Target's SMT sibling
 *   Level 4r:  Recent's SMT sibling (warm cache, always)
 *   [greedy_search=0: SIS_UTIL gate, nr_idle_scan == 0 → return -2]
 *   Level 5:   Idle CPU in L2 cluster (CTZ)
 *   Level 6:   Idle CPU across LLC (RR PTSELECT)
 *
 * Non-SMT: Level 1t → 1p → Level 2 → Level 3 (core = CPU).
 *
 * Returns: idle CPU number if found, -1 if not found (CFS may retry),
 *          -2 if SIS_UTIL overload with greedy_search=0 (caller
 *          should skip CFS)
 */

static __always_inline int select_idle_cpu_poc(int target, int prev,
				int recent,
				struct poc_domain *sd_share,
				struct task_struct *p,
	const struct cpumask *allowed)
{
	int base = sd_share->poc_cpu_base;
	/* lazy commit: refresh the shared busy mask from pending transitions */
	poc_aggregate(sd_share);
	int rct_bit = recent - base;
	int tgt_bit = target - base;
	int prv_bit = prev   - base;
#ifdef CONFIG_SCHED_SMT
	u64 core_mask __maybe_unused;
#endif
	u64 affinity;
	u64 cpu_mask;
	int level_offset = 0;

#ifdef CONFIG_SCHED_SMT
	/* SMT fallback: bail to CFS for SMT sibling selection */
	if (sched_smt_active() &&
			static_branch_unlikely(&sched_poc_smt_fallback) &&
			!READ_ONCE(sd_share->shared.has_idle_cores))
		return -1;
#endif

	prefetch(&sd_share->poc_busy_mask);
#ifdef CONFIG_SCHED_SMT
	if (sched_smt_active()) {
		if (!static_branch_likely(&sched_poc_smt_uniform)) {
			if (POC_CPU_IN_LLC(rct_bit))
				prefetch(&sd_share->poc_smt_mask[rct_bit]);
			prefetch(&sd_share->poc_smt_mask[tgt_bit]);
			if (POC_CPU_IN_LLC(prv_bit))
				prefetch(&sd_share->poc_smt_mask[prv_bit]);
		}
	}
#endif
	if (IS_ENABLED(CONFIG_SCHED_CLUSTER))
		prefetch(&sd_share->poc_cluster_mask[tgt_bit]);

	affinity = poc_allowed_mask(allowed, target, sd_share);
	cpu_mask = poc_idle_cpu_mask(affinity, sd_share);

	/* Level 0s: Saturation — no idle CPU */
	if (!cpu_mask)
		return -1;

#ifdef CONFIG_SCHED_SMT
	if (sched_smt_active()) {
		core_mask = poc_idle_core_mask(cpu_mask, sd_share);

		/* Level 1s: target CPU sticky — L1/TLB affinity shortcut */
		if (static_branch_unlikely(&sched_poc_target_sticky) && POC_IDLE_CPU(tgt_bit))
			POC_RETURN(target, POC_LV1S);

		if (core_mask) {
			/*
			 * Idle core path.  An idle recent or target core was
			 * already taken in select_idle_sibling() (Level 1r/1t).
			 */

			/* Level 1p: prev's core is idle (task's L1/L2 warm) */
			if (prev != target && POC_CPU_IN_LLC(prv_bit) && POC_IDLE_CORE(prv_bit))
				POC_RETURN(prev, POC_LV1P);

			cpu_mask = core_mask;
		} else {
			int cpu;

			/*
			 * No-idle-core path: P → T → R order.
			 * Prioritize task's own cache (prev, recent) over
			 * waker locality (target and its sibling).  A sync
			 * waker's own CPU is handled by waker-yield above,
			 * gated on its learned honesty: a raw WF_SYNC is no
			 * reason to prefer target here.
			 */

			/* Level 4p: prev's SMT sibling (cache locality) */
			if (prev != target && POC_CPU_IN_LLC(prv_bit)) {
				cpu = POC_IDLE_SMT(prev);
				POC_RETURN_IF(cpu, POC_LV4P);
			}

			/* Level 4t: target's SMT sibling */
			cpu = POC_IDLE_SMT(target);
			POC_RETURN_IF(cpu, POC_LV4T);

			/* Level 4r: recent's SMT sibling (warm cache) */
			if (POC_CPU_IN_LLC(rct_bit)) {
				cpu = POC_IDLE_SMT(recent);
				POC_RETURN_IF(cpu, POC_LV4R);
			}

			/* SIS_UTIL overload gate for Level 5/6 (greedy_search=0) */
			if (!static_branch_likely(&sched_poc_greedy_search) &&
			    sched_feat(SIS_UTIL) && !READ_ONCE(sd_share->shared.nr_idle_scan))
				return -2;

			level_offset = POC_SMT_LEVEL_OFFSET;
		}
	} else
#endif
	{
		/* Level 1t: target CPU is idle → return (non-SMT) */
		if (static_branch_unlikely(&sched_poc_target_sticky) && POC_IDLE_CPU(tgt_bit))
			POC_RETURN(target, POC_LV1S);
		/* Level 1p: prev CPU is idle (non-SMT) */
		if (prev != target && POC_CPU_IN_LLC(prv_bit) && POC_IDLE_CPU(prv_bit))
			POC_RETURN(prev, POC_LV1P);
		if (POC_IDLE_CPU(tgt_bit))
			POC_RETURN(target, POC_LV1T);
		if (POC_CPU_IN_LLC(rct_bit) && POC_IDLE_CPU(rct_bit))
			POC_RETURN(recent, POC_LV1R);
	}

	if (static_branch_likely(&sched_poc_packed) &&
	    !(sd_share->poc_llc_members >> 32)) {
		/*
		 * Level 2+3 / 5+6: packed priority search (≤32 CPUs/LLC)
		 *
		 * Packs cluster candidates (high priority) into lower 32 bits
		 * and all LLC candidates (low priority) into upper 32 bits.
		 * A single TZCNT resolves the highest-priority idle CPU.
		 * Level discrimination: (raw >> 5) yields 0 (cluster) or 1 (LLC).
		 *
		 * rr_improved=ON: rotation amount via golden-ratio scramble.
		 * rr_improved=OFF: rotation amount is (counter & 31).
		 */
		unsigned int counter = __this_cpu_inc_return(poc_rr_counter);
		int rot;
		u32 cls = 0;
		u32 all;
		u64 packed;
		int raw, bit;

		if (static_branch_likely(&sched_poc_rr_improved))
			rot = (int)(POC_SCRAMBLE(counter) >> 27);
		else
			rot = counter & 31;

		if (IS_ENABLED(CONFIG_SCHED_CLUSTER) &&
				sd_share->poc_cluster_valid)
			cls = ror32((u32)(cpu_mask &
				sd_share->poc_cluster_mask[tgt_bit]), rot);

		all = ror32((u32)cpu_mask, rot);
		packed = (u64)cls | ((u64)all << 32);

		raw = POC_CTZ64(packed);
		bit = ((raw & 31) + rot) & 31;

		POC_RETURN(base + bit, POC_LV2 + (raw >> 5) + level_offset);
	} else {
		/* Level 2/5: idle core/cpu in target's L2 cluster */
		if (IS_ENABLED(CONFIG_SCHED_CLUSTER)
				&& sd_share->poc_cluster_valid) {
			int cpu = poc_cluster_search(
				base, tgt_bit, sd_share, cpu_mask);
			if (POC_CPU_VALID(cpu))
				POC_RETURN(cpu, POC_LV2 + level_offset);
		}

		/* Level 3/6: idle core/cpu across LLC via RR */
		{
			unsigned int counter = __this_cpu_inc_return(poc_rr_counter);
			int rr_cpu = poc_select_rr(base, cpu_mask, counter);

			POC_RETURN(rr_cpu, POC_LV3 + level_offset);
		}
	}
}

/**************************************************************
 * Topology setup:
 *
 * poc_sd_shared_init - Initialize POC fields in sched_domain_shared
 * @sd: the LLC-sharing sched_domain whose ->shared was just attached
 * @sd_id: first CPU of @sd's span (used as poc_cpu_base)
 *
 * Called right after sd->shared is attached to an SD_SHARE_LLC domain,
 * from sd_init() or build_sched_domains() depending on the kernel
 * version.  Computes per-LLC bit-base and pre-builds member/SMT/cluster
 * masks for O(1) lookup at wakeup time.
 */
void poc_sd_shared_init(struct sched_domain *sd, int sd_id)
{
	struct poc_domain *domain = poc_domain(sd->shared);
	struct cpumask *sd_span = sched_domain_span(sd);
	int range = cpumask_last(sd_span) - sd_id + 1;

#ifdef CONFIG_X86
	/*
	 * One-time: the pull budget from the boot CPU's microarchitecture.
	 * Elsewhere the default is kept.
	 */
	{
		static bool poc_budget_init_done;

		if (!poc_budget_init_done) {
			poc_budget_init_done = true;
			poc_pull_budget = poc_pull_budget_x86();
		}
	}
#endif /* CONFIG_X86 */

	domain->poc_cpu_base = sd_id;
	domain->poc_affinity_shift = sd_id & 63;

	if (range <= 64) {
		domain->poc_fast_eligible = true;
		/*
		 * Disable aligned optimization if this LLC's base CPU
		 * is not 64-aligned (e.g., Threadripper CCDs).
		 */
		if (sd_id & 63)
			static_branch_disable_cpuslocked(&sched_poc_aligned);
		/*
		 * Disable packed priority search if this LLC
		 * has more than 32 CPUs.
		 */
		if (range > 32)
			static_branch_disable_cpuslocked(&sched_poc_packed);
	} else {
		domain->poc_fast_eligible = false;
		static_branch_disable_cpuslocked(&sched_poc_packed);
	}

	/* Build LLC member bitmask for reader-side aggregation */
	{
		u64 members = 0;
		int cpu_iter;

		for_each_cpu(cpu_iter, sd_span) {
			int bit = cpu_iter - sd_id;

			if ((unsigned int)bit < 64) {
				members |= 1ULL << bit;
				/*
				 * Exact initial state from the idle_cpu() snapshot.  The
				 * lazy commit mode only converges from an exact start:
				 * an all-busy start plus the commit-skip check would
				 * publish nothing and pin the busy mask all-busy.
				 */
				cpu_rq(cpu_iter)->poc_busy_bit =
					idle_cpu(cpu_iter) ? 0ULL : (1ULL << bit);
			}
		}
		domain->poc_llc_members = members;
		{
			u64 busy = 0;
			u64 t = members;

			while (t) {
				int b = POC_CTZ64(t);

				busy |= cpu_rq(sd_id + b)->poc_busy_bit;
				t &= t - 1;
			}
			atomic64_set(&domain->poc_busy_mask, busy);
		}
		atomic64_set(&domain->poc_pending, 0);
	}

#ifdef CONFIG_SCHED_SMT
	/*
	 * Pre-compute SMT sibling masks for Level 4.
	 * Each entry contains a bitmask of SMT siblings (including self)
	 * for O(1) lookup via CTZ during wakeup.
	 */
	memset(domain->poc_smt_mask, 0,
	       sizeof(domain->poc_smt_mask));
	if (domain->poc_fast_eligible) {
		int cpu_iter;

		for_each_cpu(cpu_iter, sd_span) {
			int bit = cpu_iter - sd_id;
			int sibling;
			u64 mask = 0;

			for_each_cpu(sibling, cpu_smt_mask(cpu_iter)) {
				int sib_bit;

				sib_bit = sibling - sd_id;
				if (sib_bit >= 0 && sib_bit < 64)
					mask |= 1ULL << sib_bit;
			}
			if (bit >= 0 && bit < 64)
				domain->poc_smt_mask[bit] = mask;
		}
	}

	/*
	 * Detect SMT topology and classify for poc_idle_core_mask():
	 *
	 *   Tier 1 (consecutive): uniform 2-way SMT, siblings at
	 *     consecutive bit positions (e.g., 0,1 / 2,3).
	 *     Uses compile-time constants: shift=1, mask=0x5555...
	 *
	 *   Tier 2 (uniform stride-N): uniform 2-way SMT with
	 *     constant stride between siblings (e.g., Intel Xeon
	 *     stride-8: CPU 0,8 / 1,9 / ...).  Uses precomputed
	 *     poc_smt_shift and poc_primary_mask for read-time
	 *     derivation without write-path overhead.
	 *
	 *   Tier 3 (exotic): >2-way SMT, non-uniform topology,
	 *     or mixed SMT ways.  Falls back to read-time
	 *     derivation from the per-CPU SMT sibling masks.
	 *
	 * On pure non-SMT systems, the key values are irrelevant
	 * because sched_smt_active() gates all SMT paths.
	 */
	domain->poc_smt_shift = 1;
	domain->poc_primary_mask = 0;

	if (domain->poc_fast_eligible) {
		int cpu_iter;
		bool all_2way = true;
		bool all_consecutive = true;
		int uniform_stride = -1;
		u64 primary_mask = 0;

		for_each_cpu(cpu_iter, sd_span) {
			int bit = cpu_iter - sd_id;

			if (bit < 0 || bit >= 64)
				continue;
			u64 mask = domain->poc_smt_mask[bit];
			int ways = hweight64(mask);

			if (ways != 2) {
				all_2way = false;
				all_consecutive = false;
				break;
			}

			int lo = __ffs(mask);
			int hi = __fls(mask);
			int stride = hi - lo;

			/* Track primary (lowest-numbered sibling) */
			primary_mask |= 1ULL << lo;

			/* Check consecutive: 0b11 at even position */
			if ((lo & 1) || mask != (3ULL << lo))
				all_consecutive = false;

			/* Check uniform stride */
			if (uniform_stride < 0)
				uniform_stride = stride;
			else if (stride != uniform_stride)
				all_2way = false;
		}

		if (!all_consecutive)
			static_branch_disable_cpuslocked(
				&sched_poc_smt_consecutive);

		if (all_2way && uniform_stride > 0) {
			domain->poc_smt_shift = (u8)uniform_stride;
			domain->poc_primary_mask = primary_mask;
		} else {
			static_branch_disable_cpuslocked(
				&sched_poc_smt_consecutive);
			static_branch_disable_cpuslocked(
				&sched_poc_smt_uniform);
		}
	}
#endif /* CONFIG_SCHED_SMT */

	memset(domain->poc_cluster_mask, 0,
	       sizeof(domain->poc_cluster_mask));

	domain->poc_cluster_valid = false;

#ifdef CONFIG_SCHED_CLUSTER
	/*
	 * Detect cluster (L2-sharing) topology for Level 2/5
	 * cluster-local search in POC selector.
	 *
	 * Uses cpu_clustergroup_mask() which returns the L2
	 * cache sharing mask on x86.  Validates that all
	 * clusters are uniform (same size, power-of-2, and
	 * naturally aligned in POC bit space).
	 */
	if (domain->poc_fast_eligible) {
		const struct cpumask *cls_mask = cpu_clustergroup_mask(sd_id);
		int cls_size = cpumask_weight(cls_mask);
		int smt_size = cpumask_weight(cpu_smt_mask(sd_id));

		if (cls_size > smt_size && is_power_of_2(cls_size)) {
			bool valid = true;
			int cpu_iter;

			for_each_cpu(cpu_iter, sd_span) {
				const struct cpumask *m =
					cpu_clustergroup_mask(cpu_iter);
				int first = cpumask_first(m);
				int rel = first - sd_id;

				if (cpumask_weight(m) != cls_size ||
				    (rel & (cls_size - 1)) != 0) {
					valid = false;
					break;
				}
			}
			if (valid) {
				domain->poc_cluster_valid = true;

				/*
				 * Pre-compute cluster masks for O(1) lookup.
				 * Each entry contains a bitmask of cluster
				 * members (excluding self) for fast search.
				 */
				for_each_cpu(cpu_iter, sd_span) {
					const struct cpumask *m =
						cpu_clustergroup_mask(cpu_iter);
					int bit = cpu_iter - sd_id;
					int member;
					u64 cmask = 0;

					for_each_cpu(member, m) {
						int mbit;

						if (member == cpu_iter)
							continue;
						mbit = member - sd_id;
						if (mbit >= 0 && mbit < 64)
							cmask |= 1ULL << mbit;
					}
					if (bit >= 0 && bit < 64)
						domain->poc_cluster_mask[bit] = cmask;
				}
			}
		}
	}
#endif /* CONFIG_SCHED_CLUSTER */
}

/**************************************************************
 * Sysctl interface and initialization:
 */

#ifdef CONFIG_SYSCTL
/*
 * poc_resync_idle_state - Resync POC idle bitmaps after re-enable
 *
 * When POC is re-enabled after a period of being disabled,
 * the idle bitmaps may be stale.  Walk all online CPUs and push
 * the current idle state into the shared lazy commit state (busy mask +
 * per-CPU busy bits).
 *
 * Must be called AFTER static_branch_enable() so that concurrent
 * idle transitions are also updating the flags.
 * Caller must hold cpus_read_lock().
 */
static void poc_rebuild_all_llcs_busy(void)
{
	int cpu;

	for_each_online_cpu(cpu) {
		struct poc_domain *sd_share;
		int base;
		u64 members, busy = 0;

		guard(rcu)();
		sd_share = poc_cpu_domain(cpu);
		if (!sd_share || !sd_share->poc_fast_eligible)
			continue;
		base = sd_share->poc_cpu_base;
		members = sd_share->poc_llc_members;
		while (members) {
			int b = POC_CTZ64(members);
			int c = base + b;

			if (c < nr_cpu_ids && cpu_online(c) && poc_cpu_domain(c) == sd_share)
				busy |= READ_ONCE(cpu_rq(c)->poc_busy_bit);
			members &= members - 1;
		}
		atomic64_set(&sd_share->poc_busy_mask, busy);
		atomic64_set(&sd_share->poc_pending, 0);
	}
}

static void poc_resync_idle_state(void)
{
	int cpu;

	for_each_online_cpu(cpu) {
		struct rq *rq = cpu_rq(cpu);
		struct poc_domain *sd_share;

		guard(rcu)();
		sd_share = poc_cpu_domain(cpu);
		if (sd_share && sd_share->poc_fast_eligible) {
			int bit = cpu - sd_share->poc_cpu_base;

			if (bit >= 0 && bit < 64)
				WRITE_ONCE(rq->poc_busy_bit,
						idle_cpu(cpu) ? 0ULL : (1ULL << bit));
		}
	}
	poc_rebuild_all_llcs_busy();
}

/* Serialize the two knobs and refresh snapshots under the CPU hotplug lock. */
static void poc_reevaluate_active(void)
{
	bool steer = sched_poc_selector && sched_poc_busy_steer;
	int cpu;

	if (steer && !static_branch_likely(&poc_busy_steer_active)) {
		static_branch_enable_cpuslocked(&poc_busy_steer_active);
		for_each_online_cpu(cpu)
			poc_refresh_load(cpu);
	} else if (!steer) {
		static_branch_disable_cpuslocked(&poc_busy_steer_active);
	}
	if (sched_poc_selector && !static_branch_likely(&poc_selector_active)) {
		static_branch_enable_cpuslocked(&poc_selector_active);
		poc_resync_idle_state();
	} else if (!sched_poc_selector) {
		static_branch_disable_cpuslocked(&poc_selector_active);
	}
}

static int sched_poc_sysctl_handler(struct ctl_table *table, int write,
				    void *buffer, size_t *lenp, loff_t *ppos)
{
	bool *setting = table->data;
	unsigned int val = READ_ONCE(*setting);
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		static DEFINE_MUTEX(poc_ctl_lock);

		guard(mutex)(&poc_ctl_lock);
		cpus_read_lock();
		WRITE_ONCE(*setting, !!val);
		poc_reevaluate_active();
		cpus_read_unlock();
	}
	return ret;
}

static int sched_poc_smt_fallback_sysctl_handler(struct ctl_table *table,
					       int write, void *buffer,
					       size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_unlikely(&sched_poc_smt_fallback) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_smt_fallback);
		else
			static_branch_disable(&sched_poc_smt_fallback);
	}
	return ret;
}

static int sched_poc_rr_improved_sysctl_handler(struct ctl_table *table,
					     int write, void *buffer,
					     size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_likely(&sched_poc_rr_improved) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_rr_improved);
		else
			static_branch_disable(&sched_poc_rr_improved);
	}
	return ret;
}

static int sched_poc_target_sticky_sysctl_handler(struct ctl_table *table,
					       int write, void *buffer,
					       size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_unlikely(&sched_poc_target_sticky) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_target_sticky);
		else
			static_branch_disable(&sched_poc_target_sticky);
	}
	return ret;
}

static int sched_poc_greedy_search_handler(struct ctl_table *table,
					       int write, void *buffer,
					       size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_likely(&sched_poc_greedy_search) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_greedy_search);
		else
			static_branch_disable(&sched_poc_greedy_search);
	}
	return ret;
}

static int sched_poc_count_sysctl_handler(struct ctl_table *table,
					  int write, void *buffer,
					  size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_unlikely(&sched_poc_count_enabled) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_count_enabled);
		else
			static_branch_disable(&sched_poc_count_enabled);
	}
	return ret;
}

static int sched_poc_waker_yield_handler(struct ctl_table *table,
					 int write, void *buffer,
					 size_t *lenp, loff_t *ppos)
{
	unsigned int val = static_branch_likely(&sched_poc_waker_yield) ? 1 : 0;
	struct ctl_table tmp = {
		.data    = &val,
		.maxlen  = sizeof(val),
		.extra1  = SYSCTL_ZERO,
		.extra2  = SYSCTL_ONE,
	};
	int ret = proc_douintvec_minmax(&tmp, write, buffer, lenp, ppos);

	if (!ret && write) {
		if (val)
			static_branch_enable(&sched_poc_waker_yield);
		else
			static_branch_disable(&sched_poc_waker_yield);
	}
	return ret;
}


static const unsigned int poc_load_max = POC_LOAD_MAX;

static struct ctl_table sched_poc_sysctls[] = {
	{
		.procname	= "sched_poc_selector",
		.data		= &sched_poc_selector,
		.maxlen		= sizeof(sched_poc_selector),
		.mode		= 0644,
		.proc_handler	= sched_poc_sysctl_handler,
	},
	{
		.procname	= "sched_poc_busy_steer",
		.data		= &sched_poc_busy_steer,
		.maxlen		= sizeof(sched_poc_busy_steer),
		.mode		= 0644,
		.proc_handler	= sched_poc_sysctl_handler,
	},
	{
		.procname	= "sched_poc_busy_steer_margin",
		.data		= &sched_poc_busy_steer_margin,
		.maxlen		= sizeof(sched_poc_busy_steer_margin),
		.mode		= 0644,
		.proc_handler	= proc_douintvec_minmax,
		.extra1		= SYSCTL_ONE,
		.extra2		= (void *)&poc_load_max,
	},
	{
		.procname	= "sched_poc_smt_fallback",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_smt_fallback_sysctl_handler,
	},
	{
		.procname	= "sched_poc_rr_improved",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_rr_improved_sysctl_handler,
	},
	{
		.procname	= "sched_poc_target_sticky",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_target_sticky_sysctl_handler,
	},
	{
		.procname	= "sched_poc_greedy_search",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_greedy_search_handler,
	},
	{
		.procname	= "sched_poc_count",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_count_sysctl_handler,
	},
	{
		.procname	= "sched_poc_waker_yield",
		.data		= NULL,
		.maxlen		= sizeof(unsigned int),
		.mode		= 0644,
		.proc_handler	= sched_poc_waker_yield_handler,
	},
};

static int __init sched_poc_sysctl_init(void)
{
	pr_info("%s %s by %s [CTZ: %s, PTSelect: %s]\n",
		SCHED_POC_SELECTOR_PROGNAME, SCHED_POC_SELECTOR_VERSION,
		SCHED_POC_SELECTOR_AUTHOR, POC_CTZ64_NAME, POC_PTSELECT_NAME);

	register_sysctl_init("kernel", sched_poc_sysctls);
	return 0;
}
late_initcall(sched_poc_sysctl_init);

#endif /* CONFIG_SYSCTL */

/*
 * Initialize per-CPU RR counters with CPU ID offset.
 * Different starting values shift the FASTRANGE16 phase per CPU,
 * reducing cross-CPU collision probability when multiple CPUs
 * perform burst wakeups against the same idle bitmap snapshot.
 */
static int __init sched_poc_rr_init(void)
{
	int cpu;

	for_each_possible_cpu(cpu) {
		per_cpu(poc_rr_counter, cpu) = (u32)cpu;
		per_cpu(poc_steer_cursor, cpu) = (cpu + 1) & 63;
	}
	if (IS_ENABLED(CONFIG_ARM64) && !IS_ENABLED(CONFIG_SCHED_SMT) &&
	    nr_cpu_ids <= 64) {
		poc_uncached.poc_llc_members = cpumask_bits(cpu_possible_mask)[0];
		atomic64_set(&poc_uncached.poc_busy_mask, poc_uncached.poc_llc_members);
		smp_store_release(&poc_uncached.poc_fast_eligible, true);
	}
	return 0;
}
early_initcall(sched_poc_rr_init);

/**************************************************************
 * Status: sysfs interface (always available)
 *
 * Exported at /sys/kernel/poc_selector/status/ for runtime status queries.
 * Reports whether POC is actually active (combining all conditions).
 */

#ifdef CONFIG_SYSFS

/* Root kobject shared with debug section */
static struct kobject *kobj_poc_root;

static bool poc_check_all_llc_eligible(void)
{
	int cpu;

	for_each_online_cpu(cpu) {
		struct poc_domain *sd_share;

		scoped_guard(rcu) {
			sd_share = poc_cpu_domain(cpu);
			if (!sd_share || !sd_share->poc_fast_eligible)
				return false;
		}
	}
	return true;
}

static ssize_t active_show(struct kobject *kobj,
			   struct kobj_attribute *attr, char *buf)
{
	bool active = static_branch_likely(&poc_selector_active) &&
		      poc_check_all_llc_eligible();
	return sysfs_emit(buf, "%d\n", active ? 1 : 0);
}

static ssize_t symmetric_cpucap_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", sched_asym_cpucap_active() ? 0 : 1);
}

static ssize_t all_llc_eligible_show(struct kobject *kobj,
				     struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%d\n", poc_check_all_llc_eligible() ? 1 : 0);
}

static ssize_t version_show(struct kobject *kobj,
			    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%s\n", SCHED_POC_SELECTOR_VERSION);
}

static struct kobj_attribute poc_status_active_attr = __ATTR_RO(active);
static struct kobj_attribute poc_status_asym_attr = __ATTR_RO(symmetric_cpucap);
static struct kobj_attribute poc_status_eligible_attr = __ATTR_RO(all_llc_eligible);
static struct kobj_attribute poc_status_version_attr = __ATTR_RO(version);

static struct attribute *poc_status_attrs[] = {
	&poc_status_active_attr.attr,
	&poc_status_asym_attr.attr,
	&poc_status_eligible_attr.attr,
	&poc_status_version_attr.attr,
	NULL,
};

static const struct attribute_group poc_status_group = {
	.name = "status",
	.attrs = poc_status_attrs,
};

/* --- hw_accel: expose which hardware acceleration is in use --- */

#define DEFINE_POC_HW_ATTR(fname, namestr) \
static ssize_t poc_hw_##fname##_show(struct kobject *kobj, \
		struct kobj_attribute *attr, char *buf) \
{ \
	return sysfs_emit(buf, "%s\n", namestr); \
} \
static struct kobj_attribute poc_hw_attr_##fname = { \
	.attr = { .name = #fname, .mode = 0444 }, \
	.show = poc_hw_##fname##_show, \
}

DEFINE_POC_HW_ATTR(ctz, POC_CTZ64_NAME);
DEFINE_POC_HW_ATTR(ptselect, POC_PTSELECT_NAME);

/* popcnt: x86 uses runtime alternatives, detect via boot_cpu_has */
static ssize_t poc_hw_popcnt_show(struct kobject *kobj,
				  struct kobj_attribute *attr, char *buf)
{
#if defined(__x86_64__)
	return sysfs_emit(buf, "%s\n",
		boot_cpu_has(X86_FEATURE_POPCNT) ? "HW (POPCNT)" : "SW");
#elif defined(__aarch64__)
	return sysfs_emit(buf, "hweight64\n");
#elif defined(__riscv) && defined(__riscv_zbb)
	return sysfs_emit(buf, "HW (cpop)\n");
#else
	return sysfs_emit(buf, "SW\n");
#endif
}

static struct kobj_attribute poc_hw_attr_popcnt = {
	.attr = { .name = "popcnt", .mode = 0444 },
	.show = poc_hw_popcnt_show,
};

static struct attribute *poc_hw_attrs[] = {
	&poc_hw_attr_popcnt.attr,
	&poc_hw_attr_ctz.attr,
	&poc_hw_attr_ptselect.attr,
	NULL,
};

static const struct attribute_group poc_hw_group = {
	.name = "hw_accel",
	.attrs = poc_hw_attrs,
};

/* --- count: per-level hit counters (sysctl kernel.sched_poc_count) --- */

static unsigned long poc_sum_level(enum poc_level lvl)
{
	unsigned long sum = 0;
	int cpu;

	for_each_possible_cpu(cpu)
		sum += READ_ONCE(per_cpu(poc_debug_cnt[lvl], cpu));
	return sum;
}

#define DEFINE_POC_COUNT_ATTR(fname, level)				\
static ssize_t poc_count_##fname##_show(struct kobject *kobj,	\
		struct kobj_attribute *attr, char *buf)			\
{									\
	return sysfs_emit(buf, "%lu\n", poc_sum_level(level));		\
}									\
static struct kobj_attribute poc_count_##fname##_attr = {		\
	.attr = { .name = #fname, .mode = 0444 },			\
	.show = poc_count_##fname##_show,				\
}

DEFINE_POC_COUNT_ATTR(l0w, POC_LV0W);
DEFINE_POC_COUNT_ATTR(l1s, POC_LV1S);
DEFINE_POC_COUNT_ATTR(l1t, POC_LV1T);
DEFINE_POC_COUNT_ATTR(l1p, POC_LV1P);
DEFINE_POC_COUNT_ATTR(l1r, POC_LV1R);
DEFINE_POC_COUNT_ATTR(l2, POC_LV2);
DEFINE_POC_COUNT_ATTR(l3, POC_LV3);
DEFINE_POC_COUNT_ATTR(l4p, POC_LV4P);
DEFINE_POC_COUNT_ATTR(l4r, POC_LV4R);
DEFINE_POC_COUNT_ATTR(l4t, POC_LV4T);
DEFINE_POC_COUNT_ATTR(l5, POC_LV5);
DEFINE_POC_COUNT_ATTR(l6, POC_LV6);
DEFINE_POC_COUNT_ATTR(steer, POC_STEER);
DEFINE_POC_COUNT_ATTR(steer_publish, POC_STEER_PUB);
DEFINE_POC_COUNT_ATTR(fallback, POC_FALLBACK);

DEFINE_POC_COUNT_ATTR(hint, POC_HINT);
DEFINE_POC_COUNT_ATTR(placed, POC_PLACED);

static ssize_t poc_count_reset_store(struct kobject *kobj,
		struct kobj_attribute *attr,
		const char *buf, size_t count)
{
	int cpu, level;

	for_each_possible_cpu(cpu)
		for (level = 0; level < POC_NR_LEVELS; level++)
			WRITE_ONCE(per_cpu(poc_debug_cnt[level], cpu), 0);
	return count;
}

static struct kobj_attribute poc_count_reset_attr = {
	.attr = { .name = "reset", .mode = 0200 },
	.store = poc_count_reset_store,
};

static struct attribute *poc_count_attrs[] = {
	&poc_count_l0w_attr.attr,
	&poc_count_l1s_attr.attr,
	&poc_count_l1t_attr.attr,
	&poc_count_l1p_attr.attr,
	&poc_count_l1r_attr.attr,
	&poc_count_l2_attr.attr,
	&poc_count_l3_attr.attr,
	&poc_count_l4p_attr.attr,
	&poc_count_l4r_attr.attr,
	&poc_count_l4t_attr.attr,
	&poc_count_l5_attr.attr,
	&poc_count_l6_attr.attr,
	&poc_count_steer_attr.attr,
	&poc_count_steer_publish_attr.attr,
	&poc_count_fallback_attr.attr,
	&poc_count_hint_attr.attr,
	&poc_count_placed_attr.attr,
	&poc_count_reset_attr.attr,
	NULL,
};

static const struct attribute_group poc_count_group = {
	.name = "count",
	.attrs = poc_count_attrs,
};

static int __init sched_poc_status_init(void)
{
	int ret;

	kobj_poc_root = kobject_create_and_add("poc_selector", kernel_kobj);
	if (!kobj_poc_root)
		return -ENOMEM;

	ret = sysfs_create_group(kobj_poc_root, &poc_status_group);
	if (ret)
		goto err_status;

	ret = sysfs_create_group(kobj_poc_root, &poc_hw_group);
	if (ret)
		goto err_hw;

	ret = sysfs_create_group(kobj_poc_root, &poc_count_group);
	if (ret)
		goto err_selected;

	return 0;

err_selected:
	sysfs_remove_group(kobj_poc_root, &poc_hw_group);
err_hw:
	sysfs_remove_group(kobj_poc_root, &poc_status_group);
err_status:
	kobject_put(kobj_poc_root);
	kobj_poc_root = NULL;
	return ret;
}
late_initcall(sched_poc_status_init);

#endif /* CONFIG_SYSFS */

/**************************************************************
 * WF_SYNC honesty: wakeup-time hooks, called from fair.c:
 */

/*
 * current issues a WF_SYNC wake.  A pending one less than POC_SYNC_LIE_NS
 * ago can still be kept by sleeping soon: this wake joins it, and both
 * are resolved together by the earlier mark.  An older one is a lie
 * already, as current has not slept; this wake then starts a new mark.
 */
static inline void poc_sync_note_wake(void)
{
	struct poc_sync *ps = &current->poc_sync;
	u64 now = local_clock();

	if (ps->mark) {
		if (now - (ps->mark - 1) <= POC_SYNC_LIE_NS) {
			ps->joined = true;
			return;
		}
		poc_sync_resolve(current, now - (ps->mark - 1));
	}
	ps->mark = now + 1;
	ps->on_waker_cpu = false;
	ps->joined = false;
}

/*
 * May @p take the CPU of current, its sync waker?  Only if wake_affine()
 * pulled it there (@target) and nothing else is queued there.  Unlike
 * wake_affine_idle(), count delayed-dequeue entities: such a task is asleep
 * but comes back to this very CPU through ttwu_runnable() when woken, so a
 * hub pulled onto a partner's CPU must not be handed the first wakee of its
 * next burst there as well.  It must pay for both: once they share the
 * CPU, @p in turn sync-wakes current there, and a lie then serialises them
 * as surely as current's own.  A wakee that never issued a sync wake has
 * no say: how its other wakeups are handled is EEVDF's business.
 */
static inline u8 poc_sync_decide(struct task_struct *p, int prev, int target)
{
	int cpu = smp_processor_id();
	struct rq *rq = cpu_rq(cpu);

	if (!static_branch_likely(&sched_poc_waker_yield) ||
	    target != cpu ||
	    rq->nr_running > 1 ||
	    !cpus_share_cache(cpu, prev) ||
	    !cpumask_test_cpu(cpu, p->cpus_ptr) ||
	    !poc_sync_waker_trusted(current) ||
	    !poc_sync_wakee_trusted(p))
		return POC_SYNC_NO;
	return POC_SYNC_YES;
}

/*
 * Return a hint, never a binding placement. A topology replacement,
 * concurrent wakeup or hotplug may have invalidated the LLC snapshot.
 * Recheck current state and defer the busy commit until the caller
 * actually uses the candidate.
 */
static int poc_select_hint(struct task_struct *p, int prev, int target, int *steer)
{
	struct poc_domain *domain;
	int cpu, recent = READ_ONCE(p->recent_used_cpu);

	if (unlikely((unsigned int)target >= nr_cpu_ids))
		return -1;
	guard(rcu)();
	domain = poc_cpu_domain(target);
	if (!domain || !domain->poc_fast_eligible ||
	    !POC_CPU_IN_LLC(target - domain->poc_cpu_base))
		goto fallback;
	if ((unsigned int)recent >= nr_cpu_ids || !cpus_share_cache(recent, target))
		recent = -1;
	cpu = select_idle_cpu_poc(target, prev, recent, domain, p, p->cpus_ptr);
	/* Do not steer on an SMT overload veto or an invalidated idle hint. */
	if (cpu == -1 && steer && static_branch_likely(&poc_busy_steer_active)) {
		*steer = poc_busy_steer(p, target, domain);
		if (*steer >= 0)
			return -1;
	}
	if (cpu >= 0 && cpu < nr_cpu_ids && cpu_active(cpu) &&
	    domain == poc_cpu_domain(cpu) &&
	    cpumask_test_cpu(cpu, p->cpus_ptr) && available_idle_cpu(cpu)) {
		poc_count(POC_HINT);
		return cpu;
	}
fallback:
	poc_count(POC_FALLBACK);
	return -1;
}

int poc_idle_hint(struct task_struct *p, int prev, int target)
{
	/* HMBIRD claims an idle CPU and owns a separate set of queues. */
	return poc_select_hint(p, prev, target, NULL);
}

void poc_note_placed(int cpu, int hint)
{
	if (cpu < 0 || cpu != hint)
		return;
	guard(rcu)();
	poc_commit_cpu(cpu);
	poc_count(POC_PLACED);
}

static bool poc_sync_handoff(struct task_struct *p, int prev, int target, bool sync)
{
	if (!sync || !in_task() || current->sched_class != &fair_sched_class)
		return false;

	poc_sync_note_wake();
	__this_cpu_write(poc_sync_noted, p);
	if (poc_sync_decide(p, prev, target) == POC_SYNC_NO)
		return false;
	poc_count(POC_LV0W);
	return true;
}

/*
 * A sync wakee on its waker's CPU.  A trusted waker
 * (poc_sync_waker_trusted()) sleeps within POC_SYNC_LIE_NS of its own
 * CPU time or lies briefly.  If it may still have more sync wakes to
 * issue (poc_sync_waker_busy()), let the wakee wait for it to sleep
 * rather than cut off the rest of the burst for the wakee's whole
 * run.  Otherwise the wakee preempts: it answers before the waker
 * blocks, which spares the waker a sleep and a wakeup.  Every 16th
 * such wake (the explore counter wrapping) waits instead, so that the
 * waker is still seen doing what it would anyway.  A preempting
 * wakee's wake is not learned from, liar's or not: what the waker does
 * next is then not its own choice.  A wake that came through
 * ttwu_runnable() did not pass the selection hook: note it here.
 */
static bool poc_sync_wakee_waits(struct rq *rq, struct task_struct *curr,
				 struct task_struct *p, int wake_flags)
{
	struct poc_sync *ps = &curr->poc_sync;

	if (!(wake_flags & WF_SYNC) || curr != current || !in_task() ||
	    !static_branch_likely(&poc_selector_active))
		return false;
	if (__this_cpu_read(poc_sync_noted) != p)
		poc_sync_note_wake();
	__this_cpu_write(poc_sync_noted, NULL);
	if (static_branch_likely(&sched_poc_waker_yield) &&
	    poc_sync_waker_trusted(curr) &&
	    (poc_sync_waker_busy(curr) || !++ps->explore))
		return true;
	ps->on_waker_cpu = true;
	return false;
}

#endif /* CONFIG_SCHED_POC_SELECTOR */
