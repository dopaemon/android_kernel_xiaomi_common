#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Invoked by Control via sh -s --. The app supplies registry() from controls.tsv.
export LC_ALL=C
umask 077
TAB=$(printf '\t')
conf_written= fs_written=
fail() {
    # An error after a successful write cannot establish that nothing changed.
    if [ "$conf_written" = 1 ]; then
        echo DC_ERROR=conf_unverified
    elif [ "$fs_written" = 1 ]; then
        echo DC_ERROR=fs_unverified
    else
        printf 'DC_ERROR=%s\n' "$1"
    fi
    exit 1
}

# Never use an inventory entry, a mode bit, or a caller-supplied pattern as
# authorization. Value rules and the two one-shot SLUB operations are separate.
in_scope() {
    case "$1" in
        *[!A-Za-z0-9_./:@,+#\ -]*|*//*|*/./*|*/../*|*/.|*/..|*/|/sys/kernel/debug/*|\
        /sys/kernel/tracing/*|/sys/fs/bpf/*) return 1 ;;
        /sys/*|/proc/sys/*|/proc/game_opt/*|/proc/oplus_io_priority/*|\
        /proc/oplus_resctrl/*|/proc/oplus_binder/fg_list_enable|/proc/ufs_feature/*|/proc/oplus_scheduler/sched_assist/sched_assist_enabled) return 0 ;;
        *) return 1 ;;
    esac
}

# Variable components are allowed only for known kernel interfaces.
# A device power group must belong to a registered device.
family() {
    case "$1" in
        /sys/devices/*/net/*/queues/*)
            dir=${1%/*}
            leaf=${1##*/}
            case "$dir/$leaf" in
                */queues/tx-*/byte_queue_limits/hold_time|*/queues/tx-*/byte_queue_limits/limit_min|*/queues/tx-*/byte_queue_limits/limit_max)
                    [ -f "$dir/inflight" ] || return 1
                    queue=${dir%/byte_queue_limits}
                    kind=tx leaf=byte_queue_limits/$leaf ;;
                */queues/tx-*/xps_cpus|*/queues/tx-*/xps_rxqs)
                    queue=$dir kind=tx ;;
                */queues/rx-*/rps_cpus|*/queues/rx-*/rps_flow_cnt)
                    queue=$dir kind=rx ;;
                *) return 1 ;;
            esac
            idx=${queue##*-}
            case "$idx" in ''|*[!0-9]*) return 1 ;; esac
            parent=${queue%/queues/*}
            [ "$parent/queues/$kind-$idx" = "$queue" ] || return 1
            iface=${parent##*/}
            case "$iface" in ''|.|..|*[!a-zA-Z0-9_.-]*) return 1 ;; esac
            [ "${#iface}" -le 15 ] && [ -f "$parent/uevent" ] || return 1
            case "${parent%/*}" in /sys/devices/*/net) ;; *) return 1 ;; esac
            case "$leaf" in
                xps_*) [ -f "$parent/queues/tx-1/$leaf" ] && [ -f "$parent/ifindex" ] || return 1 ;;
                rps_*) [ -f "$parent/ifindex" ] || return 1 ;;
            esac
            template="/sys/devices/**/net/@/queues/$kind-#/$leaf" ;;
        /sys/devices/virtual/workqueue/*/cpumask|/sys/devices/virtual/workqueue/*/nice|/sys/devices/virtual/workqueue/*/max_active|\
        /sys/devices/virtual/workqueue/*/affinity_scope|/sys/devices/virtual/workqueue/*/affinity_strict|/sys/fs/ext4/*/*)
            parent=${1%/*}
            instance=${parent##*/}
            case "$instance" in ''|.|..|features|*[!a-zA-Z0-9_.,:-]*) return 1 ;; esac
            case "${parent%/*}" in
                /sys/devices/virtual/workqueue) [ -f "$parent/per_cpu" ] || return 1 ;;
                /sys/fs/ext4) ;;
                *) return 1 ;;
            esac
            [ ! -L "$parent" ] || return 1
            template="${parent%/*}/@/${1##*/}" ;;
        /sys/fs/f2fs/*/*)
            parent=${1%/*}
            instance=${parent##*/}
            case "$instance" in ''|.|..|features|tuning|*[!a-zA-Z0-9_.-]*) return 1 ;; esac
            [ "${parent%/*}" = /sys/fs/f2fs ] && [ ! -L "$parent" ] && [ -f "$parent/features" ] || return 1
            template="/sys/fs/f2fs/@/${1##*/}" ;;
        /sys/fs/erofs/*/sync_decompress|/sys/fs/erofs/*/dir_ra_bytes)
            instance=${1#/sys/fs/erofs/}
            instance=${instance%/*}
            case "$instance" in ''|.|..|features|*[!a-zA-Z0-9_.:-]*) return 1 ;; esac
            [ ! -L "/sys/fs/erofs/$instance" ] || return 1
            template="/sys/fs/erofs/@/${1##*/}" ;;
        /sys/block/sd*/queue/*)
            disk=${1#/sys/block/sd}
            disk=${disk%%/*}
            case "$disk" in ''|*[!a-z]*) return 1 ;; esac
            template="/sys/block/@/${1#"/sys/block/sd$disk/"}" ;;
        /sys/kernel/slab/*/min_partial|/sys/kernel/slab/*/cpu_partial|\
        /sys/kernel/slab/*/shrink|/sys/kernel/slab/*/validate)
            instance=${1#/sys/kernel/slab/}
            instance=${instance%/*}
            case "$instance" in ''|*/*|.|..) return 1 ;; esac
            [ ! -L "/sys/kernel/slab/$instance" ] || return 1
            template="/sys/kernel/slab/@/${1##*/}" ;;
        /sys/devices/virtual/bdi/*/read_ahead_kb|/sys/devices/virtual/bdi/*/min_ratio_fine|\
        /sys/devices/virtual/bdi/*/max_ratio_fine|/sys/devices/virtual/bdi/*/strict_limit)
            instance=${1#/sys/devices/virtual/bdi/}
            instance=${instance%/*}
            case "$instance" in
                mtd-*) case "${instance#mtd-}" in ''|*[!0-9]*) return 1 ;; esac ;;
                *[!0-9:]*|:*|*:|*:*:*) return 1 ;;
                *:*) ;;
                *) return 1 ;;
            esac
            template="/sys/devices/virtual/bdi/@/${1##*/}" ;;
        /sys/devices/*/power/wakeup|/sys/devices/*/power/control|/sys/devices/*/power/async|/sys/devices/*/power/autosuspend_delay_ms)
            parent=${1%/power/*}
            [ -f "$parent/uevent" ] || return 1
            case "$1" in */wakeup) [ -f "$parent/power/wakeup_count" ] || return 1 ;; esac
            template="/sys/devices/**/power/${1##*/}" ;;
        /sys/devices/*/pmdown_time)
            parent=${1%/*}
            [ -f "$parent/uevent" ] && [ -f "$parent/dapm_widget" ] || return 1
            template="/sys/devices/**/pmdown_time" ;;
        /proc/sys/net/ipv[46]/conf/*/*|/proc/sys/net/ipv[46]/neigh/*/*|/sys/devices/virtual/net/*/*)
            parent=${1%/*}
            instance=${parent##*/}
            case "$instance" in ''|.|..|*[!a-zA-Z0-9_.-]*) return 1 ;; esac
            [ "${#instance}" -le 15 ] || return 1
            case "$parent" in /proc/sys/net/ipv[46]/conf/all) return 1 ;; esac
            template="${parent%/*}/@/${1##*/}" ;;
        *) return 1 ;;
    esac
}

# Expand only registry-supplied numeric placeholders. No caller-supplied glob.
numeric_matches() {
    prefix=${1%%#*} suffix=${1#*#}
    case "$2" in "$prefix"*"$suffix") ;; *) return 1 ;; esac
    digits=${2#"$prefix"}
    digits=${digits%"$suffix"}
    case "$digits" in ''|*[!0-9]*) return 1 ;; esac
}

# Android mksh uses an external printf. Avoid spawning a process for
# every result while preserving spaces and NUL separators for xargs.
if [ -n "${KSH_VERSION:-}" ] && command -v print >/dev/null 2>&1; then
    emit_path() { print -rn -- "$1"; print -n -- '\000'; }
else
    emit_path() { printf '%s\0' "$1"; }
fi

registry_paths() {
    registry | while IFS="$TAB" read -r key rest; do
        case "$key" in ''|'#'*) continue ;;
            /sys/block/@/queue/*)
                for item in /sys/block/sd*/"${key#/sys/block/@/}"; do
                    [ -f "$item" ] && family "$item" || continue
                    [ "$template" = "$key" ] && emit_path "$item"
                done
                continue ;;
            /sys/fs/f2fs/@/*|/sys/fs/ext4/@/*|/sys/devices/virtual/workqueue/@/*|\
            /sys/fs/erofs/@/*|/proc/sys/net/ipv[46]/conf/@/*|/proc/sys/net/ipv[46]/neigh/@/*|/sys/devices/virtual/net/@/*)
                for item in "${key%%@*}"*"${key#*@}"; do
                    [ -f "$item" ] && in_scope "$item" && family "$item" || continue
                    [ "$template" = "$key" ] && emit_path "$item"
                done
                continue ;;
            *'/@/'*|*'/**/'*) continue ;; esac
        in_scope "$key" || return 1
        case "$key" in
            *'#'*) set -- "${key%%#*}"[0-9]*"${key#*#}" ;;
            *) set -- "$key" ;;
        esac
        for item do
            [ -f "$item" ] || continue
            case "$key" in *'#'*) numeric_matches "$key" "$item" || continue ;; esac
            emit_path "$item"
        done
    done || return 1
}

control_paths() {
    registry_paths || return 1
    # Match canonical cache and device paths only. find never follows symlinks.
    find /sys/kernel/slab /sys/devices -xdev -type f \
        '(' -path '/sys/kernel/slab/*/min_partial' -o -path '/sys/kernel/slab/*/cpu_partial' \
        -o -path '/sys/devices/virtual/bdi/*/read_ahead_kb' \
        -o -path '/sys/devices/virtual/bdi/*/min_ratio_fine' -o -path '/sys/devices/virtual/bdi/*/max_ratio_fine' \
        -o -path '/sys/devices/virtual/bdi/*/strict_limit' -o -path '*/power/autosuspend_delay_ms' \
        -o -path '*/net/*/queues/tx-*/xps_cpus' -o -path '*/net/*/queues/tx-*/xps_rxqs' \
        -o -path '*/net/*/queues/rx-*/rps_cpus' -o -path '*/net/*/queues/rx-*/rps_flow_cnt' \
        -o -path '*/net/*/queues/tx-*/byte_queue_limits/hold_time' \
        -o -path '*/net/*/queues/tx-*/byte_queue_limits/limit_min' \
        -o -path '*/net/*/queues/tx-*/byte_queue_limits/limit_max' \
        -o -path '*/pmdown_time' -o -path '*/power/wakeup' -o -path '*/power/control' -o -path '*/power/async' ')' -print0 |
    while IFS= read -r -d '' item; do
        in_scope "$item" && family "$item" || continue
        # A driver may create this file but return EIO on every access.
        case "$item" in
            */power/wakeup)
                IFS= read -r state < "$item" || continue
                case "$state" in enabled|disabled) ;; *) continue ;; esac ;;
            */power/autosuspend_delay_ms) IFS= read -r delay < "$item" || continue ;;
        esac
        emit_path "$item"
    done
}

controls() {
    aliases || return 1
    control_paths | xargs -0 -r stat -L -c "%a$TAB%n"
}

# Map only editor paths to existing devices. Never traverse a symlink tree.
# Send metadata separately so the raw sysfs inventory keeps a single row
# per canonical path. The shell re-resolves the alias at read and write time.
alias_paths() {
    registry_paths || return 1
    for item in /sys/class/kgsl/kgsl-3d0/min_clock_mhz /sys/class/kgsl/kgsl-3d0/max_clock_mhz \
        /sys/class/kgsl/kgsl-3d0/devfreq/governor \
        /sys/class/qcom-battery/night_charging /sys/class/qcom-battery/input_suspend \
        /sys/class/backlight/panel0-backlight/brightness; do
        [ ! -f "$item" ] || emit_path "$item"
    done
}

aliases() {
    alias_paths | while IFS= read -r -d '' item; do
        case "$item" in /sys/class/*|/sys/block/*) ;; *) continue ;; esac
        target=$(readlink -f "$item") || continue
        case "$target" in /sys/devices/*) ;; *) continue ;; esac
        in_scope "$target" && in_scope "$item" || continue
        [ "${target##*/}" = "${item##*/}" ] || continue
        echo "DC_ALIAS${TAB}$target${TAB}$item"
    done
}

# Toybox supports -printf. Older find implementations and BusyBox use stat
# in batches. Neither branch follows directory symlinks or opens attributes.
inventory() {
    case "$1" in
        sys) aliases || return 1; set -- /sys ;;
        sysctl) set -- /proc/sys ;;
        proc)
            set --
            for dir in /proc/game_opt /proc/oplus* /proc/ufs_feature; do
                [ -d "$dir" ] && [ ! -L "$dir" ] || continue
                set -- "$@" "$dir"
            done
            [ "$#" -gt 0 ] || return 0 ;;
    esac
    set -- "$@" -xdev '(' -path /sys/kernel/debug -o -path /sys/kernel/tracing \
        -o -path /sys/fs/bpf ')' -prune -o -type f
    if find /sys -maxdepth 0 -printf '%m\t%p\n' >/dev/null 2>&1; then
        find "$@" -printf '%m\t%p\n'
    else
        find "$@" -print0 | xargs -0 -r stat -c "%a$TAB%n"
    fi
}

# Explicit read-only capability scan. Keep the ordinary sys inventory
# metadata-only. Never accept caller paths or return the delay itself.
autosuspend_paths() {
    find /sys/devices -xdev -type f -path '*/power/autosuspend_delay_ms' -print0 |
    while IFS= read -r -d '' item; do
        in_scope "$item" && family "$item" || continue
        [ "$template" = '/sys/devices/**/power/autosuspend_delay_ms' ] || continue
        if IFS= read -r delay < "$item"; then
            case "$delay" in
                -1|0) status=ready ;;
                ''|-0|0*|-0*|*[!0-9-]*) status=unavailable ;;
                -*) case "${delay#-}" in ''|*[!0-9]*) status=unavailable ;; *) status=outside ;; esac ;;
                *-*) status=unavailable ;;
                *) if [ "${#delay}" -le 5 ] && [ "$delay" -le 60000 ]; then
                       status=ready
                   else
                       status=outside
                   fi ;;
            esac
        else
            status=unavailable
        fi
        echo "$status$TAB$item"
    done
}

produce() {
    case "$1" in
        sys|sysctl|proc) inventory "$1" ;;
        controls) controls ;;
        autosuspend) autosuspend_paths ;;
        modules) cat /proc/modules ;;
        config) gzip -dc /proc/config.gz ;;
    esac
}

# Bound the response before it crosses the app channel. Continue draining
# input on overflow, and distinguish a partial scan from an empty directory.
scan() {
    case "$1" in
        sys|sysctl|proc|controls|modules|config|autosuspend) ;;
        *) fail command ;;
    esac
    { produce "$1" 2>/dev/null || echo DC_SCAN_FAILED; } |
    awk -v group="$1" '
        function emit(line) {
            if (rows >= 250000 || bytes + length(line) + 1 > 33554432) {
                partial=1
                return
            }
            print line
            rows++
            bytes+=length(line)+1
        }
        $0=="DC_SCAN_FAILED" { partial=1; next }
        group=="autosuspend" {
            if ($0 ~ /^(ready|outside|unavailable)\t\/sys\/devices\/.+\/power\/autosuspend_delay_ms$/) emit($0)
            else partial=1
            next
        }
        (group=="sys" || group=="controls") && $0 ~ /^DC_ALIAS\t\/sys\/devices\// {
            if (split($0,a,"\t")==3) {
                alias[a[2]]=a[3]
                target[a[3]]=a[2]
            }
            else partial=1
            next
        }
        group=="modules" {
            if ($1 ~ /^[a-zA-Z0-9_.-]+$/ && $2 ~ /^[0-9]+$/ && $3 ~ /^([0-9]+|-)$/)
                emit($1 "\t" $2 "\t" $3)
            else partial=1
            next
        }
        group=="config" {
            if ($0 ~ /^CONFIG_[A-Za-z0-9_]+=/) {
                key=substr($0,1,index($0,"="))
                val=substr($0,length(key)+1)
                if (val!="n")
                    emit(key (val ~ /^([ym]|-?[0-9]+|0[xX][0-9A-Fa-f]+)$/ ? val : "<string>"))
            }
            next
        }
        /^[0-7][0-7]?[0-7]?[0-7]?\t\// {
            node=substr($0,index($0,"\t")+1)
            if (node ~ /[[:cntrl:]]/) partial=1
            else if (group=="sys" && node in alias) emit($0 "\t" alias[node])
            else if (group=="controls" && node in target)
                emit(substr($0,1,index($0,"\t")) target[node] "\t" node)
            else if (group=="controls" && node ~ /^\/sys\/(block|class)\//) {
                if (node ~ /^\/sys\/class\/qcom-battery\//) emit($0)
                else partial=1
            } else emit($0)
            next
        }
        { partial=1 }
        END {
            if ((partial || group=="config") && !rows) {
                print "DC_ERROR=unavailable"
                exit 1
            }
            print (partial ? "DC_STATUS=truncated" : "DC_STATUS=ok")
        }'
}

# Match the rule before testing existence. Reject aliases out of the kernel
# filesystems and use the canonical name for the compare, write and readback.
authorize() {
    in_scope "$1" || fail invalid
    case "$1" in *'#'*|*'/@/'*) fail invalid ;; esac
    template=$1
    case "$1" in
        /sys/devices/*/pmdown_time|/sys/devices/*/net/*/queues/*)
            family "$1" || fail invalid ;;
        /sys/devices/*/power/wakeup|/sys/devices/*/power/control|/sys/devices/*/power/async|/sys/devices/*/power/autosuspend_delay_ms)
            family "$1" || fail invalid ;;
        /proc/sys/net/ipv[46]/neigh/default/gc_thresh[123]|\
        /proc/sys/net/ipv[46]/neigh/default/interval_probe_time_ms) ;;
        /proc/sys/net/ipv[46]/conf/*|/proc/sys/net/ipv[46]/neigh/*|/sys/devices/virtual/net/*/*|\
        /sys/fs/f2fs/*|/sys/fs/ext4/*|/sys/devices/virtual/workqueue/*/*|\
        /sys/fs/erofs/*|/sys/block/sd*/queue/*|/sys/kernel/slab/*|/sys/devices/virtual/bdi/*)
            family "$1" || fail invalid ;;
    esac
    spec=$(registry | awk -F '\t' -v node="$template" '
        $1==node {print $5; next}
        index($1,"#") {
            split($1,p,"#")
            n=length(node)-length(p[1])-length(p[2])
            if(n>0 && substr(node,1,length(p[1]))==p[1] &&
               substr(node,length(p[1])+1,n)~/^[0-9]+$/ &&
               substr(node,length(p[1])+n+1)==p[2]) print $5
        }') || fail invalid
    case "$spec" in ''|*[!A-Za-z0-9_'|':.,+-]*) fail invalid ;; esac
    check_file "$1"
}

check_file() {
    path=$(readlink -f "$1") || fail unavailable
    in_scope "$path" && [ -f "$path" ] || fail unavailable
    case "$1" in
        /sys/block/*)
            disk=${1#/sys/block/}
            disk=${disk%%/*}
            case "$path" in /sys/devices/*/block/"$disk"/"${1#"/sys/block/$disk/"}") ;; *) fail invalid ;; esac ;;
        *) [ "$template" = "$1" ] || [ "$path" = "$1" ] || fail invalid ;;
    esac
    case "$1" in
        /proc/*) [ "$path" = "$1" ] || fail invalid; root=/proc ;;
        /sys/*) case "$path" in /sys/*) root=/sys ;; *) fail invalid ;; esac ;;
    esac
    device=$(stat -c %d "$root") || fail unavailable
    metadata=$(stat -c '%d %a' "$path") || fail unavailable
    [ "${metadata% *}" = "$device" ] || fail invalid
    mode=${metadata#* }
}

# SLUB command files return no value. Never route them through read/write
# or accept a caller-supplied payload. The kernel may reject validation even
# when the file exists, for example without active slub_debug flags.
slab_action() {
    in_scope "$2" || fail invalid
    case "$2" in *'#'*|*'/@/'*) fail invalid ;; esac
    family "$2" || fail invalid
    case "$template" in
        /sys/kernel/slab/@/shrink|/sys/kernel/slab/@/validate) ;;
        *) fail invalid ;;
    esac
    check_file "$2"
    case "$mode" in *[2367]*) ;; *) fail write ;; esac
    if [ "${path##*/}" = validate ]; then
        debug=0
        for flag in red_zone poison store_user trace sanity_checks; do
            if IFS= read -r enabled < "${path%/*}/$flag" && [ "$enabled" = 1 ]; then
                debug=1
                break
            fi
        done
        [ "$debug" = 1 ] || fail debug_disabled
    fi
    if [ "$1" = probe ]; then
        echo DC_VALUE=ready
    else
        printf '1\n' > "$path" || fail write
        echo DC_VALUE=accepted
    fi
    echo DC_STATUS=ok
}

# Vector controls travel as one quoted argument with canonical single spaces.
# Restrict MAX/n to divisors that round-trip through the UKSM ratio scale.
valid_vector() {
    case "$1" in ''|*[!0-9MAX/\ ]*) return 1 ;; esac
    case "$path" in
        /proc/sys/net/ipv4/tcp_rmem|/proc/sys/net/ipv4/tcp_wmem) ordered=1 ;;
        *) ordered=0 ;;
    esac
    awk -v v="$1" -v fields="$spec" -v ordered="$ordered" 'BEGIN {
        count=split(fields,r,",")
        if (split(v,a," ")!=count) exit 1
        for (i=1;i<=count;i++) {
            canonical=canonical (i==1 ? "" : " ") a[i]
            if (r[i]=="ratio") {
                if (a[i] ~ /^MAX\/(1|2|4|5|10)$/) continue
                if (a[i] !~ /^[1-9][0-9]*$/ || a[i]+0 > 1000) exit 1
            } else {
                if (a[i] !~ /^(0|[1-9][0-9]*)$/ || length(a[i])>10 || split(r[i],b,":")!=2 ||
                    a[i]+0 < b[1]+0 || a[i]+0 > b[2]+0) exit 1
                if (ordered && i>1 && a[i]+0 < a[i-1]+0) exit 1
            }
        }
        exit !(v==canonical)
    }'
}

# Check integer syntax before numeric conversion. Avoid mksh signed 32-bit
# wraparound and awk automatic string coercion for enum tokens.
valid() {
    if [ "$spec" = mask32 ]; then
        case "$1" in 0) return 0 ;; ''|0*|*[!0-9a-f]*) return 1 ;; esac
        [ "${#1}" -le 8 ]
        return
    fi
    # Eight 10-digit nanosecond values and seven separators fit in 87 bytes.
    case "$spec" in *,*) [ "${#1}" -le 87 ] && valid_vector "$1"; return ;; esac
    [ "${#1}" -le 64 ] || return 1
    case "$1" in ''|*[!a-zA-Z0-9_.+-]*) return 1 ;; esac
    case "$spec" in
        *:*) awk -v v="$1" -v range="$spec" 'BEGIN {
                if (split(range,b,":")!=2) exit 1
                for (i=0;i<3;i++) {
                    s=i==0 ? v : b[i]
                    if (s !~ /^(0|-?[1-9][0-9]*)$/ || length(s)>15) exit 1
                }
                exit !(v+0 >= b[1]+0 && v+0 <= b[2]+0)
            }' ;;
        *'|'*) case "|$spec|" in *"|$1|"*) return 0 ;; *) return 1 ;; esac ;;
        *) return 1 ;;
    esac
}

current() {
    value=$(head -c 256 "$path") || fail unavailable
    [ "${#value}" -lt 256 ] || fail invalid
    if [ "$spec" = mask32 ]; then
        case "$value" in ''|*[!0-9a-f]*) fail invalid ;; esac
        [ "${#value}" -le 8 ] || fail unavailable
        while [ "${value#0}" != "$value" ]; do value=${value#0}; done
        value=${value:-0}
        return
    fi
    case "$path" in
        */core_ctl/busy_up_thres|*/core_ctl/busy_down_thres)
            # core_ctl appends a space even for a one-CPU cluster.
            value=${value% } ;;
    esac
    case "$spec" in
        *,*)
            value=$(printf '%s\n' "$value" | awk 'NR != 1 {exit 1} { $1=$1; print }') || fail invalid
            valid "$value" || fail invalid
            return ;;
    esac
    case "$path" in
        /sys/devices/system/cpu/cpu*/power/pm_qos_resume_latency_us)
            [ "$value" != 'n/a' ] || { fail unavailable; } ;;
    esac
    case "$path" in
        /sys/devices/virtual/workqueue/*/affinity_scope)
            case "$value" in 'default ('*')') value=default ;; esac ;;
    esac
    if [ "$path" = /proc/oplus_scheduler/sched_assist/sched_assist_enabled ]; then
        case "$value" in enabled=*) value=${value#enabled=} ;; *) fail invalid ;; esac
    fi
    case "$value" in
        *'['*']'*) value=${value#*'['}; value=${value%%']'*} ;;
    esac
    # Some drivers ship with a disabled numeric sentinel outside the supported
    # write choices. Display the sentinel, but never accept it as EXPECTED.
    case "$value" in
        ''|*[!0-9-]*) valid "$value" || fail invalid ;;
        *) [ "${#value}" -le 15 ] && printf '%s\n' "$value" | grep -Eq '^(0|-?[1-9][0-9]*)$' || fail invalid ;;
    esac
}

# Return the available bit indices, never infer CPU count from the mask
# width. Validate both masks immediately before a write, including on mksh
# where signed arithmetic cannot represent a full 32-bit unsigned bitmap.
mask_choices() {
    case "$path" in
        */xps_rxqs)
            set -- "${path%/queues/*}"/queues/rx-[0-9]*
            for rx do
                [ -d "$rx" ] && [ ! -L "$rx" ] || return 1
                echo "${rx##*-}"
            done ;;
        */rps_cpus|*/rps_default_mask)
            # RPS filters both the scheduling domain and workqueue masks.
            cpu_dir=/sys/devices/system/cpu
            cat "$cpu_dir/online" || return 1
            cat "$cpu_dir/isolated" || return 1
            if [ -e "$cpu_dir/nohz_full" ]; then
                cat "$cpu_dir/nohz_full" || return 1
            fi ;;
        *) cat /sys/devices/system/cpu/online ;;
    esac
}
check_mask() {
    case "$path" in */rps_cpus|*/rps_default_mask) rps=1 ;; *) rps=0 ;; esac
    global_mask=
    case "$path" in
        /sys/devices/virtual/workqueue/*/cpumask)
            global_mask=$(cat /sys/devices/virtual/workqueue/cpumask) || fail unavailable
            case "$global_mask" in ''|*[!0-9a-f]*) fail unavailable ;; esac
            [ "${#global_mask}" -le 8 ] || fail unavailable
            echo "DC_GLOBAL_MASK=$global_mask" ;;
    esac
    choices=$(mask_choices | awk -F, -v global="$global_mask" -v rps="$rps" -v old="$1" -v new="$2" '
        function bit(hex, id,   k, n, shift) {
            k=length(hex)-int(id/4)
            if (k<1) return 0
            n=index("0123456789abcdef",substr(hex,k,1))-1
            for (shift=0;shift<id%4;shift++) n=int(n/2)
            return n%2
        }
        function intersects(hex,   id) {
            for (id=0;id<32;id++)
                if (allowed[id] && bit(global,id) && bit(hex,id)) return 1
            return 0
        }
        function valid_bits(hex, i, j, n) {
            for (i=length(hex); i>0; i--) {
                n=index("0123456789abcdef",substr(hex,i,1))-1
                for (j=0; j<4; j++) {
                    if (n%2 && !allowed[4*(length(hex)-i)+j]) return 0
                    n=int(n/2)
                }
            }
            return 1
        }
        { for (i=1;i<=NF;i++) {
            if ($i !~ /^[0-9]+(-[0-9]+)?$/) exit 1
            count=split($i,b,"-")
            lo=b[1]+0; hi=b[count]+0
            if (lo>hi || hi>31) exit 1
            for (j=lo;j<=hi;j++) allowed[j]=(!rps || NR==1)
        } }
        END {
            if (length(global) && length(new) && !intersects(new)) exit 1
            if (!NR || (!length(global) && !valid_bits(old)) || !valid_bits(new)) exit 1
            for (i=0;i<32;i++) if (allowed[i]) list=list (length(list) ? "," : "") i
            if (!length(list)) exit 1
            print list
        }') || fail mask_changed
    echo "DC_CHOICES=$choices"
    if [ -n "$global_mask" ]; then
        mask_pin="work=$global_mask:$choices"
        if [ -n "$2" ]; then
            [ "$3" = "$mask_pin" ] || fail mask_changed
        else
            echo "DC_PIN=$mask_pin"
        fi
    fi
}

# A recreated netdev can have the same name, queue IDs and initial value.
# Pin the ifindex from the read, including for per-interface sysctls.
net_identity() {
    observed=$(cat "$net_dir/ifindex") || fail changed_target
    case "$observed" in ''|0*|*[!0-9]*) fail changed_target ;; esac
    [ "$observed" = "$1" ] || fail changed_target
}

# Device names and symlink targets can both be reused after media changes.
# The kernel increments diskseq even when the same loop name is rebound.
disk_identity() {
    if [ -n "$bdi_dir" ]; then
        [ "$(readlink -f "/sys/dev/block/${bdi_dir##*/}")" = "$disk_dir" ] &&
            [ "$(readlink -f "$disk_dir/bdi")" = "$bdi_dir" ] || fail changed_target
    fi
    observed_seq=$(cat "$disk_dir/diskseq") || fail changed_target
    case "$observed_seq" in ''|0*|*[!0-9]*) fail changed_target ;; esac
    [ "$observed_seq" = "$disk_seq" ] || fail changed_target
}

# Use both kernfs identity and the USB address where the device has one.
# USB port names alone can be reused when a different device is connected.
power_identity() {
    identity=$(stat -c '%d:%i' "$path") || return 1
    ancestor=${path%/*}
    while [ "$ancestor" != /sys/devices ] && [ -n "$ancestor" ]; do
        if [ -f "$ancestor/busnum" ] && [ -f "$ancestor/devnum" ]; then
            bus=$(cat "$ancestor/busnum") && num=$(cat "$ancestor/devnum") || return 1
            case "$bus:$num" in *[!0-9:]*|:*|*:) return 1 ;; esac
            identity=$identity:$bus:$num
            break
        fi
        ancestor=${ancestor%/*}
    done
    echo "power=$identity"
}

# WALT always consumes eight entries. Require a complete CPU policy map
# and accept only zero or a frequency exported for the corresponding CPU.
input_policies() {
    cpu_base=/sys/devices/system/cpu
    [ "$(cat "$cpu_base/possible")" = 0-7 ] || return 1
    for policy in "$cpu_base"/cpufreq/policy[0-9]*; do
        [ -d "$policy" ] || return 1
        related=$(cat "$policy/related_cpus") || return 1
        frequencies=$(cat "$policy/scaling_available_frequencies") || return 1
        case "$related$frequencies" in *[!0-9\ ]*) return 1 ;; esac
        echo "$related:$frequencies"
    done
}
check_input_boost() {
    policies=$(input_policies | awk -F: -v old="$1" -v proposed="$2" '
        BEGIN {
            if (split(old,a," ")!=8) exit 1
            if (length(proposed) && split(proposed,b," ")!=8) exit 1
        }
        {
            if (NF!=2) exit 1
            nc=split($1,cpu," ")
            nf=split($2,freq," ")
            if (!nc || !nf || nf>256) exit 1
            for (j=1;j<=nf;j++)
                if (freq[j] !~ /^[1-9][0-9]*$/ || freq[j]+0 > 5000000) exit 1
            for (i=1;i<=nc;i++) {
                if (cpu[i] !~ /^[0-7]$/ || seen[cpu[i]]++) exit 1
                slot=cpu[i]+1
                if (length(proposed)) {
                    first=(a[slot]=="0")
                    second=(b[slot]=="0")
                    for (j=1;j<=nf;j++) {
                        if (a[slot]==freq[j]) first=1
                        if (b[slot]==freq[j]) second=1
                    }
                    if (!first || !second) exit 1
                }
            }
            print "DC_POLICY_" NR "=" $0
        }
        END { for (i=0;i<8;i++) if (!seen[i]) exit 1 }
    ') || fail boost_policy
    if [ -z "$2" ]; then echo "$policies"; fi
}

# Match the kernel's device number, not a pathname supplied by the caller.
# Only the mount flags relevant to the controls cross the app boundary.
volume_info() {
    fs_dir=${path%/*}
    volume=${fs_dir##*/}
    block=/sys/class/block/$volume
    devno=$(cat "$block/dev") || return 1
    case "$devno" in *[!0-9:]*|:*|*:|*:*:*) return 1 ;; *:*) ;; *) return 1 ;; esac
    if [ -f "$block/partition" ]; then
        block=$(readlink -f "$block/..") || return 1
    fi
    seq=$(cat "$block/diskseq") || return 1
    case "$seq" in ''|0*|*[!0-9]*) return 1 ;; esac
    attr=$(stat -c '%d:%i' "$path") || return 1
    # Bind mounts can share a superblock. Prefer the lowest writable mount ID.
    fs_options=$(awk -v dev="$devno" '
        $3==dev && $(NF-2)=="f2fs" && $(NF-3)=="-" {
            rw=(("," $6 ",") ~ /,rw,/ && ("," $NF ",") ~ /,rw,/)
            if (!id || rw>writable || (rw==writable && $1+0<id)) {
                id=$1+0; writable=rw; opts="," $NF ","
            }
        }
        END {
            if (!id) exit 1
            flags=writable ? "rw" : "ro"
            if (opts ~ /,discard,/) flags=flags ",discard"
            if (opts ~ /,discard_unit=block,/) flags=flags ",block"
            if (opts ~ /,compress_cache,/) flags=flags ",compress"
            if (opts ~ /,age_extent_cache,/) flags=flags ",age"
            if (opts ~ /,active_logs=6,/) flags=flags ",logs6"
            if (opts ~ /,atgc,/) flags=flags ",atgc"
            if (opts ~ /,background_gc=(on|sync),/) flags=flags ",gc"
            else if (opts ~ /,gc_merge,/) flags=flags ",merge"
            if (opts ~ /,checkpoint=disable/) flags=flags ",nocp"
            print id ":" flags
        }' /proc/self/mountinfo) || return 1
    flags=${fs_options#*:}
    if [ -f "$fs_dir/atgc_enabled" ]; then
        case "$(cat "$fs_dir/atgc_enabled")" in
            1) flags=$flags,active ;;
            0) ;;
            *) return 1 ;;
        esac
    fi
    fs_token="f2fs=$devno:$seq:$attr:${fs_options%%:*}:$flags"
    fs_state=ready
    case "$path" in
        */atgc_age_threshold)
            case ",$flags," in *,active,*) ;; *) fs_state=inactive ;; esac ;;
        */atgc_*)
            case ",$flags," in *,atgc,*) ;; *) fs_state=atgc ;; esac ;;
        */compress_*)
            case ",$flags," in *,compress,*) ;; *) fs_state=compress ;; esac ;;
        */hot_data_age_threshold|*/warm_data_age_threshold|*/last_age_weight)
            case ",$flags," in *,age,logs6,*) ;; *) fs_state=age ;; esac ;;
        */min_hot_blocks)
            case ",$flags," in *,logs6,*) ;; *) fs_state=logs6 ;; esac ;;
        */discard_granularity|*/discard_io_aware_gran|*/max_ordered_discard)
            case ",$flags," in *,discard,block,*) ;; *) fs_state=block ;; esac ;;
        */*discard*)
            case ",$flags," in *,discard,*) ;; *) fs_state=discard ;; esac ;;
        */gc_*sleep_time)
            case ",$flags," in *,gc,*|*,merge,*) ;; *) fs_state=gc ;; esac ;;
        */cp_interval)
            case ",$flags," in *,nocp,*) fs_state=nocp ;; esac ;;
    esac
    case "$flags" in ro*) fs_state=ro ;; esac
    return 0
}

# A remount can reuse the pathname between the check and the write.
# Hold the original sysfs file open so a replacement cannot receive it.
write_volume() {
    [ "$(stat -Lc '%d:%i' /proc/self/fd/8)" = "$attr" ] || fail changed_target
    volume_info && [ "$fs_token" = "$fs_pin" ] || fail changed_target
    [ "$fs_state" = ready ] || fail fs_locked
    current
    [ "$value" = "$2" ] || fail stale
    printf '%s\n' "$1" >&8 || fail write
    fs_written=1
}

control() {
    authorize "$2"
    fs_pin=
    case "$path" in
        /sys/fs/f2fs/*/*)
            volume_info || fail unavailable
            fs_pin=$fs_token
            if [ "$1" = write ]; then
                [ "$#" = 5 ] && [ "$5" = "$fs_pin" ] || fail changed_target
                [ "$fs_state" = ready ] || fail fs_locked
            fi ;;
    esac
    disk_dir= bdi_dir=
    case "$path" in
        /sys/devices/*/block/*/queue/*) disk_dir=${path%/queue/*} ;;
        /sys/devices/*/block/*/power/*)
            parent=${path%/power/*}
            if [ -f "$parent/diskseq" ]; then
                disk_dir=$parent
            elif [ -f "$parent/partition" ]; then
                disk_dir=${parent%/*}
            fi ;;
        /sys/devices/virtual/bdi/*:*/*)
            bdi_dir=${path%/*}
            bdi_dir=${bdi_dir%/power}
            disk_dir=$(readlink -f "/sys/dev/block/${bdi_dir##*/}") || fail changed_target
            case "$disk_dir" in /sys/devices/*/block/*) ;; *) fail changed_target ;; esac ;;
    esac
    if [ -n "$disk_dir" ]; then
        disk_seq=$(cat "$disk_dir/diskseq") || fail changed_target
        disk_identity
        if [ "$1" = write ]; then
            [ "$#" = 5 ] && [ "$5" = "diskseq=$disk_seq:$path" ] || fail changed_target
        fi
    fi
    net_dir=
    case "$path" in
        /sys/devices/*/net/*/queues/*) net_dir=${path%/queues/*} ;;
        /sys/devices/*/net/*/power/*) net_dir=${path%/power/*} ;;
        /sys/devices/virtual/net/*/*) net_dir=${path%/*} ;;
        /proc/sys/net/ipv[46]/neigh/default/*|/proc/sys/net/ipv[46]/conf/default/*) ;;
        /proc/sys/net/ipv[46]/neigh/*/*|/proc/sys/net/ipv[46]/conf/*/*)
            dir=${path%/*}
            net_dir=/sys/class/net/${dir##*/} ;;
    esac
    # These interface settings are combined with a read-only view of
    # conf/all. Require the value displayed at confirmation to remain valid.
    all_file= conf_pin=
    case "$path" in
        /proc/sys/net/ipv4/conf/*/arp_notify|/proc/sys/net/ipv4/conf/*/arp_evict_nocarrier|/proc/sys/net/ipv4/conf/*/force_igmp_version|\
        /proc/sys/net/ipv6/conf/*/ndisc_notify|/proc/sys/net/ipv6/conf/*/ndisc_evict_nocarrier|/proc/sys/net/ipv6/conf/*/force_mld_version)
            all_file="${path%/*/*}/all/${path##*/}"
            all_value=$(cat "$all_file") || fail unavailable
            valid "$all_value" || fail unavailable
            # The default pseudo-interface has no ifindex.
            scope=default
            if [ -n "$net_dir" ]; then
                scope=$(cat "$net_dir/ifindex") || fail changed_target
                net_identity "$scope"
            fi
            conf_pin="conf=$scope:$all_value"
            if [ "$1" = write ]; then
                [ "$#" = 5 ] && [ "$5" = "$conf_pin" ] || fail changed_target
            fi ;;
    esac
    power_pin= mask_pin=
    if [ -z "$net_dir$disk_dir" ]; then
        case "$path" in
            /sys/devices/*/power/*|/sys/devices/*/pmdown_time)
                power_pin=$(power_identity) || fail changed_target
                if [ "$1" = write ]; then
                    [ "$#" = 5 ] && [ "$5" = "$power_pin" ] || fail changed_target
                fi ;;
        esac
    fi
    if [ -n "$net_dir" ]; then
        [ "$path" = "$2" ] || fail changed_target
        if [ -n "$conf_pin" ]; then
            pinned=$scope
        elif [ "$1" = write ]; then
            case "$5" in ifindex=*) pinned=${5#ifindex=} ;; *) fail changed_target ;; esac
        else
            pinned=$(cat "$net_dir/ifindex") || fail changed_target
        fi
        net_identity "$pinned"
    else
        case "$1:$#" in
            read:3) [ "$path" = "$3" ] || fail changed_target ;;
            write:5)
                case "$path" in
                    /sys/devices/virtual/workqueue/*/cpumask) ;; # verified by check_mask
                    *) [ -n "$disk_dir$power_pin$conf_pin$fs_pin" ] || [ "$path" = "$5" ] || fail changed_target ;;
                esac ;;
            write:4) [ "$path" = "$2" ] || fail changed_target ;;
        esac
    fi
    case "$path" in
        /sys/devices/virtual/workqueue/*/cpumask|/sys/devices/virtual/workqueue/*/affinity_*|/sys/devices/virtual/workqueue/*/nice)
            dir=${path%/*}
            limit=$(cat "$dir/max_active") || fail unavailable
            case "$limit" in ''|*[!0-9]*) fail invalid ;; esac
            if [ "$limit" -le 1 ] || [ "$(cat "$dir/per_cpu")" != 0 ]; then
                [ "$1" != write ] || fail ordered_queue
                echo DC_ORDERED=1
            fi ;;
    esac
    if [ "$1" = write ]; then
        case "$path" in
            /sys/devices/*/block/*/queue/nr_requests)
                scheduler=$(cat "${path%/*}/scheduler") || fail unavailable
                case "$scheduler" in none|*'[none]'*) ;; *) fail scheduler ;; esac ;;
        esac
        valid "$3" && valid "$4" || fail invalid
        case "$mode" in *[2367]*) ;; *) fail write ;; esac
        current
        if [ "$value" != "$4" ]; then
            echo "DC_VALUE=$value"
            fail stale
        fi
        case "$path" in
            */power/wakeup)
                wake_path=$(printf '%s' "$path" | tr '[:upper:]' '[:lower:]') || fail invalid
                case "$wake_path" in
                    *pwrkey*|*powerkey*|*power-key*|*gpio_keys*|*gpio-keys*|*alarmtimer*|*rtc*|*pon_hlos*|*pl031*)
                        [ "$3" != disabled ] || fail wake_guard ;;
                esac ;;
            /sys/devices/virtual/workqueue/*/cpumask)
                [ "$3" != "$4" ] || fail invalid ;;
        esac
        case "$path" in
            /sys/fs/f2fs/*/*|/proc/game_opt/*|/proc/sys/walt/input_boost/input_boost_freq)
                [ "$3" != "$4" ] || fail invalid ;;
        esac
        if [ "$spec" = mask32 ]; then check_mask "$4" "$3" "$5"; fi
        case "$path" in
            */byte_queue_limits/limit_min|*/byte_queue_limits/limit_max)
                if [ "${path##*/}" = limit_min ]; then other=limit_max; else other=limit_min; fi
                peer=$(head -c 32 "${path%/*}/$other") || fail unavailable
                valid "$peer" || fail invalid
                if [ "$other" = limit_max ]; then
                    [ "$3" -le "$peer" ] || fail bounds
                else
                    [ "$peer" -le "$3" ] || fail bounds
                fi ;;
            */core_ctl/busy_up_thres|*/core_ctl/busy_down_thres)
                # Never broadcast a single setting to a multi-core cluster.
                if [ "${path##*/}" = busy_up_thres ]; then
                    sibling=busy_down_thres
                    up=1
                else
                    sibling=busy_up_thres
                    up=0
                fi
                awk -v proposed="$3" -v up="$up" '
                    BEGIN { count = split(proposed, levels, " ") }
                    NR != 1 || NF != count { exit 1 }
                    { for (i = 1; i <= NF; i++) {
                        if ($i !~ /^(0|[1-9][0-9]*)$/ || $i+0 > 100) exit 1
                        if (up ? levels[i]+0 < $i+0 : levels[i]+0 > $i+0) exit 1
                    } }
                    END { if (NR != 1) exit 1 }
                ' "${path%/*}/$sibling" || fail cluster_bounds ;;
            /sys/devices/system/cpu/cpu*/core_ctl/task_thres)
                # The driver exports one busy threshold per CPU in the cluster.
                # Keep UINT_MAX out of signed mksh arithmetic.
                awk -v v="$3" '
                    NR != 1 || NF < 1 || NF > 6 { exit 1 }
                    { for (i=1; i<=NF; i++) if ($i !~ /^[0-9]+$/) exit 1
                      if (v+0 < NF) exit 1 }
                    END { if (NR != 1) exit 1 }
                ' "${path%/*}/busy_up_thres" || fail cluster_size ;;
        esac
        # Changing queue depth under an I/O scheduler can reset async_depth.
        case "$path" in
            /sys/devices/*/block/*/queue/scheduler)
                available=$(tr -d '[]' < "$path") || fail unavailable
                case " $available " in *" $3 "*) ;; *) fail unavailable ;; esac ;;
            /sys/devices/system/cpu/cpuidle/current_governor)
                available=$(cat "${path%/*}/available_governors") || fail unavailable
                case " $available " in *" $3 "*) ;; *) fail unavailable ;; esac ;;
            /sys/devices/*/block/*/queue/iosched/strict_guarantees)
                if [ "$3" = 1 ]; then
                    idle=$(cat "${path%/*}/slice_idle_us") || fail unavailable
                    case "$idle" in ''|*[!0-9]*) fail invalid ;; esac
                    [ "$idle" -ge 8000 ] || fail bfq_idle
                fi ;;
            /sys/devices/*/block/*/queue/nr_requests)
                scheduler=$(cat "${path%/*}/scheduler") || fail unavailable
                case "$scheduler" in none|*'[none]'*) ;; *) fail scheduler ;; esac ;;
        esac
        [ -z "$disk_dir" ] || disk_identity
        if [ -n "$power_pin" ]; then
            [ "$(power_identity)" = "$power_pin" ] || fail changed_target
        fi
        if [ -n "$mask_pin" ]; then
            [ "$(cat /sys/devices/virtual/workqueue/cpumask)" = "$global_mask" ] || fail mask_changed
        fi
        if [ -n "$conf_pin" ]; then
            [ "$(cat "$all_file")" = "$all_value" ] || fail changed_target
        fi
        [ -z "$net_dir" ] || net_identity "$pinned"
        if [ "$path" = /proc/sys/walt/input_boost/input_boost_freq ]; then
            check_input_boost "$4" "$3"
            # The policy scan can span a concurrent update.
            current
            [ "$value" = "$4" ] || fail stale
        fi
        if [ -n "$fs_pin" ]; then
            write_volume "$3" "$4" 8<>"$path" || fail write
        elif ! printf '%s\n' "$3" > "$path"; then
            if [ "$spec" = mask32 ]; then
                current
                echo "DC_VALUE=$value"
                [ "$value" = "$4" ] || fail verify
            fi
            fail write
        fi
        if [ -n "$conf_pin" ]; then conf_written=1; fi
    fi
    current
    case "$path" in
        */power/wakeup)
            count=$(head -c 32 "${path%/*}/wakeup_count") || count=
            case "$count" in ''|*[!0-9]*) ;; *) echo "DC_WAKE_COUNT=$count" ;; esac ;;
    esac
    if [ "$path" = /proc/sys/walt/input_boost/input_boost_freq ] && [ "$1" = read ]; then
        check_input_boost "$value" ""
    fi
    if [ "$spec" = mask32 ] && [ "$1" = read ]; then check_mask "$value" ""; fi
    if [ -n "$disk_dir" ]; then
        if [ "$1" = read ]; then
            case "$path" in
                */queue/scheduler|*/queue/nr_requests)
                    schedulers=$(cat "$disk_dir/queue/scheduler") || fail unavailable
                    case "$schedulers" in
                        *'['*']'*) active=${schedulers#*'['}; active=${active%%']'*} ;;
                        none) active=none ;;
                        *) fail unavailable ;;
                    esac
                    case "$path" in
                        */scheduler) [ "$active" = "$value" ] || fail stale ;;
                    esac
                    echo "DC_SCHEDULERS=$schedulers"
                    echo "DC_ACTIVE=$active" ;;
            esac
        fi
        disk_identity
        echo "DC_DISKSEQ=$disk_seq"
    fi
    if [ -n "$net_dir" ]; then
        net_identity "$pinned"
        echo "DC_IFINDEX=$pinned"
    fi
    if [ -n "$power_pin" ]; then
        [ "$(power_identity)" = "$power_pin" ] || fail changed_target
        echo "DC_PIN=$power_pin"
    fi
    if [ -n "$conf_pin" ]; then
        [ "$(cat "$all_file")" = "$all_value" ] || fail changed_target
        echo "DC_CONF_ALL=$all_value"
        echo "DC_PIN=$conf_pin"
    fi
    if [ -n "$fs_pin" ]; then
        volume_info && [ "$fs_token" = "$fs_pin" ] || fail changed_target
        echo "DC_PIN=$fs_pin"
        echo "DC_F2FS=$fs_state"
    fi
    echo "DC_VALUE=$value"
    if [ "$1" = write ] && [ "$value" != "$3" ]; then fail verify; fi
    echo DC_STATUS=ok
}

# No diagnostics from kernel or file utilities may reach the UI.
exec 2>/dev/null
set -o pipefail
[ "$(id -u)" = 0 ] || fail root
if [ -e /dev/doracore ] || [ -L /dev/doracore ]; then
    [ ! -L /dev/doracore ] && [ "$(head -c 16 /dev/doracore)" = doracore ] || fail kernel
else
    case "$(uname -r)" in *DoraCore*) ;; *) fail kernel ;; esac
fi
case "$1:$#" in
    scan:2) scan "$2" ;;
    read:2|read:3|write:4|write:5) control "$@" ;;
    probe:2|action:2) slab_action "$@" ;;
    *) fail command ;;
esac
