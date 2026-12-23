/*
 *  Burst-Oriented Response Enhancer (BORE) CPU Scheduler
 *  Copyright (C) 2021-2025 Masahito Suzuki <firelzrd@gmail.com>
 */
#include <linux/cpuset.h>
#include <linux/idr.h>
#include <linux/pid_namespace.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>
#include <linux/sched/task.h>
#include <linux/sched/bore.h>
#include "sched.h"

#ifdef CONFIG_SCHED_BORE
DEFINE_STATIC_KEY_TRUE(sched_bore_key);
u8   __read_mostly sched_bore                   = 1;
u8   __read_mostly sched_burst_inherit_type     = 2;
u8   __read_mostly sched_burst_protect_slice_lv = 1;
u8   __read_mostly sched_burst_smoothness       = 1;
u8   __read_mostly sched_burst_penalty_offset   = 24;
uint __read_mostly sched_burst_penalty_scale    = 1536;
uint __read_mostly sched_burst_cache_lifetime   = 75000000;

uint __read_mostly sched_credit_cap_us = 16000;

static int __maybe_unused maxval_6_bits  =   63;
static int __maybe_unused maxval_8_bits  =  255;
static int __maybe_unused maxval_12_bits = 4095;
static int __maybe_unused maxval_16_bits = 65535;
static int __maybe_unused maxval_1_million = 1000000;

#define MAX_BURST_PENALTY ((40U << 8) - 1)
#define BURST_CACHE_SAMPLE_LIMIT 63
#define BURST_CACHE_SCAN_LIMIT (BURST_CACHE_SAMPLE_LIMIT * 2)

#define BURST_CACHE_THREAD_LIMIT 126

static u32 bore_reciprocal_lut[BURST_CACHE_SAMPLE_LIMIT + 1];

#ifdef CONFIG_64BIT
#define BORE_PRIO_EXT 7
#else
#define BORE_PRIO_EXT 0
#endif
#define BORE_MAX_PRIO (NICE_WIDTH - 1 + BORE_PRIO_EXT)

static const u32 bore_ext_weight_fp[] = {
	12288, 9830, 7864, 6291, 5033, 4027, 3221,
};

static const u32 bore_ext_wmult[] = {
	357913941, 447410632, 559263290, 699101337,
	873841945, 1092139685, 1365428908,
};

static inline u32 prio_weight_fp(int prio)
{
	if (prio < NICE_WIDTH)
		return (u32)sched_prio_to_weight[prio] << 10;
	return bore_ext_weight_fp[prio - NICE_WIDTH];
}

static inline u32 prio_wmult(int prio)
{
	if (prio < NICE_WIDTH)
		return sched_prio_to_wmult[prio];
	return bore_ext_wmult[prio - NICE_WIDTH];
}

void bore_load_weight(int prio, struct load_weight *lw)
{
	lw->weight     = prio_weight_fp(prio) >> (20 - NICE_0_LOAD_SHIFT);
	lw->inv_weight = prio_wmult(prio);
}

DEFINE_STATIC_KEY_TRUE(sched_burst_inherit_key);
DEFINE_STATIC_KEY_TRUE(sched_burst_ancestor_key);
DEFINE_STATIC_KEY_TRUE (sched_burst_protect_slice_cond_key);
DEFINE_STATIC_KEY_FALSE(sched_burst_protect_slice_prefer_key);
DEFINE_STATIC_KEY_FALSE(sched_credit_key);

static inline u32 log2p1_u64_u32fp(u64 v, u8 fp)
{
	int clz, exponent;
	u32 mantissa;

	if (unlikely(!v)) return 0;
	clz = __builtin_clzll(v);
	exponent = 64 - clz;
	mantissa = (u32)((v << clz) << 1 >> (64 - fp));
	return exponent << fp | mantissa;
}

static inline u32 calc_burst_penalty(u64 burst_time)
{
	u32 greed = log2p1_u64_u32fp(burst_time, 8),
		tolerance = sched_burst_penalty_offset << 8;
	s32 diff = (s32)(greed - tolerance);
	u32 penalty = diff & ~(diff >> 31);
	u32 scaled_penalty = penalty * sched_burst_penalty_scale >> 10;
	s32 overflow = scaled_penalty - MAX_BURST_PENALTY;
	return scaled_penalty - (overflow & ~(overflow >> 31));
}

static inline u64 rescale_slice(u64 delta, u8 old_prio, u8 new_prio)
{
	u64 unscaled, rescaled;
	unscaled = mul_u64_u32_shr(delta, prio_weight_fp(old_prio), 20);
	rescaled = mul_u64_u32_shr(unscaled, prio_wmult(new_prio), 22);
	return rescaled;
}

static inline u32 binary_smooth(u32 new, u32 old)
{
	u32 is_growing = (new > old);
	u32 increment = (new - old) * is_growing;
	u32 shift = sched_burst_smoothness;
	u32 smoothed = old + ((increment + (1U << shift) - 1) >> shift);
	return (new & ~(-is_growing)) | (smoothed & (-is_growing));
}

static void reweight_task_by_prio(struct task_struct *p, int prio)
{
	struct sched_entity *se = &p->se;
	struct load_weight lw;

	if (task_has_idle_policy(p))
		return;
	bore_load_weight(prio, &lw);
	if (se->on_rq) {
		p->se.bore.stop_update = true;
		reweight_entity(cfs_rq_of(se), se, lw.weight);
		p->se.bore.stop_update = false;
	} else {
		se->load.weight = lw.weight;
	}
	se->load.inv_weight = lw.inv_weight;
}

u8 bore_prio(struct task_struct *p)
{
	int prio = p->static_prio - MAX_RT_PRIO;

	if (static_branch_likely(&sched_bore_key))
		prio += bore_score(p);
	return clamp(prio, 0, BORE_MAX_PRIO);
}

static void update_penalty(struct task_struct *p)
{
	struct bore_ctx *ctx = &p->se.bore;
	u16 penalty = (p->flags & PF_KTHREAD) ? 0 :
		max(ctx->curr_penalty, ctx->prev_penalty);
	u8 prev_prio, new_prio;

	/* Keep the fractional penalty for inheritance without reweighting. */
	if (likely(bore_score(p) == (penalty >> 8))) {
		WRITE_ONCE(ctx->penalty, penalty);
		return;
	}

	prev_prio = bore_prio(p);
	WRITE_ONCE(ctx->penalty, penalty);
	new_prio = bore_prio(p);
	if (new_prio != prev_prio)
		reweight_task_by_prio(p, new_prio);
}

void bore_run(struct task_struct *p, u64 delta_exec)
{
	struct bore_ctx *ctx = &p->se.bore;
	u32 curr_penalty;

	if (ctx->stop_update)
		return;

	ctx->burst_time += delta_exec;
	curr_penalty = ctx->curr_penalty = calc_burst_penalty(ctx->burst_time);

	if (curr_penalty <= ctx->prev_penalty)
		return;
	update_penalty(p);
}

static void restart_burst_bore(struct task_struct *p)
{
	struct bore_ctx *ctx = &p->se.bore;
	u32 new_penalty = binary_smooth(ctx->curr_penalty, ctx->prev_penalty);
	ctx->prev_penalty = new_penalty;
	ctx->curr_penalty = 0;
	ctx->burst_time = 0;
	update_penalty(p);
}

void bore_sleep(struct task_struct *p, u64 now)
{
	const unsigned int forced = TASK_UNINTERRUPTIBLE | TASK_RTLOCK_WAIT |
				    __TASK_STOPPED | __TASK_TRACED | TASK_FROZEN;

	/* 6.6 calls this only for DEQUEUE_SLEEP and has no delayed dequeue. */
	p->se.bore.credit_sleep = now;
	if (p->in_iowait ||
	    (!(READ_ONCE(p->__state) & forced) && !cgroup_task_frozen(p)))
		restart_burst_bore(p);
}

void bore_wake(struct task_struct *p)
{
	struct sched_entity *se = &p->se;
	u64 start = se->bore.credit_sleep;
	s64 slept;
	u64 credit;

	if (!start)
		return;
	se->bore.credit_sleep = 0;
	slept = rq_clock(task_rq(p)) - start;
	if (slept <= 0)
		return;
	credit = min_t(u64, slept, (u64)READ_ONCE(sched_credit_cap_us) * NSEC_PER_USEC);
	if (se->deadline > credit)
		se->deadline -= credit;
}

void bore_yield(struct task_struct *p)
{
	struct sched_entity *se = &p->se;
	s64 vscaled, vremain = se->deadline - se->vruntime;
	u8 old_prio = bore_prio(p);
	u8 new_prio;

	restart_burst_bore(p);
	new_prio = bore_prio(p);

	if (old_prio > new_prio) {
		vscaled = rescale_slice(abs(vremain), old_prio, new_prio);
		if (unlikely(vremain < 0))
			vscaled = -vscaled;
		se->deadline = se->vruntime + vscaled;
	}
}

static inline bool task_is_bore_eligible(struct task_struct *p)
{
	return p && READ_ONCE(p->sched_class) == &fair_sched_class &&
	       !READ_ONCE(p->exit_state);
}

#ifndef for_each_child_task
#define for_each_child_task(p, t) \
	list_for_each_entry_rcu(t, &(p)->children, sibling)
#endif

static bool has_more_children(struct task_struct *p, u32 limit)
{
	struct task_struct *thread = p, *child;
	u32 count = 0, threads = 0;

	do {
		for_each_child_task(thread, child) {
			if (rcu_access_pointer(child->real_parent) != thread)
				break;
			if (++count > limit)
				return true;
		}
		thread = next_thread(thread);
	} while (thread != p && ++threads < BURST_CACHE_THREAD_LIMIT);

	return false;
}

static inline bool burst_cache_expired(struct bore_bc *bc, u64 now)
{
	struct bore_bc bc_val = { .value = READ_ONCE(bc->value) };
	u64 timestamp = (u64)bc_val.timestamp << BORE_BC_TIMESTAMP_SHIFT;
	return now - timestamp > (u64)sched_burst_cache_lifetime;
}

static void update_burst_cache(struct bore_bc *bc,
		struct task_struct *p, u32 count, u32 total, u64 now) {
	u32 average = (count == 1) ? total :
		(u32)(((u64)total * bore_reciprocal_lut[count]) >> 32);

	struct bore_bc new_bc = {
		.penalty = max(average, READ_ONCE(p->se.bore.penalty)),
		.timestamp = now >> BORE_BC_TIMESTAMP_SHIFT
	};
	WRITE_ONCE(bc->value, new_bc.value);
}

static void update_subtree_cache(struct task_struct *p, bool use_leaves, u64 now)
{
	struct task_struct *leader = p->group_leader, *thread = p, *child;
	u32 count = 0, total = 0, scanned = 0, threads = 0;

	do {
		for_each_child_task(thread, child) {
			struct task_struct *sample = child;

			if (rcu_access_pointer(child->real_parent) != thread)
				break;
			if (count >= BURST_CACHE_SAMPLE_LIMIT ||
			    scanned++ >= BURST_CACHE_SCAN_LIMIT)
				goto done;
			while (use_leaves && scanned < BURST_CACHE_SCAN_LIMIT) {
				struct task_struct *next;

				next = list_first_or_null_rcu(&sample->children,
							      struct task_struct, sibling);
				if (!next || rcu_access_pointer(next->real_parent) != sample)
					break;
				sample = next;
				scanned++;
			}
			if (!task_is_bore_eligible(sample))
				continue;
			count++;
			total += READ_ONCE(sample->se.bore.penalty);
		}
		thread = next_thread(thread);
	} while (thread != p && ++threads < BURST_CACHE_THREAD_LIMIT);
done:
	update_burst_cache(&leader->se.bore_subtree, leader, count, total, now);
}

static u32 inherit_from_family(struct task_struct *p, u64 flags, u64 now)
{
	bool hub = static_branch_likely(&sched_burst_ancestor_key);
	struct bore_bc *bc, cached;
	u32 known = 0, depth = 0;

	if (flags & CLONE_PARENT) {
		p = rcu_dereference(p->real_parent);
		known = 1;
	}
	for (;;) {
		struct task_struct *next = rcu_dereference(p->real_parent);

		bc = &p->group_leader->se.bore_subtree;
		if (!burst_cache_expired(bc, now))
			break;
		if (!hub || next == p || depth++ >= BURST_CACHE_SCAN_LIMIT ||
		    has_more_children(p, known)) {
			update_subtree_cache(p, hub, now);
			break;
		}
		p = next;
		known = 1;
	}
	cached.value = READ_ONCE(bc->value);
	return cached.penalty;
}

static u32 inherit_from_thread_group(struct task_struct *p, u64 now)
{
	struct bore_bc bc_val;
	struct task_struct *leader = p->group_leader;
	struct bore_bc *bc = &leader->se.bore_group;

	if (burst_cache_expired(bc, now)) {
		struct task_struct *sibling;
		u32 count = 0, total = 0, scan_count = 0;

		for_each_thread(leader, sibling) {
			if (count >= BURST_CACHE_SAMPLE_LIMIT) break;
			if (scan_count++ >= BURST_CACHE_SCAN_LIMIT) break;

			if (!task_is_bore_eligible(sibling)) continue;
			count++;
			total += READ_ONCE(sibling->se.bore.penalty);
		}

		update_burst_cache(bc, leader, count, total, now);
	}

	bc_val.value = READ_ONCE(bc->value);
	return (u32)bc_val.penalty;
}

void bore_fork(struct task_struct *p, struct task_struct *parent,
	       u64 clone_flags, u64 now)
{
	struct bore_ctx *ctx = &p->se.bore;
	u32 inherited = 0;

	/* dup_task_struct() copied the parent's private caches as well. */
	p->se.bore_subtree.value = 0;
	p->se.bore_group.value = 0;
	if (!static_branch_likely(&sched_bore_key) || !task_is_bore_eligible(p)) {
		memset(ctx, 0, sizeof(*ctx));
		return;
	}

	rcu_read_lock();
	if (clone_flags & CLONE_THREAD)
		inherited = inherit_from_thread_group(parent, now);
	else if (static_branch_likely(&sched_burst_inherit_key))
		inherited = inherit_from_family(parent, clone_flags, now);
	rcu_read_unlock();

	ctx->prev_penalty = max_t(u32, ctx->prev_penalty, inherited);
	ctx->curr_penalty = 0;
	ctx->burst_time = 0;
	ctx->credit_sleep = 0;
	ctx->stop_update = false;
	ctx->futex_waiting = false;
	update_penalty(p);
}

void reset_task_bore(struct task_struct *p)
{
	memset(&p->se.bore, 0, sizeof(struct bore_ctx));
	p->se.bore_subtree.value = 0;
	p->se.bore_group.value = 0;
}

static void update_inherit_type(void)
{
	switch(sched_burst_inherit_type) {
	case 1:
		static_branch_enable(&sched_burst_inherit_key);
		static_branch_disable(&sched_burst_ancestor_key);
		break;
	case 2:
		static_branch_enable(&sched_burst_inherit_key);
		static_branch_enable(&sched_burst_ancestor_key);
		break;
	default:
		static_branch_disable(&sched_burst_inherit_key);
		break;
	}
}

void __init bore_init(void)
{
	printk(KERN_INFO "%s %s by %s\n",
		SCHED_BORE_PROGNAME, SCHED_BORE_VERSION, SCHED_BORE_AUTHOR);

	bore_reciprocal_lut[0] = 0;
	for (int i = 1; i <= BURST_CACHE_SAMPLE_LIMIT; i++)
		bore_reciprocal_lut[i] = (u32)div64_u64(0xffffffffULL + i, i);

	reset_task_bore(&init_task);
	update_inherit_type();

	if (sched_credit_cap_us)
		static_branch_enable(&sched_credit_key);
}

static void readjust_all_task_weights(void)
{
	struct task_struct *group, *task;
	struct rq *rq;
	struct rq_flags rf;

	rcu_read_lock();
	for_each_process_thread(group, task) {
		rq = task_rq_lock(task, &rf);
		if (task_is_bore_eligible(task)) {
			update_rq_clock(rq);
			reweight_task_by_prio(task, bore_prio(task));
		}
		task_rq_unlock(rq, task, &rf);
	}
	rcu_read_unlock();
}

int sched_bore_update_handler(struct ctl_table *table,
		int write, void *buffer, size_t *lenp, loff_t *ppos) {
	static DEFINE_MUTEX(bore_update_lock);
	int ret;

	if (!write)
		return proc_dou8vec_minmax(table, write, buffer, lenp, ppos);

	guard(mutex)(&bore_update_lock);
	ret = proc_dou8vec_minmax(table, write, buffer, lenp, ppos);
	if (ret || !!sched_bore == static_key_enabled(&sched_bore_key))
		return ret;

	if (sched_bore)
		static_branch_enable(&sched_bore_key);
	else
		static_branch_disable(&sched_bore_key);

	readjust_all_task_weights();

	return 0;
}

int sched_burst_inherit_type_update_handler(struct ctl_table *table,
		int write, void *buffer, size_t *lenp, loff_t *ppos) {
	int ret = proc_dou8vec_minmax(table, write, buffer, lenp, ppos);
	if (ret || !write)
		return ret;

	update_inherit_type();

	return 0;
}

int sched_burst_protect_slice_lv_update_handler(struct ctl_table *table,
		int write, void *buffer, size_t *lenp, loff_t *ppos) {
	int ret = proc_dou8vec_minmax(table, write, buffer, lenp, ppos);
	if (ret || !write)
		return ret;

	if (sched_burst_protect_slice_lv == 1 ||
	    sched_burst_protect_slice_lv == 2)
		static_branch_enable(&sched_burst_protect_slice_cond_key);
	else
		static_branch_disable(&sched_burst_protect_slice_cond_key);

	if (sched_burst_protect_slice_lv >= 2)
		static_branch_enable(&sched_burst_protect_slice_prefer_key);
	else
		static_branch_disable(&sched_burst_protect_slice_prefer_key);

	return 0;
}

int sched_credit_cap_us_update_handler(struct ctl_table *table,
		int write, void *buffer, size_t *lenp, loff_t *ppos) {
	int ret = proc_douintvec_minmax(table, write, buffer, lenp, ppos);
	if (ret || !write)
		return ret;

	if (sched_credit_cap_us)
		static_branch_enable(&sched_credit_key);
	else
		static_branch_disable(&sched_credit_key);

	return 0;
}

#ifdef CONFIG_SYSCTL
static struct ctl_table sched_bore_sysctls[] = {
	{
		.procname	= "sched_bore",
		.data		= &sched_bore,
		.maxlen		= sizeof(u8),
		.mode		= 0644,
		.proc_handler = sched_bore_update_handler,
		.extra1		= SYSCTL_ZERO,
		.extra2		= SYSCTL_ONE,
	},
	{
		.procname	= "sched_burst_inherit_type",
		.data		= &sched_burst_inherit_type,
		.maxlen		= sizeof(u8),
		.mode		= 0644,
		.proc_handler = sched_burst_inherit_type_update_handler,
		.extra1		= SYSCTL_ZERO,
		.extra2		= SYSCTL_TWO,
	},
	{
		.procname	= "sched_burst_smoothness",
		.data		= &sched_burst_smoothness,
		.maxlen		= sizeof(u8),
		.mode		= 0644,
		.proc_handler = proc_dou8vec_minmax,
		.extra1		= SYSCTL_ZERO,
		.extra2		= SYSCTL_THREE,
	},
	{
		.procname	= "sched_burst_penalty_offset",
		.data		= &sched_burst_penalty_offset,
		.maxlen		= sizeof(u8),
		.mode		= 0644,
		.proc_handler = proc_dou8vec_minmax,
		.extra1		= SYSCTL_ZERO,
		.extra2		= &maxval_6_bits,
	},
	{
		.procname	= "sched_burst_penalty_scale",
		.data		= &sched_burst_penalty_scale,
		.maxlen		= sizeof(uint),
		.mode		= 0644,
		.proc_handler = proc_douintvec_minmax,
		.extra1		= SYSCTL_ZERO,
		.extra2		= &maxval_12_bits,
	},
	{
		.procname	= "sched_burst_cache_lifetime",
		.data		= &sched_burst_cache_lifetime,
		.maxlen		= sizeof(uint),
		.mode		= 0644,
		.proc_handler = proc_douintvec,
	},
	{
		.procname	= "sched_burst_protect_slice_lv",
		.data		= &sched_burst_protect_slice_lv,
		.maxlen		= sizeof(u8),
		.mode		= 0644,
		.proc_handler = sched_burst_protect_slice_lv_update_handler,
		.extra1		= SYSCTL_ZERO,
		.extra2		= SYSCTL_THREE,
	},
	{
		.procname	= "sched_credit_cap_us",
		.data		= &sched_credit_cap_us,
		.maxlen		= sizeof(uint),
		.mode		= 0644,
		.proc_handler = sched_credit_cap_us_update_handler,
		.extra1		= SYSCTL_ZERO,
		.extra2		= &maxval_1_million,
	},
};

static int __init sched_bore_sysctl_init(void)
{
	register_sysctl_init("kernel", sched_bore_sysctls);
	return 0;
}
late_initcall(sched_bore_sysctl_init);

#endif // CONFIG_SYSCTL
#ifdef CONFIG_PROC_FS
#define BORE_SEQ_NEAR		4
#define BORE_SEQ_FAR		16
#define BORE_SEQ_PID_AHEAD	8
#define BORE_SEQ_RING		32

struct bore_seq {
	unsigned int head, tail;
	int cursor;
	struct {
		struct pid *pid;
		int nr;
	} ring[BORE_SEQ_RING];
};

#ifdef CONFIG_X86_64
static __always_inline void bore_prefetch_l1(const void *addr)
{
	asm volatile("prefetcht0 %0" : : "m" (*(const char *)addr));
}

static __always_inline void bore_prefetch_l3(const void *addr)
{
	asm volatile("prefetcht2 %0" : : "m" (*(const char *)addr));
}
#else
static __always_inline void bore_prefetch_l1(const void *addr)
{
	__builtin_prefetch(addr, 0, 3);
}

static __always_inline void bore_prefetch_l3(const void *addr)
{
	__builtin_prefetch(addr, 0, 1);
}
#endif

static __always_inline void bore_prefetch(const void *addr, const bool l1)
{
	if (l1)
		bore_prefetch_l1(addr);
	else
		bore_prefetch_l3(addr);
}

static __always_inline void bore_seq_prefetch(struct pid *pid, const bool l1)
{
	struct hlist_node *first = rcu_dereference(hlist_first_rcu(&pid->tasks[PIDTYPE_PID]));
	struct task_struct *p;

	if (!first)
		return;
	p = hlist_entry(first, struct task_struct, pid_links[PIDTYPE_PID]);
	bore_prefetch(p, l1);
	bore_prefetch(&p->prio, l1);
	bore_prefetch(&p->se.bore, l1);
	bore_prefetch(&p->policy, l1);
	bore_prefetch(&p->exit_state, l1);
	bore_prefetch(&p->pid_links[PIDTYPE_PID], l1);
	bore_prefetch(&p->thread_pid, l1);
	bore_prefetch(&p->comm, l1);
}

static struct task_struct *bore_seq_get(struct seq_file *m, loff_t *pos)
{
	struct pid_namespace *ns = proc_pid_ns(file_inode(m->file)->i_sb);
	struct bore_seq *b = m->private;

	for (;;) {
		struct task_struct *p;
		struct pid *pid;
		int nr;

		while (b->tail - b->head <= BORE_SEQ_FAR + BORE_SEQ_PID_AHEAD) {
			nr = b->cursor;
			pid = idr_get_next(&ns->idr, &nr);
			if (!pid)
				break;
			bore_prefetch_l3(pid);
			b->ring[b->tail % BORE_SEQ_RING].pid = pid;
			b->ring[b->tail % BORE_SEQ_RING].nr = nr;
			b->tail++;
			b->cursor = nr + 1;
		}
		if (b->head == b->tail)
			return NULL;
		if (b->head + BORE_SEQ_FAR < b->tail)
			bore_seq_prefetch(b->ring[(b->head + BORE_SEQ_FAR) %
						  BORE_SEQ_RING].pid, false);
		if (b->head + BORE_SEQ_NEAR < b->tail)
			bore_seq_prefetch(b->ring[(b->head + BORE_SEQ_NEAR) %
						  BORE_SEQ_RING].pid, true);

		pid = b->ring[b->head % BORE_SEQ_RING].pid;
		*pos = b->ring[b->head % BORE_SEQ_RING].nr;
		b->head++;
		p = pid_task(pid, PIDTYPE_PID);
		if (p && (fair_policy(READ_ONCE(p->policy)) ||
			  idle_policy(READ_ONCE(p->policy))))
			return p;
		++*pos;
	}
}

static void *bore_seq_start(struct seq_file *m, loff_t *pos)
	__acquires(RCU)
{
	struct bore_seq *b = m->private;

	rcu_read_lock();
	if (*pos > INT_MAX)
		return NULL;
	b->head = b->tail = 0;
	b->cursor = *pos;
	return *pos ? bore_seq_get(m, pos) : SEQ_START_TOKEN;
}

static void bore_seq_stop(struct seq_file *m, void *v)
	__releases(RCU)
{
	rcu_read_unlock();
}

static void *bore_seq_next(struct seq_file *m, void *v, loff_t *pos)
{
	++*pos;
	return bore_seq_get(m, pos);
}

static int bore_seq_show(struct seq_file *m, void *v)
{
	struct pid_namespace *ns = proc_pid_ns(file_inode(m->file)->i_sb);
	struct task_struct *p = v;
	char comm[TASK_COMM_LEN];
	pid_t nr;

	if (v == SEQ_START_TOKEN) {
		seq_printf(m, "# bore %s enabled=%u offset=%u scale=%u smoothness=%u\n",
			SCHED_BORE_VERSION, sched_bore, sched_burst_penalty_offset,
			sched_burst_penalty_scale, sched_burst_smoothness);
		seq_puts(m, "pid cpu state policy nice score burst_ns prev comm\n");
		return 0;
	}

	nr = task_pid_nr_ns(p, ns);
	if (!nr)
		return SEQ_SKIP;

	get_task_comm(comm, p);
	seq_put_decimal_ll(m, "", nr);
	seq_put_decimal_ull(m, " ", task_cpu(p));
	seq_putc(m, ' ');
	seq_putc(m, task_state_to_char(p));
	seq_put_decimal_ull(m, " ", p->policy);
	seq_put_decimal_ll(m, " ", task_nice(p));
	seq_put_decimal_ull(m, " ", bore_score(p));
	seq_put_decimal_ull(m, " ", READ_ONCE(p->se.bore.burst_time));
	seq_put_decimal_ull(m, " ", READ_ONCE(p->se.bore.prev_penalty) >> 8);
	seq_putc(m, ' ');
	if (unlikely(strpbrk(comm, "\n\\")))
		seq_escape(m, comm, "\n\\");
	else
		seq_puts(m, comm);
	seq_putc(m, '\n');
	return 0;
}

static const struct seq_operations bore_seq_ops = {
	.start = bore_seq_start,
	.next  = bore_seq_next,
	.stop  = bore_seq_stop,
	.show  = bore_seq_show,
};

static int __init bore_proc_init(void)
{
	return proc_create_seq_private("bore", 0400, NULL, &bore_seq_ops,
			sizeof(struct bore_seq), NULL) ? 0 : -ENOMEM;
}
fs_initcall(bore_proc_init);
#endif /* CONFIG_PROC_FS */

#endif /* CONFIG_SCHED_BORE */
