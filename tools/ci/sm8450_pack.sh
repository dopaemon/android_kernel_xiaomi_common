#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
#
# Turn the Kleaf dist of //vendor/xiaomi/sm8450-build:sm8450_dist into an
# AnyKernel3 payload: boot Image, vendor_boot dtb and ramdisk modules,
# dtbo.img (plus the dtbo-oc/ display overclock and dtb-gpu/ GPU
# undervolt/overclock variants), vendor_dlkm.img and (6.6) system_dlkm.img.
#
# Module staging mirrors vendor/lineage/build/tasks/kernel.mk
# (build-image-kernel-modules-lineage) for TARGET_KERNEL_PLATFORM_TARGET
# using the module lists the DoraCore tree carries in
# vendor/xiaomi/sm8450-common.  The Image and every module come from the
# one standalone waipio_perf build, so they always match each other.
# boot and vendor_boot are patched on the device by AnyKernel3, so their
# ramdisks never leave the phone.
#
# Required environment:
#   DIST          Kleaf dist directory (Image, *.ko, *.dtb, *.dtbo, ...)
#   MODULE_LISTS  directory with modules.load{,.vendor_boot} and modules.blocklist*
#                 plus modules.load.recovery for the Marble 6.6 compact set
#   KERNEL_SERIES 5.10 or 6.6
#   OUT           AnyKernel3 staging directory
#   DEVICE        device the zip is for (picks its overclock variants)
# Optional:
#   KP            kernel platform root (prebuilts)
#   KERNEL_IMAGE  Image for boot (default: $DIST/Image)

set -euo pipefail
export LC_ALL=C
CI_TOOLS=$(cd "$(dirname "$0")" && pwd)

die() { echo "ERROR: $*" >&2; exit 1; }
require_file() { [ -f "$1" ] && [ -s "$1" ] || die "missing or empty $1"; }

: "${DIST:?}" "${MODULE_LISTS:?}" "${OUT:?}" "${DEVICE:?}"
KP=${KP:-}
KERNEL_IMAGE=${KERNEL_IMAGE:-$DIST/Image}
case ${KERNEL_SERIES:-} in
  5.10) HAS_SYSTEM_DLKM=0 ;;
  6.6)  HAS_SYSTEM_DLKM=1 ;;
  *) die "set KERNEL_SERIES to 5.10 or 6.6" ;;
esac

SYSTEM_MAP=$DIST/System.map
require_file "$SYSTEM_MAP"
require_file "$KERNEL_IMAGE"
require_file "$MODULE_LISTS/modules.load"
require_file "$MODULE_LISTS/modules.load.vendor_boot"
require_file "$MODULE_LISTS/modules.blocklist"
if [ "$HAS_SYSTEM_DLKM" = 0 ]; then
  require_file "$MODULE_LISTS/modules.boot"
else
  SYSTEM_LOAD=$DIST/gki_system_dlkm_modules_arm64
  [ -f "$SYSTEM_LOAD" ] || SYSTEM_LOAD=$DIST/system_dlkm.modules.load
  require_file "$SYSTEM_LOAD"
  require_file "$MODULE_LISTS/modules.blocklist.system_dlkm"
  if [[ $DEVICE == marble ]]; then
    require_file "$MODULE_LISTS/modules.load.recovery"
  fi
fi

mkdir -p "$OUT"
# Never mix payloads from previous builds, especially across kernel versions.
existing=$(find "$OUT" -mindepth 1 -maxdepth 1 -print -quit)
[ -z "$existing" ] || die "output directory is not empty: $OUT"

WORK=$(mktemp -d "${RUNNER_TEMP:-/tmp}/sm8450-pack.XXXXXX")

# From device/xiaomi/sm8450-common/BoardConfigCommon.mk
DTBO_SIZE=$((0x01800000))

MOUNTED=
cleanup() {
  if [ -n "$MOUNTED" ]; then
    sudo umount "$MOUNTED" || return 1
  fi
  rm -rf "$WORK"
}
trap cleanup EXIT

log() { printf '\n===== %s =====\n' "$*"; }

fetch_googlesource() {
  # $1 project, $2 path, $3 dest
  curl -fsSL --retry 5 \
    "https://android.googlesource.com/$1/+/refs/heads/main/$2?format=TEXT" | base64 -d > "$3"
}

find_tool() {
  # $1 name; prints a command usable as "$cmd args"
  local p
  if [ -n "$KP" ]; then
    for p in "$KP/prebuilts/kernel-build-tools/linux-x86/bin/$1" \
             "$KP/prebuilts/build-tools/linux-x86/bin/$1" \
             "$KP/prebuilts/build-tools/bin/$1"; do
      [ -x "$p" ] && { echo "$p"; return; }
    done
  fi
  command -v "$1" 2>/dev/null && return
  return 1
}

avb_path=$(find_tool avbtool || true)
if [ -z "$avb_path" ]; then
  fetch_googlesource platform/external/avb avbtool.py "$WORK/avbtool.py"
  AVBTOOL=(python3 "$WORK/avbtool.py")
else
  AVBTOOL=("$avb_path")
fi
# avbtool add_hashtree_footer runs "fec" from PATH for the FEC data.  Expose
# only the prebuilt fec, so host e2fsprogs/kmod/lz4 stay the ones in use.
FEC=$(find_tool fec || true)
[ -n "$FEC" ] || { echo "fec not found (needed by avbtool add_hashtree_footer)" >&2; exit 1; }
mkdir -p "$WORK/bin"
ln -sf "$FEC" "$WORK/bin/fec"
export PATH="$WORK/bin:$PATH"
dtbo_path=$(find_tool mkdtboimg || find_tool mkdtimg || true)
if [ -z "$dtbo_path" ]; then
  fetch_googlesource platform/system/libufdt utils/src/mkdtboimg.py "$WORK/mkdtboimg.py"
  MKDTBOIMG=(python3 "$WORK/mkdtboimg.py")
else
  MKDTBOIMG=("$dtbo_path")
fi

# Read a module list (one .ko basename per line, comments allowed).
read_list() { sed -e 's/#.*//' -e 's/[[:space:]]//g' -e '/^$/d' "$1" | xargs -rn1 basename; }

# build_modules <outdir> <mountpoint/> <staging> <ko-list-file> <load-list-file|""> [ext-dep-dir]
#
# Same steps as build-image-kernel-modules-lineage: copy, depmod against
# System.map with "0.0" as version, rewrite modules.dep to absolute paths
# and write modules.load as bare module names.
build_modules() {
  local out=$1 mnt=$2 stg=$3 kos=$4 load=$5 ext=${6:-}
  local name missing=0

  require_file "$kos"
  mkdir -p "$out/lib/modules" "$stg/lib/modules/0.0/${mnt}lib/modules"
  while read -r name; do
    require_file "$DIST/$name"
    cp "$DIST/$name" "$out/lib/modules/"
    cp "$DIST/$name" "$stg/lib/modules/0.0/${mnt}lib/modules/"
  done < "$kos"
  [ "$missing" = 0 ] || exit 1
  [ -z "$ext" ] || cp -r "$ext" "$stg/lib/modules/0.0/"

  if ! depmod -ae -F "$SYSTEM_MAP" -b "$stg" 0.0 2> "$stg/depmod_stderr"; then
    cat "$stg/depmod_stderr" >&2
    die "depmod failed for $out"
  fi
  cat "$stg/depmod_stderr" >&2
  if grep -Eq "needs unknown symbol|depmod: (ERROR|FATAL):" "$stg/depmod_stderr"; then
    die "depmod reported module errors for $out"
  fi

  require_file "$stg/lib/modules/0.0/modules.dep"
  sed -e 's/\(.*modules.*\):/\/\1:/g' -e 's/ \([^ ]*modules[^ ]*\)/ \/\1/g' \
    "$stg/lib/modules/0.0/modules.dep" > "$out/lib/modules/modules.dep"
  cp "$stg/lib/modules/0.0/modules.softdep" "$stg/lib/modules/0.0/modules.alias" "$out/lib/modules/"

  : > "$out/lib/modules/modules.load"
  if [ -n "$load" ]; then
    read_list "$load" > "$stg/load.list"
    while read -r name; do
      name=$(basename "$name" .ko)
      if [ -f "$out/lib/modules/$name.ko" ]; then
        echo "$name" >> "$out/lib/modules/modules.load"
      else
        echo "ERROR: $name.ko from the load list was not built" >&2
        missing=1
      fi
    done < "$stg/load.list"
    [ "$missing" = 0 ] || exit 1
    require_file "$out/lib/modules/modules.load"
  fi
}

# Build smaller fallbacks for Marble ROMs with no spare super space.
# Keep the normal payload intact. The compact set gets its own depmod run.
compact_ext4() {
  local part=$1 label=$2 etc_label=$3 src=$4 img=$5
  local fc="$WORK/$part.fc" inodes blocks
  mkdir -p "$src/etc"
  printf '# %s contains kernel modules only.\n' "$part" > "$src/etc/build.prop"
  printf '/%s(/.*)? %s\n/%s/etc(/.*)? %s\n' "$part" "$label" "$part" "$etc_label" > "$fc"
  chmod 0755 "$src" "$src/etc" "$src/lib" "$src/lib/modules"
  chmod 0644 "$src/etc/build.prop" "$src/lib/modules/"*
  # Reserve inodes for the files actually staged plus ext4 bookkeeping.
  # A large provisional filesystem otherwise keeps thousands of unused
  # inodes even after resize2fs -M.
  inodes=$(find "$src" -printf 'x' | wc -c)
  inodes=$(( (inodes + 24 + 15) / 16 * 16 ))
  blocks=$(find "$src" -type f -printf '%s\n' | awk '{ n += int(($1+4095)/4096) } END { print n }')
  mkfs.ext4 -q -F -b 4096 -I 256 -m 0 -N "$inodes" -L "$part" -E root_owner=0:0 \
    -O ^has_journal,^resize_inode,^orphan_file,^metadata_csum_seed,^inline_data \
    "$img" $((blocks + inodes / 16 + 128))
  "$E2FSDROID" -e -a "/$part" -f "$src" -S "$fc" "$img"
  e2fsck -fn "$img"
  resize2fs -M "$img"
  e2fsck -fn "$img"
  "${AVBTOOL[@]}" add_hashtree_footer --partition_name "$part" --hash_algorithm sha256 --image "$img"
  "${AVBTOOL[@]}" verify_image --image "$img"
  stat -c '%n %s bytes' "$img"
}

compact_marble() {
  local root="$WORK/compact" dir
  local E2FSDROID
  E2FSDROID=$(find_tool e2fsdroid) || die "compact DLKM needs e2fsdroid"
  mkdir -p "$OUT/compact"
  python3 "$CI_TOOLS/sm8450_compact.py" "$WORK" "$MODULE_LISTS" "$DIST"
  local DIST="$root/dist"
  build_modules "$root/system_dlkm" system_dlkm/ "$root/depmod_system" \
    "$WORK/compact-system.list" "$WORK/compact-system.list"
  build_modules "$root/vendor_dlkm" vendor_dlkm/ "$root/depmod_vendor" \
    "$WORK/compact-vendor.list" "$MODULE_LISTS/modules.load" \
    "$root/depmod_system/lib/modules/0.0/system_dlkm"
  for dir in vendor_dlkm system_dlkm; do
    cp "$WORK/$dir/lib/modules/modules.blocklist" "$root/$dir/lib/modules/"
  done
  compact_ext4 vendor_dlkm u:object_r:vendor_file:s0 u:object_r:vendor_configs_file:s0 \
    "$root/vendor_dlkm" "$OUT/compact/vendor_dlkm.img"
  compact_ext4 system_dlkm u:object_r:system_dlkm_file:s0 u:object_r:system_dlkm_file:s0 \
    "$root/system_dlkm" "$OUT/compact/system_dlkm.img"
}

# make_ext4 <partition> <selinux label> <etc label> <lib/modules dir> <out.img>
#
# Build a read-only dlkm image holding lib/modules, labelled like AOSP
# system/sepolicy private/file_contexts does for that mount point.
#
# Keep etc/build.prop neutral. All image contents are final before AVB
# metadata is generated, including the block containing this file.
make_ext4() {
  local part=$1 label=$2 etc_label=$3 mods=$4 img=$5 mnt="$WORK/mnt-$1"
  local size rc blocks bsize

  size=$(du -sb "$mods" | cut -f1)
  size=$(( (size * 12 / 10 + 32 * 1024 * 1024) / 4096 * 4096 ))
  rm -f "$img"
  mkfs.ext4 -q -F -t ext4 -b 4096 -m 0 -L "$part" -E root_owner=0:0 \
    -O ^has_journal,^orphan_file,^metadata_csum_seed,^inline_data "$img" $((size / 4096))

  printf '# %s contains kernel modules only.\n' "$part" > "$WORK/$part.build.prop"

  mkdir -p "$mnt"
  sudo mount -o loop,rw -t ext4 "$img" "$mnt"
  MOUNTED=$mnt
  sudo rm -rf "$mnt/lost+found"
  sudo install -d -m 0755 -o 0 -g 0 "$mnt/etc" "$mnt/lib" "$mnt/lib/modules"
  sudo install -m 0644 -o 0 -g 0 "$WORK/$part.build.prop" "$mnt/etc/build.prop"
  sudo install -m 0644 -o 0 -g 0 "$mods"/* "$mnt/lib/modules/"
  sudo find "$mnt" -exec setfattr -n security.selinux -v "$label" {} +
  sudo find "$mnt/etc" -exec setfattr -n security.selinux -v "$etc_label" {} +
  sync
  sudo umount "$mnt"
  MOUNTED=

  rc=0; e2fsck -fy "$img" > /dev/null || rc=$?
  [ "$rc" -le 1 ] || { echo "e2fsck failed on $img ($rc)" >&2; exit 1; }
  resize2fs -M "$img"
  bsize=$(dumpe2fs -h "$img" 2>/dev/null | awk -F: '/^Block size/ {gsub(/ /,"",$2); print $2}')
  blocks=$(dumpe2fs -h "$img" 2>/dev/null | awk -F: '/^Block count/ {gsub(/ /,"",$2); print $2}')
  [[ $bsize = 4096 && $blocks =~ ^[1-9][0-9]*$ ]] || die "invalid filesystem geometry on $img"
  truncate -s $((bsize * blocks)) "$img"

  "${AVBTOOL[@]}" add_hashtree_footer --partition_name "$part" --hash_algorithm sha256 --image "$img"
  "${AVBTOOL[@]}" verify_image --image "$img"
}

log "Module lists"
# Use the GKI system list for 6.6 only. 5.10 has no system_dlkm.
if [ "$HAS_SYSTEM_DLKM" = 1 ]; then
  read_list "$SYSTEM_LOAD" | sort -u > "$WORK/system.list"
  require_file "$WORK/system.list"
else
  : > "$WORK/system.list"
fi
find "$DIST" -maxdepth 1 -type f -name '*.ko' -printf '%f\n' | sort > "$WORK/all.list"
comm -23 "$WORK/all.list" "$WORK/system.list" > "$WORK/vendor.list"
if [ "$KERNEL_SERIES" = 5.10 ]; then
  read_list "$MODULE_LISTS/modules.boot" | sort -u > "$WORK/vendor_boot.list"
else
  read_list "$MODULE_LISTS/modules.load.vendor_boot" > "$WORK/vendor_boot.list"
fi
echo "dist: $(wc -l < "$WORK/all.list") modules, system_dlkm: $(wc -l < "$WORK/system.list")," \
     "vendor_dlkm: $(wc -l < "$WORK/vendor.list"), vendor_boot: $(wc -l < "$WORK/vendor_boot.list")"

SYSTEM_DEPMOD_EXT=""
if [ "$HAS_SYSTEM_DLKM" = 1 ]; then
  log "system_dlkm modules"
  build_modules "$WORK/system_dlkm" system_dlkm/ "$WORK/depmod_system_dlkm" \
    "$WORK/system.list" "$WORK/system.list"
  cp "$MODULE_LISTS/modules.blocklist.system_dlkm" "$WORK/system_dlkm/lib/modules/modules.blocklist"
  SYSTEM_DEPMOD_EXT="$WORK/depmod_system_dlkm/lib/modules/0.0/system_dlkm"
fi

log "vendor_boot (dlkm fragment) modules"
build_modules "$WORK/vendor_ramdisk" "" "$WORK/depmod_vendor_ramdisk" \
  "$WORK/vendor_boot.list" "$MODULE_LISTS/modules.load.vendor_boot"
# The vendor ramdisk blocklist stays wherever the ROM put it; only the
# modules and their depmod files of the dlkm fragment are replaced.

log "vendor_dlkm modules"
build_modules "$WORK/vendor_dlkm" vendor_dlkm/ "$WORK/depmod_vendor" \
  "$WORK/vendor.list" "$MODULE_LISTS/modules.load" \
  "$SYSTEM_DEPMOD_EXT"
cp "$MODULE_LISTS/modules.blocklist" "$WORK/vendor_dlkm/lib/modules/modules.blocklist"

log "dtb / dtbo"
# An unrelated board can still produce a nonempty concatenated image.
# Match the stock overlay before building any device-specific variants.
DEVICE_SOC=
if [ ! -f "$DIST/dtbo.img" ]; then
  overlays=("$DIST/$DEVICE"-sm*-overlay.dtbo)
  for overlay in "${overlays[@]}"; do
    require_file "$overlay"
    case ${overlay##*/} in
      *-sm8450-*) soc=waipio ;;
      *-sm8475-*) soc=cape ;;
      *-sm7475-*) soc=ukee ;;
      *) die "unknown SoC for $overlay" ;;
    esac
    [[ -z $DEVICE_SOC || $DEVICE_SOC = "$soc" ]] || die "mixed SoCs for $DEVICE"
    DEVICE_SOC=$soc
  done
  echo "device $DEVICE: SoC $DEVICE_SOC"
fi
if [ -f "$DIST/dtb.img" ]; then
  cp "$DIST/dtb.img" "$WORK/dtb.img"
else
  if [ -n "$DEVICE_SOC" ]; then require_file "$DIST/$DEVICE_SOC.dtb"; fi
  # <base>-gpu-<name>.dtb are optional GPU undervolt/overclock variants of
  # <base>.dtb: the default dtb leaves them out and dtb-gpu/dtb-gpu-<name>
  # swaps them in, for the installer to offer.
  mapfile -t DTBS < <(find "$DIST" -maxdepth 1 -type f -name '*.dtb' ! -name '*-gpu-*.dtb' | sort)
  [ "${#DTBS[@]}" -gt 0 ] || { echo "no dtb produced" >&2; exit 1; }
  for dtb in "${DTBS[@]}"; do require_file "$dtb"; done
  printf '  %s\n' "${DTBS[@]##*/}"
  cat "${DTBS[@]}" > "$WORK/dtb.img"

  GPU_DTBS=()
  # <soc>-gpu-<name>.dtb, or <soc>-v2-gpu-<name>.dtb for a chip revision
  # (waipio-v2: retail SM8450)
  [ -z "$DEVICE_SOC" ] || mapfile -t GPU_DTBS < <(find "$DIST" -maxdepth 1 -type f \
    \( -name "$DEVICE_SOC-gpu-*.dtb" -o -name "$DEVICE_SOC-v*-gpu-*.dtb" \) | sort)
  for gpu in "${GPU_DTBS[@]}"; do
    require_file "$gpu"
    variant=${gpu##*-gpu-}; variant=${variant%.dtb}
    base=${gpu%-gpu-*}.dtb
    [ -f "$base" ] || { echo "no $(basename "$base") for $(basename "$gpu")" >&2; exit 1; }
    mkdir -p "$OUT/dtb-gpu"
    echo "dtb-gpu-$variant: $(basename "$gpu") instead of $(basename "$base")"
    cat "${DTBS[@]/#$base/$gpu}" > "$OUT/dtb-gpu/dtb-gpu-$variant"
  done
  # the installer names the GPU and its tables by SoC
  [ "${#GPU_DTBS[@]}" = 0 ] || echo "$DEVICE_SOC" > "$OUT/dtb-gpu/soc"
fi
[ -s "$WORK/dtb.img" ] || { echo "no dtb produced" >&2; exit 1; }
# make_dtbo <out.img> <dtbo>...
make_dtbo() {
  local img=$1 dtbo; shift
  for dtbo in "$@"; do require_file "$dtbo"; done
  printf '  %s\n' "${@##*/}"
  "${MKDTBOIMG[@]}" create "$WORK/dtbo.img" --page_size=4096 "$@"
  finish_dtbo "$img"
}

finish_dtbo() {
  # avbtool reads the hash descriptor's partition name to find dtbo.img.
  # Verify each variant under that name before giving it its payload name.
  require_file "$WORK/dtbo.img"
  "${AVBTOOL[@]}" add_hash_footer --partition_name dtbo --partition_size "$DTBO_SIZE" --image "$WORK/dtbo.img"
  "${AVBTOOL[@]}" verify_image --image "$WORK/dtbo.img"
  mv "$WORK/dtbo.img" "$1"
}

if [ -f "$DIST/dtbo.img" ]; then
  cp "$DIST/dtbo.img" "$WORK/dtbo.img"
  finish_dtbo "$OUT/dtbo.img"
else
  # <board>-overlay-oc<name>.dtbo are optional display overclock variants
  # of <board>-overlay.dtbo: the default dtbo.img leaves them out and
  # dtbo-oc/dtbo-oc<name>.img swaps them in, for the installer to offer.
  mapfile -t DTBOS < <(find "$DIST" -maxdepth 1 -type f -name '*.dtbo' ! -name '*-overlay-oc*.dtbo' | sort)
  [ "${#DTBOS[@]}" -gt 0 ] || { echo "no dtbo produced" >&2; exit 1; }
  echo "dtbo.img:"
  make_dtbo "$OUT/dtbo.img" "${DTBOS[@]}"

  # Only this zip's device gets its variants, so the installer offers
  # them on that device alone.
  OC_DTBOS=()
  [ -z "${DEVICE:-}" ] || mapfile -t OC_DTBOS < <(find "$DIST" -maxdepth 1 -type f -name "$DEVICE-*-overlay-oc*.dtbo" | sort)
  for oc in "${OC_DTBOS[@]}"; do
    variant=${oc##*-overlay-}; variant=${variant%.dtbo}
    base=${oc%-overlay-*}-overlay.dtbo
    [ -f "$base" ] || { echo "no $(basename "$base") for $(basename "$oc")" >&2; exit 1; }
    mkdir -p "$OUT/dtbo-oc"
    echo "dtbo-$variant.img:"
    make_dtbo "$OUT/dtbo-oc/dtbo-$variant.img" "${DTBOS[@]/#$base/$oc}"
  done
  [ "${#OC_DTBOS[@]}" -gt 0 ] || echo "no display overclock variants for ${DEVICE:-?}"
fi

log "vendor_dlkm.img / system_dlkm.img"
make_ext4 vendor_dlkm u:object_r:vendor_file:s0 u:object_r:vendor_configs_file:s0 "$WORK/vendor_dlkm/lib/modules" "$OUT/vendor_dlkm.img"
if [ "$HAS_SYSTEM_DLKM" = 1 ]; then
  make_ext4 system_dlkm u:object_r:system_dlkm_file:s0 u:object_r:system_dlkm_file:s0 "$WORK/system_dlkm/lib/modules" "$OUT/system_dlkm.img"
fi

if [[ $DEVICE == marble && $KERNEL_SERIES == 6.6 ]]; then
  log "Marble compact DLKM"
  compact_marble
fi

log "AnyKernel3 payload"
# boot-files / vendor_boot-files are picked up by AK3 setup_ak for the
# matching BLOCK; vendor_boot_modules replaces the vendor ramdisk modules.
mkdir -p "$OUT/boot-files" "$OUT/vendor_boot-files" "$OUT/vendor_boot_modules"
cp "$KERNEL_IMAGE" "$OUT/boot-files/Image"
cp "$WORK/dtb.img" "$OUT/vendor_boot-files/dtb"
cp "$WORK/vendor_ramdisk/lib/modules/"* "$OUT/vendor_boot_modules/"
du -ah "$OUT" | sort -k2 | grep -v '\.ko$'
