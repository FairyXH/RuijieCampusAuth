/*
 * School profile files: a direct port of internal/profile (Go).
 *
 * The JSON schema matches the desktop client's profile JSON files. Import
 * rewrites the `config auth` section of the UCI file, backing it up first.
 */
#ifndef RUIJIE_PROFILE_H
#define RUIJIE_PROFILE_H

#include "json.h"

#include <stddef.h>

typedef struct {
    char *name;
    char *school_code;
    char *auth_mode;
    char *service_name;
    char *static_id;
    char *self_service_url;
    char *update_url;
    char *portal_url;
    char *sam_host;
    int sam_port;
    char *dhcp_mode;
    double dhcp_timeout;
    int dhcp_option82;
    char *ad_domain;
    double ad_timeout;
    char *engine_version;
    char *notes;
} profile;

typedef struct {
    char *profile_name;
    char *config_path;
    char *backup_path;      /* empty when no backup was written */
    char **applied;         /* update keys, in order */
    int applied_count;
} profile_import_result;

void profile_init(profile *p);
void profile_free(profile *p);

/* Parse decodes a profile document. */
int profile_parse(const char *data, size_t len, const char *fallback_name,
                  profile *out, char *err, size_t errcap);
int profile_load(const char *path, profile *out, char *err, size_t errcap);

/* List returns the sorted *.json files in a directory; the caller frees the
 * array and each path. Returns 0 files on an unreadable directory. */
char **profile_list(const char *directory, int *count);
void profile_list_free(char **paths, int count);

/* Import rewrites the config auth section and returns what it applied. */
int profile_import(const profile *p, const char *config_path,
                   const char *profile_path, profile_import_result *result,
                   char *err, size_t errcap);
void profile_import_result_free(profile_import_result *result);

/* Writes the MarshalIndent form used by `profile show`. */
void profile_write_json(const profile *p, sbuf *out);

#endif /* RUIJIE_PROFILE_H */
