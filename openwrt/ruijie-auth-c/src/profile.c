#include "profile.h"

#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

void profile_init(profile *p)
{
    memset(p, 0, sizeof *p);
    p->name = xstrdup("");
    p->school_code = xstrdup("");
    p->auth_mode = xstrdup("");
    p->service_name = xstrdup("");
    p->static_id = xstrdup("");
    p->self_service_url = xstrdup("");
    p->update_url = xstrdup("");
    p->portal_url = xstrdup("");
    p->sam_host = xstrdup("");
    p->dhcp_mode = xstrdup("");
    p->ad_domain = xstrdup("");
    p->engine_version = xstrdup("");
    p->notes = xstrdup("");
}

void profile_free(profile *p)
{
    free(p->name);
    free(p->school_code);
    free(p->auth_mode);
    free(p->service_name);
    free(p->static_id);
    free(p->self_service_url);
    free(p->update_url);
    free(p->portal_url);
    free(p->sam_host);
    free(p->dhcp_mode);
    free(p->ad_domain);
    free(p->engine_version);
    free(p->notes);
    memset(p, 0, sizeof *p);
}

/* goTypeName returns the Go type name for a JSON value, for error text. */
static const char *go_type_name(const jval *value)
{
    switch (value ? value->type : JSON_NULL) {
    case JSON_STRING:
        return "string";
    case JSON_NUMBER:
        return "number";
    case JSON_BOOL:
        return "bool";
    case JSON_ARRAY:
        return "array";
    case JSON_OBJECT:
        return "object";
    default:
        return "null";
    }
}

/* check_string mirrors unmarshalling into a Go string: null is a no-op,
 * any other non-string type is an error. */
static int check_string(const jval *root, const char *key,
                        const char *field_name, char *err, size_t errcap)
{
    jval *value = json_get(root, key);

    if (!value || value->type == JSON_NULL)
        return 1;
    if (value->type != JSON_STRING) {
        set_error(err, errcap,
                  "json: cannot unmarshal %s into Go struct field "
                  "Profile.%s of type string",
                  go_type_name(value), field_name);
        return 0;
    }
    return 1;
}

static void assign_string(const jval *root, const char *key, char **slot)
{
    jval *value = json_get(root, key);

    if (value && value->type == JSON_STRING) {
        free(*slot);
        *slot = xstrdup(value->string ? value->string : "");
    }
}

static int check_number(const jval *root, const char *key, const char *field_name,
                        char *err, size_t errcap)
{
    jval *value = json_get(root, key);

    if (!value || value->type == JSON_NULL)
        return 1;
    if (value->type != JSON_NUMBER) {
        set_error(err, errcap,
                  "json: cannot unmarshal %s into Go struct field "
                  "Profile.%s of type float64",
                  go_type_name(value), field_name);
        return 0;
    }
    return 1;
}

static int check_bool(const jval *root, const char *key, const char *field_name,
                      char *err, size_t errcap)
{
    jval *value = json_get(root, key);

    if (!value || value->type == JSON_NULL)
        return 1;
    if (value->type != JSON_BOOL) {
        set_error(err, errcap,
                  "json: cannot unmarshal %s into Go struct field "
                  "Profile.%s of type bool",
                  go_type_name(value), field_name);
        return 0;
    }
    return 1;
}

int profile_parse(const char *data, size_t len, const char *fallback_name,
                  profile *out, char *err, size_t errcap)
{
    char parse_err[256];
    jval *root;
    static const struct {
        const char *key;
        const char *field;
    } strings[] = {
        {"name", "name"},
        {"school_code", "school_code"},
        {"auth_mode", "auth_mode"},
        {"service_name", "service_name"},
        {"static_id", "static_id"},
        {"self_service_url", "self_service_url"},
        {"update_url", "update_url"},
        {"portal_url", "portal_url"},
        {"sam_host", "sam_host"},
        {"dhcp_mode", "dhcp_mode"},
        {"ad_domain", "ad_domain"},
        {"engine_version", "engine_version"},
        {"notes", "notes"},
    };
    size_t i;

    profile_init(out);
    root = json_parse(data, len, parse_err, sizeof parse_err);
    if (!root) {
        profile_free(out);
        set_error(err, errcap, "档案 JSON 解析失败: %s", parse_err);
        return -1;
    }
    if (root->type != JSON_OBJECT) {
        const char *type_name = go_type_name(root);

        set_error(err, errcap,
                  "档案 JSON 解析失败: json: cannot unmarshal %s into Go "
                  "value of type profile.Profile",
                  type_name);
        json_free(root);
        profile_free(out);
        return -1;
    }
    for (i = 0; i < sizeof strings / sizeof strings[0]; i++) {
        if (check_string(root, strings[i].key, strings[i].field, err,
                         errcap) == 0) {
            json_free(root);
            profile_free(out);
            return -1;
        }
    }
    if (!check_number(root, "sam_port", "sam_port", err, errcap) ||
        !check_number(root, "dhcp_timeout", "dhcp_timeout", err, errcap) ||
        !check_number(root, "ad_timeout", "ad_timeout", err, errcap) ||
        !check_bool(root, "dhcp_option82", "dhcp_option82", err, errcap)) {
        json_free(root);
        profile_free(out);
        return -1;
    }

    for (i = 0; i < sizeof strings / sizeof strings[0]; i++) {
        if (str_eq(strings[i].key, "name"))
            assign_string(root, "name", &out->name);
        else if (str_eq(strings[i].key, "school_code"))
            assign_string(root, "school_code", &out->school_code);
        else if (str_eq(strings[i].key, "auth_mode"))
            assign_string(root, "auth_mode", &out->auth_mode);
        else if (str_eq(strings[i].key, "service_name"))
            assign_string(root, "service_name", &out->service_name);
        else if (str_eq(strings[i].key, "static_id"))
            assign_string(root, "static_id", &out->static_id);
        else if (str_eq(strings[i].key, "self_service_url"))
            assign_string(root, "self_service_url", &out->self_service_url);
        else if (str_eq(strings[i].key, "update_url"))
            assign_string(root, "update_url", &out->update_url);
        else if (str_eq(strings[i].key, "portal_url"))
            assign_string(root, "portal_url", &out->portal_url);
        else if (str_eq(strings[i].key, "sam_host"))
            assign_string(root, "sam_host", &out->sam_host);
        else if (str_eq(strings[i].key, "dhcp_mode"))
            assign_string(root, "dhcp_mode", &out->dhcp_mode);
        else if (str_eq(strings[i].key, "ad_domain"))
            assign_string(root, "ad_domain", &out->ad_domain);
        else if (str_eq(strings[i].key, "engine_version"))
            assign_string(root, "engine_version", &out->engine_version);
        else if (str_eq(strings[i].key, "notes"))
            assign_string(root, "notes", &out->notes);
    }
    {
        jval *value = json_get(root, "sam_port");

        if (value && value->type == JSON_NUMBER)
            out->sam_port = (int)value->number;
        value = json_get(root, "dhcp_timeout");
        if (value && value->type == JSON_NUMBER)
            out->dhcp_timeout = value->number;
        value = json_get(root, "ad_timeout");
        if (value && value->type == JSON_NUMBER)
            out->ad_timeout = value->number;
        value = json_get(root, "dhcp_option82");
        if (value && value->type == JSON_BOOL)
            out->dhcp_option82 = value->boolean;
    }
    json_free(root);

    {
        char *trimmed = str_trim_dup(out->name);

        if (trimmed[0] == '\0') {
            free(out->name);
            out->name = xstrdup(fallback_name ? fallback_name : "");
        }
        free(trimmed);
    }
    return 0;
}

int profile_load(const char *path, profile *out, char *err, size_t errcap)
{
    uint8_t *data;
    size_t len;
    const char *base = strrchr(path, '/');
    const char *dot;
    char *fallback;
    int rc;

    if (read_file(path, &data, &len) != 0) {
        set_error(err, errcap, "open %s: %s", path, go_errno_text(errno));
        return -1;
    }
    base = base ? base + 1 : path;
    dot = strrchr(base, '.');
    fallback = dot && dot != base ? xstrndup(base, (size_t)(dot - base))
                                  : xstrdup(base);
    rc = profile_parse((const char *)data, len, fallback, out, err, errcap);
    free(fallback);
    free(data);
    return rc;
}

static int compare_strings(const void *a, const void *b)
{
    return strcmp(*(char *const *)a, *(char *const *)b);
}

char **profile_list(const char *directory, int *count)
{
    DIR *dir;
    struct dirent *entry;
    char **paths = NULL;

    *count = 0;
    dir = opendir(directory);
    if (!dir)
        return NULL;
    while ((entry = readdir(dir)) != NULL) {
        sbuf path;
        int is_dir;

        if (entry->d_name[0] == '.' &&
            (entry->d_name[1] == '\0' ||
             (entry->d_name[1] == '.' && entry->d_name[2] == '\0')))
            continue;
        if (!str_has_suffix_ci(entry->d_name, ".json"))
            continue;
        sbuf_init(&path);
        sbuf_addf(&path, "%s/%s", directory, entry->d_name);
        is_dir = 0;
        {
            struct stat st;

            if (stat(path.data, &st) == 0 && S_ISDIR(st.st_mode))
                is_dir = 1;
        }
        if (is_dir) {
            sbuf_free(&path);
            continue;
        }
        paths = xrealloc(paths, (size_t)(*count + 1) * sizeof *paths);
        paths[*count] = path.data;
        (*count)++;
    }
    closedir(dir);
    if (*count > 1)
        qsort(paths, (size_t)*count, sizeof *paths, compare_strings);
    return paths;
}

void profile_list_free(char **paths, int count)
{
    int i;

    for (i = 0; i < count; i++)
        free(paths[i]);
    free(paths);
}

/* ---- import -------------------------------------------------------- */

typedef struct {
    char **lines;
    int count;
    int cap;
} line_list;

static void lines_push(line_list *list, char *line)
{
    if (list->count == list->cap) {
        list->cap = list->cap ? list->cap * 2 : 32;
        list->lines = xrealloc(list->lines,
                               (size_t)list->cap * sizeof *list->lines);
    }
    list->lines[list->count++] = line;
}

static void lines_insert(line_list *list, int index, char *line)
{
    int i;

    lines_push(list, NULL);
    for (i = list->count - 1; i > index; i--)
        list->lines[i] = list->lines[i - 1];
    list->lines[index] = line;
}

static void lines_free(line_list *list)
{
    int i;

    for (i = 0; i < list->count; i++)
        free(list->lines[i]);
    free(list->lines);
}

/* strings.Fields(line) with only the first two fields needed. */
static int line_fields(const char *line, char first[64], char second[64])
{
    const char *p = line;
    int field = 0;

    first[0] = '\0';
    second[0] = '\0';
    while (*p) {
        const char *start;
        size_t len;

        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' ||
               *p == '\v' || *p == '\f')
            p++;
        if (!*p)
            break;
        start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' &&
               *p != '\v' && *p != '\f')
            p++;
        len = (size_t)(p - start);
        if (field == 0) {
            if (len >= 64)
                len = 63;
            memcpy(first, start, len);
            first[len] = '\0';
        } else if (field == 1) {
            if (len >= 64)
                len = 63;
            memcpy(second, start, len);
            second[len] = '\0';
            return 2;
        }
        field++;
    }
    return field;
}

static char *quote_uci(const char *value)
{
    sbuf out;

    sbuf_init(&out);
    sbuf_addc(&out, '\'');
    {
        const char *p = value ? value : "";

        while (*p) {
            if (*p == '\'')
                sbuf_add(&out, "'\\''");
            else
                sbuf_addc(&out, *p);
            p++;
        }
    }
    sbuf_addc(&out, '\'');
    return out.data;
}

static char *trim_float(double value)
{
    char text[64];
    char *end;

    snprintf(text, sizeof text, "%.2f", value);
    end = text + strlen(text);
    while (end > text && end[-1] == '0')
        *--end = '\0';
    if (end > text && end[-1] == '.')
        *--end = '\0';
    return xstrdup(text);
}

typedef struct {
    char *key;
    char *value;
} update;

static void updates_push(update **list, int *count, const char *key,
                         const char *value)
{
    *list = xrealloc(*list, (size_t)(*count + 1) * sizeof **list);
    (*list)[*count].key = xstrdup(key);
    (*list)[*count].value = xstrdup(value ? value : "");
    (*count)++;
}

static void updates_free(update *list, int count)
{
    int i;

    for (i = 0; i < count; i++) {
        free(list[i].key);
        free(list[i].value);
    }
    free(list);
}

static char *default_auth_mode(const char *value)
{
    char *trimmed = str_trim_dup(value);

    if (trimmed[0] == '\0') {
        free(trimmed);
        return xstrdup("EAPMD5");
    }
    return trimmed;
}

static update *ordered_updates(const profile *p, const char *profile_path,
                               int *count)
{
    update *list = NULL;
    char *auth_mode;

    *count = 0;
    updates_push(&list, count, "profile_name", p->name);
    auth_mode = default_auth_mode(p->auth_mode);
    updates_push(&list, count, "auth_mode", auth_mode);
    free(auth_mode);
    {
        char *trimmed_path = str_trim_dup(profile_path);

        if (trimmed_path[0] != '\0')
            updates_push(&list, count, "profile_path", trimmed_path);
        free(trimmed_path);
    }
    {
        const char *keys[7];
        const char *values[7];
        size_t i;

        keys[0] = "school_code";
        values[0] = p->school_code;
        keys[1] = "service_name";
        values[1] = p->service_name;
        keys[2] = "static_id";
        values[2] = p->static_id;
        keys[3] = "self_service_url";
        values[3] = p->self_service_url;
        keys[4] = "update_url";
        values[4] = p->update_url;
        keys[5] = "portal_url";
        values[5] = p->portal_url;
        keys[6] = "sam_host";
        values[6] = p->sam_host;
        for (i = 0; i < 7; i++) {
            char *trimmed = str_trim_dup(values[i]);

            if (trimmed[0] != '\0')
                updates_push(&list, count, keys[i], trimmed);
            free(trimmed);
        }
    }
    if (p->sam_port > 0) {
        char text[32];

        snprintf(text, sizeof text, "%d", p->sam_port);
        updates_push(&list, count, "sam_port", text);
    }
    {
        char *mode = str_trim_dup(p->dhcp_mode);
        char *lower = str_lower_dup(mode);

        if (str_eq(lower, "before") || str_eq(lower, "after") ||
            str_eq(lower, "none"))
            updates_push(&list, count, "dhcp_mode", lower);
        free(lower);
        free(mode);
    }
    if (p->dhcp_timeout > 0) {
        char *text = trim_float(p->dhcp_timeout);

        updates_push(&list, count, "dhcp_timeout", text);
        free(text);
    }
    updates_push(&list, count, "dhcp_option82", p->dhcp_option82 ? "1" : "0");
    {
        char *trimmed = str_trim_dup(p->ad_domain);

        if (trimmed[0] != '\0')
            updates_push(&list, count, "ad_domain", trimmed);
        free(trimmed);
    }
    if (p->ad_timeout > 0) {
        char *text = trim_float(p->ad_timeout);

        updates_push(&list, count, "ad_timeout", text);
        free(text);
    }
    {
        char *trimmed = str_trim_dup(p->engine_version);

        if (trimmed[0] != '\0')
            updates_push(&list, count, "engine_version", trimmed);
        free(trimmed);
    }
    return list;
}

/* setAuthOptions rewrites option lines inside the first `config auth`
 * section, preserving comments, accounts and unknown options. */
static char *set_auth_options(const char *content, const update *updates,
                              int update_count)
{
    line_list list;
    int start = -1;
    int end;
    int i;
    sbuf out;

    memset(&list, 0, sizeof list);
    {
        const char *p = content;

        while (1) {
            const char *nl = strchr(p, '\n');

            if (nl) {
                lines_push(&list, xstrndup(p, (size_t)(nl - p)));
                p = nl + 1;
            } else {
                lines_push(&list, xstrdup(p));
                break;
            }
        }
    }
    end = list.count;
    for (i = 0; i < list.count; i++) {
        char first[64], second[64];

        if (line_fields(list.lines[i], first, second) >= 2 &&
            str_eq(first, "config") && str_eq(second, "auth")) {
            int j;

            start = i;
            for (j = i + 1; j < list.count; j++) {
                char next_first[64], next_second[64];

                if (line_fields(list.lines[j], next_first, next_second) >= 2 &&
                    str_eq(next_first, "config")) {
                    end = j;
                    break;
                }
            }
            break;
        }
    }
    if (start < 0) {
        if (list.count > 0) {
            char *last = str_trim_dup(list.lines[list.count - 1]);

            if (last[0] != '\0')
                lines_push(&list, xstrdup(""));
            free(last);
        }
        lines_push(&list, xstrdup("config auth 'main'"));
        start = list.count - 1;
        end = list.count;
    }

    for (i = 0; i < update_count; i++) {
        int replaced = 0;
        int j;

        for (j = start + 1; j < end; j++) {
            char first[64], second[64];
            sbuf line;

            if (line_fields(list.lines[j], first, second) < 2)
                continue;
            if (!str_eq(first, "option") && !str_eq(first, "list"))
                continue;
            if (!str_eq(second, updates[i].key))
                continue;
            sbuf_init(&line);
            sbuf_addf(&line, "\toption %s ", updates[i].key);
            {
                char *quoted = quote_uci(updates[i].value);

                sbuf_add(&line, quoted);
                free(quoted);
            }
            free(list.lines[j]);
            list.lines[j] = line.data;
            replaced = 1;
            break;
        }
        if (replaced)
            continue;
        {
            sbuf line;

            sbuf_init(&line);
            sbuf_addf(&line, "\toption %s ", updates[i].key);
            {
                char *quoted = quote_uci(updates[i].value);

                sbuf_add(&line, quoted);
                free(quoted);
            }
            lines_insert(&list, start + 1, line.data);
            start++;
            end++;
        }
    }

    sbuf_init(&out);
    for (i = 0; i < list.count; i++) {
        if (i)
            sbuf_addc(&out, '\n');
        sbuf_add(&out, list.lines[i]);
    }
    lines_free(&list);
    return out.data;
}

int profile_import(const profile *p, const char *config_path,
                   const char *profile_path, profile_import_result *result,
                   char *err, size_t errcap)
{
    uint8_t *existing = NULL;
    size_t existing_len = 0;
    int read_ok = 0;
    update *updates;
    int update_count;
    char *content;
    char *updated;

    memset(result, 0, sizeof *result);
    result->profile_name = xstrdup(p->name);
    result->config_path = xstrdup(config_path ? config_path : "");
    result->backup_path = xstrdup("");
    if (!config_path || !*config_path) {
        set_error(err, errcap, "配置路径为空");
        return -1;
    }
    if (read_file(config_path, &existing, &existing_len) == 0) {
        read_ok = 1;
    } else if (errno != ENOENT) {
        set_error(err, errcap, "open %s: %s", config_path, go_errno_text(errno));
        return -1;
    }
    if (read_ok) {
        char stamp[32];
        time_t now = time(NULL);
        struct tm tm;
        sbuf backup;

        localtime_r(&now, &tm);
        strftime(stamp, sizeof stamp, "%Y%m%d%H%M%S", &tm);
        sbuf_init(&backup);
        sbuf_addf(&backup, "%s.bak-%s", config_path, stamp);
        if (write_file_atomic(backup.data, existing, existing_len, 0600,
                              0755) == 0) {
            free(result->backup_path);
            result->backup_path = xstrdup(backup.data);
        }
        sbuf_free(&backup);
    }

    updates = ordered_updates(p, profile_path, &update_count);
    {
        char *trimmed;

        if (read_ok) {
            content = xmalloc(existing_len + 1);
            memcpy(content, existing, existing_len);
            content[existing_len] = '\0';
        } else {
            content = xstrdup("");
        }
        trimmed = str_trim_dup(content);
        if (trimmed[0] == '\0') {
            free(content);
            content = xstrdup("config auth 'main'\n");
        }
        free(trimmed);
    }
    updated = set_auth_options(content, updates, update_count);
    free(content);

    if (write_file_atomic(config_path, updated, strlen(updated), 0600, 0755) !=
        0) {
        set_error(err, errcap, "open %s: %s", config_path, go_errno_text(errno));
        free(updated);
        updates_free(updates, update_count);
        free(existing);
        return -1;
    }
    free(updated);
    result->applied = xmalloc((size_t)(update_count ? update_count : 1) *
                              sizeof *result->applied);
    {
        int i;

        for (i = 0; i < update_count; i++)
            result->applied[i] = xstrdup(updates[i].key);
        result->applied_count = update_count;
    }
    updates_free(updates, update_count);
    free(existing);
    return 0;
}

void profile_import_result_free(profile_import_result *result)
{
    int i;

    free(result->profile_name);
    free(result->config_path);
    free(result->backup_path);
    for (i = 0; i < result->applied_count; i++)
        free(result->applied[i]);
    free(result->applied);
    memset(result, 0, sizeof *result);
}

void profile_write_json(const profile *p, sbuf *out)
{
    jw w;

    jw_init(&w, out);
    jw_begin_object(&w);
    jw_key(&w, "name");
    jw_string(&w, p->name);
    jw_key(&w, "school_code");
    jw_string(&w, p->school_code);
    jw_key(&w, "auth_mode");
    jw_string(&w, p->auth_mode);
    jw_key(&w, "service_name");
    jw_string(&w, p->service_name);
    jw_key(&w, "static_id");
    jw_string(&w, p->static_id);
    jw_key(&w, "self_service_url");
    jw_string(&w, p->self_service_url);
    jw_key(&w, "update_url");
    jw_string(&w, p->update_url);
    jw_key(&w, "portal_url");
    jw_string(&w, p->portal_url);
    jw_key(&w, "sam_host");
    jw_string(&w, p->sam_host);
    jw_key(&w, "sam_port");
    jw_int(&w, p->sam_port);
    jw_key(&w, "dhcp_mode");
    jw_string(&w, p->dhcp_mode);
    jw_key(&w, "dhcp_timeout");
    jw_number(&w, p->dhcp_timeout);
    jw_key(&w, "dhcp_option82");
    jw_bool(&w, p->dhcp_option82);
    jw_key(&w, "ad_domain");
    jw_string(&w, p->ad_domain);
    jw_key(&w, "ad_timeout");
    jw_number(&w, p->ad_timeout);
    jw_key(&w, "engine_version");
    jw_string(&w, p->engine_version);
    jw_key(&w, "notes");
    jw_string(&w, p->notes);
    jw_end_object(&w);
}
