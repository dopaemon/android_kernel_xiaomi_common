#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Run from a shell authorized to control the system scheduler.
set -eu
h=/proc/hmbird_sched
s=/sys/kernel/sched_ext
fail()
{
	printf '%s\n' "$*" >&2
	exit 1
}

usage()
{
	cat >&2 <<'USAGE'
Usage: hmbird.sh status | check | on | partial | off
       hmbird.sh fps auto|30..240
       hmbird.sh game PACKAGE|TGID|0
       hmbird.sh session PACKAGE|TGID
USAGE
	exit 2
}

resolve_game()
{
	case "$1" in
	''|-*|*[!0-9A-Za-z_.:]*)
		fail "Invalid PID or Android process name"
		;;
	*[!0-9]*)
		pids=$(pidof "$1") || fail "Start $1 first"
		case "$pids" in
		''|*[!0-9]*) fail "Select one process by TGID" ;;
		esac
		;;
	0) pids=0 ;;
	0*) fail "Use a decimal PID without leading zeroes" ;;
	*) pids=$1 ;;
	esac
}

start()
{
	if [ "$(cat "$h/scx_enable")" = 1 ]; then
		[ "$(cat "$h/partial_ctrl")" = "$1" ] || fail "Run off before changing mode"
		return
	fi
	[ "$(cat "$s/state")" = disabled ] || fail "sched_ext is already in use"
	echo "$1" > "$h/partial_ctrl"
	echo 1 > "$h/scx_enable"
	[ "$(cat "$h/scx_enable")" = 1 ] || fail "HMBIRD did not start"
}

# Read only. The two sequence samples identify a registration racing the check.
check()
{
	before=$(cat "$s/enable_seq")
	state=$(cat "$s/state")
	ops=$(cat "$s/root/ops")
	active=$(cat "$h/scx_enable")
	partial=$(cat "$h/partial_ctrl")
	game=$(cat "$h/game_pid")
	power=$(cat "$h/power_mode")
	heartbeat=$(cat "$h/heartbeat_enable")
	printf 'sched_ext %s %s\n' "$state" "${ops:-none}"
	printf 'enabled %s partial %s power_mode %s game_pid %s heartbeat %s\n' \
		"$active" "$partial" "$power" "$game" "$heartbeat"
	if command -v getprop >/dev/null 2>&1; then
		request=$(getprop vendor.power.hmbird.active 2>/dev/null || true)
		printf 'power_request %s\n' "${request:-unknown}"
	fi
	# The first panel event can arrive well after the scheduler starts.
	grep -E '^(panel_hz|fps|follow_panel|heartbeat_timeout) ' "$h/hmbird_stats"
	cat "$h/cpu_cluster_masks"
	for policy in /sys/devices/system/cpu/cpufreq/policy*; do
		[ -d "$policy" ] || continue
		cpus=$(cat "$policy/related_cpus" 2>/dev/null || true)
		governor=$(cat "$policy/scaling_governor" 2>/dev/null || true)
		printf '%s cpus %s governor %s\n' "${policy##*/}" \
			"${cpus:-unknown}" "${governor:-unknown}"
	done
	[ "$before" = "$(cat "$s/enable_seq")" ] &&
	[ "$state" = "$(cat "$s/state")" ] ||
		fail "Scheduler changed during the check. Retry."
	case "$state:$ops:$active" in
	enabled:hmbird:1|disabled::0) ;;
	enabled:hmbird:0) fail "Inconsistent HMBIRD state" ;;
	enabled:*:0) printf 'Another sched_ext policy is running\n' ;;
	*) fail "Scheduler state is changing or inconsistent. Retry." ;;
	esac
}

[ -r "$h/scx_enable" ] || fail "HMBIRD controls unavailable or access denied"
case "${1:-}" in
check)
	[ "$#" = 1 ] || usage
	check
	;;
status)
	[ "$#" = 1 ] || usage
	cat "$h/hmbird_stats"
	printf 'game_pid %s\n' "$(cat "$h/game_pid")"
	printf 'sched_ext %s %s\n' "$(cat "$s/state")" "$(cat "$s/root/ops")"
	;;
on|partial)
	[ "$#" = 1 ] || usage
	if [ "$1" = partial ]; then start 1; else start 0; fi
	;;
off)
	[ "$#" = 1 ] || usage
	echo 0 > "$h/scx_enable"
	echo 0 > "$h/game_pid"
	;;
fps)
	[ "$#" = 2 ] || usage
	case "$2" in
	auto) echo 1 > "$h/slim_walt/follow_panel" ;;
	''|*[!0-9]*) usage ;;
	*) echo "$2" > "$h/slim_walt/frame_per_sec" ;;
	esac
	;;
game)
	[ "$#" = 2 ] || usage
	resolve_game "$2"
	echo "$pids" > "$h/game_pid"
	;;
session)
	[ "$#" = 2 ] && [ "$2" != 0 ] || usage
	[ "$(cat "$s/state")" = disabled ] || fail "sched_ext is already in use"
	[ "$(cat "$h/game_pid")" = 0 ] || fail "Clear the current game profile first"
	[ -w "$h/session" ] || fail "Session control unavailable"
	resolve_game "$2"
	# The open descriptor binds cleanup to this controller and registration.
	exec 9>"$h/session"
	trap 'exec 9>&-' EXIT
	trap 'exit 1' HUP INT TERM
	echo "$pids" >&9
	sequence=$(cat "$s/enable_seq")
	while [ "$(cat "$h/game_pid")" = "$pids" ] &&
	      [ "$(cat "$s/enable_seq")" = "$sequence" ] &&
	      [ "$(cat "$h/scx_enable")" = 1 ]; do
		echo "$pids" >&9
		sleep 2 9>&-
	done
	;;
*) usage ;;
esac
