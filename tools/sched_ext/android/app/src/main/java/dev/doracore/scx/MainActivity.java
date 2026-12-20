// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.app.*;
import android.content.*;
import android.content.res.ColorStateList;
import android.graphics.*;
import android.graphics.drawable.*;
import android.net.Uri;
import android.os.*;
import android.text.*;
import android.view.*;
import android.widget.*;

import org.json.*;

import java.io.*;
import java.util.*;
import java.util.concurrent.*;

public final class MainActivity extends Activity {
    private static final ExecutorService IO = Executors.newSingleThreadExecutor();
    private static final int EXPORT_BOOT = 22;
    private static final String BOOT_ZIP = "DoraCore-Toolkit-Boot.zip";
    private static final String[] NAV = {"home", "cpu", "display", "battery", "system"};
    private static final String[] MODES = {"off", "vtime", "fifo", "partial"};

    private final Handler ui = new Handler(Looper.getMainLooper());
    private final Map<String, String> data = new HashMap<>();
    private final Map<String, String> scx = new HashMap<>();
    private final List<Runnable> bindings = new ArrayList<>();
    private SharedPreferences prefs;
    private JSONObject dictionary;
    private LinearLayout frame, body;
    private ScrollView scroll;
    private String page = "home", parent = "home", error = "", details = "";
    private boolean vi, dark, root, busy, visible, dialog, polling, reading;
    private final Map<String, String> readings = new HashMap<>();
    private int bg, panel, surface, ink, muted, line, accent, onAccent, good, warn, selected;
    private int choice = 0;

    private int dp(int n) {
        return Math.round(n * getResources().getDisplayMetrics().density);
    }

    private String l(String v, String e) {
        return vi ? v : e;
    }

    private String t(String key) {
        try {
            return dictionary
                    .getJSONObject("T")
                    .getJSONObject(vi ? "vi" : "en")
                    .optString(key, key);
        } catch (JSONException e) {
            return key;
        }
    }

    private String d(String key) {
        return data.getOrDefault(key, "");
    }

    private boolean has(String key) {
        return !d(key).isEmpty() && !d(key).equals("null");
    }

    private static long num(String s) {
        try {
            return Long.parseLong(s);
        } catch (NumberFormatException ex) {
            return 0;
        }
    }

    private long n(String key) {
        return num(d(key));
    }

    private String fmt(double x, int decimals) {
        return String.format(Locale.US, "%." + decimals + "f", x);
    }

    private String value(String k, String unit) {
        return has(k) ? d(k) + unit : "—";
    }

    private String show(String k, double div, int precision, String unit) {
        return has(k) ? fmt(n(k) / div, precision) + unit : "—";
    }

    private String[] words(String s) {
        return s.trim().isEmpty() ? new String[0] : s.trim().split("\\s+");
    }

    private String bracket(String s) {
        int a = s.indexOf('['), b = s.indexOf(']');
        return a >= 0 && b > a ? s.substring(a + 1, b) : s;
    }

    private String[] options(String k) {
        return words(d(k).replace("[", "").replace("]", ""));
    }

    private boolean is(String... pages) {
        return Arrays.asList(pages).contains(page);
    }

    private void colors() {
        bg = dark ? 0xff0d1018 : 0xfff2f4fb;
        panel = dark ? 0xff191e2a : Color.WHITE;
        surface = dark ? 0xff242c3d : 0xffeaf0fa;
        ink = dark ? 0xfff4f6ff : 0xff131d32;
        muted = dark ? 0xffa8b4ca : 0xff54647e;
        line = dark ? 0xff2c3547 : 0xffdee4f1;
        accent = dark ? 0xffa9bdff : 0xff3659c9;
        selected = dark ? 0xff273657 : 0xffe0e9ff;
        onAccent = dark ? 0xff101f45 : Color.WHITE;
        good = dark ? 0xff6de2b7 : 0xff077553;
        warn = dark ? 0xffffb794 : 0xffa84219;
    }

    private LinearLayout layout(boolean row) {
        LinearLayout v = new LinearLayout(this);
        v.setOrientation(row ? LinearLayout.HORIZONTAL : LinearLayout.VERTICAL);
        if (row) v.setGravity(Gravity.CENTER_VERTICAL);
        return v;
    }

    private GradientDrawable box(int color, int radius, int stroke) {
        GradientDrawable g = new GradientDrawable();
        g.setCornerRadius(dp(radius));
        g.setColor(color);
        if (stroke != 0) g.setStroke(dp(1), stroke);
        return g;
    }

    private void tap(View v, int color, int radius, int stroke, Runnable run) {
        v.setBackground(
                new RippleDrawable(
                        ColorStateList.valueOf(0x326a96ee), box(color, radius, stroke), null));
        v.setOnClickListener(b -> run.run());
        v.setFocusable(true);
    }

    private TextView text(String s, int size, int color, boolean bold) {
        TextView v = new TextView(this);
        v.setText(s);
        v.setTextColor(color);
        v.setTextSize(size);
        v.setTypeface(Typeface.create(bold ? "sans-serif-medium" : "sans-serif", Typeface.NORMAL));
        v.setIncludeFontPadding(false);
        v.setLineSpacing(dp(2), 1f);
        return v;
    }

    private void add(LinearLayout parent, View v, int margin) {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(-1, -2);
        lp.topMargin = dp(margin);
        parent.addView(v, lp);
    }

    private void grow(LinearLayout parent, View v) {
        parent.addView(v, new LinearLayout.LayoutParams(0, -2, 1));
    }

    private void space(LinearLayout row, int w) {
        row.addView(new Space(this), dp(w), 1);
    }

    private void pad(View v, int h, int y) {
        v.setPadding(dp(h), dp(y), dp(h), dp(y));
    }

    private void icon(LinearLayout parent, String key, int tint, int size) {
        parent.addView(new Art(this, key, tint), dp(size), dp(size));
    }

    private void tool(LinearLayout row, String key, String label, Runnable run) {
        FrameLayout frame = new FrameLayout(this);
        frame.addView(
                new Art(this, key, ink),
                new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
        frame.setContentDescription(label);
        tap(frame, Color.TRANSPARENT, 24, 0, run);
        row.addView(frame, dp(44), dp(46));
    }

    private String name(String id) {
        return switch (id) {
            case "home" -> l("Tổng quan", "Overview");
            case "cpu" -> l("Hiệu năng", "Performance");
            case "scx" -> l("Bộ lập lịch", "Scheduler");
            default -> t(id);
        };
    }

    private void go(String target) {
        if (page.equals(target)) {
            scroll.smoothScrollTo(0, 0);
            return;
        }
        parent = target.equals("scx") || target.equals("gpu") ? page : "home";
        page = target;
        if (root && !busy) {
            scroll.scrollTo(0, 0);
            refresh(false);
        } else build(false);
    }

    private void build(boolean keep) {
        int y = keep && scroll != null ? scroll.getScrollY() : 0;
        colors();
        bindings.clear();
        frame = layout(false);
        frame.setBackgroundColor(bg);
        frame.setOnApplyWindowInsetsListener(
                (v, i) -> {
                    v.setPadding(
                            i.getSystemWindowInsetLeft(),
                            i.getSystemWindowInsetTop(),
                            i.getSystemWindowInsetRight(),
                            i.getSystemWindowInsetBottom());
                    return i;
                });
        int flags =
                dark
                        ? 0
                        : View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR
                                | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR;
        getWindow().getDecorView().setSystemUiVisibility(flags);
        getWindow().setNavigationBarColor(bg);
        if (Build.VERSION.SDK_INT < 35) getWindow().setStatusBarColor(bg);
        LinearLayout bar = layout(true);
        bar.setPadding(dp(20), dp(5), dp(8), dp(5));
        if (is("info", "scx", "gpu")) {
            bar.setPadding(dp(5), dp(5), dp(8), dp(5));
            tool(bar, "back", l("Quay lại", "Back"), this::back);
            grow(bar, text(name(page), 20, ink, true));
        } else {
            icon(bar, "logo", accent, 29);
            space(bar, 7);
            TextView brand = text("DoraCore", 21, ink, true);
            brand.setLetterSpacing(-.02f);
            grow(bar, brand);
        }
        TextView lang = text(vi ? "VI" : "EN", 13, accent, true);
        lang.setGravity(Gravity.CENTER);
        lang.setContentDescription(vi ? "Switch to English" : "Tiếng Việt");
        tap(
                lang,
                surface,
                14,
                0,
                () -> {
                    vi = !vi;
                    prefs.edit().putBoolean("vi", vi).apply();
                    build(true);
                });
        bar.addView(lang, dp(42), dp(36));
        space(bar, 5);
        tool(
                bar,
                dark ? "sun" : "night",
                dark ? t("light") : t("dark"),
                () -> {
                    dark = !dark;
                    prefs.edit().putBoolean("dark", dark).apply();
                    build(true);
                });
        tool(
                bar,
                "refresh",
                l("Làm mới", "Refresh"),
                () -> {
                    if (root) refresh(false);
                    else readLocal(true);
                });
        add(frame, bar, 0);
        scroll = new ScrollView(this);
        scroll.setVerticalScrollBarEnabled(false);
        LinearLayout wrap = layout(false);
        wrap.setGravity(Gravity.CENTER_HORIZONTAL);
        body = layout(false);
        body.setPadding(dp(18), dp(7), dp(18), dp(24));
        wrap.addView(
                body,
                new LinearLayout.LayoutParams(
                        getResources().getConfiguration().screenWidthDp > 620 ? dp(620) : -1, -2));
        scroll.addView(wrap, new ScrollView.LayoutParams(-1, -2));
        frame.addView(scroll, new LinearLayout.LayoutParams(-1, 0, 1));
        if (!is("home", "scx", "info", "gpu")) {
            TextView h = text(name(page), 28, ink, true);
            h.setLetterSpacing(-.03f);
            add(body, h, 1);
        }
        if (!is("home") && !root) connect();
        if (!error.isEmpty() && root) notice(err(error));
        switch (page) {
            case "home" -> home();
            case "scx" -> scheduler();
            case "cpu" -> cpu();
            case "gpu" -> gpu();
            case "display" -> display();
            case "battery" -> battery();
            case "system" -> system();
            case "info" -> info();
        }
        LinearLayout nav = layout(true);
        nav.setBackgroundColor(panel);
        pad(nav, 4, 6);
        for (String id : NAV) {
            boolean active =
                    id.equals(page)
                            || (id.equals("cpu") && is("scx", "gpu"))
                            || (id.equals("home") && is("info"));
            int color = active ? accent : muted;
            LinearLayout item = layout(false);
            item.setGravity(Gravity.CENTER);
            FrameLayout badge = new FrameLayout(this);
            badge.addView(
                    new Art(this, id, color),
                    new FrameLayout.LayoutParams(dp(22), dp(22), Gravity.CENTER));
            if (active) badge.setBackground(box(selected, 18, 0));
            item.addView(badge, dp(54), dp(32));
            TextView caption =
                    text(id.equals("cpu") ? l("Hiệu năng", "Tuning") : name(id), 11, color, true);
            caption.setGravity(Gravity.CENTER);
            caption.setMaxLines(1);
            caption.setEllipsize(TextUtils.TruncateAt.END);
            add(item, caption, 3);
            pad(item, 0, 4);
            tap(item, Color.TRANSPARENT, 18, 0, () -> go(id));
            item.setSelected(active);
            grow(nav, item);
        }
        add(frame, nav, 0);
        setContentView(frame);
        ScrollView target = scroll;
        target.post(() -> target.scrollTo(0, y));
    }

    private void back() {
        go(parent);
    }

    private void useLocal() {
        for (Map.Entry<String, String> e : readings.entrySet()) {
            String k = e.getKey();
            if (!root
                    || !has(k)
                    || k.equals("info.mem")
                    || k.equals("info.uptime")
                    || k.equals("display.current")
                    || (!is("battery") && k.startsWith("bat."))) data.put(k, e.getValue());
        }
    }

    // Battery, display and memory queries can wait on other Android services.
    private void readLocal(boolean redraw) {
        if (reading) return;
        reading = true;
        IO.execute(
                () -> {
                    Map<String, String> snapshot = Readings.read(this);
                    ui.post(
                            () -> {
                                if (isDestroyed() || isFinishing()) return;
                                reading = false;
                                boolean first = readings.isEmpty();
                                readings.clear();
                                readings.putAll(snapshot);
                                useLocal();
                                if (first || redraw) build(true);
                                else for (Runnable update : bindings) update.run();
                            });
                });
    }

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        prefs = getSharedPreferences("ui", MODE_PRIVATE);
        vi = prefs.getBoolean("vi", true);
        dark = prefs.getBoolean("dark", true);
        try (BufferedReader reader =
                new BufferedReader(
                        new InputStreamReader(getAssets().open("toolkit.json"), "UTF-8"))) {
            StringBuilder json = new StringBuilder();
            String s;
            while ((s = reader.readLine()) != null) json.append(s);
            dictionary = new JSONObject(json.toString());
        } catch (IOException | JSONException e) {
            throw new IllegalStateException(e);
        }
        if (saved != null) {
            page = saved.getString("page", "home");
            parent = saved.getString("parent", "home");
            choice = saved.getInt("choice", 0);
            root = saved.getBoolean("root");
        }
        if (Build.VERSION.SDK_INT >= 33)
            getOnBackInvokedDispatcher()
                    .registerOnBackInvokedCallback(
                            android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                            this::handleBack);
        data.putAll(Readings.device());
        build(false);
    }

    private void handleBack() {
        if (is("home")) finish();
        else back();
    }

    // Android 13+ uses the dispatcher registered above. This path supports API 28–32.
    @android.annotation.SuppressLint("GestureBackNavigation")
    @Override
    public void onBackPressed() {
        handleBack();
    }

    @Override
    protected void onSaveInstanceState(Bundle b) {
        super.onSaveInstanceState(b);
        b.putString("page", page);
        b.putString("parent", parent);
        b.putInt("choice", choice);
        b.putBoolean("root", root);
    }

    @Override
    protected void onResume() {
        super.onResume();
        visible = true;
        readLocal(true);
        if (root) refresh(false);
        ui.postDelayed(tick, 2500);
    }

    @Override
    protected void onPause() {
        visible = false;
        ui.removeCallbacks(tick);
        super.onPause();
    }

    private final Runnable tick =
            new Runnable() {
                public void run() {
                    if (!visible) return;
                    if (!busy && !dialog && !polling) {
                        if (root && is("cpu", "gpu", "battery", "scx")) refresh(true);
                        else readLocal(false);
                    }
                    ui.postDelayed(this, 2500);
                }
            };

    private String err(String code) {
        return switch (code) {
            case "kernel", "NOT_DORACORE" ->
                    l(
                            "Cần kernel DoraCore tương thích.",
                            "A compatible DoraCore kernel is required.");
            case "btf" -> l("Không đọc được BTF của kernel.", "Kernel BTF is unavailable.");
            case "foreign" -> l("SCX đang được ứng dụng khác quản lý.", "Another app manages SCX.");
            case "busy" -> l("Đang chuyển chế độ. Hãy thử lại.", "Busy switching. Try again.");
            case "timeout" -> l("Hết thời gian chờ. Hãy làm mới.", "Timed out. Refresh to check.");
            case "root" ->
                    l(
                            "Chưa được cấp root. Kiểm tra Magisk hoặc KernelSU.",
                            "Root denied. Check Magisk or KernelSU.");
            case "attach", "binary" ->
                    l("Không nạp được scx_simple.", "Could not load scx_simple.");
            default -> l("Không thể thực hiện yêu cầu.", "Request failed.");
        };
    }

    private void notice(String msg) {
        TextView hint = text(msg, 13, warn, false);
        hint.setPadding(dp(4), dp(8), dp(4), dp(6));
        hint.setOnClickListener(v -> show(l("Chi tiết", "Details"), msg + "\n" + details));
        add(body, hint, 4);
    }

    private void connect() {
        LinearLayout row = layout(true);
        pad(row, 14, 13);
        tap(row, selected, 19, 0, () -> refresh(false));
        icon(row, "key", accent, 22);
        space(row, 11);
        LinearLayout col = layout(false);
        add(
                col,
                text(
                        busy
                                ? l("Đang kết nối…", "Connecting…")
                                : l("Kết nối root", "Connect root"),
                        15,
                        accent,
                        true),
                0);
        add(
                col,
                text(
                        l("Cấp quyền để điều chỉnh kernel", "Grant access to tune the kernel"),
                        12,
                        muted,
                        false),
                3);
        grow(row, col);
        icon(row, "arrow", accent, 18);
        add(body, row, 12);
        if (!error.isEmpty()) notice(err(error));
    }

    // A poll never disables controls. The single executor serializes any subsequent write.
    private void refresh(boolean quiet) {
        if (busy || dialog || quiet && polling) return;
        String target = page;
        if (quiet) polling = true;
        else {
            busy = true;
            build(true);
        }
        String section = is("home") ? "info" : is("scx") ? "meta" : page;
        boolean readScx = is("scx") || !quiet && is("home", "cpu");
        IO.execute(
                () -> {
                    Control.Result dump =
                            Control.run(getApplicationContext(), false, "dump", section);
                    Control.Result scheduler =
                            readScx && dump.ok()
                                    ? Control.run(getApplicationContext(), true, "status", "vtime")
                                    : null;
                    ui.post(
                            () -> {
                                if (isDestroyed() || isFinishing()) return;
                                if (quiet) {
                                    polling = false;
                                    if (!visible || busy || dialog || !page.equals(target)) return;
                                } else busy = false;
                                boolean redraw = !quiet || !dump.ok();
                                root = dump.ok();
                                error = dump.error;
                                details = dump.output;
                                if (root) {
                                    if (!quiet) {
                                        data.clear();
                                        data.putAll(readings);
                                    }
                                    for (Map.Entry<String, String> field : dump.data.entrySet()) {
                                        String k = field.getKey(), v = field.getValue();
                                        if (v.isEmpty() && !k.startsWith("oom.")) continue;
                                        String old = data.put(k, v);
                                        if (!v.equals(old)
                                                && !(k.endsWith(".cur")
                                                        || k.equals("gpu.clk")
                                                        || k.equals("gpu.busy")
                                                        || k.equals("gpu.temp")
                                                        || k.equals("bat.curr")
                                                        || k.equals("bat.volt")
                                                        || k.equals("bat.status")
                                                        || k.equals("bat.cap")
                                                        || k.equals("bat.temp"))) redraw = true;
                                    }
                                    if (scheduler != null) {
                                        if (!scheduler.ok())
                                            scheduler.data.put("failure", scheduler.error);
                                        if (!scx.equals(scheduler.data)) {
                                            scx.clear();
                                            scx.putAll(scheduler.data);
                                            redraw = true;
                                        }
                                    }
                                } else {
                                    scx.clear();
                                    data.clear();
                                    useLocal();
                                }
                                if (!target.equals(page) && root) {
                                    refresh(false);
                                    return;
                                }
                                if (redraw) build(true);
                                else for (Runnable update : bindings) update.run();
                            });
                });
    }

    private void send(boolean scheduler, String... args) {
        if (busy) return;
        if (!root) {
            refresh(false);
            return;
        }
        busy = true;
        build(true);
        IO.execute(
                () -> {
                    Control.Result result = Control.run(getApplicationContext(), scheduler, args);
                    ui.post(
                            () -> {
                                if (isDestroyed() || isFinishing()) return;
                                busy = false;
                                if (!result.ok()) {
                                    if (result.error.equals("root")
                                            || result.error.equals("kernel")) {
                                        root = false;
                                        scx.clear();
                                        data.clear();
                                        useLocal();
                                    }
                                    build(true);
                                    show(err(result.error), result.output);
                                    return;
                                }
                                if (scheduler) {
                                    scx.clear();
                                    scx.putAll(result.data);
                                }
                                if ("check".equals(args[0])) {
                                    build(true);
                                    show(l("Kết quả kiểm tra", "Check results"), result.output);
                                } else {
                                    if ("reset".equals(args[0])) {
                                        data.clear();
                                        useLocal();
                                    }
                                    String msg =
                                            args[0].equals("force") || args[0].equals("reset")
                                                    ? t("reboot")
                                                    : t("applied");
                                    Toast.makeText(this, msg, Toast.LENGTH_SHORT).show();
                                    refresh(false);
                                }
                            });
                });
    }

    private void write(String path, String value) {
        if (path.endsWith("/input_suspend")) send(false, "set", path, value, "nopersist");
        else send(false, "set", path, value);
    }

    private void section(String title) {
        add(body, text(title, 18, ink, true), 22);
    }

    private void hint(String s) {
        add(body, text(s, 13, muted, false), 9);
    }

    private LinearLayout card() {
        LinearLayout c = layout(false);
        pad(c, 16, 4);
        c.setBackground(box(panel, 21, 0));
        add(body, c, 10);
        return c;
    }

    private void divider(LinearLayout c) {
        if (c.getChildCount() > 0) {
            View v = new View(this);
            v.setBackgroundColor(line);
            c.addView(v, -1, 1);
        }
    }

    private void bind(TextView view, java.util.function.Supplier<String> read) {
        Runnable r =
                () -> {
                    String next = read.get();
                    if (!TextUtils.equals(view.getText(), next)) view.setText(next);
                };
        bindings.add(r);
        r.run();
    }

    private TextView metric(
            LinearLayout parent, String label, java.util.function.Supplier<String> read) {
        LinearLayout col = layout(false);
        TextView value = text("", 18, ink, true);
        bind(value, read);
        add(col, value, 0);
        add(col, text(label, 12, muted, false), 5);
        grow(parent, col);
        return value;
    }

    private LinearLayout metrics() {
        LinearLayout c = card();
        LinearLayout row = layout(true);
        pad(row, 0, 13);
        add(c, row, 0);
        return row;
    }

    private void link(LinearLayout c, String glyph, String title, String desc, Runnable run) {
        divider(c);
        LinearLayout row = layout(true);
        pad(row, 0, 14);
        icon(row, glyph, accent, 23);
        space(row, 14);
        LinearLayout col = layout(false);
        add(col, text(title, 16, ink, true), 0);
        if (!desc.isEmpty()) add(col, text(desc, 12, muted, false), 4);
        grow(row, col);
        icon(row, "arrow", muted, 18);
        tap(row, 0, 8, 0, run);
        add(c, row, 0);
    }

    private TextView pair(LinearLayout c, String label, String v) {
        divider(c);
        LinearLayout row = layout(true);
        pad(row, 0, 14);
        grow(row, text(label, 14, muted, false));
        TextView val = text(v.isEmpty() ? "—" : v, 14, ink, true);
        val.setGravity(Gravity.END);
        val.setMaxWidth(dp(205));
        row.addView(val);
        add(c, row, 0);
        return val;
    }

    private void button(String title, boolean enabled, Runnable run) {
        TextView b = text(busy ? l("Đang xử lý…", "Working…") : title, 16, onAccent, true);
        b.setGravity(Gravity.CENTER);
        b.setMinHeight(dp(53));
        tap(b, accent, 17, 0, run);
        b.setEnabled(enabled && !busy);
        b.setAlpha(b.isEnabled() ? 1f : .54f);
        add(body, b, 14);
    }

    private int mem(int i) {
        String[] m = words(d("info.mem"));
        return m.length > i ? (int) num(m[i]) : 0;
    }

    private String uptime() {
        return n("info.uptime") / 3600 + "h " + n("info.uptime") % 3600 / 60 + "m";
    }

    private String scxName() {
        if (!root) return l("Chưa kết nối", "Not connected");
        return switch (scx.getOrDefault("DC_STATE", "")) {
            case "off" -> "1".equals(scx.get("DC_BORE")) ? "BORE" : l("Mặc định", "Default");
            case "foreign" -> "SCX · " + scx.getOrDefault("DC_OPS", "—");
            case "vtime" -> "SCX · Vtime";
            case "partial" -> "SCX · " + l("Từng tác vụ", "Partial");
            case "fifo" -> "SCX · FIFO";
            default -> t("none");
        };
    }

    private void home() {
        LinearLayout hero = layout(false);
        GradientDrawable grad =
                new GradientDrawable(
                        GradientDrawable.Orientation.TL_BR,
                        new int[] {0xff274baf, 0xff3459be, 0xff242f7b});
        grad.setCornerRadius(dp(26));
        hero.setBackground(grad);
        hero.setPadding(dp(20), dp(13), dp(13), dp(18));
        add(body, hero, 0);
        LinearLayout top = layout(true);
        LinearLayout title = layout(false);
        TextView badge = text("TOOLKIT   /   2.2", 11, 0xffd7e5ff, true);
        badge.setLetterSpacing(.12f);
        add(title, badge, 0);
        String label =
                d("info.model").startsWith("sdk_gphone")
                        ? "Android Emulator"
                        : d("info.model").replace('_', ' ');
        TextView model = text(label, 24, Color.WHITE, true);
        model.setMaxLines(2);
        model.setEllipsize(TextUtils.TruncateAt.END);
        add(title, model, 12);
        add(
                title,
                text(
                        "Android " + d("info.android") + "  ·  " + d("info.device"),
                        13,
                        0xffdce7ff,
                        false),
                6);
        grow(top, title);
        space(top, 8);
        Orbit orbit = new Orbit(this);
        top.addView(orbit, dp(116), dp(116));
        add(hero, top, 0);
        Runnable update = () -> orbit.used(mem(0) > 0 ? 1f - (float) mem(1) / mem(0) : 0);
        bindings.add(update);
        update.run();
        TextView k = text(d("info.kernel"), 12, 0xffe1eaff, false);
        k.setMaxLines(1);
        k.setEllipsize(TextUtils.TruncateAt.END);
        add(hero, k, 8);
        if (!root) connect();
        else {
            LinearLayout r = layout(true);
            pad(r, 4, 3);
            icon(r, "check", good, 19);
            space(r, 8);
            grow(r, text(l("Đã kết nối root", "Root connected"), 14, good, true));
            add(body, r, 12);
        }
        LinearLayout row = metrics();
        metric(row, t("battery"), () -> value("bat.cap", "%"));
        metric(row, t("temp"), () -> show("bat.temp", 10, 1, " °C"));
        metric(row, t("display"), () -> value("display.current", " Hz"));
        section(l("Điều khiển nhanh", "Quick controls"));
        LinearLayout c = card();
        link(c, "scx", name("scx"), scxName(), () -> go("scx"));
        link(c, "cpu", "CPU", d("irq.ncpu") + l(" nhân xử lý", " cores"), () -> go("cpu"));
        link(
                c,
                "gpu",
                "GPU",
                has("gpu.model")
                        ? d("gpu.model")
                        : l("Xung nhịp và governor", "Clock and governor"),
                () -> go("gpu"));
        link(
                c,
                "info",
                l("Thông tin thiết bị", "Device information"),
                uptime() + "  ·  " + fmt(mem(0) / 1024d, 1) + " GB RAM",
                () -> go("info"));
        if (root) {
            section(l("Cấu hình đã lưu", "Saved settings"));
            c = card();
            link(
                    c,
                    "check",
                    l("Kiểm tra cấu hình", "Check settings"),
                    l("Đối chiếu giá trị đang chạy", "Compare with running values"),
                    () -> send(false, "check"));
            link(
                    c,
                    "refresh",
                    l("Áp dụng lại", "Reapply"),
                    bootHint(),
                    () ->
                            confirm(
                                    l("Áp dụng lại cấu hình?", "Reapply settings?"),
                                    bootHint(),
                                    () -> send(false, "apply")));
        }
    }

    private String bootHint() {
        return "1".equals(d("meta.boot"))
                ? l(
                        "Module Toolkit áp dụng khi khởi động",
                        "Toolkit module applies settings at boot")
                : l(
                        "Chọn Áp dụng lại sau khi khởi động hoặc xuất module trong Thông tin thiết"
                            + " bị.",
                        "Reapply after reboot or export the boot module in Device information.");
    }

    private AlertDialog.Builder dialog(String title) {
        return new AlertDialog.Builder(
                        this,
                        dark
                                ? android.R.style.Theme_Material_Dialog_Alert
                                : android.R.style.Theme_Material_Light_Dialog_Alert)
                .setTitle(title);
    }

    private void open(AlertDialog.Builder b) {
        dialog = true;
        AlertDialog a = b.create();
        a.setOnDismissListener(v -> dialog = false);
        a.show();
    }

    private void show(String title, String msg) {
        open(dialog(title).setMessage(msg).setPositiveButton(t("close"), null));
    }

    private void confirm(String title, String msg, Runnable yes) {
        open(
                dialog(title)
                        .setMessage(msg)
                        .setNegativeButton(android.R.string.cancel, null)
                        .setPositiveButton(
                                t("apply"),
                                (v, i) -> {
                                    dialog = false;
                                    yes.run();
                                }));
    }

    private void help(String key) {
        try {
            JSONArray h =
                    dictionary
                            .getJSONObject("HELP")
                            .getJSONObject(vi ? "vi" : "en")
                            .getJSONArray(key);
            JSONArray lines = h.getJSONArray(1);
            StringBuilder msg = new StringBuilder();
            for (int i = 0; i < lines.length(); i++) {
                if (i > 0) msg.append("\n\n");
                msg.append(lines.getString(i).replace("<b>", "").replace("</b>", ""));
            }
            show(t(h.getString(0)), msg.toString());
        } catch (JSONException ignored) {
            show(name(page), t("none"));
        }
    }

    private void setting(
            LinearLayout c, String label, String hint, String key, String v, Runnable run) {
        divider(c);
        LinearLayout r = layout(true);
        LinearLayout desc = layout(false);
        pad(desc, 0, 13);
        add(desc, text(label, 15, ink, true), 0);
        if (!hint.isEmpty()) add(desc, text(hint, 12, muted, false), 3);
        grow(r, desc);
        if (!key.isEmpty()) {
            FrameLayout info = new FrameLayout(this);
            info.addView(
                    new Art(this, "info", muted),
                    new FrameLayout.LayoutParams(dp(17), dp(17), Gravity.CENTER));
            info.setContentDescription(l("Giải thích ", "About ") + label);
            tap(info, 0, 18, 0, () -> help(key));
            r.addView(info, dp(38), dp(46));
        }
        TextView right = text(v, 14, run == null ? muted : accent, true);
        right.setMaxWidth(dp(136));
        right.setGravity(Gravity.END);
        right.setMaxLines(2);
        right.setEllipsize(TextUtils.TruncateAt.END);
        r.addView(right);
        if (run != null) {
            space(r, 5);
            icon(r, "arrow", muted, 15);
            tap(
                    r,
                    0,
                    10,
                    0,
                    () -> {
                        if (!busy) run.run();
                    });
        }
        r.setMinimumHeight(dp(56));
        add(c, r, 0);
    }

    private void toggle(
            LinearLayout c, String label, String hint, String help, boolean on, Runnable action) {
        divider(c);
        LinearLayout r = layout(true), col = layout(false);
        pad(col, 0, 14);
        add(col, text(label, 15, ink, true), 0);
        if (!hint.isEmpty()) add(col, text(hint, 12, muted, false), 4);
        grow(r, col);
        if (!help.isEmpty()) tool(r, "info", l("Giải thích ", "About ") + label, () -> help(help));
        Switch sw = new Switch(this);
        sw.setChecked(on);
        sw.setEnabled(action != null && !busy);
        sw.setContentDescription(label);
        sw.setThumbTintList(ColorStateList.valueOf(on ? accent : muted));
        sw.setTrackTintList(ColorStateList.valueOf(on ? selected : line));
        sw.setOnClickListener(
                v -> {
                    sw.setChecked(on);
                    if (!busy && action != null) action.run();
                });
        r.addView(sw);
        r.setMinimumHeight(dp(54));
        add(c, r, 0);
    }

    private void flag(
            LinearLayout c,
            String label,
            String hint,
            String help,
            String k,
            String path,
            String yes,
            String no) {
        if (!has(k)) return;
        boolean on =
                d(k).equals(yes)
                        || (yes.equals("y") && !d(k).matches("0x0+|0|n|N"))
                        || (yes.equals("Y") && d(k).equals("1"));
        Runnable change = () -> write(path, on ? no : yes);
        toggle(
                c,
                label,
                hint,
                help,
                on,
                () -> {
                    if (("gpu.throttle".equals(k) && on) || ("bat.suspend".equals(k) && !on))
                        confirm(
                                label,
                                "gpu.throttle".equals(k)
                                        ? l(
                                                "Tắt giới hạn nhiệt có thể làm GPU quá nóng. Bạn"
                                                        + " muốn tiếp tục?",
                                                "Disabling thermal limits may overheat the GPU."
                                                        + " Continue?")
                                        : l(
                                                "Tạm dừng dòng điện vào cho đến khi bật lại hoặc"
                                                        + " khởi động lại.",
                                                "Pause input power until resumed or rebooted."),
                                change);
                    else change.run();
                });
    }

    private void pick(
            String label,
            String[] entries,
            String[] labels,
            String cur,
            java.util.function.Consumer<String> selected) {
        if (entries.length == 0) return;
        int checked = Arrays.asList(entries).indexOf(cur);
        open(
                dialog(label)
                        .setSingleChoiceItems(
                                labels,
                                checked,
                                (di, i) -> {
                                    di.dismiss();
                                    dialog = false;
                                    selected.accept(entries[i]);
                                })
                        .setNegativeButton(android.R.string.cancel, null));
    }

    private void select(
            LinearLayout c,
            String label,
            String help,
            String path,
            String cur,
            String[] vals,
            String unit) {
        if (cur.isEmpty()) return;
        String[] labels = vals.clone();
        for (int i = 0; i < vals.length; i++) labels[i] = vals[i] + unit;
        setting(
                c,
                label,
                "",
                help,
                cur + unit,
                vals.length == 0
                        ? null
                        : () -> pick(label, vals, labels, cur, v -> write(path, v)));
    }

    private boolean validPackages(String raw, int limit) {
        if (raw.isEmpty()) return true;
        if (raw.length() > limit) return false;
        for (String name : raw.split(",", -1))
            if (!name.matches("[A-Za-z][A-Za-z0-9_]*(?:[.][A-Za-z][A-Za-z0-9_]*)+")) return false;
        return true;
    }

    private void edit(
            LinearLayout c, String label, String help, String key, String path, int min, int max) {
        if (!data.containsKey(key) || min >= 0 && !has(key)) return;
        setting(
                c,
                label,
                "",
                help,
                d(key).isEmpty() ? "—" : d(key),
                () -> {
                    EditText e = new EditText(this);
                    e.setTextColor(ink);
                    e.setHintTextColor(muted);
                    e.setText(d(key));
                    e.setSelectAllOnFocus(true);
                    e.setInputType(
                            min < 0 ? InputType.TYPE_CLASS_TEXT : InputType.TYPE_CLASS_NUMBER);
                    LinearLayout wrap = layout(false);
                    pad(wrap, 22, 4);
                    add(wrap, e, 0);
                    open(
                            dialog(label)
                                    .setMessage(min < 0 ? t("oomHint") : min + " – " + max)
                                    .setView(wrap)
                                    .setNegativeButton(android.R.string.cancel, null)
                                    .setPositiveButton(
                                            t("apply"),
                                            (v, i) -> {
                                                String raw = e.getText().toString().trim();
                                                if (min < 0) raw = raw.replaceAll("\\s+", "");
                                                if (min < 0
                                                        ? !validPackages(
                                                                raw,
                                                                key.equals("oom.apps") ? 1022 : 254)
                                                        : !raw.matches("[0-9]{1,6}")
                                                                || num(raw) < min
                                                                || num(raw) > max) {
                                                    Toast.makeText(
                                                                    this,
                                                                    l(
                                                                            "Giá trị không hợp lệ",
                                                                            "Invalid value"),
                                                                    Toast.LENGTH_SHORT)
                                                            .show();
                                                    return;
                                                }
                                                dialog = false;
                                                write(
                                                        path,
                                                        min < 0 ? raw : String.valueOf(num(raw)));
                                            }));
                });
    }

    private void scheduler() {
        section(l("Đang sử dụng", "Active scheduler"));
        LinearLayout c = card();
        pair(c, t("sched"), scxName());
        pair(c, l("Số lần bật SCX", "SCX activations"), scx.getOrDefault("DC_SEQ", "—"));
        String mode = scx.getOrDefault("DC_STATE", "");
        boolean foreign = mode.equals("foreign");
        if (root && scx.containsKey("failure")) hint(err(scx.get("failure")));
        if (foreign) notice(err("foreign"));
        section(l("Chọn chế độ", "Choose a mode"));
        String[] titles = {
            "0".equals(scx.get("DC_BORE")) ? l("Mặc định", "Default") : "BORE",
            "SCX · Vtime",
            "SCX · FIFO",
            "SCX · " + l("Từng tác vụ", "Partial")
        };
        String[] hints = {
            l("Dừng SCX, dùng lịch mặc định", "Stop SCX and use the default scheduler"),
            l("Chia thời gian CPU theo trọng số", "Share CPU time by weight"),
            l("Xử lý theo thứ tự vào hàng đợi", "First in, first out"),
            l("Chỉ áp dụng cho tác vụ SCHED_EXT", "Only schedule SCHED_EXT tasks")
        };
        for (int i = 0; i < MODES.length; i++) {
            int j = i;
            LinearLayout r = layout(true);
            pad(r, 16, 15);
            boolean sel = choice == i;
            LinearLayout col = layout(false);
            add(col, text(titles[i], 16, sel ? accent : ink, true), 0);
            add(col, text(hints[i], 13, muted, false), 4);
            grow(r, col);
            if (sel) icon(r, "check", accent, 22);
            tap(
                    r,
                    sel ? selected : panel,
                    18,
                    sel ? accent : 0,
                    () -> {
                        choice = j;
                        build(true);
                    });
            r.setSelected(sel);
            r.setEnabled(!busy && !foreign);
            add(body, r, 9);
        }
        hint(
                choice == 2
                        ? l(
                                "FIFO có thể làm chậm thao tác khi CPU quá tải.",
                                "FIFO can slow down interaction under heavy load.")
                        : l(
                                "Khởi động lại sẽ tắt SCX. Dừng SCX trước khi gỡ ứng dụng.",
                                "SCX stops on reboot. Stop it before uninstalling the app."));
        if (root)
            button(
                    MODES[choice].equals(mode)
                            ? t("active")
                            : choice == 0
                                    ? l("Tắt SCX", "Stop SCX")
                                    : t("apply") + " · " + titles[choice],
                    !foreign && !mode.isEmpty() && !MODES[choice].equals(mode),
                    () ->
                            send(
                                    true,
                                    choice == 0 ? "stop" : "start",
                                    choice == 0 ? "vtime" : MODES[choice]));
    }

    private void freq(
            LinearLayout c,
            String label,
            String help,
            String key,
            String path,
            String list,
            int scale) {
        if (!has(key)) return;
        String[] vals = words(d(list));
        Arrays.sort(vals, Comparator.comparingLong(MainActivity::num));
        String[] names = new String[vals.length];
        for (int i = 0; i < vals.length; i++)
            names[i] = Math.round(num(vals[i]) / (float) scale) + " MHz";
        setting(
                c,
                label,
                "",
                help,
                show(key, scale, 0, " MHz"),
                vals.length == 0
                        ? null
                        : () -> pick(label, vals, names, d(key), v -> write(path, v)));
    }

    private boolean available(String... keys) {
        for (String k : keys) if (has(k)) return true;
        return false;
    }

    private void cpu() {
        LinearLayout c = card();
        link(c, "scx", name("scx"), scxName(), () -> go("scx"));
        link(
                c,
                "gpu",
                "GPU",
                has("gpu.model") ? d("gpu.model") : l("Điều chỉnh đồ họa", "Graphics controls"),
                () -> go("gpu"));
        section("CPU");
        boolean found = false;
        for (int i = 0; i < 256; i++) {
            String id = "cpu." + i + ".";
            if (!has(id + "path")) continue;
            found = true;
            String path = d(id + "path") + "/";
            c = card();
            LinearLayout r = layout(true);
            pad(r, 0, 12);
            grow(r, text("CPU  " + d(id + "cpus").replace(" ", ", "), 15, ink, true));
            TextView cur = text("", 19, accent, true);
            bind(cur, () -> show(id + "cur", 1000, 0, " MHz"));
            r.addView(cur);
            add(c, r, 0);
            select(
                    c,
                    t("gov"),
                    "gov",
                    path + "scaling_governor",
                    d(id + "gov"),
                    words(d(id + "govs")),
                    "");
            freq(c, t("min"), "cpufreq", id + "min", path + "scaling_min_freq", id + "freqs", 1000);
            freq(c, t("max"), "cpufreq", id + "max", path + "scaling_max_freq", id + "freqs", 1000);
            freq(
                    c,
                    t("hispeed"),
                    "hispeed",
                    id + "hs",
                    path + "walt/hispeed_freq",
                    id + "freqs",
                    1000);
        }
        if (!found) {
            c = card();
            pair(c, t("soc"), d("info.soc"));
            pair(c, l("Số nhân", "Cores"), d("irq.ncpu"));
            hint(
                    root
                            ? t("none")
                            : l(
                                    "Kết nối để xem xung và governor của từng cụm.",
                                    "Connect to inspect per-cluster clocks and governors."));
        }
        if (!available("walt.boost", "walt.ibon", "walt.ibms", "cass", "bore")) return;
        section("WALT · CASS");
        c = card();
        if (has("walt.boost")) {
            String[] vals = {"0", "1", "2", "3"}, names = {t("b0"), t("b1"), t("b2"), t("b3")};
            setting(
                    c,
                    t("boost"),
                    "",
                    "boost",
                    t("b" + d("walt.boost")),
                    () ->
                            pick(
                                    t("boost"),
                                    vals,
                                    names,
                                    d("walt.boost"),
                                    v -> write("/proc/sys/walt/sched_boost", v)));
        }
        edit(
                c,
                t("ibms") + " (ms)",
                "inputboost",
                "walt.ibms",
                "/proc/sys/walt/input_boost/input_boost_ms",
                0,
                5000);
        flag(
                c,
                t("ibon"),
                "",
                "inputboost",
                "walt.ibon",
                "/proc/sys/walt/input_boost/sched_boost_on_input",
                "1",
                "0");
        flag(
                c,
                "CASS",
                t("cassD"),
                "cass",
                "cass",
                "/proc/sys/kernel/sched_cass_override_vendor",
                "1",
                "0");
        flag(c, "BORE", t("boreD"), "bore", "bore", "/proc/sys/kernel/sched_bore", "1", "0");
    }

    private void gpu() {
        if (!has("gpu.model") && !has("gpu.clk")) {
            LinearLayout c = card();
            pair(c, t("soc"), d("info.soc"));
            pair(c, "KGSL", root ? t("none") : l("Chưa kết nối", "Not connected"));
            hint(
                    l(
                            "Các tùy chọn xung, governor và nhiệt độ hiển thị khi driver Adreno hỗ"
                                    + " trợ.",
                            "Clock, governor and temperature controls require a supported Adreno"
                                    + " driver."));
            return;
        }
        String base = "/sys/class/kgsl/kgsl-3d0/";
        section(d("gpu.model"));
        LinearLayout r = metrics();
        metric(r, t("cur"), () -> show("gpu.clk", 1e6, 0, " MHz"));
        metric(
                r,
                t("busy"),
                () -> has("gpu.busy") ? d("gpu.busy").replaceAll("[^0-9.].*", "") + "%" : "—");
        metric(r, t("temp"), () -> show("gpu.temp", n("gpu.temp") > 1000 ? 1000 : 1, 0, " °C"));
        LinearLayout c = card();
        select(
                c,
                t("gov"),
                "gpugov",
                base + "devfreq/governor",
                d("gpu.gov"),
                words(d("gpu.govs")),
                "");
        freq(c, t("min"), "gpufreq", "gpu.min", base + "min_clock_mhz", "gpu.freqs", 1);
        freq(c, t("max"), "gpufreq", "gpu.max", base + "max_clock_mhz", "gpu.freqs", 1);
        flag(c, t("throttle"), "", "throttle", "gpu.throttle", base + "throttling", "1", "0");
    }

    private void display() {
        LinearLayout r = metrics();
        metric(r, t("cur"), () -> value("display.current", " Hz"));
        metric(r, t("supported"), () -> d("display.rates").replace(" ", " / "));
        section(t("mode"));
        LinearLayout c = card();
        String[] modes = {"auto", "dynamic", "fixed"};
        String[] rates = words(d("display.rates"));
        String mode = has("display.mode") ? d("display.mode") : "auto";
        for (String m : modes) {
            String desc = t(m + "D");
            boolean on = m.equals(mode) && root && has("display.mode");
            if (on && !m.equals("auto"))
                desc =
                        d("display.min")
                                + (m.equals("fixed") ? "" : " – " + d("display.max"))
                                + " Hz";
            setting(
                    c,
                    t(m),
                    desc,
                    "refresh",
                    on ? "✓" : "",
                    root && (m.equals("auto") || rates.length > 0)
                            ? () -> rateDialog(m, rates)
                            : null);
        }
        if (!root) return;
        if (has("display.force")) {
            boolean force = d("display.force").equals("1");
            boolean hook = d("meta.boot").equals("1");
            String detail =
                    hook
                            ? (d("display.force").equals(d("display.forcelive"))
                                    ? t("forceTip")
                                    : t("reboot"))
                            : l(
                                    "Cần module DoraCore Toolkit cho bước khởi động.",
                                    "Requires the DoraCore Toolkit boot module.");
            c = card();
            toggle(
                    c,
                    t("forceT"),
                    detail,
                    "force",
                    force,
                    hook || force
                            ? () ->
                                    confirm(
                                            t("forceT"),
                                            t("forceD") + " · " + t("reboot"),
                                            () -> send(false, "force", force ? "off" : "on"))
                            : null);
        }
        if (n("bl.max") > 0) {
            section(t("bright"));
            c = card();
            setting(
                    c,
                    t("manual"),
                    d("bl.cur") + " / " + d("bl.max"),
                    "bright",
                    Math.round(n("bl.cur") * 100f / n("bl.max")) + "%",
                    this::brightness);
            pair(c, t("autoB"), d("bl.auto").equals("1") ? t("on") : t("off"));
            if (has("bl.dbv")) pair(c, "DBV", d("bl.dbv"));
            if (has("bl.nits")) pair(c, t("peak"), value("bl.nits", " nits"));
        }
        if (has("touch.dt")) {
            section(t("touch"));
            flag(
                    card(),
                    t("dt2w"),
                    "",
                    "dt2w",
                    "touch.dt",
                    "/sys/devices/virtual/touch/touch_dev/gesture_double_tap_enabled",
                    "1",
                    "0");
        }
    }

    private void rateDialog(String mode, String[] rates) {
        if (mode.equals("auto")) {
            confirm(
                    t("auto"),
                    l("Xóa giới hạn tần số quét?", "Remove refresh limits?"),
                    () -> send(false, "display", "auto"));
            return;
        }
        if (mode.equals("fixed")) {
            String[] names = rates.clone();
            for (int i = 0; i < names.length; i++) names[i] += " Hz";
            pick(
                    t("pick"),
                    rates,
                    names,
                    d("display.max"),
                    v -> send(false, "display", "fixed", v));
            return;
        }
        LinearLayout wrap = layout(false);
        pad(wrap, 20, 5);
        Spinner[] fields = new Spinner[2];
        for (int i = 0; i < 2; i++) {
            add(wrap, text(t(i == 0 ? "rmin" : "rmax") + " (Hz)", 13, muted, true), 10);
            Spinner s =
                    fields[i] =
                            new Spinner(
                                    new android.view.ContextThemeWrapper(
                                            this,
                                            dark
                                                    ? android.R.style.Theme_Material
                                                    : android.R.style.Theme_Material_Light));
            s.setAdapter(
                    new ArrayAdapter<>(
                            s.getContext(), android.R.layout.simple_spinner_dropdown_item, rates));
            int index = Arrays.asList(rates).indexOf(d(i == 0 ? "display.min" : "display.max"));
            s.setSelection(index < 0 ? (i == 0 ? 0 : rates.length - 1) : index);
            add(wrap, s, 4);
        }
        open(
                dialog(t(mode))
                        .setView(wrap)
                        .setNegativeButton(android.R.string.cancel, null)
                        .setPositiveButton(
                                t("apply"),
                                (dlg, k) -> {
                                    String lo = fields[0].getSelectedItem().toString(),
                                            hi = fields[1].getSelectedItem().toString();
                                    if (num(lo) > num(hi)) {
                                        Toast.makeText(
                                                        this,
                                                        l(
                                                                "Mức tối thiểu vượt tối đa.",
                                                                "Minimum exceeds maximum."),
                                                        Toast.LENGTH_SHORT)
                                                .show();
                                        return;
                                    }
                                    dialog = false;
                                    send(false, "display", "dynamic", lo, hi);
                                }));
    }

    private void brightness() {
        LinearLayout wrap = layout(false);
        pad(wrap, 20, 10);
        SeekBar s = new SeekBar(this);
        s.setMax((int) n("bl.max"));
        s.setMin(1);
        s.setProgress((int) n("bl.cur"));
        TextView v = text(s.getProgress() + " / " + s.getMax(), 16, ink, true);
        s.setOnSeekBarChangeListener(
                new SeekBar.OnSeekBarChangeListener() {
                    public void onProgressChanged(SeekBar b, int value, boolean user) {
                        v.setText(String.format(Locale.getDefault(), "%d / %d", value, b.getMax()));
                    }

                    public void onStartTrackingTouch(SeekBar b) {}

                    public void onStopTrackingTouch(SeekBar b) {}
                });
        add(wrap, v, 2);
        add(wrap, s, 14);
        open(
                dialog(t("bright"))
                        .setView(wrap)
                        .setMessage(
                                l(
                                        "Thao tác này tắt độ sáng tự động.",
                                        "This turns off automatic brightness."))
                        .setNegativeButton(android.R.string.cancel, null)
                        .setPositiveButton(
                                t("apply"),
                                (di, i) -> {
                                    dialog = false;
                                    send(false, "bright", String.valueOf(s.getProgress()));
                                }));
    }

    private void battery() {
        LinearLayout r = metrics();
        metric(r, t("battery"), () -> value("bat.cap", "%"));
        metric(r, t("temp"), () -> show("bat.temp", 10, 1, " °C"));
        metric(r, t("volt"), () -> show("bat.volt", 1e6, 2, " V"));
        LinearLayout c = card();
        bind(pair(c, t("status"), ""), this::batteryStatus);
        bind(pair(c, t("curr"), ""), () -> show("bat.curr", 1000, 0, " mA"));
        bind(
                pair(c, t("power"), ""),
                () ->
                        has("bat.curr") && has("bat.volt")
                                ? fmt(Math.abs(n("bat.curr") * 1.0 * n("bat.volt")) / 1e12, 1)
                                        + " W"
                                : "—");
        if (has("bat.health")) pair(c, t("health"), d("bat.health"));
        if (has("bat.cycle")) pair(c, t("cycle"), d("bat.cycle"));
        if (has("bat.soh") || n("bat.design") > 0 && has("bat.full"))
            pair(
                    c,
                    t("soh"),
                    has("bat.soh")
                            ? value("bat.soh", "%")
                            : fmt(n("bat.full") * 100d / n("bat.design"), 0) + "%");
        if (has("bat.qc")) pair(c, t("qc"), d("bat.qc"));
        link(
                c,
                "info",
                l("Cách đọc chỉ số pin", "About battery readings"),
                "",
                () -> help("batstats"));
        section(t("charging"));
        if (!available("bat.night", "bat.suspend")) {
            hint(
                    root
                            ? t("none")
                            : l(
                                    "Kết nối để xem tùy chọn sạc trên máy.",
                                    "Connect to view available charging controls."));
            return;
        }
        c = card();
        flag(
                c,
                t("night"),
                t("nightD"),
                "night",
                "bat.night",
                "/sys/class/qcom-battery/night_charging",
                "1",
                "0");
        flag(
                c,
                t("suspend"),
                t("suspendD"),
                "suspend",
                "bat.suspend",
                "/sys/class/qcom-battery/input_suspend",
                "1",
                "0");
    }

    private String batteryStatus() {
        if (!vi) return d("bat.status");
        return switch (d("bat.status")) {
            case "Charging" -> "Đang sạc";
            case "Discharging" -> "Đang dùng pin";
            case "Not charging" -> "Không sạc";
            case "Full" -> "Đầy";
            default -> d("bat.status");
        };
    }

    private void system() {
        LinearLayout r = metrics();
        metric(r, l("RAM trống", "Available RAM"), () -> fmt(mem(1) / 1024d, 1) + " GB");
        metric(r, l("Tổng RAM", "Total RAM"), () -> fmt(mem(0) / 1024d, 1) + " GB");
        metric(r, t("uptime"), this::uptime);
        if (!root) {
            section(l("Công cụ kernel", "Kernel tools"));
            LinearLayout c = card();
            link(c, "ram", "VM · ZRAM", "Swappiness, MGLRU", () -> help("zram"));
            link(c, "system", t("storage") + " · TCP", "I/O, TCP congestion", () -> help("io"));
            link(c, "cpu", "IRQ · SBalance", t("sbD"), () -> help("irq"));
            link(c, "info", t("oom"), t("oomApps"), () -> help("oomApps"));
            return;
        }
        if (available("io.sched", "io.ra", "tcp.cur")) {
            section(t("storage") + " · " + t("network"));
            LinearLayout c = card();
            select(
                    c,
                    t("io"),
                    "io",
                    "/sys/block/sd*/queue/scheduler",
                    bracket(d("io.sched")),
                    options("io.sched"),
                    "");
            select(
                    c,
                    t("ra"),
                    "ra",
                    "/sys/block/sd*/queue/read_ahead_kb",
                    d("io.ra"),
                    new String[] {"128", "256", "512", "1024", "2048"},
                    " KB");
            select(
                    c,
                    t("tcp"),
                    "tcp",
                    "/proc/sys/net/ipv4/tcp_congestion_control",
                    d("tcp.cur"),
                    words(d("tcp.avail")),
                    "");
        }
        if (available("vm.swappiness", "vm.vfs", "vm.dirty", "vm.dirtybg", "mglru", "zram.algo")) {
            section("VM · ZRAM");
            LinearLayout c = card();
            edit(c, t("swap"), "swap", "vm.swappiness", "/proc/sys/vm/swappiness", 0, 200);
            edit(c, t("vfs"), "vfs", "vm.vfs", "/proc/sys/vm/vfs_cache_pressure", 0, 1000);
            edit(c, t("dirty") + " (%)", "dirty", "vm.dirty", "/proc/sys/vm/dirty_ratio", 1, 100);
            edit(
                    c,
                    t("dirtybg") + " (%)",
                    "dirty",
                    "vm.dirtybg",
                    "/proc/sys/vm/dirty_background_ratio",
                    1,
                    100);
            flag(
                    c,
                    "MGLRU",
                    d("mglru"),
                    "mglru",
                    "mglru",
                    "/sys/kernel/mm/lru_gen/enabled",
                    "y",
                    "n");
            if (has("zram.algo")) {
                setting(
                        c,
                        "ZRAM",
                        show("zram.size", 1073741824d, 1, " GB"),
                        "zram",
                        bracket(d("zram.algo")),
                        null);
                String[] mm = words(d("zram.mm"));
                if (mm.length > 1 && num(mm[1]) > 0)
                    pair(c, t("ratio"), fmt((double) num(mm[0]) / num(mm[1]), 2) + "×");
            }
        }
        if (data.containsKey("oom.apps") || data.containsKey("oom.unkill")) {
            section(t("oom"));
            LinearLayout c = card();
            edit(
                    c,
                    t("oomApps"),
                    "oomApps",
                    "oom.apps",
                    "/sys/module/oom_protect/parameters/apps",
                    -1,
                    0);
            edit(
                    c,
                    t("oomUnkill"),
                    "oomUnkill",
                    "oom.unkill",
                    "/sys/module/oom_protect/parameters/unkillable",
                    -1,
                    0);
        }
        List<String[]> interrupts = new ArrayList<>();
        for (String key : data.keySet())
            if (key.matches("irq\\.[0-9]+")) {
                String[] irq = words(d(key));
                if (irq.length == 3) interrupts.add(irq);
            }
        interrupts.sort((a, b) -> Long.compare(num(b[0]), num(a[0])));
        if (!interrupts.isEmpty() || available("sb.enabled", "sb.running")) {
            section("IRQ");
            LinearLayout c = card();
            if (has("sb.enabled"))
                flag(
                        c,
                        "SBalance",
                        t("sbD"),
                        "sbalance",
                        "sb.enabled",
                        "/sys/module/sbalance/parameters/enabled",
                        "Y",
                        "N");
            else if (has("sb.running")) pair(c, "SBalance", t("on"));
            int count = (int) Math.min(256, Math.max(1, n("irq.ncpu")));
            String[] vals = new String[count + 1], labels = new String[count + 1];
            vals[0] = "auto";
            labels[0] = t("irqAuto");
            for (int i = 0; i < count; i++) {
                vals[i + 1] = String.valueOf(i);
                labels[i + 1] = "CPU " + i;
            }
            for (String[] irq : interrupts) {
                String cur = irq[1].matches("[0-9]+") ? irq[1] : "auto";
                setting(
                        c,
                        irq[2],
                        irq[0] + " · CPU " + irq[1],
                        "irq",
                        cur.equals("auto") ? labels[0] : "CPU " + cur,
                        () -> pick(irq[2], vals, labels, cur, v -> send(false, "irq", irq[2], v)));
            }
        }
    }

    private void info() {
        section(t("device"));
        LinearLayout c = card();
        pair(c, t("model"), d("info.model"));
        pair(c, t("device"), d("info.device"));
        pair(c, t("soc"), d("info.soc"));
        pair(c, t("android"), d("info.android") + "  ·  API " + d("info.sdk"));
        pair(c, t("rom"), d("info.rom"));
        bind(pair(c, t("mem"), ""), () -> mem(1) + " / " + mem(0) + " MB");
        bind(pair(c, t("uptime"), ""), this::uptime);
        section(t("kernel"));
        c = card();
        pair(c, t("kernel"), d("info.kernel"));
        if (root) {
            pair(c, t("ksu"), d("info.ksu"));
            pair(c, t("susfs"), d("info.susfs"));
            pair(c, t("selinux"), d("info.selinux"));
            pair(c, t("build"), d("info.version"));
            pair(
                    c,
                    l("Áp dụng khi boot", "Boot module"),
                    d("meta.boot").equals("1") ? t("on") : t("off"));
        }
        section("DoraCore Toolkit");
        c = card();
        link(
                c,
                "ram",
                l("Xuất module khởi động", "Export boot module"),
                l("Lưu tệp ZIP cho Magisk hoặc KernelSU", "Save a ZIP for Magisk or KernelSU"),
                this::exportBoot);
        link(
                c,
                "info",
                l("Mã nguồn Toolkit", "Toolkit source"),
                "dopaemon · v2.2",
                () -> browse("https://github.com/dopaemon/DoraCore-Toolkit"));
        link(
                c,
                "logo",
                t("donate"),
                "PayPal · dopaemon",
                () -> browse("https://www.paypal.com/paypalme/dopaemon"));
        if (root) {
            c = card();
            link(
                    c,
                    "refresh",
                    t("reset"),
                    t("resetD"),
                    () -> confirm(t("reset"), t("resetD"), () -> send(false, "reset")));
        }
        hint(
                l(
                        "Tắt SCX trước khi gỡ hoặc cập nhật ứng dụng.",
                        "Stop SCX before uninstalling or updating."));
    }

    private void exportBoot() {
        Intent intent =
                new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE)
                        .setType("application/zip")
                        .putExtra(Intent.EXTRA_TITLE, BOOT_ZIP);
        try {
            startActivityForResult(intent, EXPORT_BOOT);
        } catch (ActivityNotFoundException e) {
            show(BOOT_ZIP, l("Không tìm thấy trình quản lý tệp.", "No system file picker found."));
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent intent) {
        super.onActivityResult(request, result, intent);
        if (request != EXPORT_BOOT
                || result != RESULT_OK
                || intent == null
                || intent.getData() == null) return;
        Uri file = intent.getData();
        IO.execute(
                () -> {
                    boolean saved = false;
                    try (InputStream in = getAssets().open(BOOT_ZIP);
                            OutputStream out = getContentResolver().openOutputStream(file, "wt")) {
                        if (out == null) throw new IOException();
                        byte[] buf = new byte[8192];
                        int n;
                        while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
                        saved = true;
                    } catch (IOException | SecurityException e) {
                        saved = false;
                    }
                    boolean done = saved;
                    ui.post(
                            () -> {
                                if (isDestroyed() || isFinishing()) return;
                                show(
                                        BOOT_ZIP,
                                        done
                                                ? l(
                                                        "Đã lưu tệp ZIP. Nếu chưa dùng module"
                                                            + " Toolkit gốc, bạn có thể cài tệp này"
                                                            + " trong Magisk hoặc KernelSU rồi khởi"
                                                            + " động lại. Module không tự bật SCX.",
                                                        "ZIP saved. If you do not use the original"
                                                            + " Toolkit module, install the ZIP in"
                                                            + " Magisk or KernelSU and reboot. SCX"
                                                            + " stays off.")
                                                : l(
                                                        "Không lưu được tệp ZIP.",
                                                        "Could not save the ZIP."));
                            });
                });
    }

    private void browse(String url) {
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
        } catch (ActivityNotFoundException e) {
            show("URL", url);
        }
    }
}
