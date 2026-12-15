package com.gravityport.app;

import java.io.ByteArrayInputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.FileTime;
import java.util.Arrays;
import java.util.Comparator;
import java.util.HashMap;
import java.util.Map;
import java.util.Set;
import java.util.stream.Collectors;
import java.util.zip.ZipFile;

public final class DiagnosticArchiveTest {
    private static final String A = "b9fe6b2c-28ab-4989-b1c7-d8e10a48fa38";
    private static final String B = "619bb6c7-0f81-4339-8912-ebdb9a89ce18";
    private static final String REPORT = "Reason: test exit";

    public static void main(String[] args) throws IOException {
        Path root = Files.createTempDirectory("gr-diagnostics-test-");
        try {
            testLogs(root);
            testTraces(root);
            testStaging(root.resolve("staging-cache"));
        } finally {
            try (var paths = Files.walk(root)) {
                for (Path path : paths.sorted(Comparator.reverseOrder()).toList()) Files.delete(path);
            }
        }
    }

    private static void testLogs(Path root) throws IOException {
        Path current = root.resolve("gravityport.log");
        Path previous = root.resolve("gravityport.prev.log");
        byte[] original = bytes("Log initialized\n2026-01-22 11:12:13.456 [I] [tid=123] Diagnostic run: "
                + A + "\n" + "x".repeat(8500) + "\n");
        Files.write(current, original);
        var selected = DiagnosticArchive.inspectLog(current);
        check(A.equals(selected.runId()), "Current log run ID");
        Path first = DiagnosticArchive.create(root, selected, REPORT, null);
        assertRun(first, "gravityport.log", original);
        Files.move(current, previous);
        Files.writeString(current, "Diagnostic run: " + B + "\n");
        var rotated = DiagnosticArchive.inspectLog(previous);
        check(A.equals(rotated.runId()), "Rotated log run ID");
        Path older = DiagnosticArchive.create(root, rotated, REPORT, null);
        assertRun(older, "gravityport.prev.log", original);

        Path directory = first.getParent();
        assertChanged(root, directory, selected);

        Files.setLastModifiedTime(first, FileTime.fromMillis(System.currentTimeMillis() - 25 * 60 * 60 * 1000L));
        byte[] legacy = bytes("Message mentioning Diagnostic run: " + A + "\nDiagnostic run: " + A
                + " trailing text\n" + "x".repeat(4096) + "\nDiagnostic run: " + A + "\n");
        Files.write(current, legacy);
        var legacySelection = DiagnosticArchive.inspectLog(current);
        check(legacySelection.runId() == null, "Accepted a non-marker or a marker after 4 KiB");
        var entries = entries(DiagnosticArchive.create(root, legacySelection, null, null));
        check(entries.keySet().equals(Set.of("gravityport.log")), "Legacy archive entries");
        check(Arrays.equals(legacy, entries.get("gravityport.log")), "Legacy log bytes");
        check(!Files.exists(first) && Files.exists(older), "24-hour retention");

        var modified = Files.getLastModifiedTime(current);
        Files.move(current, previous, StandardCopyOption.REPLACE_EXISTING);
        byte[] replacement = legacy.clone();
        replacement[replacement.length - 2] = 'z'; // Same prefix, size and timestamp, no valid marker.
        Files.write(current, replacement);
        Files.setLastModifiedTime(current, modified);
        assertChanged(root, directory, legacySelection);

        Files.writeString(current, "\n" + "x".repeat(4042) + "\nDiagnostic run: " + A + " trailing text\n");
        check(DiagnosticArchive.inspectLog(current).runId() == null, "Accepted a marker cut off at the prefix boundary");

        Files.writeString(current, "Legacy log\n");
        var growing = DiagnosticArchive.inspectLog(current);
        Files.writeString(current, "More output\n", StandardOpenOption.APPEND);
        var grown = entries(DiagnosticArchive.create(root, growing, null, null)).get("gravityport.log");
        check(Arrays.equals(bytes("Legacy log\nMore output\n"), grown), "Legacy log bytes after append");
        Files.writeString(current, "Other log!\nMore output\n");
        assertChanged(root, directory, growing);
    }

    private static void assertChanged(Path root, Path directory, DiagnosticArchive.LogSelection log) throws IOException {
        Set<Path> before = pathsIn(directory);
        try {
            DiagnosticArchive.create(root, log, REPORT, () -> {
                throw new AssertionError("Read trace for a mismatched log");
            });
            throw new AssertionError("Exported a substituted log");
        } catch (IOException expected) {
            check("Game logs changed. Open diagnostics again.".equals(expected.getMessage()), expected.toString());
        }
        check(pathsIn(directory).equals(before), "Substitution left a ZIP or temporary file");
    }

    private static void testTraces(Path root) throws IOException {
        assertExitOnly(root, null, REPORT);
        DiagnosticArchive.TraceSource missing = () -> null;
        check(!missing.isAvailable(), "Offered a missing trace");
        assertExitOnly(root, missing, "unavailable");
        DiagnosticArchive.TraceSource denied = () -> { throw new IOException("Trace access denied"); };
        check(!denied.isAvailable(), "Offered an unreadable trace");
        assertExitOnly(root, denied, "read failed");

        // Android can discard the trace after discovery but before sharing.
        DiagnosticArchive.TraceSource discarded = new DiagnosticArchive.TraceSource() {
            private boolean closed;

            @Override public InputStream open() {
                return closed ? null : new InputStream() {
                    @Override public int read() {
                        throw new AssertionError("Read trace before consent");
                    }

                    @Override public void close() {
                        closed = true;
                    }
                };
            }
        };
        check(discarded.isAvailable(), "Hid an available trace");
        assertExitOnly(root, discarded, "unavailable");
        assertExitOnly(root, () -> new InputStream() {
            private boolean started;

            @Override public int read() throws IOException {
                if (started) throw new IOException("Trace source failed mid-read");
                started = true;
                return 42;
            }
        }, "read failed");
        assertExitOnly(root, () -> new ByteArrayInputStream(new byte[8 * 1024 * 1024 + 1]), "exceeds 8 MiB");

        byte[] trace = {0, -1, 3, -67, 0, 42};
        Path zip = DiagnosticArchive.create(root, null, REPORT, () -> new ByteArrayInputStream(trace));
        var entries = entries(zip);
        check(entries.keySet().equals(Set.of("exit-reason.txt", "trace.bin")), "Binary trace archive entries");
        check(Arrays.equals(trace, entries.get("trace.bin")), "Binary trace bytes");

        byte[] log = bytes("Diagnostic run: " + A + "\n");
        var selection = DiagnosticArchive.inspectLog(Files.write(root.resolve("trace-eviction.log"), log));
        Path evicted = DiagnosticArchive.create(root, selection, REPORT, () -> new ByteArrayInputStream(trace) {
            @Override public void close() throws IOException {
                // Simulate eviction after the trace has been staged but before it is added to the ZIP.
                for (Path path : pathsIn(zip.getParent())) {
                    String name = path.getFileName().toString();
                    if (name.startsWith("trace-") && name.endsWith(".part")) Files.delete(path);
                }
            }
        });
        var afterEviction = entries(evicted);
        check(afterEviction.keySet().equals(Set.of("exit-reason.txt", "trace-eviction.log")), "Evicted trace archive entries");
        check(Arrays.equals(log, afterEviction.get("trace-eviction.log")), "Log bytes after trace eviction");
        String report = new String(afterEviction.get("exit-reason.txt"), StandardCharsets.UTF_8);
        check(report.startsWith(REPORT + "\nDiagnostic run: " + A + "\n") && report.contains("trace omitted"), report);
        check(pathsIn(zip.getParent()).stream().allMatch(path -> path.getFileName().toString()
                .matches("gravity-rush-diagnostics-.+\\.zip")), "Incomplete files left in cache");
    }

    private static void testStaging(Path cache) throws IOException {
        Path directory = Files.createDirectories(cache.resolve("diagnostics"));
        Files.writeString(directory.resolve("gravity-rush-diagnostics-1.part"), "Partial ZIP");
        Files.writeString(directory.resolve("trace-2.part"), "Raw trace");
        Path unrelated = Files.writeString(directory.resolve("download.part"), "Partial download");
        Path completed = DiagnosticArchive.create(cache, null, REPORT, null);
        check(pathsIn(directory).equals(Set.of(unrelated, completed)),
                "Pruning did not remove just the interrupted diagnostic exports");
        check(entries(completed).keySet().equals(Set.of("exit-reason.txt")), "Pruning interfered with export");
    }

    private static void assertExitOnly(Path root, DiagnosticArchive.TraceSource source, String status) throws IOException {
        var entries = entries(DiagnosticArchive.create(root, null, REPORT, source));
        check(entries.keySet().equals(Set.of("exit-reason.txt")), "Exit-only archive entries");
        String report = new String(entries.get("exit-reason.txt"), StandardCharsets.UTF_8);
        check(source == null ? report.equals(REPORT) : report.startsWith(REPORT + "\n") && report.contains(status), report);
    }

    private static void assertRun(Path path, String basename, byte[] log) throws IOException {
        var entries = entries(path);
        check(entries.keySet().equals(Set.of(basename, "exit-reason.txt")), "Matched archive entries");
        check(Arrays.equals(log, entries.get(basename)), "Matched log bytes");
        check(Arrays.equals(bytes(REPORT + "\nDiagnostic run: " + A + "\n"), entries.get("exit-reason.txt")),
                "Matched exit report and run ID");
    }

    private static Map<String, byte[]> entries(Path path) throws IOException {
        Map<String, byte[]> result = new HashMap<>();
        try (ZipFile zip = new ZipFile(path.toFile())) {
            var entries = zip.entries();
            while (entries.hasMoreElements()) {
                var entry = entries.nextElement();
                try (var in = zip.getInputStream(entry)) {
                    check(result.put(entry.getName(), in.readAllBytes()) == null, "Duplicate ZIP entry " + entry.getName());
                }
            }
        }
        return result;
    }

    private static Set<Path> pathsIn(Path directory) throws IOException {
        try (var entries = Files.list(directory)) {
            return entries.collect(Collectors.toSet());
        }
    }

    private static byte[] bytes(String text) {
        return text.getBytes(StandardCharsets.UTF_8);
    }

    private static void check(boolean condition, String message) {
        if (!condition) throw new AssertionError(message);
    }
}
