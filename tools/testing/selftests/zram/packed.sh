#!/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Use a newly allocated zram device and a disposable loop backing file.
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

echo 'TAP version 13'
[ "$(id -u)" -eq 0 ] || skip "root required"
ctl=/sys/class/zram-control
[ -r "$ctl/hot_add" ] || skip "zram-control unavailable"
for c in losetup truncate dd awk cmp blkdiscard mktemp; do
	command -v "$c" >/dev/null || skip "$c required"
done
dir=$(mktemp -d)
id=
loop=
cleanup()
{
	if [ -n "$id" ]; then
		echo 1 > "$z/reset" || :
		echo "$id" > "$ctl/hot_remove" || :
	fi
	if [ -n "$loop" ]; then
		losetup -d "$loop" || :
	fi
	rm -rf "$dir"
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
id=$(cat "$ctl/hot_add") || skip "cannot create a zram device"
z=/sys/block/zram$id
dev=/dev/zram$id
[ -b "$dev" ] && [ -w "$z/writeback_packing" ] || skip "packed writeback unavailable"
[ -r "$z/zms_stat" ] || skip "zms_stat unavailable"
truncate -s 16M "$dir/backing"
loop=$(losetup -f) || skip "no free loop device"
if ! losetup "$loop" "$dir/backing"; then
	loop=
	skip "cannot attach backing file"
fi

echo '1..1'
echo 1 > "$z/reset"
echo "$loop" > "$z/backing_dev"
echo 16M > "$z/disksize"
echo 1 > "$z/writeback_packing"
echo 1 > "$z/writeback_prefetch"

stat_value()
{
	awk -v k="$1" '$1 == k {print $2}' "$z/zms_stat"
}

# Each 4 KiB page is different and contains a repeated 256-byte prefix.
awk 'BEGIN {
	for (p = 1; p <= 256; p++) {
		prefix = sprintf("%0256d", p)
		for (i = 0; i < 16; i++)
			printf "%s", prefix
	}
}' > "$dir/original"
dd if="$dir/original" of="$dev" bs=4096 conv=fsync 2>/dev/null
echo 1 > "$z/writeback_limit_enable"
echo 1 > "$z/writeback_limit"
if echo 'page_indexes=0-255' > "$z/writeback" 2>/dev/null; then
	fail "ignored one-block write limit"
fi
[ "$(stat_value blocks)" = 1 ] || fail "physical block accounting"
[ "$(stat_value slots)" -ge 2 ] || fail "no packing"
[ "$(cat "$z/writeback_limit")" = 0 ] || fail "quota accounting"
echo 0 > "$z/writeback_limit_enable"
echo 'page_indexes=0-255' > "$z/writeback"
echo 0 > "$z/writeback_packing"
[ "$(stat_value slots)" = 256 ] || fail "incomplete writeback"

# Direct reads must reach the device even if the host page cache is warm.
dd if="$dev" of="$dir/readback" bs=4096 count=256 iflag=direct 2>/dev/null
cmp "$dir/original" "$dir/readback" || fail "data mismatch"
[ "$(stat_value hits)" -gt 0 ] || fail "no neighbor reuse"
[ "$(stat_value reads)" -lt 256 ] || fail "no I/O saving"
[ "$(stat_value errors)" = 0 ] || fail "unexpected read failure"
blkdiscard "$dev"
[ "$(stat_value blocks)" = 0 ] || fail "block reference leak"
[ "$(stat_value slots)" = 0 ] || fail "slot reference leak"
echo 'ok 1 - zram packing, quota, neighbor reads and discard'
