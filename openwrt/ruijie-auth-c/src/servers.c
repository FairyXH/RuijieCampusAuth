#include "servers.h"

#include "json.h"
#include "proto.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void server_store_init(server_store *store)
{
    memset(store, 0, sizeof *store);
    store->version = 1;
}

void server_store_free(server_store *store)
{
    int i;

    for (i = 0; i < store->count; i++) {
        server_record *record = &store->servers[i];

        free(record->mac);
        free(record->name);
        free(record->note);
        free(record->interface);
        free(record->description);
        free(record->first_seen);
        free(record->last_seen);
        free(record->last_success);
    }
    free(store->servers);
    memset(store, 0, sizeof *store);
}

static char *now_rfc3339(void)
{
    char stamp[64];

    format_rfc3339(now_wall(), stamp, sizeof stamp);
    return xstrdup(stamp);
}

static server_record *append_record(server_store *store, const char *mac)
{
    server_record *record;

    store->servers = xrealloc(store->servers,
                              (size_t)(store->count + 1) * sizeof *store->servers);
    record = &store->servers[store->count];
    memset(record, 0, sizeof *record);
    record->mac = xstrdup(mac);
    record->name = xstrdup("");
    record->note = xstrdup("");
    record->interface = xstrdup("");
    record->description = xstrdup("");
    record->first_seen = xstrdup("");
    record->last_seen = xstrdup("");
    record->last_success = xstrdup("");
    store->count++;
    return record;
}

static void set_field(char **slot, const char *value)
{
    if (!value || !*value)
        return;
    free(*slot);
    *slot = xstrdup(value);
}

void server_store_write_json(const server_store *store, sbuf *out)
{
    jw w;
    int i;

    jw_init(&w, out);
    jw_begin_object(&w);
    jw_key(&w, "version");
    jw_int(&w, 1);
    jw_key(&w, "servers");
    if (!store->servers) {
        jw_null(&w);
    } else {
        jw_begin_array(&w);
        for (i = 0; i < store->count; i++) {
            const server_record *record = &store->servers[i];

            jw_elem(&w);
            jw_begin_object(&w);
            jw_key(&w, "mac");
            jw_string(&w, record->mac);
            jw_key(&w, "name");
            jw_string(&w, record->name);
            jw_key(&w, "note");
            jw_string(&w, record->note);
            jw_key(&w, "interface");
            jw_string(&w, record->interface);
            jw_key(&w, "description");
            jw_string(&w, record->description);
            jw_key(&w, "first_seen");
            jw_string(&w, record->first_seen);
            jw_key(&w, "last_seen");
            jw_string(&w, record->last_seen);
            jw_key(&w, "last_success");
            jw_string(&w, record->last_success);
            jw_key(&w, "success_count");
            jw_int(&w, record->success_count);
            jw_key(&w, "locked");
            jw_bool(&w, record->locked);
            jw_end_object(&w);
        }
        jw_end_array(&w);
    }
    jw_end_object(&w);
}

static int write_json_file(const char *path, const sbuf *out, unsigned dir_mode)
{
    return write_file_atomic(path, out->data, out->len, 0600, dir_mode);
}

int server_store_load(const char *path, server_store *store, char *err,
                      size_t errcap)
{
    uint8_t *data;
    size_t len;
    char parse_err[256];
    jval *root;
    jval *servers;

    server_store_init(store);
    if (read_file(path, &data, &len) != 0) {
        if (errno == ENOENT)
            return 0;
        set_error(err, errcap, "open %s: %s", path, go_errno_text(errno));
        return -1;
    }
    root = json_parse((const char *)data, len, parse_err, sizeof parse_err);
    free(data);
    if (!root) {
        set_error(err, errcap, "%s", parse_err);
        return -1;
    }
    if (root->type != JSON_OBJECT) {
        json_free(root);
        set_error(err, errcap,
                  "json: cannot unmarshal value into Go value of type "
                  "servers.Store");
        return -1;
    }
    servers = json_get(root, "servers");
    if (servers && servers->type == JSON_ARRAY) {
        size_t i;

        store->count = 0;
        for (i = 0; i < servers->count; i++) {
            jval *item = servers->items[i];
            server_record *record;
            char *text;
            double number;
            int flag;

            if (item->type != JSON_OBJECT)
                continue;
            record = append_record(store, "");
            free(record->mac);
            record->mac = xstrdup("");
            if (json_get_string(item, "mac", &text)) {
                free(record->mac);
                record->mac = xstrdup(text);
            }
            if (json_get_string(item, "name", &text))
                set_field(&record->name, text);
            if (json_get_string(item, "note", &text))
                set_field(&record->note, text);
            if (json_get_string(item, "interface", &text))
                set_field(&record->interface, text);
            if (json_get_string(item, "description", &text))
                set_field(&record->description, text);
            if (json_get_string(item, "first_seen", &text))
                set_field(&record->first_seen, text);
            if (json_get_string(item, "last_seen", &text))
                set_field(&record->last_seen, text);
            if (json_get_string(item, "last_success", &text))
                set_field(&record->last_success, text);
            if (json_get_number(item, "success_count", &number))
                record->success_count = (int)number;
            if (json_get_bool(item, "locked", &flag))
                record->locked = flag;
        }
    }
    json_free(root);
    store->version = 1;
    return 0;
}

int server_store_save(const char *path, server_store *store)
{
    sbuf out;
    int rc;

    store->version = 1;
    sbuf_init(&out);
    server_store_write_json(store, &out);
    rc = write_json_file(path, &out, 0700);
    sbuf_free(&out);
    return rc;
}

server_record *server_store_upsert(server_store *store, const char *mac,
                                   const char *iface, const char *description,
                                   int success)
{
    char normalized[18];
    char *now;
    server_record *record = NULL;
    int i;

    if (!normalize_mac(mac, normalized))
        return NULL;
    now = now_rfc3339();
    for (i = 0; i < store->count; i++) {
        if (str_eq(store->servers[i].mac, normalized)) {
            record = &store->servers[i];
            break;
        }
    }
    if (!record) {
        record = append_record(store, normalized);
    }
    free(record->last_seen);
    record->last_seen = xstrdup(now);
    set_field(&record->interface, iface);
    set_field(&record->description, description);
    if (success) {
        record->success_count++;
        free(record->last_success);
        record->last_success = xstrdup(now);
    }
    return record;
}

int server_store_lock(server_store *store, const char *mac)
{
    char normalized[18];
    int found = 0;
    int i;

    if (!normalize_mac(mac, normalized))
        return 0;
    for (i = 0; i < store->count; i++) {
        store->servers[i].locked = str_eq(store->servers[i].mac, normalized);
        if (store->servers[i].locked)
            found = 1;
    }
    return found;
}

void server_store_unlock(server_store *store)
{
    int i;

    for (i = 0; i < store->count; i++)
        store->servers[i].locked = 0;
}

char *server_store_locked_mac(const server_store *store)
{
    int i;

    for (i = 0; i < store->count; i++) {
        if (store->servers[i].locked)
            return store->servers[i].mac;
    }
    return NULL;
}

int server_store_remove(server_store *store, const char *mac)
{
    char normalized[18];
    int removed = 0;
    int kept = 0;
    int i;

    if (!normalize_mac(mac, normalized))
        return 0;
    for (i = 0; i < store->count; i++) {
        if (str_eq(store->servers[i].mac, normalized)) {
            server_record *record = &store->servers[i];

            free(record->mac);
            free(record->name);
            free(record->note);
            free(record->interface);
            free(record->description);
            free(record->first_seen);
            free(record->last_seen);
            free(record->last_success);
            removed = 1;
            continue;
        }
        if (kept != i)
            store->servers[kept] = store->servers[i];
        kept++;
    }
    store->count = kept;
    if (kept == 0 && store->servers) {
        /* Go keeps a non-nil empty slice after filtering. */
        free(store->servers);
        store->servers = xmalloc(1);
    }
    return removed;
}

int server_store_rename(server_store *store, const char *mac, const char *name)
{
    char normalized[18];
    int i;

    if (!normalize_mac(mac, normalized))
        return 0;
    for (i = 0; i < store->count; i++) {
        if (str_eq(store->servers[i].mac, normalized)) {
            free(store->servers[i].name);
            store->servers[i].name = xstrdup(name ? name : "");
            return 1;
        }
    }
    return 0;
}

/* ---- discovery ----------------------------------------------------- */

void server_discovery_init(server_discovery *discovery)
{
    memset(discovery, 0, sizeof *discovery);
    discovery->version = 1;
    discovery->interface = xstrdup("");
    discovery->description = xstrdup("");
    discovery->mac = xstrdup("");
    discovery->server_mac = xstrdup("");
    discovery->updated_at = xstrdup("");
}

void server_discovery_free(server_discovery *discovery)
{
    free(discovery->interface);
    free(discovery->description);
    free(discovery->mac);
    free(discovery->server_mac);
    free(discovery->updated_at);
    memset(discovery, 0, sizeof *discovery);
}

void server_discovery_write_json(const server_discovery *discovery, sbuf *out)
{
    jw w;

    jw_init(&w, out);
    jw_begin_object(&w);
    jw_key(&w, "version");
    jw_int(&w, 1);
    jw_key(&w, "interface");
    jw_string(&w, discovery->interface);
    jw_key(&w, "description");
    jw_string(&w, discovery->description);
    jw_key(&w, "mac");
    jw_string(&w, discovery->mac);
    jw_key(&w, "server_mac");
    jw_string(&w, discovery->server_mac);
    jw_key(&w, "updated_at");
    jw_string(&w, discovery->updated_at);
    jw_end_object(&w);
}

int server_discovery_load(const char *path, server_discovery *discovery,
                          int *present, char *err, size_t errcap)
{
    uint8_t *data;
    size_t len;
    char parse_err[256];
    jval *root;
    char *text;

    server_discovery_init(discovery);
    *present = 0;
    if (read_file(path, &data, &len) != 0) {
        if (errno == ENOENT)
            return 0;
        set_error(err, errcap, "open %s: %s", path, go_errno_text(errno));
        return -1;
    }
    root = json_parse((const char *)data, len, parse_err, sizeof parse_err);
    free(data);
    if (!root) {
        set_error(err, errcap, "%s", parse_err);
        return -1;
    }
    if (root->type != JSON_OBJECT) {
        json_free(root);
        set_error(err, errcap,
                  "json: cannot unmarshal value into Go value of type "
                  "servers.Discovery");
        return -1;
    }
    if (json_get_string(root, "interface", &text)) {
        free(discovery->interface);
        discovery->interface = xstrdup(text);
    }
    if (json_get_string(root, "description", &text)) {
        free(discovery->description);
        discovery->description = xstrdup(text);
    }
    if (json_get_string(root, "mac", &text)) {
        free(discovery->mac);
        discovery->mac = xstrdup(text);
    }
    if (json_get_string(root, "server_mac", &text)) {
        free(discovery->server_mac);
        discovery->server_mac = xstrdup(text);
    }
    if (json_get_string(root, "updated_at", &text)) {
        free(discovery->updated_at);
        discovery->updated_at = xstrdup(text);
    }
    json_free(root);
    *present = 1;
    return 0;
}

int server_discovery_save(const char *path, server_discovery *discovery)
{
    sbuf out;
    int rc;

    discovery->version = 1;
    sbuf_init(&out);
    server_discovery_write_json(discovery, &out);
    rc = write_json_file(path, &out, 0700);
    sbuf_free(&out);
    return rc;
}

int server_discovery_clear(const char *path)
{
    return remove_file_quiet(path);
}
