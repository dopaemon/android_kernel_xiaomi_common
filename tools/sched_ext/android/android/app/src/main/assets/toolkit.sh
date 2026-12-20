#!/system/bin/sh
# Native app backend adapted from dopaemon/DoraCore-Toolkit, dc.sh v2.2.
# Called as sh -s -- ACTION [ARGS...]. Never execute a config or a module script.
umask 077
DIR=/data/adb/doracore
MODULES=/data/adb/modules
SYSCONF=$DIR/sysfs.conf
DISPCONF=$DIR/display.conf
IRQCONF=$DIR/irq.conf
FORCECONF=$DIR/force_rr
CPU=/sys/devices/system/cpu/cpufreq
GPU=/sys/class/kgsl/kgsl-3d0
BL=/sys/class/backlight/panel0-backlight
SUSPEND=/sys/class/qcom-battery/input_suspend

die() { printf '%s\n' "$*" >&2; exit 1; }

identify() {
    [ "$(id -u)" = 0 ] || die DC_ERROR=root
    if [ -e /dev/doracore ] || [ -L /dev/doracore ]; then
        [ "$(cat /dev/doracore 2>/dev/null)" = doracore ] || die NOT_DORACORE
        identity=node
    else
        case "$(uname -r)" in *DoraCore*) identity=release ;; *) die NOT_DORACORE ;; esac
    fi

    # If both are present, defer to the original module for boot and display events.
    module=0 boot=0 bytes_boot=0 provider=
    for id in doracore_toolkit doracore_toolkit_boot; do
        mod=$MODULES/$id
        [ -f "$mod/module.prop" ] && grep -qx "id=$id" "$mod/module.prop" || continue
        module=1
        if [ "$identity" = node ] && [ ! -e "$mod/disable" ] && [ ! -e "$mod/remove" ] &&
           [ -f "$mod/dc.sh" ] && [ -f "$mod/service.sh" ] && [ -f "$mod/post-fs-data.sh" ]; then
            boot=1 provider=$id
            if [ "$id" = doracore_toolkit_boot ] &&
                grep -qx 'versionCode=3' "$mod/module.prop" &&
                grep -q '^writeback() {' "$mod/dc.sh"; then
                bytes_boot=1
            fi
            break
        fi
    done
    [ ! -L "$DIR" ] || die INVALID_STORAGE
    for file in "$SYSCONF" "$IRQCONF" "$DISPCONF" "$FORCECONF" "$DIR/control.lock"; do
        [ ! -L "$file" ] || die INVALID_STORAGE
        [ ! -e "$file" ] || [ -f "$file" ] || die INVALID_STORAGE
    done
}

# Reject signs, leading zeroes and integers that might wrap in shell arithmetic.
number() {
    case "$1" in ''|*[!0-9]*|0?*) return 1 ;; esac
    [ "${#1}" -le 9 ] && [ "$1" -ge "$2" ] && [ "$1" -le "$3" ]
}
listed() {
    case "$1" in ''|*[!A-Za-z0-9_.-]*) return 1 ;; esac
    tr -d '[]' < "$2" | awk -v want="$1" '{for(i=1;i<=NF;i++) if ($i == want) found=1} END{exit !found}'
}
packages() {
    case "$1" in *[!A-Za-z0-9_.,]*) return 1 ;; esac
    [ "${#1}" -le "$2" ] || return 1
    [ -z "$1" ] || printf '%s\n' "$1" | grep -Eq '^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+(,[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z][A-Za-z0-9_]*)+)*$'
}
valid_node() {
    case "$1" in
        "$CPU"/policy*/*)
            tail=${1#"$CPU"/policy}
            number "${tail%%/*}" 0 999 || return 1
            policy=$CPU/policy${tail%%/*}
            case "${tail#*/}" in
                scaling_governor) listed "$2" "$policy/scaling_available_governors" ;;
                scaling_min_freq|scaling_max_freq|walt/hispeed_freq)
                    number "$2" 1 99999999 && listed "$2" "$policy/scaling_available_frequencies" ;;
                *) return 1 ;;
            esac ;;
        "$GPU"/min_clock_mhz|"$GPU"/max_clock_mhz)
            number "$2" 1 9999 && listed "$2" "$GPU/freq_table_mhz" ;;
        "$GPU"/devfreq/governor) listed "$2" "$GPU/devfreq/available_governors" ;;
        "$GPU"/throttling|/proc/sys/kernel/sched_bore|/proc/sys/kernel/sched_cass_override_vendor|\
        /proc/sys/walt/input_boost/sched_boost_on_input|/sys/class/qcom-battery/night_charging|\
        "$SUSPEND"|/sys/devices/virtual/touch/touch_dev/gesture_double_tap_enabled) number "$2" 0 1 ;;
        /proc/sys/walt/sched_boost) number "$2" 0 3 ;;
        /proc/sys/walt/input_boost/input_boost_ms) number "$2" 0 5000 ;;
        /proc/sys/vm/swappiness) number "$2" 0 200 ;;
        /proc/sys/vm/vfs_cache_pressure) number "$2" 0 1000 ;;
        /proc/sys/vm/dirty_ratio|/proc/sys/vm/dirty_background_ratio) number "$2" 1 100 ;;
        '/sys/block/sd*/queue/read_ahead_kb')
            case "$2" in 4096|8192) return 0 ;; *) number "$2" 0 2048 ;; esac ;;
        '/sys/block/sd*/queue/scheduler') listed "$2" "$3" ;;
        /proc/sys/net/ipv4/tcp_congestion_control)
            listed "$2" /proc/sys/net/ipv4/tcp_available_congestion_control ;;
        /sys/kernel/mm/lru_gen/enabled) [ "$2" = y ] || [ "$2" = n ] ;;
        /sys/module/sbalance/parameters/enabled) [ "$2" = Y ] || [ "$2" = N ] ;;
        /sys/module/oom_protect/parameters/apps) packages "$2" 1022 ;;
        /sys/module/oom_protect/parameters/unkillable) packages "$2" 254 ;;
        *) return 1 ;;
    esac
}

# Rewrite one or two related entries atomically. The module also reads these files.
save_pair() {
    tmp=$(mktemp "$DIR/.config.XXXXXX") || die STORAGE_ERROR
    {
        if [ -f "$1" ]; then
            awk -F= -v k="$2" -v other="$4" -v drop="$5" '$1!=k && $1!=other && $1!=drop' "$1" || die STORAGE_ERROR
        fi
        if [ "$1" != "$IRQCONF" ] || [ "$3" != auto ]; then
            [ -z "$4" ] || printf '%s=%s\n' "$4" "$3" || die STORAGE_ERROR
            printf '%s=%s\n' "$2" "$3" || die STORAGE_ERROR
        fi
    } > "$tmp" || die STORAGE_ERROR
    mv -f "$tmp" "$1" || die STORAGE_ERROR
}

# The only wildcard accepted by the interface is the toolkit's literal UFS group.
# Other inputs, including saved paths, are always quoted.
nodes() {
    key=$1 value=$2 mode=$3
    case "$key" in
        '/sys/block/sd*/queue/scheduler'|'/sys/block/sd*/queue/read_ahead_kb')
            set -- /sys/block/sd*/queue/"${key##*/}" ;;
        *) set -- "$key" ;;
    esac
    for target do
        valid_node "$key" "$value" "$target" && [ -f "$target" ] || return 1
    done
    for target do
        if [ "$mode" = check ]; then
            current=$(cat "$target") || return 1
            case "$current" in
                "$value"|*"[$value]"*) continue ;;
                0x0000) [ "$value" = n ] || return 1 ;;
                0x*) [ "$value" = y ] || return 1 ;;
                *) return 1 ;;
            esac
        else
            printf '%s\n' "$value" > "$target" || return 1
        fi
    done
}
# A byte ceiling and a percentage are two representations of one limit.
# Never persist both keys. The kernel resets the other value on change.
dirty_paths() {
    case "$1" in
        /proc/sys/vm/dirty_ratio|/proc/sys/vm/dirty_bytes) stem=/proc/sys/vm/dirty ;;
        /proc/sys/vm/dirty_background_ratio|/proc/sys/vm/dirty_background_bytes) stem=/proc/sys/vm/dirty_background ;;
        *) return 1 ;;
    esac
    ratio_file=${stem}_ratio
    bytes_file=${stem}_bytes
    case "$1" in
        "$ratio_file") inactive=$bytes_file; number "$2" 1 100 ;;
        *) inactive=$ratio_file; number "$2" 1048576 536870912 ;;
    esac
}
dirty_matches() {
    [ "$(cat "$1")" = "$2" ] && [ "$(cat "$inactive")" = 0 ]
}
writeback() {
    dirty_paths "$1" "$2" || die DC_ERROR=dirty_invalid
    if [ "$#" = 4 ]; then
        number "$3" 0 100 && { [ "$4" = 0 ] || number "$4" 1048576 536870912; } &&
            { [ "$3" = 0 ] || [ "$4" = 0 ]; } || die DC_ERROR=dirty_invalid
        [ "$(cat "$ratio_file")" = "$3" ] && [ "$(cat "$bytes_file")" = "$4" ] ||
            die DC_ERROR=dirty_stale
        if [ "$1" = "$ratio_file" ]; then old=$3; else old=$4; fi
    fi
    # A retry can save a verified live value without writing the sysctl again.
    if [ "$#" != 4 ] || [ "$2" != "$old" ]; then
        printf '%s\n' "$2" > "$1" || die DC_ERROR=dirty_verify
    fi
    dirty_matches "$1" "$2" || die DC_ERROR=dirty_verify
    if [ "$#" = 4 ] || [ "$3" != nopersist ]; then
        (trap '[ -z "$tmp" ] || rm -f "$tmp"' EXIT
         save_pair "$SYSCONF" "$1" "$2" "" "$inactive") || die DC_ERROR=dirty_unsaved
    fi
}
set_node() {
    case "$1" in
        /proc/sys/vm/dirty_ratio|/proc/sys/vm/dirty_background_ratio)
            writeback "$1" "$2" "$3"
            return ;;
    esac
    other=
    # Move a conflicting limit first, just like the WebUI. Save both limits together.
    case "${1##*/}" in
        scaling_min_freq) peer=${1%/*}/scaling_max_freq; bound=min ;;
        scaling_max_freq) peer=${1%/*}/scaling_min_freq; bound=max ;;
        min_clock_mhz) peer=$GPU/max_clock_mhz; bound=min ;;
        max_clock_mhz) peer=$GPU/min_clock_mhz; bound=max ;;
        *) peer= ;;
    esac
    if [ -n "$peer" ]; then
        valid_node "$1" "$2" || die INVALID_SETTING
        [ -f "$1" ] || die INVALID_SETTING
        old=$(cat "$peer") || die INVALID_SETTING
        number "$old" 0 999999999 || die INVALID_SETTING
        if { [ "$bound" = min ] && [ "$2" -gt "$old" ]; } ||
           { [ "$bound" = max ] && [ "$2" -lt "$old" ]; }; then
            nodes "$peer" "$2" write || die WRITE_FAILED
            other=$peer
        fi
    fi
    if ! nodes "$1" "$2" write; then
        [ -z "$other" ] || nodes "$other" "$old" write
        die WRITE_FAILED
    fi
    if [ "$1" != "$SUSPEND" ] && [ "$3" != nopersist ]; then
        save_pair "$SYSCONF" "$1" "$2" "$other"
    fi
}

ncpu() { grep -c '^processor' /proc/cpuinfo; }
irq_ids() {
    awk -v name="$1" '$1 ~ /^[0-9]+:$/ && $NF==name {sub(":", "", $1); print $1}' /proc/interrupts
}
irq() {
    case "$1" in ''|*[!A-Za-z0-9_.:@,+-]*) return 1 ;; esac
    count=$(ncpu) || return 1
    if [ "$2" = auto ]; then
        affinity=0-$((count-1))
    else
        number "$2" 0 "$((count-1))" || return 1
        affinity=$2
    fi
    ids=$(irq_ids "$1")
    [ -n "$ids" ] || return 1
    for i in $ids; do
        mask=/proc/irq/$i/smp_affinity_list
        [ -f "$mask" ] || return 1
        if [ "$3" = check ]; then
            [ "$(cat "$mask")" = "$affinity" ] || return 1
        else
            printf '%s\n' "$affinity" > "$mask" || return 1
        fi
    done
}
dump_irq() {
    [ -r /proc/interrupts ] || return 0
    awk 'NR==1 {n=NF;next} $1 ~ /^[0-9]+:$/ && $NF!="arch_timer" {
        s=0; for(i=2;i<=n+1;i++) s+=$i; sub(":", "", $1); printf "%.0f %s %s\n", s,$1,$NF
    }' /proc/interrupts | sort -rn | head -n 16 | while read -r c i name; do
        aff=$(cat "/proc/irq/$i/smp_affinity_list" 2>/dev/null) || continue
        printf 'irq.%s=%s %s %s\n' "$i" "$c" "$aff" "$name"
    done
}

display_info() {
    # Keep only the lines needed by the display controls.
    panel=$(dumpsys display 2>/dev/null | grep -E 'fps=|renderFrameRate |mNits=')
    modes=$(printf '%s\n' "$panel" | grep -m1 supportedModes)
    rates=$(printf '%s\n' "${modes:-$panel}" | grep -oE 'fps=[0-9.]+' | cut -d= -f2 |
        awk '$1>0 {printf "%d\n", $1 + 0.5}' | sort -un | tr '\n' ' ' | sed 's/ $//')
}
current_rate() {
    rate=$(dumpsys SurfaceFlinger 2>/dev/null | grep -m1 -oE 'refresh-rate *: *[0-9.]+' | grep -oE '[0-9.]+$')
    [ -n "$rate" ] || rate=$(printf '%s\n' "$panel" | grep -m1 -oE 'renderFrameRate [0-9.]+' | cut -d' ' -f2)
    printf '%s\n' "$rate" | awk 'NR==1 && $1>0 {printf "%d", $1 + 0.5}'
}
valid_display() {
    case "$MODE" in
        auto) [ -z "$MIN$MAX" ]; return ;;
        fixed) [ "$MIN" = "$MAX" ] || return 1 ;;
        dynamic) ;;
        *) return 1 ;;
    esac
    number "$MIN" 1 999 && number "$MAX" "$MIN" 999 || return 1
    case " $rates " in *" $MIN "*) ;; *) return 1 ;; esac
    case " $rates " in *" $MAX "*) ;; *) return 1 ;; esac
}
load_display() {
    MODE=auto MIN='' MAX=''
    [ -f "$DISPCONF" ] || return 0
    while IFS= read -r line || [ -n "$line" ]; do
        case "$line" in
            MODE=*) MODE=${line#*=} ;;
            MIN=*) MIN=${line#*=} ;;
            MAX=*) MAX=${line#*=} ;;
            *) return 1 ;;
        esac
    done < "$DISPCONF"
    valid_display
}
write_display() {
    if [ "$MODE" = auto ]; then
        settings delete system min_refresh_rate >/dev/null &&
        settings delete system peak_refresh_rate >/dev/null || return 1
        settings delete secure user_refresh_rate >/dev/null 2>&1
        settings delete system miui_refresh_rate >/dev/null 2>&1
    else
        settings put system min_refresh_rate "$MIN" &&
        settings put system peak_refresh_rate "$MAX" || return 1
        settings put secure user_refresh_rate "$MAX" 2>/dev/null
        settings put system miui_refresh_rate "$MAX" 2>/dev/null
    fi
    return 0
}
set_display() {
    MODE=$1 MIN=$2 MAX=$3
    case "$MODE:$#" in
        auto:1) ;;
        fixed:2) MAX=$MIN ;;
        dynamic:3) ;;
        *) die BAD_MODE ;;
    esac
    [ "$MODE" = auto ] || display_info
    valid_display || die UNSUPPORTED_RATE
    tmp=$(mktemp "$DIR/.display.XXXXXX") || die STORAGE_ERROR
    printf 'MODE=%s\nMIN=%s\nMAX=%s\n' "$MODE" "$MIN" "$MAX" > "$tmp" || die STORAGE_ERROR
    write_display || die DISPLAY_FAILED
    mv -f "$tmp" "$DISPCONF" || die STORAGE_ERROR
}
force_live() {
    [ "$(getprop ro.surface_flinger.use_content_detection_for_refresh_rate 2>/dev/null)" = false ] && echo 1 || echo 0
}
bright() {
    max=$(cat "$BL/max_brightness") || die NO_BACKLIGHT
    number "$1" 1 "$max" || die INVALID_BRIGHTNESS
    [ -f "$BL/brightness" ] || die NO_BACKLIGHT
    settings put system screen_brightness_mode 0 || die WRITE_FAILED
    printf '%s\n' "$1" > "$BL/brightness" || die WRITE_FAILED
}

kv() {
    [ -r "$2" ] && printf '%s=%s\n' "$1" "$(tr '\n' ' ' < "$2" | sed 's/ *$//')"
}
dump() {
    printf 'meta.module=%s\nmeta.boot=%s\nmeta.identity=%s\n' "$module" "$boot" "$identity"
    echo "meta.bytes_boot=$bytes_boot"
    case "$1" in
        meta) ;;
        cpu)
            for p in "$CPU"/policy*; do
                [ -d "$p" ] || continue
                n=${p##*policy}
                number "$n" 0 999 || continue
                echo "cpu.$n.path=$p"
                kv "cpu.$n.cpus"  "$p/related_cpus"
                kv "cpu.$n.gov"   "$p/scaling_governor"
                kv "cpu.$n.govs"  "$p/scaling_available_governors"
                kv "cpu.$n.freqs" "$p/scaling_available_frequencies"
                kv "cpu.$n.min"   "$p/scaling_min_freq"
                kv "cpu.$n.max"   "$p/scaling_max_freq"
                kv "cpu.$n.cur"   "$p/scaling_cur_freq"
                kv "cpu.$n.hs"    "$p/walt/hispeed_freq"
            done
            kv walt.boost /proc/sys/walt/sched_boost
            kv walt.ibms  /proc/sys/walt/input_boost/input_boost_ms
            kv walt.ibon  /proc/sys/walt/input_boost/sched_boost_on_input
            kv cass       /proc/sys/kernel/sched_cass_override_vendor
            kv bore       /proc/sys/kernel/sched_bore
            ;;
        gpu)
            K=$GPU
            echo "gpu.path=$K"
            kv gpu.model $K/gpu_model
            kv gpu.clk   $K/gpuclk
            kv gpu.busy  $K/gpu_busy_percentage
            kv gpu.temp  $K/temp
            kv gpu.freqs $K/freq_table_mhz
            kv gpu.min   $K/min_clock_mhz
            kv gpu.max   $K/max_clock_mhz
            kv gpu.gov   $K/devfreq/governor
            kv gpu.govs  $K/devfreq/available_governors
            kv gpu.throttle $K/throttling
            ;;
        display)
            display_info
            load_display || { MODE=auto MIN='' MAX=''; }
            echo "display.rates=$rates"
            echo "display.mode=$MODE"
            echo "display.min=$MIN"
            echo "display.max=$MAX"
            echo "display.current=$(current_rate)"
            echo "display.force=$([ -f "$FORCECONF" ] && echo 1 || echo 0)"
            echo "display.forcelive=$(force_live)"
            kv bl.cur    $BL/brightness
            kv bl.max    $BL/max_brightness
            kv bl.dbv    "$(find /sys/devices -maxdepth 9 -name dbv 2>/dev/null | head -n 1)"
            kv touch.dt  /sys/devices/virtual/touch/touch_dev/gesture_double_tap_enabled
            echo "bl.auto=$(settings get system screen_brightness_mode)"
            # peak nits from the ROM's brightness curve, if it exposes one
            echo "bl.nits=$(printf '%s\n' "$panel" | grep -m1 -oE 'mNits=\[[^]]*\]' | grep -oE '[0-9.]+' | sort -n | tail -n1)"
            ;;
        battery)
            B=/sys/class/power_supply/battery Q=/sys/class/qcom-battery
            kv bat.cap     $B/capacity
            kv bat.status  $B/status
            kv bat.health  $B/health
            kv bat.temp    $B/temp
            kv bat.volt    $B/voltage_now
            kv bat.curr    $B/current_now
            kv bat.cycle   $B/cycle_count
            kv bat.full    $B/charge_full
            kv bat.design  $B/charge_full_design
            kv bat.soh     $Q/fg1_soh
            kv bat.qc      $Q/quick_charge_type
            kv bat.night   $Q/night_charging
            kv bat.suspend $Q/input_suspend
            ;;
        system)
            for S in /sys/block/sd*; do
                [ -d "$S/queue" ] || continue
                kv io.sched "$S/queue/scheduler"
                kv io.ra    "$S/queue/read_ahead_kb"
                break
            done
            kv tcp.cur    /proc/sys/net/ipv4/tcp_congestion_control
            kv tcp.avail  /proc/sys/net/ipv4/tcp_available_congestion_control
            kv vm.swappiness /proc/sys/vm/swappiness
            kv vm.vfs     /proc/sys/vm/vfs_cache_pressure
            kv vm.dirty   /proc/sys/vm/dirty_ratio
            kv vm.dirtybg /proc/sys/vm/dirty_background_ratio
            kv vm.bytes   /proc/sys/vm/dirty_bytes
            kv vm.bgbytes /proc/sys/vm/dirty_background_bytes
            kv mglru      /sys/kernel/mm/lru_gen/enabled
            pgrep -x sbalanced >/dev/null 2>&1 && echo "sb.running=1"
            kv sb.enabled /sys/module/sbalance/parameters/enabled
            echo "irq.ncpu=$(ncpu)"
            dump_irq
            kv zram.algo  /sys/block/zram0/comp_algorithm
            kv zram.size  /sys/block/zram0/disksize
            kv zram.mm    /sys/block/zram0/mm_stat
            kv oom.apps   /sys/module/oom_protect/parameters/apps
            kv oom.unkill /sys/module/oom_protect/parameters/unkillable
            ;;
        info)
            echo "info.kernel=$(uname -r)"
            kv info.version /proc/version
            m=$(getprop ro.product.marketname); [ -z "$m" ] && m=$(getprop ro.product.model)
            echo "info.model=$m"
            echo "info.device=$(getprop ro.product.device)"
            echo "info.android=$(getprop ro.build.version.release)"
            echo "info.sdk=$(getprop ro.build.version.sdk)"
            echo "info.rom=$(getprop ro.build.display.id)"
            echo "info.soc=$(getprop ro.soc.model)"
            echo "info.ksu=$(/data/adb/ksud -V 2>/dev/null | tr '\n' ' ')"
            echo "info.susfs=$(/data/adb/ksu/bin/ksu_susfs show version 2>/dev/null | tr '\n' ' ')"
            echo "info.selinux=$(getenforce)"
            echo "info.uptime=$(cut -d. -f1 /proc/uptime)"
            awk '/^MemTotal/{t=$2} /^MemAvailable/{a=$2} END{printf "info.mem=%d %d\n", t/1024, a/1024}' /proc/meminfo
            ;;
        *) die BAD_SECTION ;;
    esac
    return 0
}

# Report mismatches without changing live state. Only apply restores saved settings.
mark() {
    if [ "$1" = 0 ]; then
        ok=$((ok + 1))
        printf '[OK] %s\n' "$2"
    else
        bad=$((bad + 1))
        printf '[!!] %s\n' "$2"
    fi
}
saved_settings() {
    ok=0 bad=0
    printf 'DoraCore Toolkit • %s\n%s\n' "$1" "$(uname -r)"
    if [ -f "$SYSCONF" ]; then
        while IFS= read -r line || [ -n "$line" ]; do
            path=${line%%=*} val=${line#*=}
            # Suspension is always temporary, even if a legacy config contains it.
            if [ "$path" = "$SUSPEND" ]; then
                mark 1 "$path"
                continue
            fi
            if dirty_paths "$path" "$val"; then
                # Older modules could append a ratio without deleting bytes.
                # Reject duplicates and both orders of a contradictory pair.
                if ! awk -F= -v r="$ratio_file" -v b="$bytes_file" '
                    $1==r || $1==b {n++} END {exit (n!=1)}
                ' "$SYSCONF"; then
                    mark 1 "$path (conflicting limits)"
                    continue
                fi
                if [ "$1" = check ]; then
                    dirty_matches "$path" "$val"
                else
                    (writeback "$path" "$val" nopersist)
                fi
            elif [ "$1" = check ]; then
                nodes "$path" "$val" check
            else
                # As with a manual change, adjust paired limits in the right order.
                # Isolate failures so that one stale entry cannot skip later settings.
                (set_node "$path" "$val" nopersist)
            fi
            mark $? "$path = $val"
        done < "$SYSCONF"
    fi
    if [ -f "$IRQCONF" ]; then
        while IFS= read -r line || [ -n "$line" ]; do
            name=${line%%=*} core=${line#*=}
            irq "$name" "$core" "$1"
            mark $? "$name → CPU $core"
        done < "$IRQCONF"
    fi
    if [ -f "$DISPCONF" ]; then
        display_info
        if ! load_display; then
            mark 1 display.conf
        elif [ "$1" = apply ]; then
            write_display
            mark $? "Display $MODE $MIN $MAX"
        elif [ "$MODE" != auto ]; then
            a=$(settings get system min_refresh_rate)
            b=$(settings get system peak_refresh_rate)
            [ "${a%.*}" = "$MIN" ] && [ "${b%.*}" = "$MAX" ]
            mark $? "Display $MODE $MIN $MAX"
        fi
    fi
    if [ "$1" = check ] && [ -f "$FORCECONF" ]; then
        [ "$boot" = 1 ] && [ "$(force_live)" = 1 ]
        mark $? 'Force refresh rate (reboot required)'
    fi
    printf 'Result: %s OK, %s failed\n' "$ok" "$bad"
    [ "$1" = check ] || [ "$bad" = 0 ]
}

main() {
    identify
    case "$1:$#" in
        companion:1) [ "$provider" = doracore_toolkit_boot ]; exit $? ;;
        relock:1)
            [ "$provider" = doracore_toolkit_boot ] && [ -f "$DISPCONF" ] || exit 0
            grep -Eq '^MODE=(dynamic|fixed)$' "$DISPCONF" || exit 0 ;;
        dump:2) dump "$2"; exit $? ;;
        check:1) saved_settings check; exit $? ;;
        set:3|irq:3|display:2|display:3|display:4|bright:2|apply:1|reset:1) ;;
        writeback:5) ;;
        writeback:*) die DC_ERROR=dirty_invalid ;;
        set:4) [ "$4" = nopersist ] || die BAD_ARGUMENT ;;
        force:2)
            [ "$boot" = 1 ] || { [ "$2" = off ] && [ -f "$FORCECONF" ]; } || die MODULE_REQUIRED ;;
        *) die BAD_ARGUMENT ;;
    esac

    [ -d /data/adb ] || die STORAGE_ERROR
    mkdir -p "$DIR" || die STORAGE_ERROR
    {
        flock -n 9 || die DC_ERROR=busy
        tmp=
        trap '[ -z "$tmp" ] || rm -f "$tmp"' EXIT
        case "$1" in
            writeback) writeback "$2" "$3" "$4" "$5" ;;
            set) set_node "$2" "$3" "$4" ;;
            irq) irq "$2" "$3" write || die IRQ_FAILED
                 save_pair "$IRQCONF" "$2" "$3" ;;
            display) shift; set_display "$@" ;;
            bright) bright "$2" ;;
            force)
                case "$2" in
                    on) touch "$FORCECONF" || die STORAGE_ERROR ;;
                    off) rm -f "$FORCECONF" || die STORAGE_ERROR ;;
                    *) die BAD_ARGUMENT ;;
                esac ;;
            relock)
                display_info
                load_display && [ "$MODE" != auto ] || exit 0
                low=$(settings get system min_refresh_rate)
                high=$(settings get system peak_refresh_rate)
                [ "${low%.*}" = "$MIN" ] && [ "${high%.*}" = "$MAX" ] || write_display ;;
            apply) saved_settings apply ;;
            reset)
                rm -f "$SYSCONF" "$IRQCONF" "$DISPCONF" "$FORCECONF" || die STORAGE_ERROR
                MODE=auto
                write_display || die DISPLAY_FAILED ;;
        esac
    } 9>"$DIR/control.lock"
}
# Read the entire sh -s asset before any early exit closes the caller's pipe.
main "$@"
