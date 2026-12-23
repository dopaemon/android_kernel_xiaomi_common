.. SPDX-License-Identifier: GPL-2.0-only

HMBIRD on Android 6.6
=====================

The Mayfly kernel implements a native scheduling policy on its sched_ext
backport. It uses the ten latency levels, periodic and ordinary work classes,
1 ms base slice and control names from the published Oplus HMBIRD interfaces.
The queue policy, Android profile lookup, panel tracking and frequency
estimator are local implementations. This port works without a ColorOS
service. The proprietary Fengchi userspace protocol is outside its scope.

Quick start on LineageOS
------------------------

CONFIG_SCHED_HMBIRD_DEFAULT_ON starts HMBIRD in full mode during late
kernel initialization. The Mayfly performance configuration enables it.
Use hmbird_boot=0 on the kernel command line to skip this step for one
boot. A failed registration leaves the current scheduler in place.
Stopping HMBIRD or triggering the watchdog does not cause an automatic
restart. The cpufreq policies and thermal limits remain in effect.

Use an administrative shell with the required SELinux permissions.
Writes require CAP_SYS_ADMIN. To use a session that stops when the game
exits, first release the boot registration with the off command.
The following commands assume tools/sched_ext/hmbird.sh has been copied
to /data/local/tmp and the game process is already running::

    cd /data/local/tmp
    sh hmbird.sh check
    sh hmbird.sh off
    sh hmbird.sh session com.example.game

The read-only check prints SCX ownership, the Power HAL request if visible,
panel rate, effective target, CPU topology and the governor of each policy.
A panel rate of zero means no primary refresh notification has arrived.
Use status for queue and dispatch counters.

Use an exact process name or its thread group ID (TGID). Multiple matches
require a numeric TGID. The session command runs in the foreground. It starts
the full policy and sends a heartbeat every two seconds. When the process
exits or the shell receives Ctrl-C, the script closes the session file.
The last close stops the owned policy even after the controller is killed.
A ten-second timeout, checked every 2.5 seconds, covers stuck controllers.
The script requires a free SCX instance and no live manual game selection.

For interactive tuning without a session controller::

    sh hmbird.sh on
    sh hmbird.sh game com.example.game
    sh hmbird.sh fps 90
    sh hmbird.sh fps auto
    sh hmbird.sh status
    sh hmbird.sh off

The raw controls also work without installing anything::

    cd /proc/hmbird_sched
    echo 0 > partial_ctrl
    echo 1 > scx_enable
    cat /sys/kernel/sched_ext/root/ops
    cat hmbird_stats
    echo 0 > scx_enable

A successful start shows hmbird in root/ops. To test only tasks explicitly
using SCHED_EXT, use "sh hmbird.sh partial" from the disabled state.
In partial mode, the fair class takes precedence over SCHED_EXT. Pinning
a continuously busy normal task and an SCHED_EXT task to the same CPU
can starve the latter until the stall watchdog disables the policy.
Use full mode for mixed workloads that must share a CPU.
A switch of mode while running returns EBUSY. An existing BPF policy
also causes EBUSY. Stopping HMBIRD leaves other policies alone. SysRq-S
remains an emergency exit for the currently active SCX scheduler, including
BPF policies. A stalled runnable task triggers SCX's five-second watchdog.

Controls under /proc/hmbird_sched
----------------------------------

scx_enable and partial_ctrl
    Write 1 or 0 to start or stop, or to select partial or full mode,
    respectively. The full policy handles normal, batch, idle and SCHED_EXT
    tasks. Real-time and deadline scheduling retain their kernel classes.
    The SCX backport's cgroup limitations also apply in full mode.

power_mode
    A boot registration has power_mode 0. It continues running when the
    HAL clears a hint. Stop it with scx_enable before using HAL ownership.

    The optional Mayfly Power HAL extension relays the logical OR of
    Android GAME and GAME_LOADING via vendor_init. Write 1 to request a
    full policy when SCX and the manual game slot are both free. Android
    supplies no TGID in these hints. The top-app profile continues to
    identify foreground work. User-selected game sessions remain separate.

    Write 0 to release only a registration started by this control. The
    previous partial mode is restored. A delayed stop after SysRq cannot
    stop a new manual registration. The framework owns the lifetime of
    these hints, with an additional clear on Power HAL exit and restart.
    The normal SCX stall watchdog remains active. A lost hint from a
    still-running HAL can be cleared by an administrator with scx_enable.

session
    Open for writing and keep the descriptor open. Write a positive TGID
    once to start a full session and repeat the same TGID on the same
    descriptor to refresh the heartbeat. Closing a stale descriptor cannot
    stop a later policy. Session exit restores the previous partial mode.
    When GameOpt is available and idle, the session also sets its game
    process and releases it on exit. A manual GameOpt selection takes
    precedence. Inspect /proc/game_opt/heavy_task_info for runtime samples.

game_pid
    Write a process leader's positive TGID in the writer's PID namespace,
    or 0 to clear. A held PID reference prevents priority inheritance by
    an unrelated process reusing that number. Reads return 0 after exit.
    Use "game 0" to drop the reference. This manual control is independent
    of GameOpt and cannot override an active session.

slim_walt/frame_per_sec and slim_walt/follow_panel
    The primary Qualcomm panel sends the committed refresh rate on a mode
    change or unblank. Early, secondary and out-of-range events are ignored.
    Until a valid event arrives the default target is 120 Hz. A manual
    30 through 240 Hz write selects a fixed target. Set follow_panel to 1
    to resume automatic tracking. This input adjusts the scheduling window.
    The panel refresh mode and application rendering rate are unchanged.

misfit_ds
    Percentage of effective CPU capacity considered sufficient for placement,
    from 1 through 100, default 90. Placement respects affinity, CPU hotplug,
    vendor CPU halts, available capacity and utilization clamps.

cpu_cluster_masks
    Read the online topology as cluster IDs, CPU lists and capacities.
    Linux supplies the cluster masks. They are read-only because writing a
    mask that conflicts with a Xiaomi cpuset can strand runnable work.

cpuctrl_low and cpuctrl_high
    Lower and upper CPU pressure thresholds, in percent of each CPU's
    own capacity. Defaults are 40 and 55. When a frame crosses the upper
    threshold a recently busy idle CPU has lower preference than another
    fitting idle CPU. Pressure clears below the lower threshold and is
    ignored when the load estimate expires. The low value must be less
    than the high value. Allowed percentages range from 0 through 100.

parctrl_low_ratio and parctrl_high_ratio
    The corresponding thresholds in partial mode, initially 40 and 55.
    parctrl_low_ratio_l and parctrl_high_ratio_l apply to the lowest
    capacity class in partial mode, initially 50 and 65.

isolate_ctrl and iso_free_rescue
    Write 1 to isolate_ctrl to prefer keeping prime CPUs free for periodic
    work. Write 1 to iso_free_rescue to let ordinary work use a prime CPU
    at the usual priority while its load is low. isoctrl_low_ratio and
    isoctrl_high_ratio set this pressure range (60 and 75 by default).
    Both switches default to 0. This is a placement preference. A pinned
    task can still run on a prime core, CPUs stay online and WALT, thermal
    constraints and affinity remain in force.

slim_for_app
    Write 1 to exclude kernel threads from HMBIRD CPU load estimation.
    The default of 0 includes all SCX runtime.

scx_shadow_tick_enable
    With CONFIG_SCHED_HRTICK, 1 enables one-shot slice timers on contended
    CPUs. Write 0 to use the ordinary scheduler tick.

slim_freq_gov/scx_gov_ctrl
    Set to 1 to include recent SCX activity in schedutil and WALT governor
    estimates. The current governor remains selected. Set to 0 to remove
    this input.

slim_walt/slim_walt_ctrl and slim_walt/slim_walt_policy
    Tracking starts enabled. Write 0 to slim_walt_ctrl to stop the window
    estimator and its governor contribution. A new run, an FPS change or a
    long idle interval clears the previous history on the next update.
    The per-task demand used for placement is independent of this switch.

    Policy 0 uses the most recent complete frame. Policy 1 uses the maximum
    of the last five frames, 2 uses the larger of the most recent frame and
    the five-frame mean, and 3 uses the mean. As with the other HMBIRD
    controls, these settings affect SCX tasks while HMBIRD owns the policy.
    Each estimate accounts for bursts in the current frame and decays when
    a CPU stops executing SCX tasks.

slim_walt/slim_walt_dump
    Read the frame count, last estimate and five completed frames per CPU,
    newest first. Values use scheduler capacity units with 1024 at full
    scale. This is a diagnostic snapshot. Offline CPUs can retain an old
    sample. hmbird_stats shows the current input to the governors.

cpu7_tl
    Target load in percent for the highest-capacity CPUs on asymmetric
    systems. 100 keeps the raw estimate. A lower value increases only the
    HMBIRD contribution, up to scheduler capacity. The implementation uses
    normalized capacity, so a device may number its prime CPU differently.

watchdog_enable
    Read-only. The SCX watchdog is compulsory while the policy is active.

heartbeat_enable and heartbeat
    Optional, disabled at each exit. Arm by writing 1 to heartbeat_enable
    after starting HMBIRD. Any unsigned decimal value written to heartbeat
    refreshes the deadline. Disarm with 0 in heartbeat_enable. Monitoring
    for stalled tasks remains active independently.

save_gov
    Write 1 to snapshot CPUFreq governor names into hmbird_stats, or 0
    to clear the snapshot. If no CPU has a governor the request returns
    ENODEV. A snapshot never changes a policy. The active governor remains
    under the control of LineageOS and the CPUFreq subsystem.

hmbirdcore_debug, slim_stats, highres_tick_ctrl_dbg and slim_freq_gov/slim_gov_debug
    Set these switches to 1 to include extra rows in hmbird_stats. The
    rows show the five most recent policy transitions, per-CPU frame
    accounting, per-CPU timer starts and governor inputs, respectively.
    Transition records contain monotonic nanoseconds, the SCX exit kind
    (zero indicates initialization), partial mode and heartbeat timeout.
    Timer controls require CONFIG_SCHED_HRTICK. The switches default to 0
    and do not write a log message on each scheduling event.

hmbird_stats
    Read the mode, effective FPS, last SCX exit kind, heartbeat timeout,
    per-CPU capacity and recent utilization. For each level, queued counts
    all enqueue decisions and served counts successful pulls from
    both shared and per-CPU queues.
    Local dispatches are reported separately. The light_wakeups counter
    counts level 4 turns for light sleepers. The top_wakeups counter
    counts priority insertions within the level 2 queue. Per-CPU pressure
    bits 0 to 3 represent full, partial, partial little and isolation
    pressure. The picks counter records successful idle selections made
    from that CPU. Counts restart on enable.

Oplus scheduler assist hints
----------------------------

With CONFIG_OPLUS_FEATURE_SCHED_ASSIST and CONFIG_SCHED_HMBIRD, privileged
controls under /proc/oplus_scheduler/sched_assist accept optional hints.
They apply to tasks dispatched by HMBIRD. The normal scheduler, real-time
policies, SCHED_IDLE and external sched_ext policies keep their own rules.
Writes and setters require CAP_SYS_ADMIN. The Oplus sched_assist_enabled
switch must also be active.

ddl_task
    Write "p TID MS" to set a thread's soft queue wait target in milliseconds
    (1 through 5000) or 0 to clear. Write "r TID" to select a thread for
    subsequent reads. "r 0" clears the global selector. A PID reference
    prevents the selection from following a reused thread ID. An exited
    target gives an empty read. A new thread starts with no target.

    The Oplus ioctl command family 0xdd uses _IOW commands 0 (one thread)
    and 1 (all current threads of the process), with an aligned 16-byte
    request containing a signed 32-bit TID and a 64-bit millisecond value
    at offset 8. This is a snapshot of existing threads with UX state.
    Changes take effect on the next enqueue. Queue aging can become more
    urgent, never less. No service time is reserved.

sched_ddl_enabled and ddl_sinfo
    The switch defaults to 1. Set it to 0 to ignore all per-thread targets.
    Read ddl_sinfo for the selected thread's cumulative count of dispatches
    later than its requested interval. Reading does not clear the count.
    The counter follows the lifetime of the thread.

pipeline_pids_cpus
    Write up to six pairs of TID and CPU preference in one operation. For
    example, "123 7 456 205" gives the render thread 123 a preference for
    CPU 7 and the UI thread 456 a preference for CPU 5. Use live thread
    IDs from the writer's PID namespace. An invalid pair leaves the old
    list intact. Write "-1" to clear the entire list. Reads show six
    pairs, with "-1 -1" for empty entries and exited threads.

    A positive CPU number selects render work (level 1). Add 200 for UI
    or 300 for top-app work (level 2). The values -1, -2 and -3 select
    those roles without a CPU preference. As in the reference interface,
    CPU 0 cannot be requested explicitly. A preference resolves ties
    between idle CPUs that both fit and have the same pressure penalty.
    Affinity, online state, thermal capacity and CPU halts still apply.
    No affinity mask or CPU frequency is changed.

    Hints are independent of sessions and remain associated with their
    original thread identities until replaced, cleared or the thread exits.
    They leave the existing Binder and lock inheritance flags alone.
    The published SM8750 sched_assist/sa_ddl.h and sa_pipeline.c at
    d50b305f7da9 define the reference commands and encodings.

Scheduling and testing
----------------------

Android cpuset profiles take precedence over CPU-cgroup profiles. The
classifier walks up to four levels for nested uid and pid groups. HMBIRD,
Oplus UX readahead, UFS priority and futex tracking share the classifier.
A cgroup move uses the destination group's serial immediately, even when
v1 CPU and cpuset hierarchies have overlapping inode numbers. In-place
renames can take up to a quarter second to propagate. The policy also
recognizes Oplus UX and render-thread hints. The LineageOS
audio-app cpuset selects level 3 for non-real-time audio work. Its allowed
CPUs continue to come from Android's cpuset configuration.

Levels 0 to 4 serve display, game, top-app, audio, UX and explicit SCX work. Levels
5 to 9 serve foreground, kernel, system-background, ordinary and background
work. Each level has a shared queue and a per-CPU queue for tasks pinned
to one CPU. The scheduler compares the heads of both queues. The oldest
waiter becomes eligible for rescue after its frame-scaled aging target
even if its virtual execution time is ahead of the other tasks.
Targets are soft scheduling preferences with no real-time guarantee.

HMBIRD charges elapsed CPU service according to nice, SCHED_IDLE and the
weights of runnable groups on that CPU. A runnable subgroup contributes
its weight once to its parent. Changing cpu.shares (v1), cpu.weight (v2)
or cpu.idle updates the contribution while the subgroup is runnable.
These weights describe relative service under contention on one CPU.
The scheduler does not implement a cgroup CPU bandwidth quota.

Periodic work can lead ordinary work by up to 3 ms of virtual time at
selection. A four-dispatch burst limit makes room for eligible regular
tasks. The base slice is 1 ms. Most regular tasks at nice 0 or higher
priority receive 2 ms. Idle tasks receive a quarter of the base slice.
An explicit yield gives another eligible task a turn. Slices can expire
late on a system without high-resolution scheduler ticks.

The scheduler accounts utilization clamps when tasks enter and leave
the runqueue. WALT applies each CPU's clamps before selecting the highest
request for a shared policy. Another CPU or a policy floor can still
raise the frequency above a single task's request.

A normal foreground (level 5) or unclassified (level 8) task with a
non-positive nice value and less than one eighth of full-scale demand
can take one short turn at level 4 after sleeping. This avoids a full
rotation behind compute-bound peers on a busy CPU. The next slice refill
uses its ordinary level. A yield, fork or idle CPU selection cannot request
that turn. Background and restricted profiles remain at level 9.

Android can place an entire game in top-app, including both periodic
frame producers and compute workers. A light level 2 sleeper can take the
head of its level 2 queue when the level already has work. This uses the
same sleep, demand, nice and policy tests as above. An explicit latency
hint or disabled migration excludes the shortcut. A CPU must pull two
tasks from this queue before granting another such wakeup. The task
retains its level, affinity, slice and the normal periodic burst limit.

To measure relative CPU service, boot a disposable test system with
HMBIRD in full mode. Enable the CPU controller in the root cgroup v2
subtree before testing group weights. The test creates temporary
subgroups and skips the group cases if the controller is unavailable::

    make -C tools/testing/selftests/sched hmbird_weights
    HMBIRD_WEIGHT_TEST=1 tools/testing/selftests/sched/hmbird_weights

WALT can pause a CPU while work assigned to it is still on a non-local
dispatch queue. The migration picker uses the source runqueue's SCX
watchdog list to find its queued tasks. A CPU with an empty local
dispatch queue can still own runnable tasks. Its idle thread must
never be detached during the drain.

On a disposable eight-CPU Waipio VM with full HMBIRD active, the
following test runs 16 workers pinned to CPU 5. It asks WALT core_ctl
to pause and resume that CPU four times. The test checks worker
progress, affinity and scheduler ownership. It requires an initially
disabled core_ctl policy for CPUs 4 to 6. Affected kernels can panic
in this test, so run it only in a disposable VM::

    make -C tools/testing/selftests/sched hmbird_walt
    HMBIRD_WALT_TEST=1 tools/testing/selftests/sched/hmbird_walt

The basic selftest requires CONFIG_SCHED_DEBUG and a free sched_ext
instance. Use hmbird_boot=0 on the test kernel command line.
Run it only on an isolated test system, since it changes the system policy::

    make -C tools/testing/selftests/sched hmbird
    HMBIRD_TEST=1 tools/testing/selftests/sched/hmbird

The optional hint selftest needs a separate full HMBIRD instance with
the default 120 Hz target, no other scheduler clients, no active pipeline
and CPUs 0 to 2 available. It exercises the aligned thread/process ioctls,
queue selection, invalid updates, affinity, thread exit and the progress
of level 2 workers competing with a light sleeper. In a disposable
test VM, after the basic selftest has restored the scheduler::

    make -C tools/testing/selftests/sched hmbird_hints
    sh tools/sched_ext/hmbird.sh on
    HMBIRD_TEST=1 tools/testing/selftests/sched/hmbird_hints
    sh tools/sched_ext/hmbird.sh off

Measuring a game on LineageOS
-----------------------------

The kernel counters show scheduling decisions. Measure the app separately
on a physical device with Perfetto. Use the same scene and display settings,
start each run at a similar temperature and alternate the order of the two
policies across repetitions. Confirm the active scheduler with the read-only
check before and after each capture. Avoid changing any power or thermal
settings between runs. Keep traces private as they contain process names.

Run the following from the kernel checkout on the host with an authorized
ADB connection. Each recording takes 15 seconds. Use a distinct filename
for each capture, for example base and hmbird. In a separate administrative
shell, run the desired session before starting the hmbird capture. If the
Power HAL supplies game hints, check actual policy ownership before using
a capture as a baseline. Use a matching build without automatic hints if
necessary. Never assume that closing a shell ended a HAL-owned request::

    name=base
    adb shell perfetto --txt -c - -o /data/misc/perfetto-traces/$name.pftrace \
        < tools/sched_ext/hmbird.pbtxt
    adb pull /data/misc/perfetto-traces/$name.pftrace

With Perfetto trace_processor_shell v60 on the host, run::

    python3 tools/sched_ext/hmbird-trace.py com.example.game base.pftrace hmbird.pftrace
    python3 tools/sched_ext/hmbird-trace.py --thread RenderThread com.example.game base.pftrace hmbird.pftrace

Use the exact Android process name. The runnable rows describe completed
runnable intervals, including preemption, on the main thread by default.
The surface rows count completed Android FrameTimeline slices per layer
and report duration percentiles in milliseconds excluding dropped frames.
The app_missed and dropped columns count the corresponding flags. These
counts can overlap. Multiple layers can share a frame token, so do not
sum across layers. These durations measure the app frame timeline.
Use a presentation trace for display refresh intervals. Some games or surfaces may have
no FrameTimeline events. The command exits nonzero on missing samples
or trace errors and data loss. Discard incomplete captures.

See the Perfetto documentation on
`FrameTimeline <https://perfetto.dev/docs/data-sources/frametimeline>`_
and `trace analysis <https://perfetto.dev/docs/quickstart/trace-analysis>`_.

Public interface references for the OnePlus 13 Android 16 release are
include/linux/sched/hmbird.h in OnePlusOSS/android_kernel_common_oneplus_sm8750
at e1b346b6b4f4096eb342ae3684838a942fd6f6c4 and
vendor/oplus/kernel/cpu/sched_ext/main.c in
OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750 at
d50b305f7da9e14715a25120a4ac7b1a4b8b97c3.
