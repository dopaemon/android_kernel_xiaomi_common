Piece-Of-Cake CPU selector on Android 6.6
==========================================

Based on firelzrd/poc-selector v3.0.2, commit e8c1e8848323.
CONFIG_SCHED_POC_SELECTOR enables a per-LLC idle bitmap for domains
spanning up to 64 CPU IDs. On small non-SMT arm64 systems a cache
domain may be absent. In this case the bitmap uses absolute CPU IDs,
and selection stays in the target CPU's topology cluster.

The fair scheduler can use a direct lookup on symmetric systems.
CASS and HMBIRD treat a result as an idle candidate and retain their
capacity, thermal pressure and placement checks. Vendor selections
continue to take precedence over CASS. HMBIRD commits a hit after
claiming the idle CPU. Full sched_ext mode therefore need not disable
the bitmap. Stale or ineligible results fall back to normal selection.

Check the selector from an administrative shell::

    cd /sys/kernel/poc_selector
    cat status/version status/active status/symmetric_cpucap
    cat /proc/sys/kernel/sched_poc_selector

The master sysctl accepts zero or one. For temporary statistics, set
kernel.sched_poc_count to one. The count/hint file counts validated
candidates. The count/placed file counts matches with the placement
chosen by the scheduler. These are cumulative per-CPU counters summed
when read. Write one to count/reset to clear the counters. Updating
counters costs CPU time, so leave them disabled outside measurements.
