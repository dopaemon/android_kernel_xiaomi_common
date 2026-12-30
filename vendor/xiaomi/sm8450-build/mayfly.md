<!-- SPDX-License-Identifier: GPL-2.0-only -->

# Xiaomi 12S (Mayfly) and the OnePlus SM8750 feature set

Mayfly uses SM8475, four efficiency cores, three performance cores and a
prime core. Keep its Cape device tree, panel and touch drivers, charger,
radio firmware, audio routes and camera stack. The target is a standalone
LineageOS Waipio 6.6 kernel with selected portable features. The SM8750
manifests describe a different platform with multiple products and releases.

## Scheduler and Android endpoints

The [HMBIRD policy](../../../Documentation/scheduler/hmbird.rst) uses the
existing sched_ext implementation, its emergency exit and its stall watchdog.
The 31 control names from the published OnePlus 13 scheduler module are
present on Mayfly. Their behavior is documented locally. Several diagnostic
and topology files are read-only. Access requires appropriate privileges.
The watchdog stays armed. The public source provides interfaces and controls.
The actual dispatch algorithm here is a local implementation. Exact timing,
userspace protocols and performance of the original Fengchi stack are unknown.

| Input or subsystem | Mayfly integration |
| --- | --- |
| Game start and end | Optional [Power HAL integration](README.md#lineageos-game-hints-on-mayfly) for GAME and GAME_LOADING. A manual session accepts an exact package process name or TGID. |
| Foreground and audio | Android cpuset or CPU cgroup, including nested UID and PID groups. LineageOS assigns audio-app to CPUs 1 and 2. Affinity and vendor halts still constrain placement. |
| Refresh rate | The existing Qualcomm panel notifier receives committed FPS events from the primary display. The driver does not need a ColorOS display service. |
| CPU demand | Five frames of history, thermal pressure and CPU capacity feed the policy. WALT and schedutil remain available. No governor is replaced on activation. |
| GameOpt | Runtime accounting includes SCX tasks. An explicitly selected game can own process-group telemetry. No PID is guessed for a HAL hint. |
| Frequency limits | Per-policy scaling_min_freq_limit bounds the userspace minimum request. cpufreq_health reports floor and ceiling history, OPP voltages and WALT boost intervals. |
| Per-app CPU policy | [`/dev/thermal_apps`](../../../Documentation/ABI/testing/dev-thermal_apps) accepts a package name to request full CPU demand while it runs. Prefix the name with a minus to remove it. Shared thermal limits remain in force. |
| Synchronization | /dev/oplus_sync provides privileged software timelines using the existing Linux sync framework. |
| Memory | UKSM, MGLRU by default, optional [CAST](../../../Documentation/admin-guide/mm/lru_cast.rst), UX memory helpers, dynamic readahead, proactive compaction and global reclaim tuning under /proc/oplus_mem. |
| Compressed swap | zram.ko stays in system_dlkm with LZ4 as the primary compressor. Packed backing blocks are an independent implementation. Packing is opt-in per device with an appropriate backing device. |
| Storage | The referenced LineageOS fstab uses F2FS for userdata and ext4 for system partitions. EROFS page sharing and codecs apply when EROFS is actually mounted. SPADFS is optional. |
| Network | BBR3 and FQ are kernel defaults. FQ-CoDel, BBR, BBRplus, Brutal, ipset, IPVLAN, IPVTAP and MACVTAP are available. |
| Thermal and charging | The Xiaomi thermal_message sensor files report board temperatures. Battery, charger, gauge and cooling drivers retain their hardware limits and calibration. |

The Waipio performance configuration starts full HMBIRD at boot.
The boot policy, manual sessions and the Power HAL share one SCX instance.
Use `sh hmbird.sh check` in an authorized administrative shell to inspect
ownership, the refresh rate and CPU policy topology. The output
of `getprop vendor.power.hmbird.active` expresses a request from the HAL.
The value of `/proc/hmbird_sched/power_mode` identifies a request actually
owned by the HAL. Boot and manual registrations have power_mode equal to 0.

## Performance controls

| Feature | Waipio performance build | Read from an administrative shell |
| --- | --- | --- |
| [BORE 7.1.0r2](../../../Documentation/scheduler/bore-android.rst) | Enabled for the fair class. Full HMBIRD retains its own weights. | `head /proc/bore` |
| [POC Selector 3.1.0](../../../Documentation/scheduler/poc-android.rst) | Testing release. CASS can use lighter busy CPUs to break ties. HMBIRD uses idle hints only. | `cat /sys/kernel/poc_selector/status/active /proc/sys/kernel/sched_poc_busy_steer` |
| [Nap 0.7.1](../../../Documentation/admin-guide/pm/nap-arm64.rst) | Available for testing. The Qualcomm idle governor retains its higher priority. | `cat /sys/devices/system/cpu/cpuidle/current_governor` |
| CAST 0.3.2 | MGLRU is the default. Use `lru_cast=1` to test CAST. | `cat /sys/kernel/mm/lru_cast/enabled /sys/kernel/mm/lru_gen/enabled` |
| [ZRAM-IR 1.4](../../../Documentation/admin-guide/blockdev/zram.rst) | One extra attempt by default when a secondary compressor is configured. | `cat /proc/sys/vm/zram_recomp_immediate /sys/block/zram0/recomp_algorithm` |

The [Charcoal patch list](https://github.com/V10lator/linux-charcoal/blob/dfe38f01a107e8f15725fb053754f612acb72ed9/PKGBUILD)
supplied two portable additions. Older Wine/Proton clients can call
`FUTEX_WAIT_MULTIPLE` (opcode 31) through the existing waitv implementation.
The OpenWrt rate-control changes affect drivers using mac80211 Minstrel HT.
The QCA6490 vendor driver retains its own rate control.

## Configuration choices

* DAMON virtual and physical monitoring, sysfs, reclaim, LRU sorting and
  bandwidth statistics are built in. The boot command line selects reclaim.
  Stop it before starting another exclusive monitor. Running all consumers at
  once returns EBUSY. Debugfs and KUnit are for separate diagnostic builds.
* Keep PSI for Android memory management. A second low-memory killer can
  interfere with userspace lmkd. Keep the existing reclaim path for costly
  high-order allocations without a fallback.
* ADIOS is selectable. The referenced Android init scripts write BFQ to UFS
  queues, set page-cluster to zero and lower dm readahead after boot. Check
  the live settings before interpreting a benchmark.
* The SM8475 CPU topology has no SMT siblings and uses Arm Cortex cores.
  Retain the LZ4 API required by kernel modules and the current Zstandard
  library. Clang builds enable Polly only when the compiler accepts it.
* Adding IPVLAN L3S requires L3 master support which changes network driver
  layouts. Leave L3S disabled. Keep the original cgroup layout and the
  existing namespace policy. Some Android container applications require
  additional controllers, profiles or a userspace runtime.
* OnePlus and Samsung device patches can require different firmware, service
  contracts or incompatible board data. This series skips patches that substitute firmware or
  modules, bypass protections, mask device identity, offset temperature
  readings globally or cut off active wakeup sources.

## Source scope

The reference [OnePlus SM8750 manifest](https://github.com/OnePlusOSS/kernel_manifest/tree/f8e50677874c65b6da41057d2f39be7b4ef3c08a)
has 16 XML files, 64 project names and 14 product revisions of each of
three OnePlus source repositories. Across those trees, vendor/oplus/kernel
contains 3,502 distinct paths in 25 groups. This is a tree inventory.
A path count cannot establish functional or binary compatibility.

| Groups | Integration boundary |
| --- | --- |
| cpu, power | Scheduler, GameOpt, policy health and the optional HAL extension. GEAS, MIDAS and vendor power diagnostics require additional clients and platform support. |
| mm, storage | Portable reclaim, compressed swap and filesystem features. AI DMA-buffer caching, hybridswap and the OEM storage monitor are separate designs. |
| graphics, synchronize, ipc, hans | Software fences, synchronization, Binder and HANS support. ColorOS clients and their process policies are absent. |
| network, wifi, bluetooth | Retain local Oplus network helpers with Xiaomi QCA6490 and Bluetooth support. Carrier and OEM radio services stay platform-specific. |
| boot, device_info, secureguard | Keep the Mayfly boot chain, identity, peripherals and LineageOS security policy. |
| audio, camera, charger, touchpanel, tp, vibrator | Use the Xiaomi board files, drivers and firmware. SM8750 calibration and device addresses do not describe the hardware on Mayfly. |
| dfr, dft, framework_stability, multimedia, patch | OEM factory, fault injection, telemetry, recovery, feedback and build tooling depend on the vendor environment. |

The [OnePlus common tree](https://github.com/OnePlusOSS/android_kernel_common_oneplus_sm8750/blob/e1b346b6b4f4096eb342ae3684838a942fd6f6c4/include/linux/sched/hmbird.h)
and [scheduler control module](https://github.com/OnePlusOSS/android_kernel_modules_and_devicetree_oneplus_sm8750/blob/d50b305f7da9e14715a25120a4ac7b1a4b8b97c3/vendor/oplus/kernel/cpu/sched_ext/main.c)
are the primary references. [Numbersf](https://github.com/Numbersf/SCHED_PATCH/tree/26e3774a9794e9728a3cc6840f01527de5536eca)
describes unofficial code. [cctv18](https://github.com/cctv18/oppo_oplus_realme_sm8750/tree/1f68e2c058416a79dcdc5f5052000d8b7d3e7d36)
documents a build system for different devices.
[brokestar233](https://github.com/brokestar233/android_kernel_common_oneplus_sm8750/blob/e65763aca474652b9e8ec5ec8a7ddf19c3710d39/README_EN.md)
describes a closed-source implementation. Matching these projects feature
for feature would require sources, services and hardware outside the
Mayfly kernel tree.

The [WildKernels snapshot](https://github.com/WildKernels/kernel_patches/tree/ea31ce95ddeaaab38862b07ba021cdb412e127e0)
includes 360 patches, many for other kernel versions and mutually exclusive
variants. The CPU scan order, page clearing, scalar comparison, minimum
frequency limit series and normal-boot module denylist are integrated here.
The tree already provides BBR3, ntsync and several of the F2FS, memory,
power-management and networking changes.
