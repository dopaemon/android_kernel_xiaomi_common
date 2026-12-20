#!/system/bin/sh
# Adapted from dopaemon/DoraCore-Toolkit v2.2. The original module takes priority.
MODDIR=${0%/*}
until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 2; done
sleep 5
sh "$MODDIR/dc.sh" companion || exit 0
sh "$MODDIR/dc.sh" apply
bb=/data/adb/ksu/bin/busybox
[ -x "$bb" ] || bb=/data/adb/magisk/busybox
[ -x "$bb" ] || exit 0
"$bb" inotifyd - /data/system/users/0:wy | while read -r event dir name; do
    case "$name" in
        settings_system.xml|settings_secure.xml) sh "$MODDIR/dc.sh" relock ;;
    esac
done
