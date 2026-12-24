#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0
# Linux test with regular files only. Pass the pinned AnyKernel3 checkout
# and the AOSP system/tools/mkbootimg checkout as arguments.
set -euo pipefail
ci=$(cd "$(dirname "$0")/.." && pwd)
tools=$(cd "${1:?missing AK3 checkout}/tools" && pwd)
mkbootimg=$(realpath "${2:?missing mkbootimg checkout}/mkbootimg.py")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
export work tools
cd "$work"
mkdir -p rd/lib/modules
echo 'old module' > rd/lib/modules/old.ko
echo 'old dtb' > dtb
(cd rd && find . | cpio -o -H newc | gzip > ../rd.gz)
base=(--header_version 4 --pagesize 4096 --kernel kernel --ramdisk rd.gz --dtb dtb
      --ramdisk_type dlkm --ramdisk_name dlkm --vendor_ramdisk_fragment rd.gz)
for series in 5.10 6.6; do
  echo "Linux version $series.1 (test)" > kernel
  python3 "$mkbootimg" "${base[@]}" -o "boot-$series.img" --vendor_boot vendor_boot.img
done
python3 "$mkbootimg" "${base[@]}" --vendor_boot double.img \
  --ramdisk_type platform --ramdisk_name other --vendor_ramdisk_fragment rd.gz
truncate -s 65536 boot-*.img vendor_boot.img double.img

cat > runner <<'ASH'
. tools/doracore-flash.sh
BIN=$AKHOME/tools
BOOTIMG=$AKHOME/boot.img
SPLITIMG=$AKHOME/split_img
ui_print() { echo "$@"; }
abort() { echo "ABORT $*"; exit 1; }
slot_block() {
  [ -f "$work/mock/$1$SLOT" ] || return 1
  echo "$work/mock/$1$SLOT"
}
check_mapping() { [ "$testcase" != mounted ]; }
mountpoint() { return 1; }
httools_static() { if [ "$testcase" = signed ]; then echo enabled; else echo disabled; fi; }
lptools_static() {
  echo "$*" >> "$work/lpcalls"
  case "$1" in
    free)
      case "$testcase" in
        compact-grow) echo 'Free space: 16384' ;;
        compact*) echo 'Free space: 0' ;;
        *) echo 'Free space: 16384' ;;
      esac ;;
    map|unmap) return 0 ;;
    resize) truncate -s "$3" "$work/mock/$2" ;;
    *) return 1 ;;
  esac
}
blockdev() {
  case "$1" in
    --getsize64) bytes "$2" ;;
    --getro) echo 0 ;;
    *) return 1 ;;
  esac
}
magiskboot() {
  if [ "$testcase" = modules ] && [ "$1" = cpio ]; then
    case "$*" in *"add 0644"*) return 1 ;; esac
  fi
  qemu-arm "$tools/magiskboot" "$@"
}
dd() {
  case "$1" in of=original.img) command dd "$@"; return ;; esac
  case "$2" in
    "of=$work/mock/"*) echo "$2" >> "$work/writes" ;;
    "of=$BACKUP/"*) ;;
    *) echo "unexpected dd destination" >&2; return 1 ;;
  esac
  if { [ "${testcase%%-*}" = io ] || [ "$testcase" = compact-io ]; } &&
     [ "$2" = "of=$work/mock/vendor_boot$SLOT" ] &&
     [ ! -e interrupted ]; then
    touch interrupted
    case "$testcase" in
      io-untouched) echo corrupt >> "$BACKUP/boot.img" ;;
      io-badbackup) echo corrupt >> "$BACKUP/dtbo.img" ;;
    esac
    printf partial | command dd "$2" conv=notrunc
    return 1
  fi
  command dd "$@"
}
# Force backups into this test's temporary area only.
mktemp() { command mktemp -d "$work/backups.XXXXXX"; }
# Select the second display option and accept its warning.
timeout() {
  if [ ! -e pressed ]; then touch pressed; return 115; fi
  return 114
}
cp boot-files/Image Image
# Exercise the menu and the real installation order with the mocks above.
sed -n '/^check_payload$/,$p' anykernel.sh > ../install
[ -s ../install ] || exit 1
. ../install
ASH

exercise() (
  export series=$1 testcase=$2
  export SLOT=_a DEVICE=mayfly
  [[ $testcase != slotb ]] || SLOT=_b
  if [[ $testcase == compact* ]]; then DEVICE=marble; SLOT=_b; fi
  export BLOCK="$work/mock/boot$SLOT"
  rm -rf mock saved zip writes lpcalls
  mkdir -p zip/{boot-files,vendor_boot-files,vendor_boot_modules} mock
  cp -a "$tools" zip/tools
  cd zip
  export AKHOME=$PWD
  sed -e "s/@DEVICE@/$DEVICE/g" -e "s/@KERNEL_STRING@/DoraCore $DEVICE/g" \
    "$ci/sm8450_anykernel.sh" > anykernel.sh
  echo "DoraCore $DEVICE" > doracore-info.txt
  echo newkernel > boot-files/Image
  echo newdtb > vendor_boot-files/dtb
  echo newmodule > vendor_boot_modules/abc.ko
  echo abc > vendor_boot_modules/modules.load
  echo 'abc.ko:' > vendor_boot_modules/modules.dep
  touch vendor_boot_modules/{modules.softdep,modules.alias}
  for p in dtbo vendor_dlkm system_dlkm; do
    if [[ $series = 5.10 && $p = system_dlkm ]]; then continue; fi
    echo "old $p" > "../mock/$p$SLOT"
    echo "new $p" > "$p.img"
    truncate -s 16384 "../mock/$p$SLOT" "$p.img"
  done
  cp "../boot-$series.img" "../mock/boot$SLOT"
  cp ../vendor_boot.img "../mock/vendor_boot$SLOT"
  case $testcase in
    short) printf '\001\000\000\000' | dd of=../mock/vendor_boot_a bs=1 seek=12288 conv=notrunc 2>/dev/null ;;
    badvendor) echo invalid > ../mock/vendor_boot_a ;;
    multiple) cp ../double.img ../mock/vendor_boot_a ;;
    missing) rm ../mock/system_dlkm_a ;;
    unexpected) touch ../mock/system_dlkm_a ;;
    size) truncate -s 1 ../mock/dtbo_a ;;
    wrongseries)
      if [[ $series = 5.10 ]]; then other=6.6; else other=5.10; fi
      cp "../boot-$other.img" ../mock/boot_a ;;
    ocsize|oc)
      mkdir dtbo-oc
      touch tools/keycheck
      chmod +x tools/keycheck
      cp dtbo.img dtbo-oc/dtbo-ocall.img
      echo selected > dtbo-oc/dtbo-oc144.img
      if [[ $testcase = oc ]]; then truncate -s 16384 dtbo-oc/dtbo-oc144.img; fi ;;
    grow|io*) truncate -s 8192 ../mock/vendor_dlkm_a ;;
    full) truncate -s 65536 vendor_dlkm.img ;;
    compact*)
      mkdir compact
      for p in vendor_dlkm system_dlkm; do
        length=8192
        if [[ $p = vendor_dlkm ]]; then length=12288; fi
        echo "compact $p" > "compact/$p.img"
        truncate -s "$length" "compact/$p.img"
        printf 'AVBf%s' "$p" | dd of="compact/$p.img" bs=1 seek=$((length - 64)) conv=notrunc 2>/dev/null
      done
      case $testcase in
        compact-full) ;;
        compact-grow) truncate -s 32768 vendor_dlkm.img ;;
        *) truncate -s 65536 vendor_dlkm.img; truncate -s 32768 system_dlkm.img ;;
      esac
      case $testcase in
        compact-small) truncate -s 8192 ../mock/vendor_dlkm_b ;;
        compact-sys) truncate -s 4096 ../mock/system_dlkm_b ;;
        compact-unaligned) truncate -s 16383 ../mock/vendor_dlkm_b ;;
        compact-exact) truncate -s 12288 ../mock/vendor_dlkm_b; truncate -s 8192 ../mock/system_dlkm_b ;;
        compact-missing) rm compact/system_dlkm.img ;;
        compact-wrong) sed -i 's/marble/mayfly/g' anykernel.sh ;;
      esac ;;
  esac
  cp -a ../mock ../saved
  if [[ $testcase == compact-missing || $testcase == compact-wrong ]]; then
    if bash "$ci/sm8450_prepare_ak3.sh" "$PWD" "$series" > ../log 2>&1; then
      echo "Accepted invalid package $testcase"; exit 1
    fi
    grep -Eq 'Missing compact/|Unexpected compact payload' ../log
    echo "PASS $series $testcase"
    exit 0
  fi
  bash "$ci/sm8450_prepare_ak3.sh" "$PWD" "$series" >/dev/null
  if [[ $testcase = damaged ]]; then echo damaged >> vendor_boot_modules/abc.ko; fi
  case $testcase in
    compact-damaged) echo damaged >> compact/vendor_dlkm.img ;;
    compact-unchecked) sed -i '/compact\/vendor_dlkm.img/d' payload.sha256 ;;
    compact-device) DEVICE=mayfly ;;
    compact-footer)
      printf 'bad!' | dd of=compact/system_dlkm.img bs=1 seek=8128 conv=notrunc 2>/dev/null
      sed -i '/compact\/system_dlkm.img/d' payload.sha256
      sha256sum ./compact/system_dlkm.img >> payload.sha256 ;;
  esac
  rc=0
  qemu-arm "$tools/busybox" ash ../runner > ../log 2>&1 || rc=$?
  case $testcase in
    compact|compact-exact)
      if (( rc != 0 )); then tail -30 ../log; exit 1; fi
      grep -q 'Using compact' ../log
      [[ $(cat ../lpcalls) == free && $(wc -l < ../writes) == 5 ]]
      grep -q "/boot$SLOT$" <(tail -1 ../writes)
      cmp dtbo.img "../mock/dtbo$SLOT"
      for p in vendor_dlkm system_dlkm; do
        size=$(stat -c %s "../saved/$p$SLOT")
        head -c -4096 "compact/$p.img" > expected
        truncate -s "$((size - 4096))" expected
        tail -c 4096 "compact/$p.img" >> expected
        cmp expected "../mock/$p$SLOT"
      done
      ;;
    ok|short|grow|slotb|oc|compact-full|compact-grow)
      if (( rc != 0 )); then tail -30 ../log; exit 1; fi
      if grep -q 'Using compact' ../log; then exit 1; fi
      if [[ $testcase = oc ]]; then grep -q selected dtbo.img; fi
      for p in dtbo vendor_dlkm system_dlkm; do
        if [[ -f $p.img ]]; then cmp "$p.img" "../mock/$p$SLOT"; fi
      done
      grep -q "/boot$SLOT$" <(tail -1 ../writes)
      if [[ $testcase = short ]]; then grep -q 'Correcting the vendor' ../log; fi
      ;;
    *)
      if (( rc == 0 )); then echo "Expected rejection of $testcase"; exit 1; fi
      if [[ $testcase = io-badbackup ]]; then
        grep -q 'RESTORE INCOMPLETE.*dtbo' ../log
        cmp dtbo.img ../mock/dtbo_a
        for img in ../saved/*; do
          [[ ${img##*/} = dtbo_a ]] || cmp "$img" "../mock/${img##*/}"
        done
      else
        diff -qr ../mock ../saved
      fi
      if [[ $testcase == compact-io ]]; then [[ $(cat ../lpcalls) == free ]]; fi
      if [[ $testcase = io || $testcase = io-untouched || $testcase = compact-io ]]; then
        grep -q 'Original images restored and verified' ../log
      elif [[ $testcase != io-badbackup ]]; then
        test ! -e ../writes
        grep -q 'ABORT' ../log
      fi
      ;;
  esac
  echo "PASS $series $testcase"
)
for series in 5.10 6.6; do
  for testcase in ok slotb short badvendor multiple modules size damaged io io-untouched io-badbackup mounted grow full signed wrongseries oc ocsize; do
    exercise "$series" "$testcase"
  done
done
exercise 6.6 missing
exercise 5.10 unexpected
for testcase in compact compact-exact compact-full compact-grow compact-small compact-sys compact-unaligned \
                compact-missing compact-wrong compact-damaged compact-unchecked compact-device compact-footer compact-io; do
  exercise 6.6 "$testcase"
done
