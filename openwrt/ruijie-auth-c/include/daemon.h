/*
 * Resident daemon loop: a direct port of internal/daemon (Go).
 */
#ifndef RUIJIE_DAEMON_H
#define RUIJIE_DAEMON_H

#include <stddef.h>

typedef struct {
    char *config;
    char *socket;
    char *status;
    char *data_dir;
    char *log;
} daemon_paths;

void daemon_default_paths(daemon_paths *paths);
void daemon_paths_free(daemon_paths *paths);

int daemon_run(const daemon_paths *paths);

#endif /* RUIJIE_DAEMON_H */
