/*
 * Daemon status document: a direct port of internal/status (Go).
 */
#ifndef RUIJIE_STATUS_H
#define RUIJIE_STATUS_H

#include "util.h"

#define STATUS_DEFAULT_PATH "/var/run/ruijie-auth/status.json"

typedef struct {
    char *name;
    int type;
    char *value;
    char *hex;
} status_property;

typedef struct {
    char *time;
    char *state;
    char *message;
    char *account;
    char *interface;
    char **devices;
    int device_count;
    char *server;
    char *auth_mode;
    char *profile;
    int reauth_interval;
    char **messages;
    int message_count;
    status_property *properties;
    int property_count;
} status_snapshot;

void status_snapshot_init(status_snapshot *snapshot);
void status_snapshot_free(status_snapshot *snapshot);

/* Write atomically updates the status document (mode 0600, dir 0755). */
int status_write(const char *path, status_snapshot *snapshot);
int status_read(const char *path, status_snapshot *snapshot);
/* ReadOrDefault loads a status document, or returns a stopped snapshot. */
void status_read_or_default(const char *path, status_snapshot *snapshot);

/* Renders the MarshalIndent form. */
void status_write_json(const status_snapshot *snapshot, sbuf *out);

#endif /* RUIJIE_STATUS_H */
