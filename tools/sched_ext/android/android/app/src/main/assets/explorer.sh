#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Invoked by Control via sh -s --. The app supplies registry() from controls.tsv.
export LC_ALL=C
umask 077
TAB=$(printf '\t')
fail() { printf 'DC_ERROR=%s\n' "$1"; exit 1; }

# Never use an inventory entry, a mode bit, or a caller-supplied pattern as
# authorization. Only templates in the packaged registry can grant access.
in_scope() {
    case "$1" in
        *[!A-Za-z0-9_./:@,+#-]*|*//*|*/./*|*/../*|*/.|*/..|*/|/sys/kernel/debug/*|\
        /sys/kernel/tracing/*|/sys/fs/bpf/*) return 1 ;;
        /sys/*|/proc/sys/*|/proc/game_opt/*|/proc/oplus_io_priority/*|\
        /proc/oplus_resctrl/*|/proc/ufs_feature/*|/proc/oplus_scheduler/sched_assist/sched_assist_enabled) return 0 ;;
        *) return 1 ;;
    esac
}

# One numeric placeholder per path. No eval, regex interpolation or globbing
# of a user-provided path. The prefix and suffix are literal.
matches() {
    case "$1" in
        *'#'*)
            prefix=${1%%#*} suffix=${1#*#}
            case "$2" in "$prefix"*"$suffix") ;; *) return 1 ;; esac
            digits=${2#"$prefix"}
            digits=${digits%"$suffix"}
            case "$digits" in ''|*[!0-9]*) return 1 ;; esac ;;
        *) [ "$1" = "$2" ] ;;
    esac
}

# Emit NUL-separated names for batched stat. Validate the digits after
# glob expansion, so e.g. cpu1foo cannot match cpu#.
controls() {
    registry | while IFS="$TAB" read -r template rest; do
        case "$template" in ''|'#'*) continue ;; esac
        in_scope "$template" || return 1
        case "$template" in
            *'#'*) set -- "${template%%#*}"[0-9]*"${template#*#}" ;;
            *) set -- "$template" ;;
        esac
        for item do
            matches "$template" "$item" && [ -f "$item" ] || continue
            printf '%s\0' "$item"
        done
    done | xargs -0 -r stat -L -c "%a$TAB%n"
}

# Toybox supports -printf. Older find implementations and BusyBox use stat
# in batches. Neither branch follows directory symlinks or opens attributes.
inventory() {
    case "$1" in
        sys) set -- /sys ;;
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

produce() {
    case "$1" in
        sys|sysctl|proc) inventory "$1" ;;
        controls) controls ;;
        modules) cat /proc/modules ;;
        config) gzip -dc /proc/config.gz ;;
    esac
}

# Bound the response before it crosses the app channel. Continue draining
# input on overflow, and distinguish a partial scan from an empty directory.
scan() {
    case "$1" in
        sys|sysctl|proc|controls|modules|config) ;;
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
            if (substr($0,index($0,"\t")+1) ~ /[[:cntrl:]]/) partial=1
            else emit($0)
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
    case "$1" in *'#'*) fail invalid ;; esac
    spec=$(
        registry | while IFS="$TAB" read -r template category en vi rule unit source; do
            matches "$template" "$1" || continue
            printf '%s\n' "$rule"
        done
    ) || fail invalid
    case "$spec" in ''|*[!A-Za-z0-9_'|':.+-]*) fail invalid ;; esac
    path=$(readlink -f "$1") || fail unavailable
    in_scope "$path" && [ -f "$path" ] || fail unavailable
    case "$1" in
        /proc/*) [ "$path" = "$1" ] || fail invalid; root=/proc ;;
        /sys/*) case "$path" in /sys/*) root=/sys ;; *) fail invalid ;; esac ;;
    esac
    device=$(stat -c %d "$root") || fail unavailable
    metadata=$(stat -c '%d %a' "$path") || fail unavailable
    [ "${metadata% *}" = "$device" ] || fail invalid
    mode=${metadata#* }
}

# Check integer syntax before numeric conversion. Avoid mksh signed 32-bit
# wraparound and awk automatic string coercion for enum tokens.
valid() {
    case "$1" in ''|*[!a-zA-Z0-9_.+-]*) return 1 ;; esac
    [ "${#1}" -le 64 ] || return 1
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

control() {
    authorize "$2"
    if [ "$1" = write ]; then
        valid "$3" && valid "$4" || fail invalid
        case "$mode" in *[2367]*) ;; *) fail write ;; esac
        current
        if [ "$value" != "$4" ]; then
            echo "DC_VALUE=$value"
            fail stale
        fi
        printf '%s\n' "$3" > "$path" || fail write
    fi
    current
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
    read:2|write:4) control "$@" ;;
    *) fail command ;;
esac
