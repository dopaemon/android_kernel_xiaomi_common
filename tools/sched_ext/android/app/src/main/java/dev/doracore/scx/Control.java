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
        Result r = new Result();
        Process proc = null;
        try {
            StringBuilder cmd = new StringBuilder("exec /system/bin/sh -s --");
            if (scx)
                cmd.append(
                        quote(context.getApplicationInfo().nativeLibraryDir + "/libscx_simple.so"));
            for (String arg : args) cmd.append(quote(arg));
            proc = new ProcessBuilder("su", "-c", cmd.toString()).redirectErrorStream(true).start();
            Process child = proc;
            long deadline = System.nanoTime() + TimeUnit.SECONDS.toNanos(40);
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
                                        if (text.length() < 131072) text.append(buf, 0, n);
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
                                try (OutputStream os = child.getOutputStream();
                                        InputStream in =
                                                context.getAssets()
                                                        .open(scx ? "root.sh" : "toolkit.sh")) {
                                    byte[] buf = new byte[4096];
                                    int n;
                                    while ((n = in.read(buf)) != -1) os.write(buf, 0, n);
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
