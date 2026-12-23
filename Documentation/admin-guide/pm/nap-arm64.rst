Nap on arm64
============

The optional CPUIdle governor is based on firelzrd/nap v0.7.1,
commit f2988364f0e5. The 6.6 arm64 port supports scalar and four-lane
NEON arithmetic. The initial self-test compares the model output and
plans over 1000 periods. Only implementations that pass can be selected.

CONFIG_CPU_IDLE_GOV_NAP enables the governor. Its rating is below menu
and qcom-cpu-lpm. Switching governors replaces the platform governor
and its cluster policy. Use a test device to validate suspend, battery
drain and latency before deploying a change of governor.

From an administrative shell, check availability and the current policy::

    cd /sys/devices/system/cpu
    cat cpuidle/available_governors
    cat cpuidle/current_governor
    cat nap/version nap/simd

On a supported driver, an example test session is::

    saved=$(cat cpuidle/current_governor)
    echo nap > cpuidle/current_governor
    cat nap/structure nap/stats
    echo "$saved" > cpuidle/current_governor

The planner prepares its estimate on the idle CPU with interrupts enabled.
The IRQ-disabled callback checks the actual timer horizon, the driver's
state table, disabled states and the CPU latency constraint. The CPU
topology's cluster ID selects one of three learned classes. The first
state on PSCI is normally WFI. Polling and prewake behavior require a
driver with a polling state. Plan timings measured on a virtual CPU
do not predict physical residency or energy savings.
