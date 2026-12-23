// SPDX-License-Identifier: GPL-2.0-only
/*
 * HMBIRD policy for the Android 6.6 sched_ext backport.
 *
 * The Oplus HMBIRD interface defines ten latency levels, a 1 ms base
 * slice and separate periodic and non-periodic service. Use SCX ownership,
 * task sidecars, queue migration and watchdog recovery on this kernel.
 * No vendor task or runqueue slots are allocated by this policy.
 */
#include <linux/moduleparam.h>
#include <linux/oplus_ux.h>
#include <linux/pid.h>
#include <linux/proc_fs.h>
#include <linux/sched/hmbird.h>
#include <linux/sched/thermal_apps.h>
#include <linux/seq_file.h>
#include <linux/uidgid.h>

#include "android_profiles.h"
#include "../oplus_ux/hmbird_hints.h"

#define HB_LEVELS	10
#define HB_TOP		2
#define HB_NORMAL	5
#define HB_BASE_ID	0x48420000ULL
#define HB_SLICE_NS	NSEC_PER_MSEC
#define HB_BURST_MAX	4
#define HB_HISTORY	5
#define HB_SWITCHES	5
#define HB_HEARTBEAT	(10 * HZ)

/* Queue aging targets at 120 Hz. */
static const u8 hb_latency_ms[HB_LEVELS] = { 0, 1, 2, 4, 6, 8, 16, 32, 64, 128 };

/* Match the four window-stat policies used by the Qualcomm governor. */
enum hb_load_policy {
	HB_RECENT,
	HB_MAX,
	HB_MAX_RECENT_AVG,
	HB_AVG,
};

enum hb_pressure {
	HB_CPU_LOAD,
	HB_PARTIAL_LOAD,
	HB_LITTLE_LOAD,
	HB_ISO_LOAD,
	HB_NR_LOADS,
};

struct hb_threshold {
	unsigned int low;
	unsigned int high;
};

static struct hb_threshold hb_thresholds[HB_NR_LOADS] = {
	[HB_CPU_LOAD] = { 40, 55 },
	[HB_PARTIAL_LOAD] = { 40, 55 },
	[HB_LITTLE_LOAD] = { 50, 65 },
	[HB_ISO_LOAD] = { 60, 75 },
};

struct hb_cpu {
	/* Single-CPU work cannot be pulled by any other dispatch CPU. */
	struct scx_dispatch_q *pinned[HB_LEVELS];
	u64 window_start;
	u64 busy;
	u64 last_update;
	unsigned long util;
	u64 frame_ns;
	unsigned int frame_util;
	unsigned int history[HB_HISTORY];
	u64 frames;
	unsigned int pressure;
	u64 selections;
	u64 vtime;
	unsigned int periodic;
	u64 queued[HB_LEVELS];
	u64 served[HB_LEVELS];
	u64 local;
	u64 wakeups;
	u64 top_wakeups;
	u64 next_top_wakeup;
	u64 rescue;
	u64 ticks;
};

static DEFINE_PER_CPU(struct hb_cpu, hb_cpus);
static struct scx_dispatch_q *hb_queues[HB_LEVELS];
static DEFINE_MUTEX(hb_control_lock);
static bool hb_boot __ro_after_init = IS_ENABLED(CONFIG_SCHED_HMBIRD_DEFAULT_ON);
core_param(hmbird_boot, hb_boot, bool, 0);

static struct pid __rcu *hb_game;
static struct file *hb_session;
static bool hb_power_mode;
static unsigned int hb_saved_partial;
static unsigned int hb_fps = 120;
static unsigned int hb_partial;
static unsigned int hb_tick = 1;
static unsigned int hb_gov = 1;
static unsigned int hb_track = 1;
static u64 hb_track_start;
static unsigned int hb_policy = HB_RECENT;
static unsigned int hb_prime_target = 100;
static unsigned int hb_misfit = 90;
static unsigned int hb_isolate;
static unsigned int hb_rescue;
static unsigned int hb_app_only;
static unsigned long hb_min_capacity;
static unsigned int hb_last_exit;
static unsigned int hb_debug;
static unsigned int hb_load_stats;
static unsigned int hb_tick_debug;
static unsigned int hb_gov_debug;
static unsigned int hb_save_gov;
struct hb_governor {
	char name[CPUFREQ_NAME_LEN];
};

static DEFINE_PER_CPU(struct hb_governor, hb_governors);

struct hb_switch {
	u64 time_ns;
	unsigned int kind;
	bool partial;
	bool timeout;
};

/* The SCX enable mutex serializes the bounded transition log. */
static struct hb_switch hb_switches[HB_SWITCHES];
static unsigned int hb_switch_idx;
static atomic_long_t hb_expires = ATOMIC_LONG_INIT(0);
static unsigned int hb_heartbeat;
static unsigned int hb_timeout;
static unsigned int hb_panel_rate;
static unsigned int hb_follow_panel = 1;

/* Display notifiers can run under DRM locks. Never take scheduler locks. */
void hmbird_panel_refresh(unsigned int hz)
{
	if (hz >= 30 && hz <= 240)
		WRITE_ONCE(hb_panel_rate, hz);
}
EXPORT_SYMBOL_GPL(hmbird_panel_refresh);

static unsigned int hb_current_fps(void)
{
	unsigned int panel = READ_ONCE(hb_panel_rate);

	return panel && READ_ONCE(hb_follow_panel) ? panel : READ_ONCE(hb_fps);
}

static u64 hb_window_ns(void)
{
	return div_u64(NSEC_PER_SEC, hb_current_fps());
}

/* The existing SCX watchdog owns the work item and drains it on exit. */
static bool hmbird_heartbeat_expired(void)
{
	unsigned long deadline = atomic_long_read(&hb_expires);

	if (!deadline || time_before(jiffies, deadline))
		return false;
	if (atomic_long_cmpxchg(&hb_expires, deadline, 0) != deadline)
		return false;
	WRITE_ONCE(hb_timeout, 1);
	return true;
}

static bool hb_game_task(struct task_struct *p)
{
	struct pid *game;
	bool match;

	rcu_read_lock();
	game = rcu_dereference(hb_game);
	match = game && task_tgid(p) == game;
	rcu_read_unlock();
	return match;
}

static int hb_level(struct task_struct *p, int pipeline)
{
	unsigned long roles;

	if (task_has_idle_policy(p))
		return 9;
	if (p->flags & PF_KTHREAD)
		return 6;
	roles = oplus_get_im_flag(p);
	if (hb_game_task(p))
		return p->pid == p->tgid || (roles & BIT(IM_FLAG_RENDER_THREAD)) ||
		       (pipeline && oplus_pipeline_level(pipeline) == 1) ? 1 : HB_TOP;

	/* Only system processes may be identified by their display roles. */
	if (uid_eq(task_uid(p), KUIDT_INIT(1000))) {
		if ((roles & (BIT(IM_FLAG_SURFACEFLINGER) | BIT(IM_FLAG_HWC))) ||
		    !strncmp(p->comm, "surfaceflinger", TASK_COMM_LEN))
			return 0;
		if (!pipeline && ((roles & BIT(IM_FLAG_RENDERENGINE)) ||
		    !strncmp(p->comm, "ndroid.systemui", TASK_COMM_LEN)))
			return 4;
	}
	if (unlikely(pipeline))
		return oplus_pipeline_level(pipeline);
	if (test_task_ux(p))
		return 3;
	switch (android_task_profile(p)) {
	case AP_TOP_APP:
		return HB_TOP;
	case AP_AUDIO_APP:
		return 3;
	case AP_FOREGROUND:
	case AP_CAMERA_DAEMON:
		return 5;
	case AP_SYSTEM_BACKGROUND:
		return 7;
	case AP_BACKGROUND:
	case AP_RESTRICTED:
		return 9;
	default:
		break;
	}
	if (p->policy == SCHED_EXT)
		return 4;
	if (p->static_prio < DEFAULT_PRIO)
		return 6;
	return p->static_prio > DEFAULT_PRIO ? 9 : 8;
}

/* The scheduler clock is monotonic across CPUs, including during pulls. */
static u64 hb_deadline(int level)
{
	return div_u64((u64)hb_latency_ms[level] * 120 * NSEC_PER_MSEC,
		       hb_current_fps());
}

static unsigned long hb_recent_util(struct hb_cpu *hc, u64 now, u64 window)
{
	u64 age = now - READ_ONCE(hc->last_update);

	if (age >= 4 * window || READ_ONCE(hc->frame_ns) != window ||
	    READ_ONCE(hc->last_update) < READ_ONCE(hb_track_start))
		return 0;
	return READ_ONCE(hc->util) >> div64_u64(age, window);
}

unsigned long hmbird_cpu_util(int cpu)
{
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);
	unsigned long util;
	unsigned int target;

	if (!scx_enabled() || !hmbird_active() || !READ_ONCE(hb_gov) ||
	    !READ_ONCE(hb_track))
		return 0;

	util = hb_recent_util(hc, ktime_get_ns(), hb_window_ns());
	target = READ_ONCE(hb_prime_target);
	/* The prime CPU may be renumbered. Use normalized capacity on Arm. */
	if (target < 100 && arch_scale_cpu_capacity(cpu) == SCHED_CAPACITY_SCALE &&
	    sched_asym_cpucap_active())
		util = min_t(unsigned long, util * 100 / target, SCHED_CAPACITY_SCALE);
	return util;
}
EXPORT_SYMBOL_GPL(hmbird_cpu_util);

/*
 * A 32-bit clock in 1024 ns units keeps the last accounting stamp and
 * scaled task demand in six bytes. Use modular subtraction across wraps.
 * A sleeping task loses its old demand after a complete frame.
 */
static void hb_enable_task(struct task_struct *p, struct scx_enable_args *args)
{
	oplus_ddl_stamp(p, 0);
	p->scx->hb_demand = min_t(unsigned long, p->se.avg.util_avg, SCHED_CAPACITY_SCALE);
	p->scx->hb_stamp = ktime_get_ns() >> 10;
	p->scx->hb_vtime = 0;
	p->scx->hb_weight = 0;
	p->scx->hb_yielded = false;
}

static unsigned long hb_task_demand(struct task_struct *p)
{
	u32 now = ktime_get_ns() >> 10;
	u32 age = now - p->scx->hb_stamp;
	u32 window = hb_window_ns() >> 10;

	if (age >= window)
		return 0;
	return p->scx->hb_demand * (window - age) / window;
}

static void hb_account_task(struct task_struct *p, u64 now, u64 delta,
			    u64 window, unsigned long capacity)
{
	u32 stamp = now >> 10;
	u32 elapsed = stamp - p->scx->hb_stamp;
	u32 period = window >> 10;
	u32 served = min_t(u64, delta >> 10, period);
	u32 retained = period - min(max(elapsed, served), period);

	p->scx->hb_demand = (p->scx->hb_demand * retained + served * capacity) / period;
	p->scx->hb_stamp = stamp;
}

/* One sample per completed frame. Empty frames count as zero load. */
static unsigned int hb_close_frame(struct hb_cpu *hc, unsigned long capacity,
				   u64 window, u64 busy)
{
	unsigned int sample, sum = 0, peak = 0;
	unsigned int policy = READ_ONCE(hb_policy);
	int i;

	sample = div64_u64(min(busy, window) * capacity, window);
	for (i = HB_HISTORY - 1; i > 0; i--)
		WRITE_ONCE(hc->history[i], hc->history[i - 1]);
	WRITE_ONCE(hc->history[0], sample);
	hc->frames++;
	if (policy == HB_RECENT)
		return sample;
	for (i = 0; i < HB_HISTORY; i++) {
		sum += hc->history[i];
		peak = max(peak, hc->history[i]);
	}
	if (policy == HB_MAX)
		return peak;
	if (policy == HB_AVG)
		return sum / HB_HISTORY;
	return max(sample, sum / HB_HISTORY);
}

/*
 * Record threshold crossings at frame boundaries and hold the state
 * between watermarks. Placement only reads these bits on idle CPUs.
 */
static void hb_update_pressure(struct hb_cpu *hc, unsigned long capacity)
{
	unsigned int bits = hc->pressure;
	unsigned int percent;
	int i;

	percent = hc->frame_util * 100 / max(capacity, 1UL);
	for (i = 0; i < HB_NR_LOADS; i++) {
		const struct hb_threshold *threshold = &hb_thresholds[i];

		if (percent >= READ_ONCE(threshold->high))
			bits |= BIT(i);
		else if (percent <= READ_ONCE(threshold->low))
			bits &= ~BIT(i);
	}
	WRITE_ONCE(hc->pressure, bits);
}

/*
 * A runnable group contributes its weight to its parent once per CPU,
 * independently of its number of runnable threads. Only the owner rq
 * updates this CPU's group loads. Charge elapsed time, not dispatches.
 */
static u32 hb_group_weight(struct task_group *tg)
{
#ifdef CONFIG_FAIR_GROUP_SCHED
	return scale_load_down(READ_ONCE(tg->shares));
#else
	return sched_weight_from_cgroup(READ_ONCE(tg->scx_weight));
#endif
}

/* Called with this CPU's rq locked, including for a live cpu.idle change. */
void hmbird_reweight_group(struct task_group *tg, int cpu)
{
	struct hb_group_cpu *group, *parent;
	u32 weight;

	if (!tg->parent || !tg->parent->parent)
		return;

	lockdep_assert_rq_held(cpu_rq(cpu));
	group = per_cpu_ptr(tg->hb_cpu, cpu);
	if (!group->load)
		return;
	parent = per_cpu_ptr(tg->parent->hb_cpu, cpu);
	weight = hb_group_weight(tg);
	parent->load = parent->load - group->weight + weight;
	group->weight = weight;
}

static void hb_runnable(struct task_struct *p, u64 flags)
{
	int cpu = task_cpu(p);
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);
	struct task_group *tg;
	u32 weight;

	weight = task_has_idle_policy(p) ? WEIGHT_IDLEPRIO :
		 sched_prio_to_weight[p->static_prio - MAX_RT_PRIO];
	p->scx->hb_weight = weight;
	for (tg = task_group(p); tg->parent; tg = tg->parent) {
		struct hb_group_cpu *group = per_cpu_ptr(tg->hb_cpu, cpu);

		group->load += weight;
		if (group->load != weight)
			break;
		weight = hb_group_weight(tg);
		group->weight = weight;
	}

	/* Don't bank service while asleep or carry debt to another CPU. */
	if (!p->scx->hb_vtime || (flags & (SCX_ENQ_WAKEUP | ENQUEUE_MIGRATED)))
		p->scx->hb_vtime = hc->vtime;
}

static void hb_quiescent(struct task_struct *p, u64 flags)
{
	int cpu = task_cpu(p);
	struct task_group *tg;
	u32 weight = p->scx->hb_weight;

	if (!weight)
		return;
	for (tg = task_group(p); tg->parent; tg = tg->parent) {
		struct hb_group_cpu *group = per_cpu_ptr(tg->hb_cpu, cpu);

		group->load -= weight;
		if (group->load)
			break;
		weight = group->weight;
	}
	p->scx->hb_weight = 0;
	if (!(flags & DEQUEUE_SAVE))
		p->scx->hb_vtime = 0;
}

static void hb_charge(struct rq *rq, u64 delta)
{
	struct task_struct *p = rq->curr;
	struct task_group *tg;
	u32 weight = p->scx->hb_weight;
	int cpu = cpu_of(rq);
	u64 charge;

	if (!weight)
		return;

	/* There is no competing ext task to pay back on an otherwise idle rq. */
	if (rq->scx->nr_running == 1) {
		p->scx->hb_vtime = per_cpu(hb_cpus, cpu).vtime;
		return;
	}

	/* Bound a single debit, including after an extended IRQ stall. */
	charge = min_t(u64, delta, NSEC_PER_SEC);
	if (weight != SCHED_FIXEDPOINT_SCALE)
		charge = div_u64(charge * SCHED_FIXEDPOINT_SCALE, weight);
	for (tg = task_group(p); tg->parent; tg = tg->parent) {
		struct hb_group_cpu *group = per_cpu_ptr(tg->hb_cpu, cpu);
		u32 shares = hb_group_weight(tg);

		if (group->load != shares)
			charge = min_t(u64, mul_u64_u64_div_u64(charge, group->load, shares),
				       NSEC_PER_SEC);
	}
	p->scx->hb_vtime += min_t(u64, charge, NSEC_PER_SEC);
}

/* Executed with the runqueue locked, without a separate polling timer. */
static void hmbird_account_runtime(struct rq *rq, u64 delta)
{
	int cpu = cpu_of(rq);
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);
	u64 now = ktime_get_ns();
	u64 window = hb_window_ns();
	u64 elapsed = now - hc->window_start;
	unsigned long capacity = arch_scale_cpu_capacity(cpu);
	unsigned long util;

	hb_charge(rq, delta);
	hb_account_task(rq->curr, now, delta, window, capacity);
	if (!READ_ONCE(hb_track) ||
	    (READ_ONCE(hb_app_only) && (rq->curr->flags & PF_KTHREAD)))
		return;

	/* Do not carry a 60 Hz history over to a 120 Hz panel, or vice versa. */
	if (hc->frame_ns != window || elapsed >= (HB_HISTORY + 1) * window ||
	    hc->last_update < READ_ONCE(hb_track_start)) {
		int i;

		WRITE_ONCE(hc->last_update, 0);
		WRITE_ONCE(hc->util, 0);
		WRITE_ONCE(hc->frame_ns, window);
		for (i = 0; i < HB_HISTORY; i++)
			WRITE_ONCE(hc->history[i], 0);
		hc->frame_util = 0;
		WRITE_ONCE(hc->pressure, 0);
		hc->busy = 0;
		elapsed = min(delta, window);
		hc->window_start = now - elapsed;
	}
	delta = min(delta, elapsed);
	if (elapsed >= window) {
		/* Split an execution interval across at most five boundaries. */
		do {
			u64 tail = elapsed - window;
			u64 in_frame = delta - min(delta, tail);

			hc->frame_util = hb_close_frame(hc, capacity, window,
						       hc->busy + in_frame);
			hc->window_start += window;
			hc->busy = 0;
			delta -= in_frame;
			elapsed = tail;
		} while (elapsed >= window);
		hb_update_pressure(hc, capacity);
	} else if (now - hc->last_update < HB_SLICE_NS) {
		hc->busy = min(hc->busy + delta, window);
		return;
	}
	hc->busy = min(hc->busy + delta, window);
	/* Respond to a burst before the next frame boundary. */
	util = div64_u64(hc->busy * capacity, window);
	util = max_t(unsigned long, util, hc->frame_util);
	WRITE_ONCE(hc->util, util);
	WRITE_ONCE(hc->last_update, now);
	if (READ_ONCE(hb_gov))
		cpufreq_update_util(rq, 0);
}

/*
 * A preference, never an eligibility test. Affinity, thermal pressure and
 * the WALT is_cpu_allowed hook continue to constrain the candidate set.
 * No CPUs are halted, removed from the system or reserved from RT work.
 */
static unsigned int hb_idle_penalty(int cpu, bool periodic, u64 now, u64 window)
{
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);
	unsigned long capacity = arch_scale_cpu_capacity(cpu);
	unsigned int pressure = 0;
	enum hb_pressure load;
	bool prime;

	if (READ_ONCE(hb_track) && hb_recent_util(hc, now, window))
		pressure = READ_ONCE(hc->pressure);
	if (READ_ONCE(hb_partial))
		load = capacity == hb_min_capacity ? HB_LITTLE_LOAD : HB_PARTIAL_LOAD;
	else
		load = HB_CPU_LOAD;

	prime = sched_asym_cpucap_active() && capacity == SCHED_CAPACITY_SCALE;
	if (!periodic && prime && READ_ONCE(hb_isolate) &&
	    (!READ_ONCE(hb_rescue) || (pressure & BIT(HB_ISO_LOAD))))
		return 2;
	return !!(pressure & BIT(load));
}

/*
 * Favor a fitting core in the lowest sufficient capacity class. For a
 * frame-critical task prefer a fast idle core, allowing thermal pressure
 * and a busy higher-priority class to change the effective ordering.
 */
static s32 hb_select_cpu(struct task_struct *p, s32 prev, u64 wake_flags)
{
	unsigned long need, best_cap = 0;
	unsigned int fit = READ_ONCE(hb_misfit);
	unsigned int best_penalty = UINT_MAX;
	u64 now, window;
	int cpu, best = -1, fallback = -1;
#ifdef CONFIG_SCHED_POC_SELECTOR
	int hint = -1;
#endif
	int level, pipeline, preferred;

	if (p->nr_cpus_allowed == 1 || is_migration_disabled(p))
		return prev;
	pipeline = oplus_pipeline_hint(p);
	preferred = oplus_pipeline_cpu(pipeline);
	level = hb_level(p, pipeline);
	need = max(hb_task_demand(p), uclamp_eff_value(p, UCLAMP_MIN));
	if (level <= HB_TOP)
		need = max_t(unsigned long, need, SCHED_CAPACITY_SCALE * 3 / 4);
	if (level < HB_NORMAL)
		need = max_t(unsigned long, need, SCHED_CAPACITY_SCALE / 2);
	need = min_t(unsigned long, need, uclamp_eff_value(p, UCLAMP_MAX));

#ifdef CONFIG_SCHED_POC_SELECTOR
	if (static_branch_likely(&poc_selector_active))
		hint = poc_idle_hint(p, prev, prev);
#endif
	now = ktime_get_ns();
	window = hb_window_ns();
	for_each_cpu_and(cpu, p->cpus_ptr, cpu_active_mask) {
		struct rq *rq = cpu_rq(cpu);
		unsigned long cap, used;
		unsigned int penalty;
		bool fits, best_fits;

		if (!hmbird_cpu_allowed(p, cpu))
			continue;
		if (fallback < 0 || cpu == prev)
			fallback = cpu;
		if (!cpumask_test_cpu(cpu, idle_masks.cpu) || !available_idle_cpu(cpu))
			continue;

		cap = max_t(unsigned long, arch_scale_cpu_capacity(cpu), 1);
		used = thermal_load_avg(rq) + cpu_util_rt(rq) + cpu_util_dl(rq) +
		       cpu_util_irq(rq);
		cap -= min(used, cap - 1);
		penalty = hb_idle_penalty(cpu, level < HB_NORMAL, now, window);
		fits = cap * fit >= need * 100;
		best_fits = best_cap * fit >= need * 100;
		if (best >= 0) {
			if (best_fits != fits) {
				if (!fits)
					continue;
			} else if (penalty != best_penalty && fits) {
				if (penalty > best_penalty)
					continue;
			} else if (fits && (cpu == preferred || best == preferred)) {
				/* A hint only wins between equally pressured, fitting CPUs. */
				if (best == preferred)
					continue;
			} else if (cap != best_cap) {
				if (fits ? cap > best_cap : cap < best_cap)
					continue;
#ifdef CONFIG_SCHED_POC_SELECTOR
			} else if (hint >= 0 && (cpu == hint || best == hint)) {
				/* Only break ties after fit, pressure, pipeline and capacity. */
				if (best == hint)
					continue;
#endif
			} else if (cpu != prev) {
				continue;
			}
		}
		best = cpu;
		best_cap = cap;
		best_penalty = penalty;
	}
#ifdef CONFIG_SCHED_THERMAL_APPS
	/* Keep explicit pipeline hints and non-periodic prime isolation. */
	if (static_branch_unlikely(&thermal_apps_enabled) && best >= 0 &&
	    best != preferred && !(wake_flags & (WF_EXEC | WF_CURRENT_CPU)) &&
	    (level < HB_NORMAL || !READ_ONCE(hb_isolate)))
		best = thermal_apps_pick_cpu(p, best, idle_masks.cpu);
#endif
	if (best >= 0 && test_and_clear_cpu_idle(best)) {
#ifdef CONFIG_SCHED_POC_SELECTOR
		poc_note_placed(best, hint);
#endif
		this_cpu_inc(hb_cpus.selections);
		p->scx->flags |= SCX_TASK_ENQ_LOCAL;
		return best;
	}
	return fallback >= 0 ? fallback : prev;
}

static bool hb_ready(struct hb_cpu *hc, int level)
{
	return READ_ONCE(hc->pinned[level]->nr) || READ_ONCE(hb_queues[level]->nr);
}

static void hb_enqueue(struct task_struct *p, u64 flags)
{
	struct rq *rq = task_rq(p);
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu_of(rq));
	struct scx_dispatch_q *dsq;
	int level = hb_level(p, oplus_pipeline_hint(p));
	u64 slice = HB_SLICE_NS;
	unsigned int ddl = p->policy == SCHED_IDLE ? 0 : oplus_ddl_ms(p);
	u64 expires = 0;

	/*
	 * Give light periodic clients one short turn after a real sleep.
	 * A fork, yield, idle placement or slice refill cannot earn it.
	 */
	if ((flags & SCX_ENQ_WAKEUP) && (p->scx->flags & SCX_TASK_DEQD_FOR_SLEEP) &&
	    !(flags & SCX_ENQ_LOCAL) && (level == HB_TOP || level == HB_NORMAL || level == 8) &&
	    p->policy == SCHED_NORMAL && p->static_prio <= DEFAULT_PRIO &&
	    hb_task_demand(p) < SCHED_CAPACITY_SCALE / 8) {
		if (level != HB_TOP) {
			hc->wakeups++;
			level = HB_NORMAL - 1;
		} else if (!ddl && !is_migration_disabled(p) &&
			   hc->served[HB_TOP] >= hc->next_top_wakeup &&
			   hb_ready(hc, HB_TOP)) {
			/*
			 * Android puts both frame producers and compute workers
			 * in top-app. Let one light wake lead that queue per
			 * two successful pulls by this CPU. Keep the same
			 * level, burst limit and eligibility checks.
			 */
			flags |= SCX_ENQ_HEAD;
			hc->top_wakeups++;
			hc->next_top_wakeup = hc->served[HB_TOP] + 2;
		}
	}

	/*
	 * A soft latency target can only tighten the default. Pick a queue
	 * with a matching or shorter wait so that an earlier FIFO entry
	 * with a long target cannot hide a time-sensitive task.
	 */
	if (unlikely(ddl)) {
		u64 budget = (u64)ddl * NSEC_PER_MSEC;
		unsigned int fps = hb_current_fps();

		while (level > 1 && hb_latency_ms[level] * 120 > ddl * fps)
			level--;
		expires = ktime_get_ns() + budget;
	}
	oplus_ddl_stamp(p, expires);
	if (level >= HB_NORMAL) {
		if (task_has_idle_policy(p) ||
		    (task_group(p)->parent && hb_group_weight(task_group(p)) == WEIGHT_IDLEPRIO))
			slice = HB_SLICE_NS / 4;
		else if (p->static_prio <= DEFAULT_PRIO)
			slice = 2 * HB_SLICE_NS;
	}
	hc->queued[level]++;
	/* Last runnable tasks must remain available on their own runqueue. */
	if ((flags & SCX_ENQ_LAST) || is_migration_disabled(p) ||
	    ((flags & SCX_ENQ_LOCAL) && !rq->scx->local_dsq.nr)) {
		hc->local++;
		scx_bpf_dispatch(p, SCX_DSQ_LOCAL, slice, flags);
		return;
	}

	/* Stamp a soft deadline for the queue aging check. */
	p->scx->hb_deadline = ktime_get_ns() + hb_deadline(level);
	if (expires && time_before64(expires, p->scx->hb_deadline))
		p->scx->hb_deadline = expires;
	dsq = p->nr_cpus_allowed == 1 ? hc->pinned[level] : hb_queues[level];
	if (flags & SCX_ENQ_HEAD) {
		p->scx->dsq_vtime = p->scx->hb_vtime;
		scx_bpf_dispatch(p, dsq->id, slice, flags);
	} else {
		scx_bpf_dispatch_vtime(p, dsq->id, slice, p->scx->hb_vtime, flags);
	}
	if ((flags & SCX_ENQ_WAKEUP) && rq->curr->sched_class == &ext_sched_class &&
	    ((level < HB_NORMAL && rq->curr->scx->slice > HB_SLICE_NS) ||
	     (!task_has_idle_policy(p) && task_has_idle_policy(rq->curr)))) {
		rq->curr->scx->slice = 0;
		resched_curr(rq);
	}
}

/*
 * Inspect at most two heads per active level. The DSQ lock protects
 * queued tasks, and the normal SCX consume path rechecks eligibility
 * and ownership after we drop it. Never retain a task pointer here.
 */
struct hb_pick {
	struct scx_dispatch_q *dsq;
	u64 vtime;
	u64 deadline;
	int level;
};

static void hb_peek(struct scx_dispatch_q *dsq, int level, u64 now, struct hb_pick *pick)
{
	struct sched_ext_entity *head;
	struct rb_node *node;

	raw_spin_lock(&dsq->lock);
	head = list_first_entry_or_null(&dsq->fifo, struct sched_ext_entity, dsq_node.fifo);
	if (!head || scx_defer_to_priq(head, now)) {
		node = rb_first_cached(&dsq->priq);
		if (node)
			head = container_of(node, struct sched_ext_entity, dsq_node.priq);
	}
	if (head) {
		pick->dsq = dsq;
		pick->vtime = head->dsq_vtime;
		pick->deadline = head->hb_deadline;
		pick->level = level;
	}
	raw_spin_unlock(&dsq->lock);
}

static bool hb_before(struct hb_pick *a, struct hb_pick *b, u64 now)
{
	bool late_a, late_b;

	if (b->level < 0)
		return true;
	late_a = time_before64(a->deadline, now);
	late_b = time_before64(b->deadline, now);
	if (late_a != late_b)
		return late_a;
	if (late_a)
		return time_before64(a->deadline, b->deadline);

	if (a->level < HB_NORMAL && a->level != b->level)
		return a->level < b->level;
	if (a->vtime != b->vtime)
		return time_before64(a->vtime, b->vtime);
	return time_before64(a->deadline, b->deadline);
}

/*
 * A fresh periodic wake can start promptly, but a CPU-bound periodic
 * worker must also pay for its CPU time. Bound the lead in virtual time,
 * leaving room for one 3 ms job and enforcing the burst limit.
 */
static bool hb_choose_regular(struct hb_cpu *hc, const struct hb_pick *periodic,
			      const struct hb_pick *regular, u64 now)
{
	if (periodic->level < 0)
		return true;
	if (regular->level < 0)
		return false;
	if (hc->periodic >= HB_BURST_MAX)
		return true;
	if (hc->periodic && time_before64(regular->deadline, now) &&
	    time_before64(regular->deadline, periodic->deadline))
		return true;

	return time_after64(periodic->vtime, regular->vtime + 3 * HB_SLICE_NS);
}

/*
 * An exhausted but runnable previous task isn't on a DSQ yet. Ignoring
 * it forces a switch even if the only other work is SCHED_IDLE.
 */
static void hb_dispatch(s32 cpu, struct task_struct *prev)
{
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);
	struct hb_pick queued[HB_LEVELS * 2];
	unsigned long ready = 0;
	struct hb_pick last = { .level = -1 };
	u64 now = ktime_get_ns();
	int level, i;

	for (level = 0; level < HB_LEVELS; level++) {
		struct scx_dispatch_q *dsq[2] = { hc->pinned[level], hb_queues[level] };
		int q;

		for (q = 0; q < 2; q++) {
			struct hb_pick *pick = &queued[2 * level + q];

			if (!READ_ONCE(dsq[q]->nr))
				continue;
			pick->dsq = NULL;
			hb_peek(dsq[q], level, now, pick);
			if (pick->dsq)
				ready |= BIT(2 * level + q);
		}
	}
	if (!ready)
		return;

	if (prev && (prev->scx->flags & SCX_TASK_QUEUED) && !prev->scx->hb_yielded &&
	    !is_migration_disabled(prev) && !scx_ops_disabling()) {
		last.level = hb_level(prev, oplus_pipeline_hint(prev));
		last.vtime = prev->scx->hb_vtime;
		last.deadline = now + hb_deadline(last.level);
	}

	while (ready) {
		struct hb_pick regular = { .level = -1 };
		struct hb_pick periodic = { .level = -1 };
		struct hb_pick *best;

		if (last.level >= HB_NORMAL)
			regular = last;
		else if (last.level >= 0)
			periodic = last;

		for_each_set_bit(i, &ready, ARRAY_SIZE(queued)) {
			struct hb_pick *pick = &queued[i];
			struct hb_pick *slot = pick->level < HB_NORMAL ? &periodic : &regular;

			if (hb_before(pick, slot, now))
				*slot = *pick;
		}

		best = hb_choose_regular(hc, &periodic, &regular, now) ? &regular : &periodic;

		if (best->dsq) {
			int index = 2 * best->level + (best->dsq == hb_queues[best->level]);

			if (!scx_bpf_consume(best->dsq->id)) {
				ready &= ~BIT(index);
				continue;
			}
			hc->served[best->level]++;
			if (time_before64(best->deadline, now))
				hc->rescue++;
		}
		if (best->level < HB_NORMAL)
			hc->periodic = min(hc->periodic + 1, HB_BURST_MAX);
		else
			hc->periodic = 0;
		return;
	}
}

static bool hb_yield(struct task_struct *from, struct task_struct *to)
{
	if (to)
		return false;
	from->scx->hb_yielded = true;
	from->scx->slice = 0;
	return true;
}

static void hb_running(struct task_struct *p)
{
#ifdef CONFIG_SCHED_HRTICK
	struct rq *rq = task_rq(p);
#endif
	struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, task_cpu(p));

	p->scx->hb_yielded = false;
	/*
	 * An aged, very low weight task can be well ahead of its peers.
	 * Do not carry its whole debit over to freshly waking tasks.
	 */
	if (time_after64(p->scx->hb_vtime, hc->vtime))
		hc->vtime += min_t(u64, p->scx->hb_vtime - hc->vtime, 4 * HB_SLICE_NS);
	oplus_ddl_running(p);
#ifdef CONFIG_SCHED_HRTICK

	/* One-shot expiry only when there is actual competition for this CPU. */
	if (READ_ONCE(hb_tick) && rq->nr_running > 1 && hrtick_enabled(rq) &&
	    p->scx->slice && p->scx->slice < TICK_NSEC) {
		hrtick_start(rq, p->scx->slice);
		per_cpu(hb_cpus, cpu_of(rq)).ticks++;
	}
#endif
}

static void hb_record_switch(unsigned int kind)
{
	struct hb_switch *entry = &hb_switches[hb_switch_idx];

	lockdep_assert_held(&scx_ops_enable_mutex);
	entry->kind = kind;
	entry->partial = READ_ONCE(hb_partial);
	entry->timeout = READ_ONCE(hb_timeout);
	entry->time_ns = ktime_get_ns();
	hb_switch_idx = (hb_switch_idx + 1) % HB_SWITCHES;
}

static s32 hb_init(void)
{
	int level, cpu;

	for (level = 0; level < HB_LEVELS; level++) {
		struct scx_dispatch_q *dsq;

		dsq = create_dsq(HB_BASE_ID + level, NUMA_NO_NODE);
		if (IS_ERR(dsq))
			return PTR_ERR(dsq);
		hb_queues[level] = dsq;
	}
	hb_min_capacity = ULONG_MAX;
	for_each_possible_cpu(cpu) {
		struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);

		hb_min_capacity = min_t(unsigned long, hb_min_capacity,
					arch_scale_cpu_capacity(cpu));
		memset(hc, 0, sizeof(*hc));
		for (level = 0; level < HB_LEVELS; level++) {
			u64 id = HB_BASE_ID + (cpu + 1) * HB_LEVELS + level;
			struct scx_dispatch_q *dsq = create_dsq(id, cpu_to_node(cpu));

			if (IS_ERR(dsq))
				return PTR_ERR(dsq);
			hc->pinned[level] = dsq;
		}
		hc->vtime = ktime_get_ns();
		hc->window_start = ktime_get_ns();
	}
	WRITE_ONCE(hb_timeout, 0);
	hb_record_switch(SCX_EXIT_NONE);
	if (!hb_partial)
		scx_bpf_switch_all();
	return 0;
}

static void hb_exit(struct scx_exit_info *info)
{
	hb_record_switch(info->kind);
	atomic_long_set(&hb_expires, 0);
	if (hb_power_mode) {
		WRITE_ONCE(hb_power_mode, false);
		WRITE_ONCE(hb_partial, hb_saved_partial);
	}
	if (hb_session) {
		struct pid *game;

		game = rcu_replace_pointer(hb_game, NULL, lockdep_is_held(&scx_ops_enable_mutex));
		hb_session = NULL;
		WRITE_ONCE(hb_partial, hb_saved_partial);
		game_opt_hmbird_session(NULL);
		synchronize_rcu();
		put_pid(game);
	}
	WRITE_ONCE(hb_last_exit, info->kind);
	memset(hb_queues, 0, sizeof(hb_queues));
}

static struct sched_ext_ops hmbird_ops = {
	.select_cpu = hb_select_cpu,
	.enqueue = hb_enqueue,
	.runnable = hb_runnable,
	.quiescent = hb_quiescent,
	.dispatch = hb_dispatch,
	.yield = hb_yield,
	.running = hb_running,
	.enable = hb_enable_task,
	.init = hb_init,
	.exit = hb_exit,
	.flags = SCX_OPS_ENQ_LAST | SCX_OPS_CGROUP_KNOB_WEIGHT,
	.timeout_ms = 5000,
	.name = "hmbird",
};

static int hb_set_game(unsigned int tgid)
{
	struct pid *next = NULL, *old;
	struct task_struct *task;

	guard(mutex)(&scx_ops_enable_mutex);
	if (hb_session || hb_power_mode)
		return -EBUSY;
	if (tgid) {
		next = find_get_pid(tgid);
		if (!next)
			return -ESRCH;
		task = get_pid_task(next, PIDTYPE_TGID);
		if (!task || (task->flags & PF_KTHREAD)) {
			if (task)
				put_task_struct(task);
			put_pid(next);
			return -EINVAL;
		}
		put_task_struct(task);
	}
	old = rcu_replace_pointer(hb_game, next, lockdep_is_held(&hb_control_lock));
	if (old) {
		synchronize_rcu();
		put_pid(old);
	}
	return 0;
}

/*
 * Android Power HAL GAME hints have no TGID. Use the existing top-app
 * cpuset instead of guessing a PID. vendor_init relays this one bit.
 * A delayed stop must never tear down a manual session or a BPF policy.
 */
static int hb_set_power_mode(bool enable)
{
	bool stop;
	int ret;

	lockdep_assert_held(&hb_control_lock);
	if (!enable) {
		mutex_lock(&scx_ops_enable_mutex);
		stop = hb_power_mode && hmbird_active();
		if (stop)
			scx_ops_disable(SCX_EXIT_UNREG);
		mutex_unlock(&scx_ops_enable_mutex);
		if (stop)
			kthread_flush_work(&scx_ops_disable_work);
		return 0;
	}

	if (READ_ONCE(hb_power_mode) && scx_ops_enable_state() == SCX_OPS_ENABLED)
		return 0;
	if (scx_ops_enable_state() != SCX_OPS_DISABLED || rcu_access_pointer(hb_game))
		return -EBUSY;

	hb_saved_partial = READ_ONCE(hb_partial);
	WRITE_ONCE(hb_partial, 0);
	ret = scx_ops_enable(&hmbird_ops);
	if (!ret) {
		guard(mutex)(&scx_ops_enable_mutex);
		if (hmbird_active() && scx_ops_enable_state() == SCX_OPS_ENABLED)
			WRITE_ONCE(hb_power_mode, true);
		else
			ret = -ENODEV;
	}
	if (ret)
		WRITE_ONCE(hb_partial, hb_saved_partial);
	return ret;
}

/* An open session owns only its own SCX registration. */
static ssize_t hb_session_write(struct file *file, const char __user *buf,
				size_t count, loff_t *ppos)
{
	struct pid *game;
	struct task_struct *task;
	unsigned int tgid;
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!count || count > 12)
		return -EINVAL;
	ret = kstrtouint_from_user(buf, count, 10, &tgid);
	if (ret || !tgid || tgid >= PID_MAX_LIMIT)
		return -EINVAL;

	guard(mutex)(&hb_control_lock);
	if (file->private_data) {
		guard(mutex)(&scx_ops_enable_mutex);
		if (file != hb_session || scx_ops_enable_state() != SCX_OPS_ENABLED)
			return -ENODEV;
		game = rcu_dereference_protected(hb_game, lockdep_is_held(&scx_ops_enable_mutex));
		rcu_read_lock();
		ret = pid_task(game, PIDTYPE_TGID) && pid_vnr(game) == tgid ? 0 : -ESRCH;
		rcu_read_unlock();
		if (ret)
			return ret;
		atomic_long_set(&hb_expires, (jiffies + HB_HEARTBEAT) ?: 1);
		return count;
	}
	if (scx_ops_enable_state() != SCX_OPS_DISABLED)
		return -EBUSY;
	if (rcu_access_pointer(hb_game)) {
		rcu_read_lock();
		game = rcu_dereference(hb_game);
		ret = game && pid_task(game, PIDTYPE_TGID) ? -EBUSY : 0;
		rcu_read_unlock();
		if (ret)
			return ret;
		ret = hb_set_game(0);
		if (ret)
			return ret;
	}
	game = find_get_pid(tgid);
	if (!game)
		return -ESRCH;
	task = get_pid_task(game, PIDTYPE_TGID);
	if (!task || (task->flags & PF_KTHREAD)) {
		if (task)
			put_task_struct(task);
		put_pid(game);
		return -EINVAL;
	}

	hb_saved_partial = READ_ONCE(hb_partial);
	WRITE_ONCE(hb_partial, 0);
	ret = scx_ops_enable(&hmbird_ops);
	if (!ret) {
		guard(mutex)(&scx_ops_enable_mutex);
		if (!hmbird_active() || scx_ops_enable_state() != SCX_OPS_ENABLED) {
			ret = -ENODEV;
		} else {
			hb_session = file;
			file->private_data = file;
			rcu_assign_pointer(hb_game, game);
			game_opt_hmbird_session(task);
			atomic_long_set(&hb_expires, (jiffies + HB_HEARTBEAT) ?: 1);
		}
	}
	put_task_struct(task);
	if (ret) {
		WRITE_ONCE(hb_partial, hb_saved_partial);
		put_pid(game);
		return ret;
	}
	return count;
}

static int hb_session_release(struct inode *inode, struct file *file)
{
	bool owner;

	if (!file->private_data)
		return 0;
	guard(mutex)(&hb_control_lock);
	mutex_lock(&scx_ops_enable_mutex);
	owner = hb_session == file && hmbird_active();
	if (owner)
		scx_ops_disable(SCX_EXIT_UNREG);
	mutex_unlock(&scx_ops_enable_mutex);
	if (owner)
		kthread_flush_work(&scx_ops_disable_work);
	return 0;
}

static const struct proc_ops hb_session_ops = {
	.proc_write = hb_session_write,
	.proc_release = hb_session_release,
	.proc_lseek = noop_llseek,
};

enum hb_knob {
	HB_ENABLE, HB_PARTIAL, HB_GAME, HB_FPS, HB_TICK, HB_GOV, HB_MISFIT,
	HB_PANEL, HB_HEARTBEAT_ENABLE, HB_PULSE, HB_TRACK, HB_POLICY, HB_PRIME,
	HB_WATCHDOG, HB_ISOLATE, HB_RESCUE, HB_APP_ONLY, HB_LOW, HB_HIGH,
	HB_DEBUG, HB_LOAD_STATS, HB_TICK_DEBUG, HB_GOV_DEBUG, HB_SAVE_GOV,
	HB_POWER_MODE,
};

struct hb_control {
	const char *name;
	enum hb_knob knob;
	unsigned int min;
	unsigned int max;
	enum hb_pressure load;
};

static const struct hb_control hb_controls[] = {
	{ "scx_enable", HB_ENABLE, 0, 1 },
	{ "partial_ctrl", HB_PARTIAL, 0, 1 },
	{ "game_pid", HB_GAME, 0, PID_MAX_LIMIT - 1 },
	{ "power_mode", HB_POWER_MODE, 0, 1 },
	{ "heartbeat_enable", HB_HEARTBEAT_ENABLE, 0, 1 },
	{ "heartbeat", HB_PULSE, 0, UINT_MAX },
	{ "slim_walt/follow_panel", HB_PANEL, 0, 1 },
	{ "misfit_ds", HB_MISFIT, 1, 100 },
	{ "cpu7_tl", HB_PRIME, 1, 100 },
	{ "watchdog_enable", HB_WATCHDOG, 1, 1 },
	{ "hmbirdcore_debug", HB_DEBUG, 0, 1 },
	{ "slim_stats", HB_LOAD_STATS, 0, 1 },
	{ "slim_freq_gov/slim_gov_debug", HB_GOV_DEBUG, 0, 1 },
	{ "save_gov", HB_SAVE_GOV, 0, 1 },
	{ "isolate_ctrl", HB_ISOLATE, 0, 1 },
	{ "iso_free_rescue", HB_RESCUE, 0, 1 },
	{ "slim_for_app", HB_APP_ONLY, 0, 1 },
	{ "cpuctrl_low", HB_LOW, 0, 99, HB_CPU_LOAD },
	{ "cpuctrl_high", HB_HIGH, 1, 100, HB_CPU_LOAD },
	{ "parctrl_low_ratio", HB_LOW, 0, 99, HB_PARTIAL_LOAD },
	{ "parctrl_high_ratio", HB_HIGH, 1, 100, HB_PARTIAL_LOAD },
	{ "parctrl_low_ratio_l", HB_LOW, 0, 99, HB_LITTLE_LOAD },
	{ "parctrl_high_ratio_l", HB_HIGH, 1, 100, HB_LITTLE_LOAD },
	{ "isoctrl_low_ratio", HB_LOW, 0, 99, HB_ISO_LOAD },
	{ "isoctrl_high_ratio", HB_HIGH, 1, 100, HB_ISO_LOAD },
	{ "slim_walt/slim_walt_ctrl", HB_TRACK, 0, 1 },
	{ "slim_walt/slim_walt_policy", HB_POLICY, HB_RECENT, HB_AVG },
#ifdef CONFIG_SCHED_HRTICK
	{ "scx_shadow_tick_enable", HB_TICK, 0, 1 },
	{ "highres_tick_ctrl_dbg", HB_TICK_DEBUG, 0, 1 },
#endif
	{ "slim_walt/frame_per_sec", HB_FPS, 30, 240 },
	{ "slim_freq_gov/scx_gov_ctrl", HB_GOV, 0, 1 },
};

static int hb_control_show(struct seq_file *m, void *unused)
{
	const struct hb_control *ctl = m->private;
	struct pid *game;
	unsigned int value;

	guard(mutex)(&hb_control_lock);
	switch (ctl->knob) {
	case HB_ENABLE:
		value = hmbird_active() && scx_ops_enable_state() == SCX_OPS_ENABLED;
		break;
	case HB_POWER_MODE:
		value = READ_ONCE(hb_power_mode);
		break;
	case HB_PARTIAL:
		value = READ_ONCE(hb_partial);
		break;
	case HB_GAME:
		rcu_read_lock();
		game = rcu_dereference(hb_game);
		value = game && pid_task(game, PIDTYPE_TGID) ? pid_vnr(game) : 0;
		rcu_read_unlock();
		break;
	case HB_FPS:
		value = hb_current_fps();
		break;
	case HB_PANEL:
		value = hb_follow_panel;
		break;
	case HB_HEARTBEAT_ENABLE:
		value = !!atomic_long_read(&hb_expires);
		break;
	case HB_PULSE:
		value = hb_heartbeat;
		break;
	case HB_DEBUG:
		value = hb_debug;
		break;
	case HB_LOAD_STATS:
		value = hb_load_stats;
		break;
	case HB_TICK_DEBUG:
		value = hb_tick_debug;
		break;
	case HB_GOV_DEBUG:
		value = hb_gov_debug;
		break;
	case HB_SAVE_GOV:
		value = hb_save_gov;
		break;
	case HB_LOW:
		value = hb_thresholds[ctl->load].low;
		break;
	case HB_HIGH:
		value = hb_thresholds[ctl->load].high;
		break;
	case HB_ISOLATE:
		value = hb_isolate;
		break;
	case HB_RESCUE:
		value = hb_rescue;
		break;
	case HB_APP_ONLY:
		value = hb_app_only;
		break;
	case HB_TRACK:
		value = hb_track;
		break;
	case HB_POLICY:
		value = hb_policy;
		break;
	case HB_PRIME:
		value = hb_prime_target;
		break;
	case HB_WATCHDOG:
		value = 1;
		break;
	case HB_TICK:
		value = hb_tick;
		break;
	case HB_GOV:
		value = hb_gov;
		break;
	case HB_MISFIT:
		value = hb_misfit;
		break;
	default:
		return -EINVAL;
	}
	seq_printf(m, "%u\n", value);
	return 0;
}

static int hb_control_open(struct inode *inode, struct file *file)
{
	return single_open(file, hb_control_show, pde_data(inode));
}

/*
 * Capture the governor names without switching the CPUFreq policy. Keep the
 * policy lock outside scheduler and hotplug critical sections. An offline
 * CPU or an inactive policy has no governor to save.
 */
static int hb_snapshot_governors(bool save)
{
	bool found = false;
	int cpu;

	for_each_possible_cpu(cpu) {
		struct hb_governor *gov = per_cpu_ptr(&hb_governors, cpu);
		struct cpufreq_policy *policy;

		gov->name[0] = '\0';
		if (!save)
			continue;
		policy = cpufreq_cpu_get(cpu);
		if (!policy)
			continue;
		down_read(&policy->rwsem);
		if (!policy_is_inactive(policy) && policy->governor) {
			strscpy(gov->name, policy->governor->name, sizeof(gov->name));
			found = true;
		}
		up_read(&policy->rwsem);
		cpufreq_cpu_put(policy);
	}
	hb_save_gov = found;
	return save && !found ? -ENODEV : 0;
}

static ssize_t hb_control_write(struct file *file, const char __user *buf,
				size_t count, loff_t *ppos)
{
	const struct hb_control *ctl = pde_data(file_inode(file));
	unsigned int value;
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (!count || count > 12)
		return -EINVAL;
	ret = kstrtouint_from_user(buf, count, 10, &value);
	if (ret)
		return ret;
	if (value < ctl->min || value > ctl->max)
		return -ERANGE;

	guard(mutex)(&hb_control_lock);
	switch (ctl->knob) {
	case HB_ENABLE:
		if (value) {
			if (!hmbird_active() || scx_ops_enable_state() != SCX_OPS_ENABLED)
				ret = scx_ops_enable(&hmbird_ops);
		} else {
			scx_unregister_owner(&hmbird_ops);
		}
		break;
	case HB_POWER_MODE:
		ret = hb_set_power_mode(value);
		break;
	case HB_PARTIAL:
		if (hmbird_active())
			return value == READ_ONCE(hb_partial) ? (ssize_t)count : -EBUSY;
		WRITE_ONCE(hb_partial, value);
		break;
	case HB_GAME:
		ret = hb_set_game(value);
		break;
	case HB_FPS:
		WRITE_ONCE(hb_fps, value);
		WRITE_ONCE(hb_follow_panel, 0);
		break;
	case HB_PANEL:
		WRITE_ONCE(hb_follow_panel, value);
		break;
	case HB_HEARTBEAT_ENABLE:
	case HB_PULSE: {
		unsigned long next = (jiffies + HB_HEARTBEAT) ?: 1;

		guard(mutex)(&scx_ops_enable_mutex);
		if (!hmbird_active() || scx_ops_enable_state() != SCX_OPS_ENABLED)
			return -ENODEV;
		if (hb_session || hb_power_mode)
			return -EBUSY;
		if (ctl->knob == HB_PULSE) {
			if (!atomic_long_read(&hb_expires))
				return -EINVAL;
			hb_heartbeat = value;
		} else if (!value) {
			next = 0;
		}
		atomic_long_set(&hb_expires, next);
		break;
	}
	case HB_DEBUG:
		WRITE_ONCE(hb_debug, value);
		break;
	case HB_LOAD_STATS:
		WRITE_ONCE(hb_load_stats, value);
		break;
	case HB_TICK_DEBUG:
		WRITE_ONCE(hb_tick_debug, value);
		break;
	case HB_GOV_DEBUG:
		WRITE_ONCE(hb_gov_debug, value);
		break;
	case HB_SAVE_GOV:
		ret = hb_snapshot_governors(value);
		break;
	case HB_LOW:
		if (value >= hb_thresholds[ctl->load].high)
			return -ERANGE;
		WRITE_ONCE(hb_thresholds[ctl->load].low, value);
		break;
	case HB_HIGH:
		if (value <= hb_thresholds[ctl->load].low)
			return -ERANGE;
		WRITE_ONCE(hb_thresholds[ctl->load].high, value);
		break;
	case HB_ISOLATE:
		WRITE_ONCE(hb_isolate, value);
		break;
	case HB_RESCUE:
		WRITE_ONCE(hb_rescue, value);
		break;
	case HB_APP_ONLY:
		if (value != hb_app_only)
			WRITE_ONCE(hb_track_start, ktime_get_ns());
		WRITE_ONCE(hb_app_only, value);
		break;
	case HB_TRACK:
		if (value && !hb_track)
			WRITE_ONCE(hb_track_start, ktime_get_ns());
		WRITE_ONCE(hb_track, value);
		break;
	case HB_POLICY:
		WRITE_ONCE(hb_policy, value);
		break;
	case HB_PRIME:
		WRITE_ONCE(hb_prime_target, value);
		break;
	case HB_WATCHDOG:
		return -EPERM;
	case HB_TICK:
		WRITE_ONCE(hb_tick, value);
		break;
	case HB_GOV:
		WRITE_ONCE(hb_gov, value);
		break;
	case HB_MISFIT:
		WRITE_ONCE(hb_misfit, value);
		break;
	default:
		return -EINVAL;
	}
	if (ret)
		return ret;
	return count;
}

static const struct proc_ops hb_proc_ops = {
	.proc_open = hb_control_open,
	.proc_read = seq_read,
	.proc_write = hb_control_write,
	.proc_lseek = seq_lseek,
	.proc_release = single_release,
};

/* Diagnostic snapshots do not acquire rq locks or perturb frame accounting. */
static int hb_history_show(struct seq_file *m, void *unused)
{
	int cpu, i;

	guard(mutex)(&scx_ops_enable_mutex);
	seq_printf(m, "tracking %u policy %u window_ns %llu\n",
		   READ_ONCE(hb_track), READ_ONCE(hb_policy), hb_window_ns());
	for_each_possible_cpu(cpu) {
		struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);

		seq_printf(m, "cpu %d frames %llu util %lu history", cpu,
			   READ_ONCE(hc->frames), READ_ONCE(hc->util));
		for (i = 0; i < HB_HISTORY; i++)
			seq_printf(m, " %u", READ_ONCE(hc->history[i]));
		seq_putc(m, '\n');
	}
	return 0;
}

static int hb_clusters_show(struct seq_file *m, void *unused)
{
	int cpu;

	cpus_read_lock();
	for_each_online_cpu(cpu) {
		const struct cpumask *mask = topology_cluster_cpumask(cpu);

		if (cpu != cpumask_first_and(mask, cpu_online_mask))
			continue;
		seq_printf(m, "cluster %d cpus %*pbl capacity %lu\n",
			   topology_cluster_id(cpu), cpumask_pr_args(mask),
			   (unsigned long)arch_scale_cpu_capacity(cpu));
	}
	cpus_read_unlock();
	return 0;
}

static int hb_stats_show(struct seq_file *m, void *unused)
{
	u64 queued[HB_LEVELS] = {}, served[HB_LEVELS] = {};
	u64 local = 0, rescue = 0, ticks = 0, wakeups = 0;
	u64 top_wakeups = 0;
	int cpu, i;

	/* Use the same order as control writes. Dispatch takes neither mutex. */
	guard(mutex)(&hb_control_lock);
	guard(mutex)(&scx_ops_enable_mutex);
	seq_printf(m, "enabled %u\npartial %u\nfps %u\nlast_exit %u\n",
		   hmbird_active() && scx_ops_enable_state() == SCX_OPS_ENABLED,
		   READ_ONCE(hb_partial), hb_current_fps(), READ_ONCE(hb_last_exit));
	seq_printf(m, "panel_hz %u\nfollow_panel %u\nheartbeat_timeout %u\n",
		   READ_ONCE(hb_panel_rate), READ_ONCE(hb_follow_panel), READ_ONCE(hb_timeout));
	seq_printf(m, "power_mode %u\n", READ_ONCE(hb_power_mode));
	if (hb_debug) {
		for (i = 0; i < HB_SWITCHES; i++) {
			struct hb_switch *entry;

			entry = &hb_switches[(hb_switch_idx + i) % HB_SWITCHES];
			if (entry->time_ns)
				seq_printf(m, "switch %llu kind %u partial %u timeout %u\n",
					   entry->time_ns, entry->kind,
					   entry->partial, entry->timeout);
		}
	}
	for_each_possible_cpu(cpu) {
		struct hb_cpu *hc = per_cpu_ptr(&hb_cpus, cpu);

		for (i = 0; i < HB_LEVELS; i++) {
			queued[i] += READ_ONCE(hc->queued[i]);
			served[i] += READ_ONCE(hc->served[i]);
		}
		local += READ_ONCE(hc->local);
		wakeups += READ_ONCE(hc->wakeups);
		top_wakeups += READ_ONCE(hc->top_wakeups);
		rescue += READ_ONCE(hc->rescue);
		ticks += READ_ONCE(hc->ticks);
		seq_printf(m, "cpu %d capacity %lu util %lu online %u pressure %u picks %llu\n",
			   cpu, (unsigned long)arch_scale_cpu_capacity(cpu),
			   hmbird_cpu_util(cpu), cpu_online(cpu), READ_ONCE(hc->pressure),
			   READ_ONCE(hc->selections));
		if (hb_load_stats)
			seq_printf(m, "load %d frames %llu busy_ns %llu window_ns %llu\n",
				   cpu, READ_ONCE(hc->frames), READ_ONCE(hc->busy),
				   READ_ONCE(hc->frame_ns));
		if (hb_tick_debug)
			seq_printf(m, "hrtick_cpu %d %llu\n", cpu, READ_ONCE(hc->ticks));
		if (hb_gov_debug)
			seq_printf(m, "governor %d raw %lu input %lu target %u\n",
				   cpu, READ_ONCE(hc->util), hmbird_cpu_util(cpu),
				   READ_ONCE(hb_prime_target));
		if (hb_save_gov && per_cpu(hb_governors, cpu).name[0])
			seq_printf(m, "saved_governor %d %s\n",
				   cpu, per_cpu(hb_governors, cpu).name);
	}
	seq_printf(m, "light_wakeups %llu\n", wakeups);
	seq_printf(m, "top_wakeups %llu\n", top_wakeups);
	seq_printf(m, "local %llu\nrescue %llu\nhrtick %llu\n", local, rescue, ticks);
	for (i = 0; i < HB_LEVELS; i++)
		seq_printf(m, "level %d target_ns %llu queued %llu served %llu\n",
			   i, hb_deadline(i), queued[i], served[i]);
	return 0;
}

static int __init hb_proc_init(void)
{
	struct proc_dir_entry *dir;
	int i;

	dir = proc_mkdir("hmbird_sched", NULL);
	if (!dir)
		return -ENOMEM;
	if (!proc_mkdir("slim_walt", dir) || !proc_mkdir("slim_freq_gov", dir))
		goto fail;

	for (i = 0; i < ARRAY_SIZE(hb_controls); i++) {
		const struct hb_control *ctl = &hb_controls[i];
		umode_t mode = ctl->knob == HB_WATCHDOG ? 0400 : 0600;

		if (!proc_create_data(ctl->name, mode, dir, &hb_proc_ops, (void *)ctl))
			goto fail;
	}
	if (!proc_create("session", 0200, dir, &hb_session_ops))
		goto fail;
	if (!proc_create_single("slim_walt/slim_walt_dump", 0400, dir, hb_history_show))
		goto fail;
	if (!proc_create_single("cpu_cluster_masks", 0400, dir, hb_clusters_show))
		goto fail;
	if (!proc_create_single("hmbird_stats", 0400, dir, hb_stats_show))
		goto fail;

	/* Keep the controls available even if the one-time registration fails. */
	if (hb_boot) {
		int ret;

		guard(mutex)(&hb_control_lock);
		ret = scx_ops_enable(&hmbird_ops);
		if (ret)
			pr_warn("HMBIRD: boot registration failed (%d)\n", ret);
	}
	return 0;
fail:
	proc_remove(dir);
	return -ENOMEM;
}
late_initcall(hb_proc_init);
