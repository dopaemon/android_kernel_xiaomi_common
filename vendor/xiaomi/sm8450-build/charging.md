<!-- SPDX-License-Identifier: GPL-2.0-only -->
# Wired charge inhibition on Xiaomi boards

The Waipio driver can ask the charger firmware to stop charging the battery while
leaving USB input available. A successful request confirms a zero fast
charge current (FCC) reading. Actual battery current depends on the charger,
firmware and system load. A weak supply can still leave the battery
discharging. Electrical isolation of the pack has not been established.

## Board audit

The baseline is the pre-change DoraCore build `e39b4e12f2ef`. The table
counts all 49 matching base DTB and overlay combinations, including GPU
and panel variants. Each device has one distinct charger configuration
across its variants. The first cell of `xiaomi,miboard-id` is in hex.
The second cell is zero.

| Device | SoC | Board ID | Combinations | Shutdown (mV) | Reverse TX | SOC update | Dual panel |
| --- | --- | --- | ---: | ---: | --- | --- | --- |
| cupid | SM8450 | 0x02 | 9 | 3350 | yes | no | no |
| zeus | SM8450 | 0x01 | 3 | 3350 | yes | no | no |
| mayfly (Xiaomi 12S) | SM8475 | 0x0c | 12 | 3150 | yes | no | no |
| diting | SM8475 | 0x0a | 4 | 3350 | no | no | no |
| mondrian | SM8475 | 0x0e | 4 | 3350 | no | no | no |
| thor | SM8475 | 0x06 | 4 | 3350 | yes | yes | no |
| unicorn | SM8475 | 0x08 | 4 | 3350 | yes | no | no |
| zizhan | SM8475 | 0x05 | 4 | 3350 | no | yes | yes |
| marble | SM7475 | 0x0f | 5 | 3350 | no | yes | no |

All use `qcom,waipio-battery-charger` under the PMIC GLINK device. The DT
thermal mitigation table is 3000000, 1500000, 1000000 and 500000 µA.
The shared `idt9415.bin` firmware name does not establish the presence of
wireless hardware. Reverse TX, SOC update and panel flags come directly
from the charger node. Ziyi is outside the enabled targets.

The shared [waipio_perf.config](../../../arch/arm64/configs/vendor/waipio_perf.config)
builds `qti_pmic_glink.ko` and `qti_battery_charger_main.ko` as modules.
Both are in the normal and recovery load lists. The default configuration
enables MI_CHARGER_M81 and MI_WIRELESS for SM8450 and SM8475. Marble
uses [marble_charger.config](../../../arch/arm64/configs/vendor/marble_charger.config)
to disable both. Its ADSP expects the original Xiaomi property numbers,
including `XM_PROP_THERMAL_BOARD_TEMP` at 8 and `XM_PROP_INPUT_SUSPEND`
at 39. Sending M81 property numbers can crash the ADSP during boot.
Select `target_product=marble` for the entire Kleaf build, including
the recovery modules. Keep the device's charger and kernel together.

All three platforms enable BQ_FUEL_GAUGE, BQ_FG_UPDATE and
MI_THERMAL_MULTI_CHARGE. The latter supplies the thermal charger
attributes independently of the PMIC GLINK property layout.
BQ_FG_2S, XM_POWER_SUPPLY and the standalone LN8000 and SC8551A pump
drivers are off. No pump driver, new module or additional load entry is
needed. The SM7475 device tree inherits the SM8475 charger definition.

## SM7450 and the Ziyi charger

Ziyi has a separate charger stack. The GLINK battery node is disabled.
The [Ziyi overlay](../../../arch/arm64/boot/dts/vendor/qcom/l9ds_charger.dtsi)
uses a BQ2589x-compatible switch charger, two LN8000 pumps, the BQ27Z561
gauge and RT1711H USB PD. Its `xiaomi,battmngr` node opts in with
`xiaomi,usb-charge-inhibit` and four additional IIO channels. Keep the
DT and provider modules together.

Use [ziyi_charger.config](../../../arch/arm64/configs/vendor/ziyi_charger.config)
as a fragment with an ARM64 Diwali configuration that provides IIO,
I2C, Type-C, GPIO and the battery manager dependencies. The fragment
selects only the charger stack. This tree still lacks the complete
Diwali base platform and has no standalone Ziyi boot image target.
Leave this fragment out of the Waipio and Cape builds.

The three controls below share the same polarity on both platforms.
On Ziyi the manager requires wired input, a healthy gauge reading and
both pumps already in standby. It rejects an active PPS session. The
request holds the pumps in standby and clears the main charger enable
bit. The driver checks the hardware before reporting success. Other
charger requests remain in force, including a thermal stop. Release
restores the current normal switch-charger request before dropping the
pump holds. Hardware errors trigger recovery. During recovery, read
errors indicate that the state is uncertain.

The Ziyi overlay has been combined with Diwali, Diwali-P and Diwali LTE
reference bases. The manager, controls and fault paths have been tested
with simulated providers. Physical validation of the regulator, pumps,
gauge and USB input remains necessary.

## Control contract

Use a matching kernel, modules and DT images. The GLINK driver requires the
Waipio compatible and the `xiaomi,usb-charge-inhibit` property. It boots
with inhibition off. Use one policy owner and one of these interfaces.

| File | Inhibit | Release |
| --- | ---: | ---: |
| `/sys/class/power_supply/battery/battery_charging_enabled` | 0 | 1 |
| `/sys/class/qcom-battery/charging_enabled` | 0 | 1 |
| `/sys/class/qcom-battery/bypass_charge` | 1 | 0 |

All three expose one request. Prefer the first file for LineageOS. On a
legacy DT the first file is absent and the old `bypass_charge` loop varies
the USB input limit through MTBF. Do not use the presence of that class
file alone to infer firmware support.

The GLINK driver uses the existing [Xiaomi FCC property](https://github.com/MiCode/Xiaomi_Kernel_OpenSource/blob/mayfly-s-oss/drivers/power/supply/qti_battery_charger.c#L1630-L1648)
(`BATT_CONSTANT_CURRENT`, ID 12, µA). It checks USB, wireless, reverse
boost on equipped devices, input suspension, VBUS and actual battery
telemetry. The battery must be present and healthy, at least 1% charged
and above its DT shutdown voltage. A manual MTBF setting conflicts with
inhibition. The driver rechecks conditions after writing zero, verifies
FCC readback and watches for changes through notifications and a five-second
delayed check. Checks run while the kernel can execute work.

Losing eligibility, a GLINK restart, power-off or driver removal triggers
release. Reconnect does not automatically opt in again. Release reinstates
the latest independent AP FCC request combined with any enabled
`restrict_chg` cap, even if that request was zero. With no such request
the AP releases its vote with the existing -1 convention. Thermal,
charging IC and firmware policies continue to apply. The driver leaves
USB ICL, `input_suspend` and the thermal level alone. The Waipio firmware
property ceiling still excludes `BATT_CHG_CTRL_EN` and later IDs.

Treat errors as a failed operation. A rejected or unverifiable zero vote
never falls back to limiting USB input. Reads can fail during a link
outage or while waiting for a release acknowledgment. The bound driver
retries failed releases. Wait for recovery and reread the control. For
details see the [sysfs ABI](../../../Documentation/ABI/testing/sysfs-class-qcom-battery).

## Verify before enabling ROM policy

1. Build the target with the updated device trees and charger module. Run
   [validate-waipio.py](../../../arch/arm64/boot/dts/vendor/tools/validate-waipio.py)
   for the 11 standard base and overlay pairs. It checks the charger
   compatible, capability, voltage, thermal table and board flags.
2. On a test phone with an approved supply and a healthy battery at
   moderate charge, inspect the default state. The
   [selftest](../../../tools/testing/selftests/drivers/xiaomi-charger/bypass.sh)
   reads the controls by default. It returns the kselftest skip code 4
   if the controls are absent.
3. For the optional write test, keep other charge policy writers idle.
   Run in an authorized root shell. The test skips an existing inhibit
   request and attempts to release its own request on exit.

```sh
adb push tools/testing/selftests/drivers/xiaomi-charger/bypass.sh /data/local/tmp/
adb shell su -c 'sh /data/local/tmp/bypass.sh'
adb shell su -c 'XIAOMI_BYPASS_TEST=1 sh /data/local/tmp/bypass.sh'
```

4. Independently compare `usb/online`, `battery/constant_charge_current`,
   `battery/current_now`, `battery/status`, charge counter and temperature
   before, during and after a supervised cycle. Use an inline USB meter to
   check input power at idle and under a repeatable load. Verify the gauge
   sign convention on the device and allow for averaging. Confirm that
   USB stays online, net pack charging stops and normal charging can resume.
   Repeat on cable removal and reconnection. Record the charger, firmware
   and device. Do not advertise bypass on an unverified combination.

## Later LineageOS integration

The reviewed [LineageOS health HAL](https://github.com/LineageOS/android_hardware_lineage_interfaces/blob/17defbdde35213d2fe2cb64815b128b0b690b10f/health/aidl/default/ChargingControl.cpp#L23-L41)
probes `battery_charging_enabled` first and associates it with
`TOGGLE | BYPASS` if readable and writable. Its `input_suspend` fallback
only supports toggle. The [shared device configuration](https://github.com/cupid-development/android_device_xiaomi_sm8450-common/blob/7c191bb2d19d9c8d03371fe7fa38be0906fa05bd/common.mk#L258-L262)
currently sets `charging_control_supports_bypass` to false. The HAL uses
the detected node's mode when probing automatically, and the configured
flags when using an explicit path.

For a validated product with matching images, configure the existing
`vendor.lineage.health-service.default` in the device project. Replace
the old false setting for that product. An explicit path uses the HAL's
default enabled value 1 and disabled value 0.

```make
$(call soong_config_set,lineage_health,charging_control_charging_path,/sys/class/power_supply/battery/battery_charging_enabled)
$(call soong_config_set_bool,lineage_health,charging_control_supports_toggle,true)
$(call soong_config_set_bool,lineage_health,charging_control_supports_bypass,true)
```

The kernel attribute defaults to mode 0644 with root ownership. In the
ROM, resolve `readlink -f /sys/class/power_supply/battery` on the target
and verify the battery uevent path. Grant the system health service
read/write access to this attribute alone through ueventd (0660, system
system) and a matching, narrowly scoped SELinux label and HAL rule.
The existing permission for `qcom-battery/input_suspend` does not cover it.
Verify access with SELinux enforcing and check the selected node with
`adb shell dumpsys vendor.lineage.health.IChargingControl/default`.
Do not set an explicit path on builds that can boot an older DT without
that file. Keep percentage thresholds and the decision to resume a
session in the ROM.
