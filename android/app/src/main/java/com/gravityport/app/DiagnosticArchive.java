package com.gravityport.app;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.DirectoryStream;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.NoSuchFileException;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.attribute.BasicFileAttributes;
import java.util.Objects;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

final class DiagnosticArchive {
    private static final int PREFIX_LIMIT = 4096;
    private static final int TRACE_LIMIT = 8 * 1024 * 1024;
    private static final long RETENTION_MS = 24 * 60 * 60 * 1000L;
    private static final String ZIP_PREFIX = "gravity-rush-diagnostics-";
    private static final String TRACE_PREFIX = "trace-";
    private static final String STAGING_SUFFIX = ".part";
    private static final Pattern RUN_MARKER = Pattern.compile(
            "(?dm)^(?:[0-9]{4}-[0-9]{2}-[0-9]{2} [0-9]{2}:[0-9]{2}:[0-9]{2}\\.[0-9]{3}"
            + " \\[[DIWE]\\] \\[tid=[0-9]+\\] )?Diagnostic run: "
            + "([0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12})(?:\\r?\\n|\\z)");

    private DiagnosticArchive() {}

    interface TraceSource {
        InputStream open() throws IOException;

        default boolean isAvailable() {
            try (InputStream in = open()) {
                return in != null;
            } catch (IOException e) {
                return false;
            }
        }
    }

    record LogSelection(Path path, String runId, LegacyLog legacy) {}

    private record LegacyLog(BasicFileAttributes attributes, byte[] prefix, int length) {
        boolean matches(BasicFileAttributes current) {
            Object key = attributes.fileKey();
            if (!current.isRegularFile() || !Objects.equals(key, current.fileKey())) return false;
            // An open game can append to the selected file. Without an inode, require unchanged metadata.
            return key != null ? current.size() >= attributes.size()
                    : current.size() == attributes.size()
                            && current.lastModifiedTime().equals(attributes.lastModifiedTime());
        }

        boolean matchesPrefix(InputStream in, byte[] buffer) throws IOException {
            if (readPrefix(in, buffer, length) != length) return false;
            for (int i = 0; i < length; i++) {
                if (prefix[i] != buffer[i]) return false;
            }
            return true;
        }
    }

    static LogSelection inspectLog(Path log) throws IOException {
        try {
            BasicFileAttributes attributes = logAttributes(log);
            if (!attributes.isRegularFile() || attributes.size() == 0) return null;
            byte[] bytes = new byte[PREFIX_LIMIT];
            try (InputStream in = Files.newInputStream(log, LinkOption.NOFOLLOW_LINKS)) {
                int length = readPrefix(in, bytes, PREFIX_LIMIT);
                if (length == 0) return null;
                String runId = runId(bytes, length);
                if (runId != null) return new LogSelection(log, runId, null);
                LegacyLog legacy = new LegacyLog(attributes, bytes, length);
                return legacy.matches(logAttributes(log)) ? new LogSelection(log, null, legacy) : null;
            }
        } catch (NoSuchFileException e) {
            return null;
        }
    }

    private static BasicFileAttributes logAttributes(Path log) throws IOException {
        return Files.readAttributes(log, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
    }

    // Only the launcher process exports. Serialize its workers so pruning cannot remove active staging.
    static synchronized Path create(Path cacheDir, LogSelection log, String exitText,
                                    TraceSource traceSource) throws IOException {
        Path directory = Files.createDirectories(cacheDir.resolve("diagnostics"));
        prune(directory);
        Path staging = Files.createTempFile(directory, ZIP_PREFIX, STAGING_SUFFIX);
        try {
            try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(staging))) {
                byte[] buffer = new byte[8192];
                if (log != null) addLog(zip, log, buffer);
                if (exitText != null) {
                    StringBuilder report = new StringBuilder(exitText);
                    if (log != null && log.runId() != null) appendLine(report, "Diagnostic run: " + log.runId());
                    if (traceSource != null) {
                        String status = addTrace(zip, directory, traceSource, buffer);
                        if (status != null) appendLine(report, status);
                    }
                    zip.putNextEntry(new ZipEntry("exit-reason.txt"));
                    zip.write(report.toString().getBytes(StandardCharsets.UTF_8));
                    zip.closeEntry();
                }
            }
            String name = staging.getFileName().toString();
            Path completed = directory.resolve(name.substring(0, name.length() - STAGING_SUFFIX.length()) + ".zip");
            return Files.move(staging, completed, StandardCopyOption.ATOMIC_MOVE);
        } finally {
            Files.deleteIfExists(staging);
        }
    }

    private static void prune(Path directory) throws IOException {
        long cutoff = System.currentTimeMillis() - RETENTION_MS;
        try (DirectoryStream<Path> entries = Files.newDirectoryStream(directory)) {
            for (Path entry : entries) {
                String name = entry.getFileName().toString();
                boolean archive = name.startsWith(ZIP_PREFIX);
                boolean staging = name.endsWith(STAGING_SUFFIX) && (archive || name.startsWith(TRACE_PREFIX));
                boolean completed = archive && name.endsWith(".zip");
                if (!staging && !completed) continue;
                BasicFileAttributes attributes;
                try {
                    attributes = Files.readAttributes(entry, BasicFileAttributes.class, LinkOption.NOFOLLOW_LINKS);
                } catch (NoSuchFileException e) {
                    // Android may evict cache files while the directory is being scanned.
                    continue;
                }
                if (attributes.isRegularFile() && (staging || attributes.lastModifiedTime().toMillis() < cutoff)) {
                    Files.deleteIfExists(entry);
                }
            }
        }
    }

    private static int readPrefix(InputStream in, byte[] buffer, int limit) throws IOException {
        int length = 0;
        while (length < limit) {
            int read = in.read(buffer, length, limit - length);
            if (read < 0) break;
            length += read;
        }
        return length;
    }

    private static String runId(byte[] bytes, int length) {
        Matcher marker = RUN_MARKER.matcher(new String(bytes, 0, length, StandardCharsets.ISO_8859_1));
        while (marker.find()) {
            // A full prefix can cut off the rest of a line; require its newline in that case.
            if (length < PREFIX_LIMIT || marker.end() < length || bytes[length - 1] == '\n') {
                return marker.group(1);
            }
        }
        return null;
    }

    private static void addLog(ZipOutputStream zip, LogSelection log, byte[] buffer) throws IOException {
        Path path = log.path();
        LegacyLog legacy = log.legacy();
        try {
            if (legacy != null && !legacy.matches(logAttributes(path))) throw changedLog();
            try (InputStream in = Files.newInputStream(path, LinkOption.NOFOLLOW_LINKS)) {
                int length;
                if (legacy != null) {
                    // Check both sides of open, then keep copying from the validated stream.
                    if (!legacy.matches(logAttributes(path)) || !legacy.matchesPrefix(in, buffer)) throw changedLog();
                    length = legacy.length();
                } else {
                    length = readPrefix(in, buffer, PREFIX_LIMIT);
                    if (!log.runId().equals(runId(buffer, length))) throw changedLog();
                }
                zip.putNextEntry(new ZipEntry(path.getFileName().toString()));
                zip.write(buffer, 0, length);
                copy(in, zip, buffer);
                zip.closeEntry();
            }
        } catch (NoSuchFileException e) {
            throw changedLog();
        }
    }

    private static IOException changedLog() {
        return new IOException("Game logs changed. Open diagnostics again.");
    }

    private static String addTrace(ZipOutputStream zip, Path directory, TraceSource source, byte[] buffer)
            throws IOException {
        Path staging = null;
        try {
            try (InputStream in = source.open()) {
                if (in == null) return "Android system trace unavailable.";
                staging = Files.createTempFile(directory, TRACE_PREFIX, STAGING_SUFFIX);
                try (OutputStream out = Files.newOutputStream(staging)) {
                    int total = 0;
                    int read;
                    while ((read = in.read(buffer, 0, Math.min(buffer.length, TRACE_LIMIT - total + 1))) != -1) {
                        if (read > TRACE_LIMIT - total) return "Android system trace omitted: exceeds 8 MiB.";
                        out.write(buffer, 0, read);
                        total += read;
                    }
                }
            } catch (IOException e) {
                return "Android system trace omitted: read failed.";
            }
            InputStream staged;
            try {
                staged = Files.newInputStream(staging);
            } catch (NoSuchFileException e) {
                return "Android system trace omitted: temporary file evicted.";
            }
            try (InputStream in = staged) {
                // An ANR trace can be retained even if the process later exits for another reason.
                zip.putNextEntry(new ZipEntry("trace.bin"));
                copy(in, zip, buffer);
                zip.closeEntry();
            }
            return null;
        } finally {
            if (staging != null) Files.deleteIfExists(staging);
        }
    }

    private static void copy(InputStream in, OutputStream out, byte[] buffer) throws IOException {
        int read;
        while ((read = in.read(buffer)) != -1) out.write(buffer, 0, read);
    }

    private static void appendLine(StringBuilder text, String line) {
        if (text.length() != 0 && text.charAt(text.length() - 1) != '\n') text.append('\n');
        text.append(line).append('\n');
    }
}
