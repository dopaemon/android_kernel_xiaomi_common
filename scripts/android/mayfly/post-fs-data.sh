#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0
# Xiaomi 12S (mayfly), 8 GiB, 4 KiB pages. Run as root after sysfs is mounted.
# Do not wait for boot completion in the blocking post-fs-data stage.

thp=/sys/kernel/mm/transparent_hugepage
uksm=/sys/kernel/mm/uksm
status=0

selected() {
	IFS= read -r value < "$1" || return 1
	case "$value" in
		"$2"|*"[$2]"*) return 0 ;;
		*) return 1 ;;
	esac
}

apply_setting() {
	if [ -r "$1" ]; then
		selected "$1" "$2" && return 0
		if [ -w "$1" ] && printf '%s\n' "$2" > "$1" &&
		   selected "$1" "$2"; then
			return 0
		fi
	fi
	printf 'mayfly-mm: cannot set %s to %s\n' "$1" "$2" >&2
	return 1
}

apply_setting "$thp/hugepages-2048kB/enabled" never || status=1
apply_setting "$thp/defrag" defer+madvise || status=1
apply_setting "$thp/enabled" madvise || status=1
apply_setting "$thp/hugepages-64kB/enabled" madvise || status=1

# Changing the governor resets its scan ladder and CPU target.
# Do not start a stopped scanner if a required setting failed.
if [ -d "$uksm" ]; then
	apply_setting "$uksm/cpu_governor" quiet &&
		apply_setting "$uksm/max_cpu_percentage" 1 &&
		apply_setting "$uksm/sleep_millisecs" 100 &&
		apply_setting "$uksm/run" 1 || status=1
else
	printf 'mayfly-mm: UKSM sysfs unavailable\n' >&2
	status=1
fi
exit "$status"
