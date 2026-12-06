/*
 * Logger: stdout plus a 1 MiB rotating file, matching internal/logging (Go).
 *
 * Format mirrors log.New(..., "", log.LstdFlags) with the level prefix
 * "[错误] ", "[信息] ", "[调试] ". procd forwards stdout/stderr to syslog.
 */
#ifndef RUIJIE_LOGGING_H
#define RUIJIE_LOGGING_H

#include <stdio.h>

#define LOG_LEVEL_ERROR 0
#define LOG_LEVEL_INFO 1
#define LOG_LEVEL_DEBUG 2

typedef struct {
    int level;
    FILE *file;
    char *path;
    long size;
} logger;

void logger_init(logger *log, const char *path, const char *level);
void logger_close(logger *log);
void logger_set_level(logger *log, const char *level);
int logger_level(const char *level);

void logger_errorf(logger *log, const char *fmt, ...);
void logger_infof(logger *log, const char *fmt, ...);
void logger_debugf(logger *log, const char *fmt, ...);

#endif /* RUIJIE_LOGGING_H */
