<!-- SPDX-License-Identifier: GPL-2.0-only -->

This platform builds Xiaomi SM8450, SM8475 and SM7475 with kernel 6.6.
Supported build targets are cupid, diting, marble, mayfly, mondrian, thor,
unicorn, zeus and zizhan. Ziyi/SM7450 is not enabled.

For the per-device charging configuration, kernel control and LineageOS
integration notes, see [Wired charge inhibition](charging.md).

For this standalone kernel on Xiaomi 12S, see the
[Mayfly checkout](#standalone-mayfly-checkout) below.

For the original split projects on a LineageOS Xiaomi SM8450 checkout, install
`sm8450-manifest.xml` as `.repo/local_manifests/xiaomi_sm8450_6.6.xml`.
It selects the kernel, device, vendor, display and audio branches required
by this platform. Remove duplicate project declarations from other local
manifests. MIUI Camera and other local product additions are optional and
are not selected by this manifest.

Configure and build from the Android checkout root:

```sh
source build/envsetup.sh
breakfast marble
m bacon
```

Substitute any supported device for marble. The `target_product` flag in
`BoardConfigCommon.mk` selects both audio and the charger firmware ABI.
For a standalone Marble build, pass
`--//vendor/xiaomi/sm8450-modules/qcom/opensource/audio-kernel:target_product=marble`
to Kleaf. The default M81 charger module can crash Marble's ADSP.

Compile and check all supported base/overlay combinations:

```sh
python3 kernel/platform/kernel-6.6/vendor/xiaomi/sm8450-devicetrees/tools/validate-waipio.py --out out/sm8450-dt-validation
```

The validator checks bindings consumed by the drivers and supports optional
firmware and working-device baselines. It does not replace hardware testing
or full dt-schema validation.

## Check the Marble build and CPUCP startup path

Check the SM7475 and Xiaomi board IDs, the charger configuration embedded
in the kernel, and the matching GLINK module before packing either module
set. The command also validates dependency closure and symbol CRCs.

```sh
python3 vendor/xiaomi/sm8450-build/check-mayfly.py --device marble /path/to/sm8450_dist
```

Use the uncompressed `Image` and `qcom_cpucp.ko` from one Kleaf distribution.
The test needs Python 3, `qemu-system-aarch64`, `fdtput`, `cpio` and a static
ARM64 BusyBox with `sh`, `mount`, `insmod`, `rmmod`, `grep` and `poweroff`.

```sh
python3 vendor/xiaomi/sm8450-build/check-cpucp.py /path/to/sm8450_dist /path/to/busybox
```

QEMU runs two isolated boots. The second starts with an interrupt pending
on CPUCP channel zero when the module loads. Both runs check that the
driver binds, acknowledges a later interrupt on channel one and unloads.
The test uses reserved guest RAM for the mailbox registers and the virtual
GIC for interrupt delivery. It does not interact with a phone.

## Standalone Mayfly checkout

Use [mayfly-standalone.xml](mayfly-standalone.xml) in a clean LineageOS
24.0 workspace. Select only one SM8450 manifest. This one links the kernel,
device trees, external modules and Bazel rules from one Rebase-6.6 tree.
Avoid installing it over existing split project directories. Check any
pending local changes before switching workspaces.

From the Android root, with `src` set to this kernel checkout

```sh
mkdir -p .repo/local_manifests
cp "$src/vendor/xiaomi/sm8450-build/mayfly-standalone.xml" .repo/local_manifests/
repo sync -c
kernel="$PWD/kernel/platform/kernel-6.6/vendor/xiaomi/sm8450-kernel"
git -C "$kernel" log -1 --oneline
```

A sync selects the published branch. To use a local revision before it
has been published, fetch the signed kernel bundle from its absolute path
and create a local branch in the synced kernel project.

```sh
git -C "$kernel" fetch "$bundle" HEAD
git -C "$kernel" verify-commit FETCH_HEAD
git -C "$kernel" switch -c mayfly-local FETCH_HEAD
```

The bundle requires its base commit to be present. Verify the signature
with the corresponding trusted public key. Check the branch again after
subsequent repo sync operations. Apply the [board patches](mayfly-board.patch)
for every build from this layout, even with automatic game hints disabled.
They select only `cape.dtb` and `mayfly-sm8475-pm8008-overlay.dtbo`. They
also pass the three linked directories to Kleaf as extra Git projects so
that version stamping finds the kernel revision for the external modules.

## Mayfly kernel features

The [Mayfly feature notes](mayfly.md) cover the scheduler, memory and storage
options, Xiaomi device interfaces and differences from the SM8750 platform.

### Validate a Mayfly distribution

From the kernel checkout, run this before packing the flat output of
`//vendor/xiaomi/sm8450-build:sm8450_dist` into ROM partitions.

```sh
python3 vendor/xiaomi/sm8450-build/check-mayfly.py /path/to/sm8450_dist
```

The script uses Python 3 and its standard library. By default it reads the
module lists in `vendor/xiaomi/sm8450-common`. Use
`--lists /path/to/device/xiaomi/sm8450-common` for a separate device checkout.

The checks cover the configuration embedded in the uncompressed Image,
the Cape and Mayfly identifiers, ARM64 module versions and symbol CRCs,
the HMBIRD links in WALT and the panel notifier, and the dependencies of
the boot, recovery and system module sets. Keep all non-system modules in
vendor_dlkm. The vendor load list alone omits implicit dependencies.
Use the device tree validator above to apply the overlays. This check cannot
verify firmware compatibility, module signatures or boot on a physical device.

## LineageOS game hints on Mayfly

Mayfly starts full HMBIRD at boot. Use `hmbird_boot=0` on the kernel
command line to skip automatic startup, or run
`echo 0 > /proc/hmbird_sched/scx_enable` as an administrator before
using a session controller or handing ownership to the Power HAL. See
[HMBIRD on Android 6.6](../../../Documentation/scheduler/hmbird.rst) for
the required privileges and recovery controls.

For automatic game hints, the companion [device patch](mayfly-power.patch)
targets `cupid-development/android_device_xiaomi_mayfly` at
`7428d6999fbc9298c6f6b8ba58efbbb89d7764b4` on `lineage-24.0-6.6`.
The [QTI power patch](qti-power-modes.patch) targets
`LineageOS/android_vendor_qcom_opensource_power` at
`a6984e1ec7774cbd1956346b1f74d8b578138729`. It makes the AIDL support
mask include the GAME and GAME_LOADING modes provided by the Mayfly
extension. Apply the device and board patches in the Mayfly project.
Apply the Power HAL patch in the QTI project. Keep the matching standalone
kernel checked out in the platform workspace.

From the LineageOS root with both repositories clean and Git signing configured

```sh
kernel="$PWD/kernel/platform/kernel-6.6/vendor/xiaomi/sm8450-kernel"
patch="$kernel/vendor/xiaomi/sm8450-build/mayfly-power.patch"
board="$kernel/vendor/xiaomi/sm8450-build/mayfly-board.patch"
power="$kernel/vendor/xiaomi/sm8450-build/qti-power-modes.patch"
git -C device/xiaomi/mayfly apply --check "$patch"
git -C device/xiaomi/mayfly apply --check "$board"
git -C vendor/qcom/opensource/power apply --check "$power"
git -C device/xiaomi/mayfly am -S -s "$patch" "$board"
git -C vendor/qcom/opensource/power am -S -s "$power"
export TARGET_MAYFLY_HMBIRD=true
source build/envsetup.sh
breakfast mayfly
m bacon
```

The flag selects the QTI Power HAL mode extension, init rules and vendor
policy together. Leave it unset when building for the stock kernel or a
different device. Keep the same value through product selection and build.
Without a mode extension the QTI patch preserves the original mask. Only one
`qtipower.mode_ext_lib` can be selected at a time.

The HAL forwards GAME and GAME_LOADING through a nonpersistent vendor
property. Either active hint keeps the request asserted. After boot,
vendor init writes the request to `/proc/hmbird_sched/power_mode`. Service
exit or restart clears it. Existing SCX policies and manual profiles have
priority. A rejected request requires another game hint to retry. These
hints carry no PID. The scheduler follows the Android top-app cpuset.
For explicit render-group telemetry use a manual session on a free policy.

With an authorized administrative shell, inspect these values before,
during and after a game that reports Android game mode

```sh
getprop vendor.power.hmbird.active
cat /proc/hmbird_sched/power_mode
cat /sys/kernel/sched_ext/root/ops
cat /proc/hmbird_sched/hmbird_stats
cat /proc/hmbird_sched/cpu_cluster_masks
```

The property reports the request. Confirm ownership using `power_mode` and
`root/ops`. After the last hint clears, `power_mode` should read 0. If the
framework fails to signal an exit, an administrator can stop HMBIRD with
`echo 0 > /proc/hmbird_sched/scx_enable`. Keep SELinux enforcing. Check
the built vendor init file, the HAL selection and device policy if the
property changes while the scheduler remains inactive.

## Reducing log volume on LineageOS

The kernel keeps MGLRU as the Waipio default. CAST is available for
comparison with `lru_cast=1`. See [Mayfly performance controls](mayfly.md#performance-controls).

Two companion patches cover logging in Android userspace. Apply the
[loader patch](quiet-modprobe.patch) in the SM8450 common device project.
It passes `-q` to the two boot module loaders. Module order, dependencies,
parallelism, exit codes and warning/error reporting are preserved. The
[Mayfly patch](mayfly-sensor-logging.patch) sets the minimum log level
for `sensors` and `libsensor-ssccalapi` to warning. Both tags are device-wide.
Sampling and the display power notification path remain enabled.

From the ROM checkout root, set `build_dir` to this directory and run

```sh
build_dir="$PWD/kernel/platform/kernel-6.6/vendor/xiaomi/sm8450-kernel/vendor/xiaomi/sm8450-build"
git -C device/xiaomi/sm8450-common apply --check "$build_dir/quiet-modprobe.patch"
git -C device/xiaomi/mayfly apply --check "$build_dir/mayfly-sensor-logging.patch"
git -C device/xiaomi/sm8450-common apply "$build_dir/quiet-modprobe.patch"
git -C device/xiaomi/mayfly apply "$build_dir/mayfly-sensor-logging.patch"
```

The patch bases are `7c191bb2d19d9c8d03371fe7fa38be0906fa05bd` for
sm8450-common and `7428d6999fbc9298c6f6b8ba58efbbb89d7764b4` for mayfly
in the cupid-development projects. Rebuild the ROM for these two changes.
