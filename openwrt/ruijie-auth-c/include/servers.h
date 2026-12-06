/*
 * Learned authenticators and the discovery cache: a direct port of
 * internal/servers (Go).
 */
#ifndef RUIJIE_SERVERS_H
#define RUIJIE_SERVERS_H

#include "util.h"

#define SERVERS_FILE "servers.json"
#define DISCOVERY_FILE "discovery.json"

typedef struct {
    char *mac;
    char *name;
    char *note;
    char *interface;
    char *description;
    char *first_seen;
    char *last_seen;
    char *last_success;
    int success_count;
    int locked;
} server_record;

typedef struct {
    int version;
    server_record *servers;
    int count;
} server_store;

typedef struct {
    int version;
    char *interface;
    char *description;
    char *mac;
    char *server_mac;
    char *updated_at;
} server_discovery;

void server_store_init(server_store *store);
void server_store_free(server_store *store);
/* Load reads servers.json; a missing file returns an empty store. */
int server_store_load(const char *path, server_store *store, char *err,
                      size_t errcap);
int server_store_save(const char *path, server_store *store);
server_record *server_store_upsert(server_store *store, const char *mac,
                                   const char *iface, const char *description,
                                   int success);
int server_store_lock(server_store *store, const char *mac);
void server_store_unlock(server_store *store);
char *server_store_locked_mac(const server_store *store);
int server_store_remove(server_store *store, const char *mac);
int server_store_rename(server_store *store, const char *mac,
                        const char *name);
void server_store_write_json(const server_store *store, sbuf *out);

void server_discovery_init(server_discovery *discovery);
void server_discovery_free(server_discovery *discovery);
/* LoadDiscovery returns 0 with *required == 0 when the file is missing. */
int server_discovery_load(const char *path, server_discovery *discovery,
                          int *present, char *err, size_t errcap);
int server_discovery_save(const char *path, server_discovery *discovery);
int server_discovery_clear(const char *path);
void server_discovery_write_json(const server_discovery *discovery,
                                 sbuf *out);

#endif /* RUIJIE_SERVERS_H */
