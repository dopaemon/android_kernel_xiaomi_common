# DoraCore Kernel (`Rebase-6.6`) — Mandatory Kernel for ColorOS 17 Xiaomi SM8450 / SM8475

> **Status (`2026-12-03`, HEAD `95a33f3a8b6b`, Build `#6`):**
> **DoraCore Linux `6.6.162`** (`Rebase-6.6`, NonGKI full-stack `boot` + `vendor_boot` + `dtbo` + `vendor_dlkm` + `system_dlkm`) is the **mandatory kernel** paired with [`dopaemon/ColorOS-mayfly`](https://github.com/dopaemon/ColorOS-mayfly) (`lineage-base`, ColorOS 17 OnePlus 13 → Xiaomi 12S `mayfly`, Android 17 / board API `202604`) while preserving compatibility with AOSP/LineageOS SM8450/SM8475 and HyperOS builds.

---

## 1. Core Stack & KMI Discipline

- **Base:** Linux `6.6.162` Android Common Kernel (`android15-6.6` lineage) + Qualcomm SM8450/SM8475 (`taro`/`cape`) NonGKI vendor modules (`sched-walt.ko`, `qti_battery_charger_main.ko`, display/camera/touch/audio/Wi-Fi DLKMs).
- **Scheduler & Security Stack:** `CONFIG_SCHED_BORE=y`, `sched-walt.ko`, **KernelSU-Next v3.4.2**, **SUSFS v2.4.0**, **Baseband-guard**, **`CONFIG_ANDROID_SIMPLE_LMK=n`** (disabled so Android `lmkd` + `uxmem_opt` manage memory cleanly without conflict).
- **Strict KMI CRC Invariance:** All OnePlus 13 ColorOS 17 kernel ports are implemented cleanly without breaking Android KMI symbol CRCs (`Baseline=16844, Final=16847, Missing=0, Changed=0, Added=3` on Build `#6`), guaranteeing safe kernel-only `boot.img` updates when `dtbo` / `vendor_dlkm` modules do not change ABI.

---

## 2. Ported OnePlus 13 ColorOS 17 Subsystems (By Function)

| Subsystem | Kernel Config & Sources | ColorOS 17 Userspace Interface |
|---|---|---|
| **UX Locking (`oplus_locking`)** | `CONFIG_OPLUS_FEATURE_LOCKING_STRATEGY=y` (`kernel/locking/oplus_locking/{mutex,rwsem,futex}.c`) | UX/RT lock inheritance + OSQ control; hardened against `HANDOFF`/`PICKUP`/`ww_ctx`/RT races, RCU owner lookup, `rwsem_downgrade_wake_finish`, `FLAGS_OWNER_MASK`, and task-free `lkinfo.holder` cleanup. |
| **UX Scheduler (`oplus_ux`)** | `CONFIG_OPLUS_FEATURE_UX=y` (`kernel/oplus_ux/{ux_core,ux_sysfs}.c`) | `/proc/oplus_scheduler/sched_assist/*` (`ux_task`, `ux_task_app`, `im_flag`, `im_flag_app`, `sched_assist_enabled`); clamped `inherit_ux` `[0,255]`, `0660 root:system` admin procfs + same-tgid enforcement. |
| **Binder UX (`oplus_binder`)** | `CONFIG_OPLUS_BINDER_STRATEGY=y` (`drivers/android/oplus_binder/{binder_sched,binder_sysfs}.c`) | `/proc/oplus_binder/*` + ioctl `0x6900`, `fg_todo` worklist, RT-to-RT PI; hardened against slab double-alloc/free, dangling `binder_thread_node`, and 8-bit refcount overflows. |
| **HANS App Freezer** | `CONFIG_OPLUS_FEATURE_HANS=y` (`drivers/soc/oplus/hans/{hans,hans_help,hans_netfilter}.c`) | ColorOS background app freezing via Generic Netlink (`GENL_ADMIN_PERM` + `nla_policy`) & Netfilter (`sk_uid`, `skb_header_pointer`, `register_pernet_subsys`, UID `10000` boundary fix). |
| **UX Memory (`uxmem_opt`)** | `CONFIG_OPLUS_UXMEM_OPT=y` (`mm/oplus_mm/uxmem_opt.c`) | `/proc/oplus_mem/ux_page_pool`; separates `UNMOVABLE`/`MOVABLE` GFP, excludes CMA, forbids `UNMOVABLE→MOVABLE` fallback, Linux 6.6 `pcp_list`, 8 GB tier threshold. |
| **GameOpt & Frame Sync** | `CONFIG_OPLUS_FEATURE_GAME_OPT=y` (`drivers/soc/oplus/game_opt/*`) | `/proc/game_opt/*` (ioctls `0xdf00-0xdf03`, `0xe100-0xe107`, `0xe200`, WALT-safe `task_util`/`heavy_task_boost`/`yield_opt`) + `/proc/oplus_game_frame_sync/*` consumed directly by real OP13 `vendor.oplus.hardware.gameopt-service`. |
| **UFS Storage (`oplus_storage`)** | `CONFIG_OPLUS_FEATURE_UFS_FASTDISCARD=y`, `CONFIG_OPLUS_FEATURE_IO_PRIORITY=y` (`drivers/soc/oplus/storage/*`) | `/proc/ufs_feature/fastdiscard_en` + alias `/proc/ufs_feature/fastdiscard_enable`, `/proc/oplus_io_priority/*`, `oplus_iocost`/`oplus_resctrl`. |
| **Network, eBPF & LinkPower** | `CONFIG_OPLUS_FEATURE_LINKPOWER=y`, `CONFIG_OPLUS_FEATURE_GAME_FIRST=y`, `CONFIG_OPLUS_FEATURE_STATS_CALC=y`, `CONFIG_OPLUS_FEATURE_DNS_HOOK=y`, `CONFIG_OPLUS_FEATURE_APP_MONITOR=y`, `CONFIG_BPF_STREAM_PARSER=y` (`drivers/soc/oplus/network/*`) | Generic Netlink `"linkpower"` v1 (`sk_pid_hook`, `qrtr_hook`, `data_wakeup_hook`) for `OAppNetControlService`/`LinkPowerService`; `OplusDnsHook`; `GameFirst`; `StatsCalc`; deferrable `TIMER_DEFERRABLE` app monitors; eBPF stream parser for `oplus_net_bpfloader`. |

---

## 3. Xiaomi `mayfly` (SM8475) Hardware Fixes

- **Thermal, BCL & PMIC DTBs (`mayfly-sm8475.dtsi`, `pm8350b.dtsi`, `mayfly-sm8475-pm8008.dtsi`):** Restored `socd` thermal sensor (`<&bcl_soc>`), migrated `pmk8350_adc_tm` & `pmk8350_adc_tm_iio` to Linux 6.6 Gen2 bindings (restoring `pm8450_tz` + 9 board thermistors), removed nonexistent `pmr735b` VADC nodes, and disabled unused `pmr735b@5`/`pm8008i@8/@9` to unblock `RPMH sync_state()`.
- **Xiaomi Battery Charger (`qti_battery_charger_xiaomi.c`):** Guarded M81-absent enum IDs to align `XM_PROP_FG1_*` with `mayfly` ADSP, raised `BYPASS_MAX_MA` to `3000 mA` (capped by `USB_CURR_MAX`), balanced `reverse_chg_mode` `pm_stay_awake`/`pm_relax`, and re-enabled wireless reverse charging (dropped `CONFIG_WIRELESS_REVERSE_CLOSE`).
- **Haptics & Clean dmesg:** Tuned `&pm8350b_haptics` (`2500 mV`, `5879 us` = 170.1 Hz) for Xiaomi 12S CyberEngine LRA; removed unconditional `#define DEBUG` in `fts_spi/fts.h` and downgraded routine `fts.c`/`mi_thermal_interface.c`/`qti_battery_charger.c` spam to debug level.

---

## 4. Packaging & Sync Notes for ColorOS 17

- Because DoraCore is a **NonGKI full-stack build**, keep `boot.img`, `vendor_boot.img`, `dtbo.img`, `vendor_dlkm.img`, and `system_dlkm.img` vermagic-synchronized (`6.6.162-DoraCore`).
- For ColorOS 17 EROFS `system`/`system_ext`/`product`, pack DoraCore's `Image` into a Header v4 `boot.img` carrying the EROFS-patched `first_stage_ramdisk/fstab.qcom` ramdisk while keeping `vendor_boot.img` untouched.
- **macOS APFS note:** This Linux repository contains case-colliding upstream netfilter filenames on case-insensitive APFS — **never run `git add -A`**; always stage modified paths explicitly and commit with `git commit -s`.
