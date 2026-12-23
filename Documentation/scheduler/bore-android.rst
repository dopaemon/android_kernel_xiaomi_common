BORE on Android 6.6
===================

This is a backport of the 7.1.0r2 testing patch for 6.12.37 from
https://github.com/firelzrd/bore-scheduler/tree/09d41733c49af7eaa1709e4cff32166b8097af29.
It applies to the fair class. HMBIRD full mode uses its own task weights.
Switching back to fair resets burst state and restores the fair weight.

With CONFIG_SCHED_BORE, read /proc/bore as root to inspect the version,
parameters, visible thread IDs and burst statistics. The lookup uses the
PID namespace of the proc mount. The score ranges from 0 to 39. On arm64
the effective weight can extend seven steps past nice +19. The displayed
nice value stays unchanged. Sleep credit is capped in microseconds by
kernel.sched_credit_cap_us. Zero disables the credit.

The backport keeps the two burst caches and 24-byte context in the
existing sched_entity storage. It bounds thread and descendant scans
during fork. Involuntary stops do not restart a burst. The 6.6 tree
has no delayed-dequeue flag.

To check the active scheduler and BORE settings, run::

    cat /sys/kernel/sched_ext/root/ops
    head /proc/bore
    cat /proc/sys/kernel/sched_bore
