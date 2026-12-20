#!/system/bin/sh
# SPDX-License-Identifier: GPL-2.0-only
# Invoked once per request. $1 is the immutable APK native library executable.
umask 077
BIN=$1
ACTION=$2
MODE=${3:-vtime}
SYS=/sys/kernel/sched_ext
RUN=/data/adb/doracore_scx_app
fail() {
    echo "DC_ERROR=$1"
    [ ! -s "$RUN/error.log" ] || [ "$1" != attach ] || tail -n 5 "$RUN/error.log"
    exit 1
}
[ "$(id -u)" = 0 ] || fail root
case "$ACTION" in status|start|stop) ;; *) fail command ;; esac
case "$MODE" in vtime|fifo|partial) ;; *) fail command ;; esac
echo "DC_KERNEL=$(uname -r)"
[ -r "$SYS/state" ] && [ -r "$SYS/root/ops" ] && [ -r "$SYS/enable_seq" ] || fail kernel
[ -d /data/adb ] || fail storage
mkdir -p "$RUN" || fail storage
cd "$RUN" || fail storage
{
flock -n 9 || fail busy

state() { cat "$SYS/state" 2>/dev/null; }
ops() { cat "$SYS/root/ops" 2>/dev/null; }
owned() {
    [ -r owner ] && read -r pid born active < owner || return 1
    case "$pid" in ''|*[!0-9]*|0|1) return 1 ;; esac
    case "$active" in vtime|fifo|partial) ;; *) return 1 ;; esac
    [ -n "$born" ] && [ "$(readlink "/proc/$pid/exe")" = "$BIN" ] &&
        [ "$(awk '{print $22}' "/proc/$pid/stat" 2>/dev/null)" = "$born" ]
}
status() {
    s=$(state)
    echo "DC_BORE=$(cat /proc/sys/kernel/sched_bore 2>/dev/null)"
    echo "DC_SEQ=$(cat "$SYS/enable_seq")"
    case "$s" in
        disabled)
            [ -s /sys/kernel/btf/vmlinux ] || fail btf
            echo DC_STATE=off ;;
        enabled)
            if owned && [ "$(ops)" = simple ]; then
                echo "DC_STATE=$active"
            else
                echo "DC_OPS=$(ops)"
                echo DC_STATE=foreign
            fi ;;
        *) fail busy ;;
    esac
}
stop() {
    if ! owned; then
        [ "$(state)" = disabled ] || fail foreign
        rm -f owner
        return 0
    fi
    kill -TERM "$pid" || fail stop
    for i in $(seq 1 50); do
        if ! owned && [ "$(state)" = disabled ]; then
            rm -f owner
            return 0
        fi
        sleep 0.1
    done
    fail stop
}
start() {
    [ -x "$BIN" ] || fail binary
    [ -s /sys/kernel/btf/vmlinux ] || fail btf
    if owned; then
        if [ "$active" = "$MODE" ] && [ "$(state)" = enabled ] && [ "$(ops)" = simple ]; then
            return 0
        fi
        stop
    fi
    [ "$(state)" = disabled ] || fail foreign
    rm -f owner
    case "$MODE" in
        vtime) set -- ;;
        partial) set -- -p ;;
        fifo) set -- -f ;;
    esac
    : >error.log || fail storage
    setsid sh -c '
        trap "" HUP
        born=$(awk "{print \$22}" /proc/$$/stat) || exit 1
        echo "$$ $born $1" >owner || exit 1
        shift
        exec "$@"
    ' scx-worker "$MODE" "$BIN" "$@" 9>&- </dev/null >/dev/null 2>error.log &
    for i in $(seq 1 80); do
        sleep 0.1
        if owned; then
            if [ "$(state)" = enabled ] && [ "$(ops)" = simple ]; then
                return 0
            fi
        elif [ -s owner ] && [ -s error.log ]; then
            break
        fi
    done
    if owned; then kill -TERM "$pid" || :; else rm -f owner; fi
    fail attach
}
case "$ACTION" in start) start ;; stop) stop ;; esac
status
} 9>control.lock
