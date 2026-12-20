// SPDX-License-Identifier: GPL-2.0-only
package dev.doracore.scx;

import android.content.Context;

import java.io.*;
import java.nio.charset.StandardCharsets;
import java.util.*;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;

/** A single vetted APK asset and argv are sent to each root shell. */
final class Control {
    static final class Result {
        final Map<String, String> data = new LinkedHashMap<>();
        String error = "", output = "";

        boolean ok() {
            return error.isEmpty();
        }
    }

    private static String quote(String word) {
        if (word.length() > 4096
                || word.indexOf('\0') >= 0
                || word.indexOf('\n') >= 0
                || word.indexOf('\r') >= 0) throw new IllegalArgumentException();
        return " '" + word.replace("'", "'\\''") + "'";
    }

    private static Thread daemon(String name, Runnable task) {
        Thread thread = new Thread(task, name);
        thread.setDaemon(true);
        thread.start();
        return thread;
    }

    static Result run(Context context, boolean scx, String... args) {
        return execute(context, scx, false, args);
    }

    static Result explore(Context context, String[] args) {
        return execute(context, false, true, args);
    }

    private static void streamAsset(Context context, String name, OutputStream out)
            throws IOException {
        try (InputStream in = context.getAssets().open(name)) {
            byte[] buffer = new byte[8192];
            int n;
            while ((n = in.read(buffer)) != -1) out.write(buffer, 0, n);
        }
    }

    private static Result execute(Context context, boolean scx, boolean explorer, String[] args) {
        Result r = new Result();
        boolean scan = explorer && args.length == 2 && args[0].equals("scan");
        int limit = scan ? 32 * 1024 * 1024 + 4096 : 131072;
        Process proc = null;
        try {
            StringBuilder cmd = new StringBuilder("exec /system/bin/sh -s --");
            if (scx)
                cmd.append(
                        quote(context.getApplicationInfo().nativeLibraryDir + "/libscx_simple.so"));
            for (String arg : args) cmd.append(quote(arg));
            proc = new ProcessBuilder("su", "-c", cmd.toString()).redirectErrorStream(true).start();
            Process child = proc;
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(scan ? 90 : 40);
            // Drain the pipe while sending the script. A report can exceed the pipe buffer.
            StringBuffer text = new StringBuffer();
            Thread read =
                    daemon(
                            "DoraCore output",
                            () -> {
                                try (Reader in =
                                        new InputStreamReader(
                                                child.getInputStream(), StandardCharsets.UTF_8)) {
                                    char[] buf = new char[4096];
                                    int n;
                                    while ((n = in.read(buf)) != -1) {
                                        if (text.length() < limit) text.append(buf, 0, n);
                                    }
                                } catch (IOException ignored) {
                                }
                            });
            // su can leave stdin unread until the user responds to the root prompt.
            AtomicBoolean sent = new AtomicBoolean();
            Thread write =
                    daemon(
                            "DoraCore input",
                            () -> {
                                try (OutputStream os = child.getOutputStream()) {
                                    if (explorer) {
                                        os.write(
                                                "registry() { cat <<'DC_REGISTRY'\n"
                                                        .getBytes(StandardCharsets.UTF_8));
                                        streamAsset(context, "controls.tsv", os);
                                        os.write(
                                                "\nDC_REGISTRY\n}\n"
                                                        .getBytes(StandardCharsets.UTF_8));
                                        streamAsset(context, "explorer.sh", os);
                                    } else {
                                        streamAsset(context, scx ? "root.sh" : "toolkit.sh", os);
                                    }
                                    os.flush();
                                    sent.set(true);
                                } catch (IOException ignored) {
                                    // An early shell exit can close stdin after reporting a
                                    // specific error.
                                }
                            });
            if (!proc.waitFor(deadline - System.nanoTime(), TimeUnit.NANOSECONDS)) {
                r.error = "timeout";
                return r;
            }
            long drain =
                    Math.min(deadline, System.nanoTime() + TimeUnit.MILLISECONDS.toNanos(1500));
            TimeUnit.NANOSECONDS.timedJoin(read, drain - System.nanoTime());
            TimeUnit.NANOSECONDS.timedJoin(write, drain - System.nanoTime());
            r.output = text.toString().trim();
            if (scan) {
                // Only inspect the trailer. Splitting and mapping thousands of paths on
                // both sides of the platform channel can exhaust the Android heap.
                int last = r.output.lastIndexOf('\n');
                String trailer = r.output.substring(last + 1);
                if (trailer.startsWith("DC_ERROR=")) r.error = trailer.substring(9);
                else if (proc.exitValue() != 0) r.error = "root";
                else if (trailer.equals("DC_STATUS=ok") || trailer.equals("DC_STATUS=truncated")) {
                    r.data.put("DC_STATUS", trailer.substring(10));
                    r.output = last < 0 ? "" : r.output.substring(0, last);
                } else r.error = "incomplete";
                if (!r.ok()) r.output = "";
                return r;
            }
            for (String line : r.output.split("\n")) {
                int p = line.indexOf('=');
                if (p > 0 && line.substring(0, p).matches("[A-Za-z0-9_.-]+"))
                    r.data.put(line.substring(0, p), line.substring(p + 1).trim());
            }
            boolean dump = !scx && args.length > 0 && "dump".equals(args[0]);
            String error = r.data.getOrDefault("DC_ERROR", "");
            if (!error.isEmpty()) r.error = error;
            else if (r.output.contains("NOT_DORACORE")) r.error = "kernel";
            else if (proc.exitValue() != 0) {
                if (r.output.isEmpty()
                        || r.output.contains("su:")
                        || r.output.contains("Permission denied")) r.error = "root";
                else r.error = "command";
            } else if (explorer) {
                if (!"ok".equals(r.data.get("DC_STATUS")) || !r.data.containsKey("DC_VALUE"))
                    r.error = "incomplete";
            } else if (scx) {
                if (r.data.getOrDefault("DC_STATE", "").isEmpty()) r.error = "root";
            } else if (dump) {
                String identity = r.data.get("meta.identity");
                if (!"node".equals(identity) && !"release".equals(identity)) r.error = "root";
            } else if (!sent.get()) r.error = "root";
        } catch (IOException e) {
            r.error = "root";
            r.output = e.getMessage() == null ? "" : e.getMessage();
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            r.error = "timeout";
        } catch (IllegalArgumentException e) {
            r.error = "command";
        } finally {
            // Process.destroyForcibly also closes stdin, which can block behind a writer.
            if (proc != null && proc.isAlive()) daemon("DoraCore cleanup", proc::destroyForcibly);
        }
        return r;
    }
}
