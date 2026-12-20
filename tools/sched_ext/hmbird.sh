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
Usage: hmbird.sh status | on | partial | off
       hmbird.sh fps auto|30..240
       hmbird.sh game PACKAGE|TGID|0
       hmbird.sh session PACKAGE|TGID
USAGE
	exit 2
}

set_game()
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
	*) pids=$1 ;;
	esac
	echo "$pids" > "$h/game_pid"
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

finish_session()
{
	trap - EXIT HUP INT TERM
	if [ "$(cat "$h/scx_enable")" = 1 ] &&
	   [ "$(cat "$s/enable_seq")" = "$sequence" ]; then
		echo 0 > "$h/scx_enable"
	fi
	if [ "$(cat "$h/game_pid")" = "$game" ]; then
		echo 0 > "$h/game_pid"
	fi
}

[ -r "$h/scx_enable" ] || fail "HMBIRD controls unavailable or access denied"
case "${1:-}" in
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
	set_game "$2"
	;;
session)
	[ "$#" = 2 ] && [ "$2" != 0 ] || usage
	[ "$(cat "$s/state")" = disabled ] || fail "sched_ext is already in use"
	[ "$(cat "$h/game_pid")" = 0 ] || fail "Clear the current game profile first"
	[ -r "$s/enable_seq" ] || fail "Missing sched_ext generation counter"
	set_game "$2"
	game=$(cat "$h/game_pid")
	[ "$game" != 0 ] || fail "Process exited"
	sequence=none
	trap finish_session EXIT
	trap 'exit 1' HUP INT TERM
	start 0
	sequence=$(cat "$s/enable_seq")
	echo 1 > "$h/heartbeat_enable"
	while [ "$(cat "$h/game_pid")" = "$game" ] &&
	      [ "$(cat "$s/enable_seq")" = "$sequence" ] &&
	      [ "$(cat "$h/scx_enable")" = 1 ]; do
		echo 1 > "$h/heartbeat"
		sleep 2
	done
	;;
*) usage ;;
esac
