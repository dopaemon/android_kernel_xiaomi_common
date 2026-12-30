Piece-Of-Cake CPU selector on Android 6.6
==========================================

Based on firelzrd/poc-selector v3.1.0 (testing), commit b7f68158f375.
CONFIG_SCHED_POC_SELECTOR enables a per-LLC idle bitmap for domains
spanning up to 64 CPU IDs. On small non-SMT arm64 systems a cache
domain may be absent. In this case the bitmap uses absolute CPU IDs,
and selection stays in the target CPU's topology cluster.

When POC finds no idle CPU, the fair scheduler can steer a wakeup to a
lighter fair runqueue. Each CPU publishes its root CFS load in one byte
when the load level changes. The selector compares the projected loads
after adding the wakee's share of its scheduling group on either CPU.
Four levels represent a doubling of weight below saturation.

The fair scheduler can use the result directly on symmetric systems.
CASS uses the hint to break ties after its capacity, utilization and
latency checks. Vendor placement still takes precedence by default.
HMBIRD uses only idle hints and commits a hit after claiming the CPU.
An ineligible candidate falls back to normal selection.

Check the selector from an administrative shell::

    cd /sys/kernel/poc_selector
    cat status/version status/active status/symmetric_cpucap
    cat /proc/sys/kernel/sched_poc_selector
    cat /proc/sys/kernel/sched_poc_busy_steer
    cat /proc/sys/kernel/sched_poc_busy_steer_margin

Both switches default to one. Set ``kernel.sched_poc_busy_steer`` to
zero to keep only idle selection and sync handoffs. The margin defaults
to three levels and accepts 1 through 127. Higher values require a
larger load difference. Disabling ``kernel.sched_poc_selector`` also
stops load publication. Re-enabling it preserves the steering setting
and refreshes the load snapshots if steering is enabled.

Set ``kernel.sched_poc_count`` to one for temporary statistics.
``count/hint`` counts valid idle hints and ``count/placed`` counts those
selected by the scheduler. ``count/steer`` counts selected busy hints
and ``count/steer_publish`` counts load publications, including refreshes.
Write one to ``count/reset`` to clear the counters. Leave counting
disabled outside measurements to avoid the extra CPU cost.

Enable ``CONFIG_SCHED_POC_KUNIT_TEST`` to check the encoding, margin
and packed comparisons with the ``sched-poc-load`` KUnit suite.
