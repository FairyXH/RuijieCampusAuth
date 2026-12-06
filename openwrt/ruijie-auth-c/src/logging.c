#include "logging.h"

#include "util.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOG_ROTATE_BYTES (1L << 20)

static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;

int logger_level(const char *level)
{
    char *trimmed = str_trim_dup(level);

    if (str_eq_ci(trimmed, "error")) {
        free(trimmed);
        return LOG_LEVEL_ERROR;
    }
    if (str_eq_ci(trimmed, "debug")) {
        free(trimmed);
        return LOG_LEVEL_DEBUG;
    }
    free(trimmed);
    return LOG_LEVEL_INFO;
}

void logger_init(logger *log, const char *path, const char *level)
{
    memset(log, 0, sizeof *log);
    log->level = logger_level(level);
    log->path = xstrdup(path ? path : "");
    if (path && *path) {
        if (mkdir_parents(path, 0755) == 0) {
            log->file = fopen(path, "ab");
            if (log->file) {
                long size = 0;
                long position;

                if (fseek(log->file, 0, SEEK_END) == 0 &&
                    (position = ftell(log->file)) >= 0)
                    size = position;
                log->size = size;
            }
        }
    }
}

static void rotate(logger *log, size_t incoming)
{
    sbuf backup;

    if (!log->file || log->size + (long)incoming <= LOG_ROTATE_BYTES)
        return;
    fclose(log->file);
    log->file = NULL;
    sbuf_init(&backup);
    sbuf_addf(&backup, "%s.1", log->path);
    unlink(backup.data);
    rename(log->path, backup.data);
    log->file = fopen(log->path, "ab");
    log->size = 0;
    sbuf_free(&backup);
}

static void emit(logger *log, int level, const char *prefix, const char *fmt,
                 va_list ap)
{
    char message[4096];
    char stamp[32];
    sbuf line;

    if (log->level < level)
        return;
    vsnprintf(message, sizeof message, fmt, ap);
    format_log_stamp(now_wall(), stamp, sizeof stamp);
    sbuf_init(&line);
    sbuf_addf(&line, "%s %s%s\n", stamp, prefix, message);

    pthread_mutex_lock(&log_mutex);
    if (log->file) {
        rotate(log, line.len);
        if (log->file) {
            size_t written = fwrite(line.data, 1, line.len, log->file);

            log->size += (long)written;
            fflush(log->file);
        }
        fwrite(line.data, 1, line.len, stdout);
        fflush(stdout);
    } else {
        fwrite(line.data, 1, line.len, stderr);
        fflush(stderr);
    }
    pthread_mutex_unlock(&log_mutex);
    sbuf_free(&line);
}

void logger_errorf(logger *log, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    emit(log, LOG_LEVEL_ERROR, "[错误] ", fmt, ap);
    va_end(ap);
}

void logger_infof(logger *log, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    emit(log, LOG_LEVEL_INFO, "[信息] ", fmt, ap);
    va_end(ap);
}

void logger_debugf(logger *log, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    emit(log, LOG_LEVEL_DEBUG, "[调试] ", fmt, ap);
    va_end(ap);
}

void logger_set_level(logger *log, const char *level)
{
    pthread_mutex_lock(&log_mutex);
    log->level = logger_level(level);
    pthread_mutex_unlock(&log_mutex);
}

void logger_close(logger *log)
{
    if (log->file) {
        fclose(log->file);
        log->file = NULL;
    }
    free(log->path);
    log->path = NULL;
}
