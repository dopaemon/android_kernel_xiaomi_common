// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.app.Activity;
import android.app.ActivityManager;
import android.content.*;
import android.os.*;
import android.view.Display;

import java.util.*;

/** Unprivileged Android readings keep the dashboard useful before root access. */
final class Readings {
    static Map<String, String> device() {
        Map<String, String> m = new HashMap<>();
        m.put("info.model", Build.MODEL);
        m.put("info.device", Build.DEVICE);
        m.put("info.rom", Build.DISPLAY);
        m.put("info.android", Build.VERSION.RELEASE);
        m.put("info.sdk", String.valueOf(Build.VERSION.SDK_INT));
        m.put("info.soc", Build.VERSION.SDK_INT >= 31 ? Build.SOC_MODEL : Build.HARDWARE);
        m.put("info.kernel", android.system.Os.uname().release);
        m.put("irq.ncpu", String.valueOf(Runtime.getRuntime().availableProcessors()));
        return m;
    }

    static Map<String, String> read(Activity a) {
        Map<String, String> m = device();
        ActivityManager.MemoryInfo mem = new ActivityManager.MemoryInfo();
        a.getSystemService(ActivityManager.class).getMemoryInfo(mem);
        m.put("info.mem", mem.totalMem / 1048576 + " " + mem.availMem / 1048576);
        m.put("info.uptime", String.valueOf(SystemClock.elapsedRealtime() / 1000));
        Display display = a.getWindowManager().getDefaultDisplay();
        Set<Integer> rates = new TreeSet<>();
        for (Display.Mode mode : display.getSupportedModes())
            rates.add(Math.round(mode.getRefreshRate()));
        m.put("display.rates", android.text.TextUtils.join(" ", rates));
        m.put("display.current", String.valueOf(Math.round(display.getRefreshRate())));
        Intent b = a.registerReceiver(null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (b != null) {
            int scale = b.getIntExtra(BatteryManager.EXTRA_SCALE, 100);
            int level = b.getIntExtra(BatteryManager.EXTRA_LEVEL, -1);
            if (level >= 0 && scale > 0)
                m.put("bat.cap", String.valueOf(Math.round(100f * level / scale)));
            if (b.hasExtra(BatteryManager.EXTRA_TEMPERATURE))
                m.put(
                        "bat.temp",
                        String.valueOf(b.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, 0)));
            if (b.hasExtra(BatteryManager.EXTRA_VOLTAGE))
                m.put(
                        "bat.volt",
                        String.valueOf(b.getIntExtra(BatteryManager.EXTRA_VOLTAGE, 0) * 1000L));
            m.put(
                    "bat.status",
                    switch (b.getIntExtra(BatteryManager.EXTRA_STATUS, 0)) {
                        case 2 -> "Charging";
                        case 3 -> "Discharging";
                        case 4 -> "Not charging";
                        case 5 -> "Full";
                        default -> "—";
                    });
        }
        int current =
                a.getSystemService(BatteryManager.class)
                        .getIntProperty(BatteryManager.BATTERY_PROPERTY_CURRENT_NOW);
        if (current != Integer.MIN_VALUE) m.put("bat.curr", String.valueOf(current));
        return m;
    }
}
