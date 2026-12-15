#include "gr_log.h"

#include <android/log.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#define GR_LOG_TAG "GravityPort"

static pthread_mutex_t g_log_mutex = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_log_file = NULL;
static int g_log_fd = -1;
static char g_log_path[1024] = {0};

static android_LogPriority to_android_prio(int level) {
    switch (level) {
    case GR_LOG_DEBUG: return ANDROID_LOG_DEBUG;
    case GR_LOG_INFO:  return ANDROID_LOG_INFO;
    case GR_LOG_WARN:  return ANDROID_LOG_WARN;
    case GR_LOG_ERROR: return ANDROID_LOG_ERROR;
    default:           return ANDROID_LOG_INFO;
    }
}

static char level_char(int level) {
    switch (level) {
    case GR_LOG_DEBUG: return 'D';
    case GR_LOG_INFO:  return 'I';
    case GR_LOG_WARN:  return 'W';
    case GR_LOG_ERROR: return 'E';
    default:           return 'I';
    }
}

/* Logging cost matters: /sdcard/Android/data is a FUSE mount (a write() per line is ~100 us+) and logd writes are
 * syscalls too; a chatty runtime log used to throttle the whole game. Lines are collected in a buffer that is written
 * out when it fills, on WARN/ERROR, and by a 200 ms flusher thread; logcat gets WARN/ERROR plus the first
 * GR_LOGCAT_INFO_LINES info lines (start-up diagnostics). */
#define GR_LOG_BUF 65536
#define GR_LOGCAT_INFO_LINES 400
static char g_buf[GR_LOG_BUF];
static size_t g_buf_len = 0;
static int g_logcat_info_left = GR_LOGCAT_INFO_LINES;
static int g_flusher_started = 0;

/* g_log_mutex held */
static void buf_flush_locked(void) {
    size_t off = 0;
    while (g_log_fd >= 0 && off < g_buf_len) {
        ssize_t w = write(g_log_fd, g_buf + off, g_buf_len - off);
        if (w < 0) { if (errno == EINTR) continue; break; }
        off += (size_t)w;
    }
    g_buf_len = 0;
}

static void *flusher_main(void *arg) {
    (void)arg;
    for (;;) {
        usleep(200 * 1000);
        pthread_mutex_lock(&g_log_mutex);
        if (g_buf_len) buf_flush_locked();
        pthread_mutex_unlock(&g_log_mutex);
    }
    return NULL;
}

static void write_formatted_line(int level, const char *msg) {
    int to_logcat = level >= GR_LOG_WARN;
    pthread_mutex_lock(&g_log_mutex);
    if (!to_logcat && g_logcat_info_left > 0) { g_logcat_info_left--; to_logcat = 1; }
    if (g_log_file) {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        struct tm tm_now;
        localtime_r(&ts.tv_sec, &tm_now);
        long ms = ts.tv_nsec / 1000000L;
        pid_t tid = gettid();
        char line[2200];
        int n = snprintf(line, sizeof line, "%04d-%02d-%02d %02d:%02d:%02d.%03ld [%c] [tid=%d] %s\n",
                tm_now.tm_year + 1900, tm_now.tm_mon + 1, tm_now.tm_mday,
                tm_now.tm_hour, tm_now.tm_min, tm_now.tm_sec, ms,
                level_char(level), (int)tid, msg);
        if (n < 0) n = 0;
        if ((size_t)n >= sizeof line) n = (int)sizeof line - 1;
        if (g_buf_len + (size_t)n > GR_LOG_BUF) buf_flush_locked();
        memcpy(g_buf + g_buf_len, line, (size_t)n);
        g_buf_len += (size_t)n;
        if (level >= GR_LOG_WARN) buf_flush_locked();
        if (!g_flusher_started) {
            pthread_t th;
            if (pthread_create(&th, NULL, flusher_main, NULL) == 0) { pthread_detach(th); g_flusher_started = 1; }
        }
    }
    pthread_mutex_unlock(&g_log_mutex);
    if (to_logcat) __android_log_write(to_android_prio(level), GR_LOG_TAG, msg);
}

void gr_log_init(const char *log_file_path, const char *previous_path, const char *fallback_path) {
    if (!log_file_path || !log_file_path[0]) {
        return;
    }

    pthread_mutex_lock(&g_log_mutex);
    if (g_log_file) {
        buf_flush_locked();
        fflush(g_log_file);
        fclose(g_log_file);
        g_log_file = NULL;
        g_log_fd = -1;
    }

    g_log_path[0] = '\0';
    size_t path_len = strlen(log_file_path);
    int open_err = 0;
    if (path_len >= sizeof(g_log_path)) {
        open_err = ENAMETOOLONG;
    } else {
        char staging[sizeof(g_log_path) + sizeof(".XXXXXX")];
        snprintf(staging, sizeof(staging), "%s.XXXXXX", log_file_path);
        // Open the replacement before moving the last run. Never truncate an
        // inode that an ongoing diagnostics export may be reading.
        int fd = mkostemp(staging, O_CLOEXEC);
        if (fd < 0) {
            open_err = errno;
        } else {
            FILE *next = fdopen(fd, "w");
            if (!next) {
                open_err = errno;
                close(fd);
            } else {
                if (rename(log_file_path, previous_path) != 0 && errno != ENOENT) {
                    __android_log_print(ANDROID_LOG_WARN, GR_LOG_TAG,
                                        "Could not rotate game log: %s", strerror(errno));
                    if (rename(log_file_path, fallback_path) != 0) open_err = errno;
                }
                if (!open_err && rename(staging, log_file_path) != 0) open_err = errno;
                if (!open_err) {
                    g_log_file = next;
                    g_log_fd = fd;
                    memcpy(g_log_path, log_file_path, path_len + 1);
                } else {
                    fclose(next);
                }
            }
            if (open_err) unlink(staging);
        }
    }
    pthread_mutex_unlock(&g_log_mutex);

    if (!open_err) {
        gr_log(GR_LOG_INFO, "Log initialized: %s", log_file_path);
    } else {
        __android_log_print(ANDROID_LOG_ERROR, GR_LOG_TAG,
                            "Failed to open log file %s: %s", log_file_path, strerror(open_err));
    }
}

void gr_log(int level, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    gr_log_v(level, fmt, ap);
    va_end(ap);
}

void gr_log_v(int level, const char *fmt, va_list ap) {
    char buf[2048];
    vsnprintf(buf, sizeof(buf), fmt, ap);

    /* Strip trailing newlines so logcat and file formatting stay consistent. */
    size_t len = strlen(buf);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r')) {
        buf[--len] = '\0';
    }
    write_formatted_line(level, buf);
}

void gr_log_line(int level, const char *line) {
    if (!line) return;
    write_formatted_line(level, line);
}

void gr_log_flush(void) {
    pthread_mutex_lock(&g_log_mutex);
    buf_flush_locked();
    if (g_log_file) {
        fflush(g_log_file);
        if (g_log_fd >= 0) {
            fsync(g_log_fd);
        }
    }
    pthread_mutex_unlock(&g_log_mutex);
}

const char *gr_log_get_path(void) {
    return g_log_path;
}

int gr_log_get_fd(void) {
    return g_log_fd;
}

void gr_log_shutdown(void) {
    pthread_mutex_lock(&g_log_mutex);
    buf_flush_locked();
    if (g_log_file) {
        fflush(g_log_file);
        if (g_log_fd >= 0) {
            fsync(g_log_fd);
        }
        fclose(g_log_file);
        g_log_file = NULL;
        g_log_fd = -1;
        g_log_path[0] = '\0';
    }
    pthread_mutex_unlock(&g_log_mutex);
}
