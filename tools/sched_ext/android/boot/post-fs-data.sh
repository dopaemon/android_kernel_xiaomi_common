#!/system/bin/sh
# Adapted from dopaemon/DoraCore-Toolkit v2.2. SurfaceFlinger reads these only at startup.
MODDIR=${0%/*}
[ -f /data/adb/doracore/force_rr ] || exit 0
sh "$MODDIR/dc.sh" companion || exit 0
rp=/data/adb/ksu/bin/resetprop
[ -x "$rp" ] || rp=resetprop
"$rp" -n ro.surface_flinger.enable_frame_rate_override false
"$rp" -n ro.surface_flinger.use_content_detection_for_refresh_rate false
"$rp" -n ro.surface_flinger.set_idle_timer_ms 0
"$rp" -n ro.surface_flinger.set_touch_timer_ms 0
"$rp" -n ro.surface_flinger.set_display_power_timer_ms 0
