# SPDX-License-Identifier: GPL-2.0
# Recovery ash. AK3 has already matched the device and selected its boot slot.
# Only the commit phase may change a block device or logical partition.
slot_block() {
  local name="$1$SLOT" dir
  case "$1" in
    vendor_dlkm|system_dlkm) dir=/dev/block/mapper ;;
    boot|vendor_boot|dtbo) dir="/dev/block/by-name /dev/block/bootdevice/by-name" ;;
    *) return 1 ;;
  esac
  for dir in $dir; do
    if [ -b "$dir/$name" ]; then
      echo "$dir/$name"
      return 0
    fi
  done
  return 1
}

bytes() { stat -Lc %s "$1"; }
space_for() {
  local available
  available=$(df -Pk "$1" | awk 'END {print $4}')
  case "$available" in ''|*[!0-9]*) return 1;; esac
  [ "$available" -ge "$((($2 + 1023) / 1024))" ]
}

# Only accept the slot-specific raw mapping, never an unslotted alias or
# a live OTA snapshot. A mounted or stacked mapping cannot be resized safely.
check_mapping() {
  local node dm id holders slave
  node=$(readlink -f "$2") || return 1
  dm=/sys/class/block/${node##*/}
  [ "$(cat "$dm/dm/name")" = "$1$SLOT" ] || return 1
  holders=$(ls -A "$dm/holders") && [ -z "$holders" ] || return 1
  # A linear super mapping has physical backing. Stacked DM nodes may
  # represent snapshots even if there is no corresponding mapper alias.
  [ -r "$dm/slaves" ] || return 1
  for slave in "$dm"/slaves/*; do
    [ -e "$slave" ] && [ ! -d "$slave/dm" ] || return 1
  done
  id=$(cat "$dm/dev") && [ -n "$id" ] || return 1
  [ ! -e "/dev/block/mapper/$1$SLOT-cow" ] || return 1
  [ ! -e "/dev/block/mapper/$1$SLOT-base" ] || return 1
  [ ! -e "/dev/block/mapper/$1$SLOT-source" ] || return 1
  awk -v id="$id" '$3==id {bad=1} END {exit bad}' /proc/self/mountinfo
}

check_payload() {
  local mod boot line part
  cd "$AKHOME" || abort "Cannot open the installer directory."
  [ -s payload.sha256 ] && sha256sum -c payload.sha256 >/dev/null ||
    abort "Payload missing or damaged. Download the zip again."
  SERIES=$(cat kernel-series)
  case "$SERIES" in
    6.6) LOGICAL="vendor_dlkm system_dlkm" ;;
    5.10)
      [ ! -e system_dlkm.img ] || abort "Unexpected system_dlkm in a 5.10 package."
      LOGICAL=vendor_dlkm ;;
    *) abort "Unknown kernel series." ;;
  esac
  if [ -e compact ] || [ -L compact ]; then
    [ "$SERIES" = 6.6 ] && [ "$DEVICE" = marble ] &&
      [ -d compact ] && [ ! -L compact ] || abort "Unexpected compact payload."
    for part in $LOGICAL; do
      [ -f "compact/$part.img" ] && [ ! -L "compact/$part.img" ] &&
        awk -v path="./compact/$part.img" '$2 == path {n++} END {exit n != 1}' payload.sha256 ||
        abort "Missing or unchecked compact $part."
    done
  fi
  case "$SLOT" in _a|_b) ;; *) abort "Invalid A/B slot." ;; esac
  [ ! -d /postinstall/tmp ] && [ "$SLOT_SELECT" != inactive ] ||
    abort "Only active-slot recovery installs are supported."
  boot=$(slot_block boot) && [ "$(readlink -f "$BLOCK")" = "$(readlink -f "$boot")" ] ||
    abort "Slot and boot partition disagree."
  for mod in "$AKHOME"/vendor_boot_modules/*.ko; do
    [ -s "$mod" ] || abort "Empty or missing module payload."
  done
  [ -s vendor_boot_modules/modules.load ] && [ -s vendor_boot_modules/modules.dep ] ||
    abort "Missing vendor module lists."
  while IFS= read -r mod; do
    [ -s "$AKHOME/vendor_boot_modules/$mod.ko" ] ||
      abort "Missing module $mod."
  done < vendor_boot_modules/modules.load
  while IFS= read -r line; do ui_print "$line"; done < doracore-info.txt
  ui_print "Target slot $SLOT"
}

preflight() {
  local part dev size needed growth=0 free flags seen="" node
  local compact=0 fits=1 small
  PARTS="$LOGICAL dtbo vendor_boot boot"
  DLKM_DIR=$AKHOME
  if [ -d "$AKHOME/compact" ]; then compact=1; fi
  WORK="$AKHOME/doracore"
  mkdir "$WORK" || abort "Cannot create staging directory."
  if [ "$SERIES" = 5.10 ] && slot_block system_dlkm >/dev/null; then
    abort "A system_dlkm partition is present. Check the ROM kernel series."
  fi
  for part in $PARTS; do
    dev=$(slot_block "$part") || abort "Missing $part$SLOT. Check ROM layout and recovery mappings."
    node=$(readlink -f "$dev") || abort "Cannot resolve $dev."
    case " $seen " in *" $node "*) abort "Duplicate block target $dev." ;; esac
    seen="$seen $node"
    size=$(blockdev --getsize64 "$dev") && [ "$size" -gt 0 ] ||
      abort "Cannot determine $dev capacity."
    echo "$size" > "$WORK/$part.size" || abort "Cannot record partition size."
    case "$part" in
      boot|vendor_boot) continue ;;
      dtbo)
        [ "$(bytes "$AKHOME/dtbo.img")" -eq "$size" ] ||
          abort "DTBO image does not match $dev capacity."
        continue ;;
    esac
    check_mapping "$part" "$dev" ||
      abort "Unsafe $part mapping. Check mounts and finish any OTA first."
    needed=$(bytes "$AKHOME/$part.img") || abort "Missing $part image."
    [ "$needed" -gt 0 ] && [ $((needed % 4096)) -eq 0 ] ||
      abort "Invalid $part size."
    ui_print "$part$SLOT capacity $size bytes, full image $needed bytes"
    if [ "$needed" -gt "$size" ]; then growth=$((growth + needed - size)); fi
    if [ "$compact" = 1 ]; then
      small=$(bytes "$AKHOME/compact/$part.img") || abort "Missing compact $part image."
      [ "$small" -gt 4096 ] && [ "$small" -lt "$needed" ] &&
        [ $((small % 4096)) -eq 0 ] || abort "Invalid compact $part geometry."
      ui_print "$part$SLOT compact image $small bytes"
      if [ "$small" -gt "$size" ] || [ $((size % 4096)) -ne 0 ]; then fits=0; fi
    fi
  done
  if [ "$growth" -gt 0 ]; then
    free=$(lptools_static free 2>&1) || abort "Cannot query super capacity."
    free=$(echo "$free" | awk '/Free space:/ {print $3} /^[0-9]+$/ {print $1}')
    case "$free" in ''|*[!0-9]*) abort "Unknown super capacity." ;; esac
    ui_print "super needs $growth extra bytes, $free bytes available"
    if [ "$free" -lt "$growth" ]; then
      [ "$compact" = 1 ] && [ "$fits" = 1 ] ||
        abort "Not enough space in super. No partitions changed."
      DLKM_DIR="$AKHOME/compact"
      ui_print "Using compact Marble modules. Keeping both partition sizes." \
        "Optional network, USB and debug modules are omitted."
    fi
  fi
  # Keep the ROM's AVB policy. Do not modify installed vbmeta partitions.
  flags=$(httools_static disable-flags) || abort "Cannot check ROM verification policy."
  [ "$flags" = disabled ] ||
    abort "This ROM needs a matching signed image set. No partitions changed."
}

# Preserve the exact original lengths, including padding and any AVB footers.
backup_partitions() {
  local part dev size total=0 root=/tmp scratch
  for part in $PARTS; do
    size=$(cat "$WORK/$part.size") || abort "Cannot read $part size."
    total=$((total + size))
  done
  scratch=$(cat "$WORK/boot.size") || abort "Missing boot size."
  size=$(cat "$WORK/vendor_boot.size") || abort "Missing vendor_boot size."
  # Two unpacked copies and the staged image must coexist during checks.
  scratch=$((2 * scratch + 3 * size + 67108864))
  if [ "$DLKM_DIR" != "$AKHOME" ]; then
    for part in $LOGICAL; do
      size=$(cat "$WORK/$part.size") || abort "Missing $part size."
      scratch=$((scratch + size))
    done
  fi
  umask 077
  if mountpoint -q /data && [ -d /data/media/0 ] &&
     space_for /data "$((total + 16777216))" &&
     mkdir -p /data/DoraCore && [ ! -L /data/DoraCore ]; then
    root=/data/DoraCore
  else
    scratch=$((scratch + total))
    ui_print "Temporary backup only. Pull it with adb before reboot."
  fi
  space_for "$WORK" "$scratch" || abort "Not enough recovery workspace."
  BACKUP=$(mktemp -d "$root/DoraCore$SLOT.XXXXXX") || abort "Cannot create backup."
  ui_print "Backup directory" "$BACKUP"
  printf '%s\n' "$DEVICE $SLOT $SERIES" > "$BACKUP/target" || abort "Cannot save target."
  for part in $PARTS; do
    dev=$(slot_block "$part") || abort "Missing $part during backup."
    dd if="$dev" of="$BACKUP/$part.img" bs=1048576 conv=fsync &&
      [ "$(bytes "$BACKUP/$part.img")" = "$(cat "$WORK/$part.size")" ] &&
      cmp -s "$dev" "$BACKUP/$part.img" ||
      abort "Could not verify backup of $part."
  done
  (cd "$BACKUP" && sha256sum target *.img > SHA256SUMS && sha256sum -c SHA256SUMS) >/dev/null ||
    abort "Could not verify backup checksums."
  umask 022
}

u32() { od -An -tu4 -j "$2" -N4 "$1" | tr -d ' \n'; }

# A few ports truncate the size of a single fragment in the v4 table.
# Repair only the scratch file, never the partition or the saved original.
prepare_vendor_header() {
  local file="$1" page rd hdr dt count entry table off old octets
  [ "$(head -c 8 "$file")" = VNDRBOOT ] && [ "$(u32 "$file" 8)" = 4 ] ||
    abort "Expected a v4 vendor_boot."
  page=$(u32 "$file" 12)
  rd=$(u32 "$file" 24)
  hdr=$(u32 "$file" 2096)
  dt=$(u32 "$file" 2100)
  table=$(u32 "$file" 2112)
  count=$(u32 "$file" 2116)
  entry=$(u32 "$file" 2120)
  case "$page" in 2048|4096|8192|16384) ;; *) abort "Invalid vendor page size." ;; esac
  [ "$hdr" = 2128 ] && [ "$rd" -gt 0 ] && [ "$dt" -gt 0 ] &&
    [ "$count" -gt 0 ] && [ "$entry" = 108 ] && [ "$table" -eq $((count * entry)) ] ||
    abort "Invalid vendor ramdisk table."
  off=$(( ((hdr+page-1)/page + (rd+page-1)/page + (dt+page-1)/page) * page ))
  [ $((off + table)) -le "$(bytes "$file")" ] || abort "Table outside vendor_boot."
  [ "$count" = 1 ] || return 0
  old=$(u32 "$file" "$off")
  [ "$(u32 "$file" $((off+4)))" = 0 ] && [ "$old" -gt 0 ] && [ "$old" -le "$rd" ] ||
    abort "Invalid single vendor ramdisk entry."
  if [ "$old" -lt "$rd" ]; then
    ui_print "Correcting the vendor ramdisk length in the working copy."
    octets=$(printf '\\0%03o\\0%03o\\0%03o\\0%03o' "$((rd & 255))" "$((rd >> 8 & 255))" \
      "$((rd >> 16 & 255))" "$((rd >> 24 & 255))")
    printf '%b' "$octets" | dd of="$file" bs=1 seek="$off" count=4 conv=notrunc &&
      [ "$(u32 "$file" "$off")" = "$rd" ] || abort "Cannot fix vendor table."
  fi
}

# Inspect fragments without extracting arbitrary files from a ROM into recovery.
find_modules() {
  local cpio
  MODULE_CPIO=
  for cpio in vendor_ramdisk/*.cpio; do
    [ -s "$cpio" ] || abort "Missing vendor ramdisk."
    magiskboot cpio "$cpio" "ls -r" > entries || abort "Unreadable vendor fragment."
    if grep -q 'lib/modules/[^/]*\.ko$' entries; then
      [ -z "$MODULE_CPIO" ] || abort "Multiple module ramdisks."
      MODULE_CPIO=$cpio
      awk -F '\t' '$6 ~ /^lib\/modules\/[^\/]*\.ko$/ {print $6}' entries > old-modules ||
        abort "Cannot inventory kernel modules."
      [ -s old-modules ] || abort "Unrecognized module list."
    fi
  done
  [ -n "$MODULE_CPIO" ] || abort "Missing vendor module ramdisk."
}

update_modules() {
  local name file
  find_modules
  set --
  while IFS= read -r name; do
    case "${name##*/}" in *[!A-Za-z0-9_.+-]*) abort "Invalid module name." ;; esac
    set -- "$@" "rm $name"
  done < old-modules
  for file in "$AKHOME"/vendor_boot_modules/*; do
    name=${file##*/}
    case "$name" in *[!A-Za-z0-9_.+-]*) abort "Invalid payload filename." ;; esac
    set -- "$@" "add 0644 lib/modules/$name $file"
  done
  magiskboot cpio "$MODULE_CPIO" "$@" || abort "Replacing vendor modules failed."
}

verify_modules() {
  local file name
  find_modules
  mkdir check || abort "Cannot create module verification directory."
  set --
  for file in "$AKHOME"/vendor_boot_modules/*; do
    name=${file##*/}
    set -- "$@" "extract lib/modules/$name check/$name"
  done
  magiskboot cpio "$MODULE_CPIO" "$@" || abort "Cannot extract staged modules."
  (cd check && sha256sum -c "$AKHOME/ramdisk.sha256") >/dev/null ||
    abort "The staged module set is incomplete."
  while IFS= read -r name; do
    [ -f "$AKHOME/vendor_boot_modules/${name##*/}" ] || abort "Stale vendor module."
  done < old-modules
}

unpack_vendor() {
  local rc
  magiskboot unpack -h "$1"
  rc=$?
  [ "$rc" = 3 ] && [ -s dtb ] && [ -d vendor_ramdisk ] ||
    abort "Failed to unpack vendor_boot v4."
}

# Match avbtool resize_image for raw DLKM images. Move only the last
# footer block across a zero-filled gap. Preserve all hashed bytes, FEC,
# vbmeta and the input image in the checked ZIP.
stage_compact() {
  local part="$1" input="$DLKM_DIR/$1.img" output="$WORK/$1.img"
  local size length body footer="$WORK/$1.footer"
  size=$(cat "$WORK/$part.size") || return 1
  length=$(bytes "$input") || return 1
  [ "$length" -gt 4096 ] && [ "$length" -le "$size" ] &&
    [ $((length % 4096 + size % 4096)) -eq 0 ] || return 1
  body=$((length - 4096))
  tail -c 4096 "$input" > "$footer" &&
    [ "$(bytes "$footer")" = 4096 ] &&
    [ "$(tail -c 64 "$footer" | head -c 4)" = AVBf ] || return 1
  head -c "$body" "$input" > "$output" &&
    [ "$(bytes "$output")" = "$body" ] &&
    truncate -s "$((size - 4096))" "$output" &&
    cat "$footer" >> "$output" &&
    [ "$(bytes "$output")" = "$size" ] &&
    cmp -s -n "$body" "$input" "$output" &&
    tail -c 4096 "$output" | cmp -s "$footer" -
}

stage_images() {
  local part size
  # AK3 setup_ak has copied boot-files/Image into AKHOME.
  cmp -s "$AKHOME/boot-files/Image" "$AKHOME/Image" || abort "Missing boot kernel."
  ln -s "$BACKUP/boot.img" "$BOOTIMG" && mkdir "$SPLITIMG" && cd "$SPLITIMG" ||
    abort "Cannot stage boot."
  [ "$(head -c 8 "$BOOTIMG")" = 'ANDROID!' ] && [ "$(u32 "$BOOTIMG" 40)" = 4 ] &&
    magiskboot unpack -h "$BOOTIMG" && [ -s kernel ] || abort "Expected v4 boot."
  # Recovery may only expose some logical partitions. In particular, a
  # missing system_dlkm mapping alone cannot identify a 5.10 ROM.
  strings kernel | grep -qF "Linux version $SERIES." ||
    abort "The installed boot kernel does not match Linux $SERIES.x."
  # Keep the installed ramdisk and ROM verification policy. The v4
  # repack only needs a new kernel, with no additional Magisk patches.
  export PATCHVBMETAFLAG=false
  cp "$AKHOME/Image" kernel &&
    magiskboot repack "$BOOTIMG" "$WORK/boot.img" || abort "Cannot repack boot."
  mkdir "$WORK/check-boot" && cd "$WORK/check-boot" &&
    magiskboot unpack -h "$WORK/boot.img" && [ -s kernel ] ||
    abort "Invalid repacked boot."
  cmp -s kernel "$AKHOME/Image" || abort "Repacked kernel mismatch."
  if [ -f "$SPLITIMG/ramdisk.cpio" ] || [ -f ramdisk.cpio ]; then
    cmp -s ramdisk.cpio "$SPLITIMG/ramdisk.cpio" || abort "Boot ramdisk changed."
  fi

  mkdir "$WORK/vendor" && cd "$WORK/vendor" &&
    cp "$BACKUP/vendor_boot.img" original.img || abort "Cannot stage vendor_boot."
  prepare_vendor_header original.img
  unpack_vendor original.img
  update_modules
  cp "$AKHOME/vendor_boot-files/dtb" dtb &&
    magiskboot repack original.img "$WORK/vendor_boot.img" ||
    abort "Cannot repack vendor_boot."
  mkdir "$WORK/check-vendor" && cd "$WORK/check-vendor" ||
    abort "Cannot verify vendor_boot."
  unpack_vendor "$WORK/vendor_boot.img"
  cmp -s dtb "$AKHOME/vendor_boot-files/dtb" || abort "Vendor DTB mismatch."
  verify_modules
  cd "$AKHOME" || abort "Lost installer directory."
  for part in boot vendor_boot; do
    size=$(cat "$WORK/$part.size") || abort "Missing capacity for $part."
    [ "$(bytes "$WORK/$part.img")" -le "$size" ] &&
      truncate -s "$size" "$WORK/$part.img" || abort "$part does not fit."
  done
  for part in $LOGICAL dtbo; do
    if [ "$part" != dtbo ] && [ "$DLKM_DIR" != "$AKHOME" ]; then
      stage_compact "$part" || abort "Cannot stage compact $part."
    else
      ln -s "$AKHOME/$part.img" "$WORK/$part.img" || abort "Missing $part image."
    fi
  done
}

# Resize only the named active-slot partition. Do not clear OTA snapshots,
# replace partitions in super, or modify vbmeta. A failed resize must still
# attempt to restore the mapping so the backup can be written.
map_size() {
  local part="$1" size="$2" dev current
  dev=$(slot_block "$part") || {
    [ "$DLKM_DIR" = "$AKHOME" ] || return 1
    lptools_static map "$part$SLOT" || return 1
    dev=$(slot_block "$part") || return 1
  }
  check_mapping "$part" "$dev" || return 1
  current=$(blockdev --getsize64 "$dev") || return 1
  [ "$current" != "$size" ] || return 0
  [ "$DLKM_DIR" = "$AKHOME" ] || return 1
  lptools_static unmap "$part$SLOT" || return 1
  if ! lptools_static resize "$part$SLOT" "$size"; then
    lptools_static map "$part$SLOT"
    return 1
  fi
  lptools_static map "$part$SLOT" || return 1
  dev=$(slot_block "$part") && check_mapping "$part" "$dev"
}

write_image() {
  local part="$1" img="$2" dev size ro rc=0
  size=$(bytes "$img") && [ "$size" -gt 0 ] || return 1
  case "$part" in
    vendor_dlkm|system_dlkm) map_size "$part" "$size" || return 1 ;;
  esac
  dev=$(slot_block "$part") || return 1
  [ "$(blockdev --getsize64 "$dev")" = "$size" ] || return 1
  ro=$(blockdev --getro "$dev") || return 1
  case "$ro" in
    1) blockdev --setrw "$dev" || return 1 ;;
    0) ;;
    *) return 1 ;;
  esac
  dd if="$img" of="$dev" bs=1048576 conv=notrunc,fsync &&
    cmp -s "$img" "$dev" || rc=1
  if [ "$ro" = 1 ]; then blockdev --setro "$dev" || rc=1; fi
  return "$rc"
}

# During rollback a damaged, unrelated backup must not prevent restoration
# of the other partitions. Verify each image immediately before using it.
verified_backup() (
  local expected actual
  cd "$BACKUP" || return 1
  expected=$(awk -v name="$1" '$2 == name {print $1}' SHA256SUMS) &&
    actual=$(sha256sum "$1") && [ "${actual%% *}" = "$expected" ]
)

rollback() {
  local part failed=""
  trap - EXIT HUP INT TERM
  ui_print "Install interrupted. Restoring from $BACKUP"
  if verified_backup target &&
     [ "$(cat "$BACKUP/target")" = "$DEVICE $SLOT $SERIES" ]; then
    for part in $TOUCHED; do
      if ! verified_backup "$part.img" || ! write_image "$part" "$BACKUP/$part.img"; then
        failed="$failed $part"
      fi
    done
    if sync && [ -z "$failed" ]; then
      ui_print "Original images restored and verified."
      exit 1
    fi
  fi
  ui_print "RESTORE INCOMPLETE $failed" "Stay in recovery. Save $BACKUP before reboot."
  exit 1
}

commit_images() {
  local part
  # All preparation and backup checks are complete. Keep boot for last.
  TOUCHED=
  trap 'rollback' EXIT
  trap 'exit 1' HUP INT TERM
  for part in $PARTS; do
    ui_print "Writing and verifying $part$SLOT"
    TOUCHED="$part $TOUCHED"
    write_image "$part" "$WORK/$part.img" || abort "Failed to write $part."
  done
  sync || abort "Sync failed."
  trap - EXIT HUP INT TERM
  ui_print "All images verified." "Backup directory" "$BACKUP"
}
