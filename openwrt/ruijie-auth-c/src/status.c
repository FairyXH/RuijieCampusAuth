#include "status.h"

#include "json.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void status_snapshot_init(status_snapshot *snapshot)
{
    memset(snapshot, 0, sizeof *snapshot);
    snapshot->time = xstrdup("");
    snapshot->state = xstrdup("");
    snapshot->message = xstrdup("");
    snapshot->account = xstrdup("");
    snapshot->interface = xstrdup("");
    snapshot->server = xstrdup("");
    snapshot->auth_mode = xstrdup("");
    snapshot->profile = xstrdup("");
}

static void free_strings(char ***items, int *count)
{
    int i;

    for (i = 0; i < *count; i++)
        free((*items)[i]);
    free(*items);
    *items = NULL;
    *count = 0;
}

void status_snapshot_free(status_snapshot *snapshot)
{
    int i;

    free(snapshot->time);
    free(snapshot->state);
    free(snapshot->message);
    free(snapshot->account);
    free(snapshot->interface);
    free(snapshot->server);
    free(snapshot->auth_mode);
    free(snapshot->profile);
    free_strings(&snapshot->devices, &snapshot->device_count);
    free_strings(&snapshot->messages, &snapshot->message_count);
    for (i = 0; i < snapshot->property_count; i++) {
        free(snapshot->properties[i].name);
        free(snapshot->properties[i].value);
        free(snapshot->properties[i].hex);
    }
    free(snapshot->properties);
    memset(snapshot, 0, sizeof *snapshot);
}

void status_write_json(const status_snapshot *snapshot, sbuf *out)
{
    jw w;
    int i;

    jw_init(&w, out);
    jw_begin_object(&w);
    jw_key(&w, "time");
    jw_string(&w, snapshot->time);
    jw_key(&w, "state");
    jw_string(&w, snapshot->state);
    jw_key(&w, "message");
    jw_string(&w, snapshot->message);
    jw_key(&w, "account");
    jw_string(&w, snapshot->account);
    jw_key(&w, "interface");
    jw_string(&w, snapshot->interface);
    if (snapshot->device_count > 0) {
        jw_key(&w, "devices");
        jw_begin_array(&w);
        for (i = 0; i < snapshot->device_count; i++) {
            jw_elem(&w);
            jw_string(&w, snapshot->devices[i]);
        }
        jw_end_array(&w);
    }
    jw_key(&w, "server");
    jw_string(&w, snapshot->server);
    if (snapshot->auth_mode && snapshot->auth_mode[0]) {
        jw_key(&w, "auth_mode");
        jw_string(&w, snapshot->auth_mode);
    }
    if (snapshot->profile && snapshot->profile[0]) {
        jw_key(&w, "profile");
        jw_string(&w, snapshot->profile);
    }
    if (snapshot->reauth_interval != 0) {
        jw_key(&w, "reauth_interval");
        jw_int(&w, snapshot->reauth_interval);
    }
    if (snapshot->message_count > 0) {
        jw_key(&w, "server_messages");
        jw_begin_array(&w);
        for (i = 0; i < snapshot->message_count; i++) {
            jw_elem(&w);
            jw_string(&w, snapshot->messages[i]);
        }
        jw_end_array(&w);
    }
    if (snapshot->property_count > 0) {
        jw_key(&w, "properties");
        jw_begin_array(&w);
        for (i = 0; i < snapshot->property_count; i++) {
            const status_property *property = &snapshot->properties[i];

            jw_elem(&w);
            jw_begin_object(&w);
            jw_key(&w, "name");
            jw_string(&w, property->name);
            jw_key(&w, "type");
            jw_int(&w, property->type);
            jw_key(&w, "value");
            jw_string(&w, property->value);
            jw_key(&w, "hex");
            jw_string(&w, property->hex);
            jw_end_object(&w);
        }
        jw_end_array(&w);
    }
    jw_end_object(&w);
}

int status_write(const char *path, status_snapshot *snapshot)
{
    sbuf out;

    if (!snapshot->time || !snapshot->time[0]) {
        char stamp[64];

        format_rfc3339(now_wall(), stamp, sizeof stamp);
        free(snapshot->time);
        snapshot->time = xstrdup(stamp);
    }
    sbuf_init(&out);
    status_write_json(snapshot, &out);
    if (write_file_atomic(path, out.data, out.len, 0600, 0755) != 0) {
        sbuf_free(&out);
        return -1;
    }
    sbuf_free(&out);
    return 0;
}

static char *dup_json_string(const jval *object, const char *key)
{
    char *value;

    if (json_get_string(object, key, &value))
        return xstrdup(value);
    return xstrdup("");
}

static char **json_string_array(const jval *object, const char *key, int *count)
{
    jval *array = json_get(object, key);
    char **items = NULL;
    size_t i;

    *count = 0;
    if (!array || array->type != JSON_ARRAY)
        return NULL;
    for (i = 0; i < array->count; i++) {
        const char *text = json_string_value(array->items[i]);

        items = xrealloc(items, (size_t)(*count + 1) * sizeof *items);
        items[*count] = xstrdup(text ? text : "");
        (*count)++;
    }
    return items;
}

int status_read(const char *path, status_snapshot *snapshot)
{
    uint8_t *data;
    size_t len;
    char err[256];
    jval *root;
    jval *properties;

    status_snapshot_init(snapshot);
    if (read_file(path, &data, &len) != 0) {
        status_snapshot_free(snapshot);
        return -1;
    }
    root = json_parse((const char *)data, len, err, sizeof err);
    free(data);
    if (!root) {
        status_snapshot_free(snapshot);
        return -1;
    }
    if (root->type != JSON_OBJECT) {
        json_free(root);
        status_snapshot_free(snapshot);
        return -1;
    }
    free(snapshot->time);
    snapshot->time = dup_json_string(root, "time");
    free(snapshot->state);
    snapshot->state = dup_json_string(root, "state");
    free(snapshot->message);
    snapshot->message = dup_json_string(root, "message");
    free(snapshot->account);
    snapshot->account = dup_json_string(root, "account");
    free(snapshot->interface);
    snapshot->interface = dup_json_string(root, "interface");
    free(snapshot->server);
    snapshot->server = dup_json_string(root, "server");
    free(snapshot->auth_mode);
    snapshot->auth_mode = dup_json_string(root, "auth_mode");
    free(snapshot->profile);
    snapshot->profile = dup_json_string(root, "profile");
    snapshot->devices =
        json_string_array(root, "devices", &snapshot->device_count);
    snapshot->messages =
        json_string_array(root, "server_messages", &snapshot->message_count);
    {
        double number;

        if (json_get_number(root, "reauth_interval", &number))
            snapshot->reauth_interval = (int)number;
    }
    properties = json_get(root, "properties");
    if (properties && properties->type == JSON_ARRAY) {
        size_t i;

        snapshot->properties = xcalloc(properties->count,
                                       sizeof *snapshot->properties);
        snapshot->property_count = (int)properties->count;
        for (i = 0; i < properties->count; i++) {
            jval *item = properties->items[i];
            status_property *property = &snapshot->properties[i];
            double type;

            property->name = dup_json_string(item, "name");
            property->type =
                json_get_number(item, "type", &type) ? (int)type : 0;
            property->value = dup_json_string(item, "value");
            property->hex = dup_json_string(item, "hex");
        }
    }
    json_free(root);
    return 0;
}

void status_read_or_default(const char *path, status_snapshot *snapshot)
{
    if (status_read(path, snapshot) == 0)
        return;
    status_snapshot_init(snapshot);
    {
        char stamp[64];

        format_rfc3339(now_wall(), stamp, sizeof stamp);
        free(snapshot->time);
        snapshot->time = xstrdup(stamp);
    }
    free(snapshot->state);
    snapshot->state = xstrdup("stopped");
    free(snapshot->message);
    snapshot->message = xstrdup("服务未运行");
}
