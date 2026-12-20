// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.content.ActivityNotFoundException;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.Uri;

import io.flutter.embedding.android.FlutterActivity;
import io.flutter.embedding.engine.FlutterEngine;
import io.flutter.plugin.common.MethodCall;
import io.flutter.plugin.common.MethodChannel;

import java.io.ByteArrayOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.Callable;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/** Android host for device readings, root commands, and user-selected exports. */
public final class MainActivity extends FlutterActivity {
    private static final String CHANNEL = "dev.doracore.scx/control";
    private static final String BOOT_ZIP = "DoraCore-Toolkit-Boot.zip";
    private static final int EXPORT_FILE = 0xDC01;

    // Serialize commands even when the view is recreated during a root prompt.
    private static final ExecutorService IO = Executors.newSingleThreadExecutor();
    private MethodChannel channel;
    private MethodChannel.Result pendingExport;
    private byte[] pendingReport;

    @Override
    public void configureFlutterEngine(FlutterEngine engine) {
        super.configureFlutterEngine(engine);
        channel = new MethodChannel(engine.getDartExecutor().getBinaryMessenger(), CHANNEL);
        channel.setMethodCallHandler(this::handle);
    }

    @Override
    public void cleanUpFlutterEngine(FlutterEngine engine) {
        channel.setMethodCallHandler(null);
        channel = null;
        if (pendingExport != null) {
            pendingExport.success(false);
            pendingReport = null;
            pendingExport = null;
        }
        super.cleanUpFlutterEngine(engine);
    }

    private void handle(MethodCall call, MethodChannel.Result reply) {
        switch (call.method) {
            case "read" -> background(reply, () -> Readings.read(this));
            case "run" -> background(reply, () -> runCommand(call));
            case "dictionary" -> background(reply, () -> assetText("toolkit.json"));
            case "registry" -> background(reply, () -> assetText("controls.tsv"));
            case "explore" -> background(reply, () -> runCommand(call));
            case "prefs" ->
                    background(
                            reply,
                            () -> {
                                SharedPreferences prefs = getSharedPreferences("ui", MODE_PRIVATE);
                                Map<String, Boolean> values = new HashMap<>();
                                values.put("vi", prefs.getBoolean("vi", true));
                                values.put("dark", prefs.getBoolean("dark", true));
                                return values;
                            });
            case "save" ->
                    background(
                            reply,
                            () -> {
                                boolean vi = call.argument("vi");
                                boolean dark = call.argument("dark");
                                getSharedPreferences("ui", MODE_PRIVATE)
                                        .edit()
                                        .putBoolean("vi", vi)
                                        .putBoolean("dark", dark)
                                        .apply();
                                return null;
                            });
            case "exportBoot" -> exportFile(reply, null);
            case "exportInventory" -> {
                if (call.arguments instanceof byte[] report && report.length > 0)
                    exportFile(reply, report);
                else reply.error("inventory", "Missing report", null);
            }
            case "browse" -> {
                if (browse(call.arguments())) reply.success(true);
                else reply.error("browse", "Unable to open link", null);
            }
            default -> reply.notImplemented();
        }
    }

    private void background(MethodChannel.Result reply, Callable<?> task) {
        IO.execute(
                () -> {
                    try {
                        Object value = task.call();
                        runOnUiThread(
                                () -> {
                                    if (channel != null) reply.success(value);
                                });
                    } catch (Exception error) {
                        runOnUiThread(
                                () -> {
                                    if (channel != null)
                                        reply.error("android", error.toString(), null);
                                });
                    }
                });
    }

    private Map<String, Object> runCommand(MethodCall call) {
        boolean scx = Boolean.TRUE.equals(call.argument("scx"));
        List<String> args = call.argument("args");
        if (args == null || args.isEmpty()) throw new IllegalArgumentException("Missing command");
        Control.Result result =
                call.method.equals("explore")
                        ? Control.explore(getApplicationContext(), args.toArray(new String[0]))
                        : Control.run(getApplicationContext(), scx, args.toArray(new String[0]));
        Map<String, Object> response = new HashMap<>();
        response.put("data", result.data);
        response.put("error", result.error);
        response.put("output", result.output);
        return response;
    }

    private static void copy(InputStream in, OutputStream out) throws IOException {
        byte[] buf = new byte[8192];
        int n;
        while ((n = in.read(buf)) != -1) out.write(buf, 0, n);
    }

    private String assetText(String name) throws IOException {
        try (InputStream input = getAssets().open(name)) {
            ByteArrayOutputStream bytes = new ByteArrayOutputStream();
            copy(input, bytes);
            return bytes.toString(StandardCharsets.UTF_8.name());
        }
    }

    private boolean browse(String destination) {
        String url;
        if ("source".equals(destination)) url = "https://github.com/dopaemon/DoraCore-Toolkit";
        else if ("donate".equals(destination)) url = "https://www.paypal.com/paypalme/dopaemon";
        else return false;
        try {
            startActivity(new Intent(Intent.ACTION_VIEW, Uri.parse(url)));
            return true;
        } catch (ActivityNotFoundException | SecurityException e) {
            return false;
        }
    }

    private void exportFile(MethodChannel.Result reply, byte[] report) {
        if (pendingExport != null) {
            reply.success(false);
            return;
        }
        Intent intent =
                new Intent(Intent.ACTION_CREATE_DOCUMENT)
                        .addCategory(Intent.CATEGORY_OPENABLE)
                        .setType(report == null ? "application/zip" : "application/json")
                        .putExtra(
                                Intent.EXTRA_TITLE,
                                report == null ? BOOT_ZIP : "DoraCore-inventory.json");
        pendingReport = report;
        pendingExport = reply;
        try {
            startActivityForResult(intent, EXPORT_FILE);
        } catch (ActivityNotFoundException | SecurityException e) {
            pendingExport = null;
            pendingReport = null;
            reply.success(false);
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent intent) {
        super.onActivityResult(request, result, intent);
        if (request != EXPORT_FILE || pendingExport == null) return;
        MethodChannel.Result reply = pendingExport;
        byte[] report = pendingReport;
        pendingReport = null;
        pendingExport = null;
        Uri file = intent == null ? null : intent.getData();
        if (result != RESULT_OK || file == null) {
            reply.success(false);
            return;
        }
        background(
                reply,
                () -> {
                    try (InputStream in =
                                    report == null
                                            ? getAssets().open(BOOT_ZIP)
                                            : new java.io.ByteArrayInputStream(report);
                            OutputStream out = getContentResolver().openOutputStream(file, "wt")) {
                        if (out == null) return false;
                        copy(in, out);
                        return true;
                    } catch (IOException | SecurityException e) {
                        return false;
                    }
                });
    }
}
