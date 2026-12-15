package com.gravityport.app;

import android.app.ActivityManager;
import android.app.ApplicationExitInfo;
import android.content.Context;
import android.os.Build;
import android.util.Log;

import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.time.Instant;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

final class GameDiagnostics {
    static final String TITLE = "Share game diagnostics";

    private GameDiagnostics() {}

    private record Exit(byte[] summary, Instant time, int pid, String reason, int code, int status,
                        String description, String traceName, DiagnosticArchive.TraceSource traceSource) {
        String report() {
            return "Android game process exit\n"
                    + "Time (UTC): " + time + "\n"
                    + "PID: " + pid + "\n"
                    + "Reason: " + reason + " (" + code + ")\n"
                    + "Status: " + status + "\n"
                    + (description == null ? "" : "Description: " + description + "\n");
        }
    }

    record Choice(String title, DiagnosticArchive.LogSelection log, Exit exit, boolean canIncludeTrace) {
        Choice(String title, DiagnosticArchive.LogSelection log, Exit exit) {
            this(title, log, exit, exit != null && exit.traceSource().isAvailable());
        }

        String label() {
            return title + "\n" + (exit == null ? "Android exit details unavailable"
                    : exit.reason() + " · " + exit.time());
        }

        Path archive(Path cacheDir, boolean includeTrace) throws IOException {
            boolean trace = includeTrace && canIncludeTrace;
            return DiagnosticArchive.create(cacheDir, log, exit == null ? null : exit.report(),
                    trace ? exit.traceName() : null, trace ? exit.traceSource() : null);
        }
    }

    static List<Choice> discover(Context context, Path filesDir) {
        List<Choice> choices = new ArrayList<>(3);
        List<Exit> exits = Build.VERSION.SDK_INT >= 30 ? Api30.history(context) : Collections.emptyList();
        addLog(choices, exits, filesDir.resolve("gravityport.log"), "Most recent game log");
        addLog(choices, exits, filesDir.resolve("gravityport.prev.log"), "Older game log");
        if (!exits.isEmpty()) {
            Exit newest = exits.get(0);
            if (choices.stream().noneMatch(choice -> choice.exit() == newest)) {
                choices.add(new Choice("Latest Android game exit", null, newest));
            }
        }
        return choices;
    }

    private static void addLog(List<Choice> choices, List<Exit> exits, Path log, String title) {
        try {
            DiagnosticArchive.LogSelection selection = DiagnosticArchive.inspectLog(log);
            if (selection == null) return;
            String runId = selection.runId();
            Exit match = null;
            if (runId != null) {
                byte[] id = runId.getBytes(StandardCharsets.US_ASCII);
                for (Exit exit : exits) {
                    if (Arrays.equals(id, exit.summary())) {
                        match = exit;
                        break;
                    }
                }
            }
            choices.add(new Choice(title, selection, match));
        } catch (IOException | SecurityException e) {
            Log.w("GravityPort", "Could not inspect game log " + log.getFileName(), e);
        }
    }

    // Keep ApplicationExitInfo types out of the code that lists and shares logs on Android 10.
    private static final class Api30 {
        static List<Exit> history(Context context) {
            String pkg = context.getPackageName();
            String process = pkg + ":game";
            try {
                ActivityManager manager = context.getSystemService(ActivityManager.class);
                if (manager == null) return Collections.emptyList();
                List<Exit> game = new ArrayList<>();
                // Android returns records newest first.
                for (ApplicationExitInfo exit : manager.getHistoricalProcessExitReasons(pkg, 0, 0)) {
                    if (!process.equals(exit.getProcessName())) continue;
                    int code = exit.getReason();
                    String trace = Build.VERSION.SDK_INT >= 31 && code == ApplicationExitInfo.REASON_CRASH_NATIVE
                            ? "trace.pb" : "trace.txt";
                    game.add(new Exit(exit.getProcessStateSummary(), Instant.ofEpochMilli(exit.getTimestamp()),
                            exit.getPid(), reason(code), code, exit.getStatus(), exit.getDescription(),
                            trace, () -> openTrace(exit)));
                }
                return game;
            } catch (RuntimeException e) {
                Log.w("GravityPort", "Android exit history unavailable", e);
                return Collections.emptyList();
            }
        }

        private static InputStream openTrace(ApplicationExitInfo exit) throws IOException {
            try {
                return exit.getTraceInputStream();
            } catch (RuntimeException e) {
                throw new IOException("Android did not provide a trace", e);
            }
        }
    }

    private static String reason(int reason) {
        return switch (reason) {
            case ApplicationExitInfo.REASON_EXIT_SELF -> "Exited normally";
            case ApplicationExitInfo.REASON_SIGNALED -> "Terminated by signal";
            case ApplicationExitInfo.REASON_LOW_MEMORY -> "Low memory";
            case ApplicationExitInfo.REASON_CRASH -> "Java crash";
            case ApplicationExitInfo.REASON_CRASH_NATIVE -> "Native crash";
            case ApplicationExitInfo.REASON_ANR -> "Not responding (ANR)";
            case ApplicationExitInfo.REASON_INITIALIZATION_FAILURE -> "Initialization failure";
            case ApplicationExitInfo.REASON_PERMISSION_CHANGE -> "Permission change";
            case ApplicationExitInfo.REASON_EXCESSIVE_RESOURCE_USAGE -> "Excessive resource usage";
            case ApplicationExitInfo.REASON_USER_REQUESTED -> "User requested";
            case ApplicationExitInfo.REASON_USER_STOPPED -> "User stopped";
            case ApplicationExitInfo.REASON_DEPENDENCY_DIED -> "Dependency died";
            case ApplicationExitInfo.REASON_OTHER -> "Other";
            case ApplicationExitInfo.REASON_FREEZER -> "Freezer";
            case ApplicationExitInfo.REASON_PACKAGE_STATE_CHANGE -> "Package state change";
            case ApplicationExitInfo.REASON_PACKAGE_UPDATED -> "Package updated";
            default -> "Unknown";
        };
    }
}
