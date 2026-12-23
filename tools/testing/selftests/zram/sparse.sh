#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Only use a device created by this test. Leave the global budget intact.
set -eu

skip()
{
	echo "1..0 # SKIP $*"
	exit 4
}

fail()
{
	echo "not ok 1 - $*"
	exit 1
}

echo "TAP version 13"
ctl=/sys/class/zram-control
budget=/proc/sys/vm/zram_recomp_immediate
[ "$(id -u)" = 0 ] && [ -r "$ctl/hot_add" ] || skip "requires zram-control and root"
[ -r "$budget" ] && [ "$(cat "$budget")" -ge 1 ] || skip "no immediate recompression"
for cmd in awk cmp dd mktemp; do
	command -v "$cmd" >/dev/null || skip "requires $cmd"
done

tmp=$(mktemp -d)
id=
cleanup()
{
	if [ -n "$id" ]; then
		echo 1 > "$z/reset" || :
		echo "$id" > "$ctl/hot_remove" || :
	fi
	rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
id=$(cat "$ctl/hot_add") || skip "cannot allocate test device"
z=/sys/block/zram$id
dev=/dev/zram$id
[ -b "$dev" ] || skip "device node missing"
[ -w "$z/recomp_algorithm" ] || skip "no secondary compressors"
[ "$(cat "$z/initstate")" = 0 ] && [ "$(cat "$z/disksize")" = 0 ] ||
	fail "new device already initialized"
echo lz4 > "$z/comp_algorithm" || skip "no lz4"
echo "algo=zstd priority=1" > "$z/recomp_algorithm" || skip "no zstd"

# A deterministic printable alphabet leaves little redundancy for LZ4
# matches while Zstd can still reduce the character width.
LC_ALL=C awk 'BEGIN {
	x = 123
	for (i = 0; i < 65536; i++) {
		x = (x * 16807) % 2147483647
		printf "%c", 32 + (x % 64)
	}
}' > "$tmp/data"

echo "1..1"
for slot in 1 2 3; do
	if [ "$slot" -ne 1 ]; then
		echo 1 > "$z/reset"
		echo lz4 > "$z/comp_algorithm"
		echo "algo=zstd priority=$slot" > "$z/recomp_algorithm"
	fi
	echo 4M > "$z/disksize"
	[ "$(cat "$z/disksize")" = 4194304 ] || fail "userspace size rejected"
	dd if="$tmp/data" of="$dev" bs=65536 count=1 conv=fsync 2>/dev/null ||
		fail "write at priority $slot"
	set -- $(cat "$z/mm_stat")
	[ "$1" = 65536 ] || fail "short write"
	if [ "$slot" -eq 1 ]; then
		first=$2
		[ "$first" -lt "$1" ] || fail "reference compressor ineffective"
	else
		[ "$first" = "$2" ] || fail "sparse priority $slot skipped"
	fi
	dd if="$dev" of="$tmp/read" bs=65536 count=1 2>/dev/null ||
		fail "read at priority $slot"
	cmp "$tmp/data" "$tmp/read" || fail "data mismatch at priority $slot"
done
echo "ok 1 - explicit sizing and sparse immediate recompression"
