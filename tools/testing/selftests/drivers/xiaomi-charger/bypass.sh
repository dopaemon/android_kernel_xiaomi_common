#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run with XIAOMI_BYPASS_TEST=1 to exercise one wired inhibit/release cycle.
# Use exclusive control of the charging policy for the duration of that test.

battery=/sys/class/power_supply/battery
usb=/sys/class/power_supply/usb
qcom=/sys/class/qcom-battery
enabled=$battery/battery_charging_enabled
inhibit=$qcom/bypass_charge

skip()
{
	echo "1..0 # SKIP $*"
	exit 4
}

fail()
{
	echo "not ok 1 - $*"
	echo "1..1"
	exit 1
}

matches()
{
	value=$(cat "$1") && [ "$value" = "$2" ]
}

check_state()
{
	matches "$enabled" "$1" &&
		matches "$qcom/charging_enabled" "$1" &&
		matches "$inhibit" "$((1 - $1))"
}

restore()
{
	# A timed out transaction may already have installed a vote.
	echo 1 > "$enabled" && check_state 1
}

cleanup()
{
	trap - EXIT HUP INT TERM
	if ! restore; then
		echo "# Cannot confirm release. Check $enabled and the charger log." >&2
		exit 1
	fi
}

echo "TAP version 13"
[ -e "$inhibit" ] && [ -e "$enabled" ] || skip "no Xiaomi charge inhibit support"
[ -r "$inhibit" ] && [ -r "$enabled" ] || skip "cannot read charging controls"
state=$(cat "$enabled") || fail "cannot read initial state"
case "$state" in
0|1) check_state "$state" || fail "inconsistent charging controls" ;;
*) fail "unexpected battery_charging_enabled value" ;;
esac

if [ "${XIAOMI_BYPASS_TEST:-0}" = 1 ]; then
	[ -w "$enabled" ] || skip "no write access"
	[ "$state" = 1 ] || skip "charge inhibition is already in use"
	matches "$usb/online" 1 || skip "no online USB supply"
	matches "$battery/present" 1 || skip "no battery"
	matches "$battery/health" Good || skip "battery health is not Good"
	matches "$qcom/input_suspend" 0 || skip "input is suspended"
	fcc=$(cat "$battery/constant_charge_current") || skip "cannot read FCC"
	[ "$fcc" -gt 0 ] || skip "no positive FCC at entry"

	trap cleanup EXIT
	trap 'exit 1' HUP INT TERM
	echo 0 > "$enabled" || fail "firmware or driver rejected inhibition"
	check_state 0 || fail "inhibit state disagrees across sysfs nodes"
	echo 1 > "$inhibit" || fail "repeated inhibit failed"
	check_state 0 || fail "repeated request changed the state"
	matches "$battery/constant_charge_current" 0 || fail "nonzero FCC"
	matches "$usb/online" 1 || fail "lost USB input"
	matches "$qcom/input_suspend" 0 || fail "input suspended"
	restore || fail "could not release charge inhibit"
	trap - EXIT HUP INT TERM
	echo "ok 1 - wired inhibit and release"
else
	echo "ok 1 - Xiaomi charging controls agree (read only)"
fi
echo "1..1"
