#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
# Prepare the recovery-only installer after the selected payload is complete.
set -euo pipefail
src=$(cd "$(dirname "$0")" && pwd)
cd "${1:?missing AK3 directory}"
case ${2:-} in
  6.6) [[ -s system_dlkm.img ]] || { echo 'Missing system_dlkm.img' >&2; exit 1; } ;;
  5.10) [[ ! -e system_dlkm.img ]] || { echo 'Unexpected system_dlkm.img' >&2; exit 1; } ;;
  *) exit 1 ;;
esac
for f in anykernel.sh doracore-info.txt tools/ak3-core.sh tools/magiskboot tools/busybox tools/lptools_static tools/httools_static \
         boot-files/Image vendor_boot-files/dtb dtbo.img vendor_dlkm.img \
         vendor_boot_modules/{modules.dep,modules.load,*.ko}; do
  [[ -f "$f" && -s "$f" ]] || { echo "Missing or empty $f" >&2; exit 1; }
done
[[ ! -e vendor_dlkm.img.prop_offset && ! -e system_dlkm.img.prop_offset ]]
if [[ -e compact || -L compact ]]; then
  [[ $2 == 6.6 && -d compact && ! -L compact ]] &&
    grep -Fxq 'device.name1=marble' anykernel.sh &&
    grep -Fxq 'DEVICE=marble;' anykernel.sh ||
    { echo 'Unexpected compact payload' >&2; exit 1; }
  for f in vendor_dlkm.img system_dlkm.img; do
    [[ -f compact/$f && ! -L compact/$f ]] ||
      { echo "Missing compact/$f" >&2; exit 1; }
    size=$(stat -c %s "compact/$f")
    full=$(stat -c %s "$f")
    (( size > 4096 && size < full && size % 4096 == 0 )) &&
      [[ $(tail -c 64 "compact/$f" | head -c 4) == AVBf ]] ||
      { echo "Invalid compact/$f" >&2; exit 1; }
  done
fi
for f in vendor_boot_modules/{modules.alias,modules.softdep}; do
  [[ -f "$f" ]] || { echo "Missing $f" >&2; exit 1; }
done
while IFS= read -r mod || [[ -n "$mod" ]]; do
  [[ "$mod" =~ ^[a-zA-Z0-9_.+-]+$ && -s "vendor_boot_modules/$mod.ko" ]] ||
    { echo "Missing vendor ramdisk module $mod" >&2; exit 1; }
done < vendor_boot_modules/modules.load

cp "$src/sm8450_flash.sh" tools/doracore-flash.sh
printf '%s\n' "$2" > kernel-series
for f in anykernel.sh tools/doracore-flash.sh; do sh -n "$f"; done

# Check the entire payload before offering the OC menus. The ramdisk data
# gets a second check after extraction from the newly repacked vendor_boot.
(
  cd vendor_boot_modules
  sha256sum -- * > ../ramdisk.sha256
)
find . -type f ! -path './.git/*' ! -name 'payload.sha256' -print0 |
  LC_ALL=C sort -z | xargs -0 sha256sum > payload.sha256
sha256sum -c --quiet payload.sha256
