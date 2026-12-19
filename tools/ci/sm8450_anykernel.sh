### AnyKernel3 Ramdisk Mod Script
## osm0sis @ xda-developers
## DoraCore SM8450 5.10 / 6.6: boot + vendor_boot (hdr v4) + dtbo + vendor_dlkm + system_dlkm

### AnyKernel setup
# global properties
# shellcheck disable=SC2289 # AK3 parses the literal property block.
properties() { '
kernel.string=@KERNEL_STRING@
do.devicecheck=1
do.modules=0
do.systemless=1
do.cleanup=1
do.cleanuponabort=0
device.name1=@DEVICE@
device.name2=
device.name3=
device.name4=
device.name5=
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; } # end properties


### AnyKernel install
## boot shell variables
DEVICE=@DEVICE@;
BLOCK=boot;
IS_SLOT_DEVICE=1;

# AK3 looks for the slot with getprop and in /proc/cmdline only; Android 12+
# bootloaders can pass androidboot.* in /proc/bootconfig alone, which some
# recoveries don't expose as ro.boot.* props ("Unable to determine active slot")
getprop() {
  local val
  val=$(command getprop "$@" 2>/dev/null)
  [ "$val" ] || val=$(sed -n "s/^androidboot\.${1#ro.boot.} = \"\(.*\)\"$/\1/p" /proc/bootconfig 2>/dev/null);
  echo "$val";
}

# import functions/variables and setup patching - see for reference (DO NOT REMOVE)
[ -s tools/ak3-core.sh ] || exit 1
. tools/ak3-core.sh
. tools/doracore-flash.sh || exit 1

# recovery only: this zip remaps vendor_dlkm/system_dlkm in super and
# replaces every kernel module, which must not happen under a running
# Android (Kernel Flasher, KernelSU/Magisk manager, FKM, ...).
# update-binary does not export BOOTMODE, so look for Android ourselves.
for proc in zygote zygote64 system_server; do
  if pidof $proc >/dev/null 2>&1 \
    || ps 2>/dev/null | grep -v grep | grep -qw $proc \
    || ps -A 2>/dev/null | grep -v grep | grep -qw $proc; then
    abort "DoraCore must be flashed from recovery (OrangeFox/TWRP)." \
      "Flashing from Android apps is not supported. Aborting...";
  fi;
done;

check_payload

# Bound both the press and release reads, including a stuck input device.
# A timeout or an unexpected key keeps stock settings.
vol_key() {
  local rc keyname
  timeout -k 1 10 "$AKHOME/tools/keycheck" >/dev/null 2>&1
  rc=$?
  case $rc in
    42|115) keyname=up ;;
    21|41|114) keyname=down ;;
    *) echo none; return ;;
  esac
  timeout -k 1 2 "$AKHOME/tools/keycheck" >/dev/null 2>&1
  echo "$keyname"
}

# menu <title> <option>...: Vol+ steps through the options, Vol- picks the
# shown one. Sets $choice (1 = first option, also without key input) and
# $key ("none" when there is no key input).
menu() {
  local title=$1 n label;
  shift;
  n=$#;
  choice=1;
  eval "label=\"\$$choice\"";
  ui_print " " "$title" "  Vol+ = next option, Vol- = select" "> $label";
  while true; do
    key=$(vol_key);
    case $key in
      up) choice=$((choice % n + 1));
        eval "label=\"\$$choice\"";
        ui_print "> $label";;
      none) choice=1;
        ui_print "  No key input, using the default";
        break;;
      *) break;;
    esac;
  done;
}

# confirm <warning line>...: show the warning and disclaimer, return 0 when
# Vol- accepts it; on Vol+ or without key input return 1
confirm() {
  ui_print " " "$@" \
    "You use it entirely at your own risk: DoraCore" \
    "and its developers take NO responsibility for" \
    "any damage, data loss or voided warranty." \
    " " \
    "  Vol- = I accept the risk, use it" \
    "  Vol+ = go back to the menu";
  key=$(vol_key);
  case $key in
    down) ui_print " " "Accepted.";
      return 0;;
    up) ui_print " " "Back to the menu.";;
  esac;
  return 1;
}

# pick <title> <warning function> <option>...: menu, then confirm every
# option but the first (default) one; sets $choice
pick() {
  local title=$1 warn=$2;
  shift 2;
  while true; do
    menu "$title" "$@";
    [ $choice = 1 ] && return;
    eval "$warn" && return;
    [ "$key" = none ] && { choice=1; return; };
  done;
}

has_keys() {
  [ -x $AKHOME/tools/keycheck ] && return 0;
  ui_print " " "No key input in this recovery, keeping the default $1";
  return 1;
}

# display refresh rate: the default dtbo.img or one of the overclocked
# variants the CI put in dtbo-oc/ (only built for some devices)
oc_warning() {
  case $choice in
    2) label="146 Hz";;
    *) label="146 Hz and 155 Hz";;
  esac;
  confirm "!!!!!!!!!! WARNING: DISPLAY OVERCLOCK !!!!!!!!!!" \
    "$label drives the panel beyond its rated" \
    "120 Hz with a higher DSI clock (998.4 MHz at" \
    "146 Hz, 1331.2 MHz at 155 Hz). It can cause" \
    "colour shift, flicker, artifacts, more heat and" \
    "battery drain or a black screen, and lasting" \
    "damage to the panel cannot be ruled out." \
    "If the screen stays black, flash this zip again" \
    "from recovery and choose Default.";
}
if [ -f "$AKHOME/dtbo-oc/dtbo-oc144.img" ] && [ -f "$AKHOME/dtbo-oc/dtbo-ocall.img" ] && has_keys "refresh rate"; then
  pick "Display refresh rate:" oc_warning \
    "Default (60/120 Hz)" \
    "146 Hz (overclock)" \
    "All: 146 Hz + 155 Hz (overclock)";
  case $choice in
    2) mv -f $AKHOME/dtbo-oc/dtbo-oc144.img $AKHOME/dtbo.img || abort "Selecting dtbo failed. Aborting...";
      ui_print "Display refresh rate: 146 Hz (overclock)";;
    3) mv -f $AKHOME/dtbo-oc/dtbo-ocall.img $AKHOME/dtbo.img || abort "Selecting dtbo failed. Aborting...";
      ui_print "Display refresh rate: 146 Hz + 155 Hz (overclock)";;
    *) ui_print "Display refresh rate: Default (60/120 Hz)";;
  esac;
fi;
rm -rf $AKHOME/dtbo-oc;

# GPU: the default dtb or one of the undervolt/overclock variants the CI
# put in dtb-gpu/ (only built for some SoCs; dtb-gpu/soc names the SoC)
gpu_soc=$(cat $AKHOME/dtb-gpu/soc 2>/dev/null);
case $gpu_soc in
  waipio) gpu_name="Adreno 730"; gpu_stock=818;;
  cape) gpu_name="Adreno 730"; gpu_stock=900;;
  ukee) gpu_name="Adreno 725"; gpu_stock=580;;
  *) gpu_name="GPU"; gpu_stock=;;
esac;
gpu_label() {
  case $gpu_soc-$1 in
    *-uv) echo "Undervolt (stock $gpu_stock MHz, lower voltage)";;
    cape-oc) echo "Overclock (912 MHz max)";;
    cape-uvoc) echo "Undervolt + overclock (912 MHz max)";;
    waipio-uvoc) echo "Undervolt + overclock (831 MHz max)";;
    ukee-uvoc) echo "Balance: undervolt + overclock (591 MHz max)";;
    ukee-perf) echo "Performance: UV + OC, higher DDR (591 MHz max)";;
    ukee-save) echo "Battery save: UV + underclock (547 MHz max)";;
    *) echo "$1";;
  esac;
}
gpus=;
for v in uv oc uvoc perf save; do
  [ -f $AKHOME/dtb-gpu/dtb-gpu-$v ] && gpus="${gpus:+$gpus }$v";
done;
# gpu_at <menu choice>: the variant shown at that position (2 = first one)
gpu_at() {
  local n=$(($1 - 1));
  set -- $gpus;
  eval echo \$$n;
}
gpu_warning() {
  label=$(gpu_label "$(gpu_at "$choice")");
  confirm "!!!!! WARNING: GPU UNDERVOLT / OVERCLOCK !!!!!" \
    "\"$label\"" \
    "runs the $gpu_name outside Qualcomm's stock" \
    "voltage/frequency table." \
    "Undervolting can cause graphics glitches, app" \
    "crashes, GPU hangs, reboots or a bootloop;" \
    "overclocking adds heat, battery drain and wear." \
    "Every chip is different: a table that is stable" \
    "on one phone may fail on another." \
    "If the phone crashes or bootloops, flash this" \
    "zip again from recovery and choose Default.";
}
gpu_pick() {
  local v;
  set -- "Default (stock, $gpu_stock MHz)";
  for v in $gpus; do
    set -- "$@" "$(gpu_label $v)";
  done;
  pick "GPU ($gpu_name):" gpu_warning "$@";
}
if [ "$gpus" ] && has_keys "GPU table"; then
  gpu_pick;
  gpu=; label=Default;
  if [ $choice -gt 1 ]; then
    gpu=$(gpu_at $choice);
    label=$(gpu_label $gpu);
    mv -f $AKHOME/dtb-gpu/dtb-gpu-$gpu $AKHOME/vendor_boot-files/dtb || abort "Selecting dtb failed. Aborting...";
  fi;
  ui_print "GPU: $label";
fi;
rm -rf $AKHOME/dtb-gpu;

# Validate the actual DTBO and GPU selection before backing up or writing.
preflight
backup_partitions
stage_images
commit_images
