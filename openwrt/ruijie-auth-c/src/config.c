#include "config.h"

#include "util.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static void set_str(char **slot, const char *value)
{
    free(*slot);
    *slot = xstrdup(value ? value : "");
}

static void list_add(char ***list, int *count, const char *value)
{
    *list = xrealloc(*list, (size_t)(*count + 1) * sizeof **list);
    (*list)[*count] = xstrdup(value);
    (*count)++;
}

static void list_clear(char ***list, int *count)
{
    int i;

    for (i = 0; i < *count; i++)
        free((*list)[i]);
    free(*list);
    *list = NULL;
    *count = 0;
}

static void default_targets(config *cfg)
{
    list_clear(&cfg->connectivity_targets, &cfg->connectivity_target_count);
    list_add(&cfg->connectivity_targets, &cfg->connectivity_target_count,
             "223.5.5.5:53");
    list_add(&cfg->connectivity_targets, &cfg->connectivity_target_count,
             "119.29.29.29:53");
    list_add(&cfg->connectivity_targets, &cfg->connectivity_target_count,
             "180.76.76.76:53");
    list_add(&cfg->connectivity_targets, &cfg->connectivity_target_count,
             "114.114.114.114:53");
}

static void default_fallbacks(config *cfg)
{
    list_clear(&cfg->connectivity_fallbacks, &cfg->connectivity_fallback_count);
    list_add(&cfg->connectivity_fallbacks, &cfg->connectivity_fallback_count,
             "https://www.bing.com/");
    list_add(&cfg->connectivity_fallbacks, &cfg->connectivity_fallback_count,
             "https://www.qq.com/");
}

void config_init(config *cfg)
{
    memset(cfg, 0, sizeof *cfg);
    cfg->enabled = 1;
    list_add(&cfg->devices, &cfg->device_count, CONFIG_AUTO_DEVICE);
    cfg->auth_mode = xstrdup("EAPMD5");
    cfg->dhcp_mode = xstrdup("none");
    cfg->dhcp_timeout = 30;
    cfg->ad_timeout = 120;
    cfg->timeout = 20;
    cfg->retries = 4;
    cfg->repeats = 3;
    cfg->start_timeout = 3;
    cfg->response_delay = 0.04;
    cfg->reauth_interval = 0;
    cfg->proactive_reauth = 0;
    cfg->quiet_window = 1;
    cfg->quiet_start = 0;
    cfg->quiet_end = 360;
    cfg->check_interval = 2;
    cfg->retry_interval = 3;
    cfg->heartbeat = 0;
    cfg->heartbeat_interval = 30;
    cfg->pause_on_home = 1;
    cfg->connectivity_url = xstrdup("https://www.baidu.com/");
    default_targets(cfg);
    cfg->connectivity_domain = xstrdup("www.baidu.com");
    default_fallbacks(cfg);
    cfg->connectivity_timeout = 2;
    cfg->disguise = xstrdup("basic");
    cfg->log_level = xstrdup("info");
    cfg->autoguard = 1;
    cfg->preempt = 1;
    cfg->discovery_cache = 1;
    cfg->logoff_on_stop = 0;
    cfg->private_tail = 1;
    cfg->logoff_first = 1;
}

void config_free(config *cfg)
{
    int i;

    list_clear(&cfg->devices, &cfg->device_count);
    list_clear(&cfg->connectivity_targets, &cfg->connectivity_target_count);
    list_clear(&cfg->connectivity_fallbacks, &cfg->connectivity_fallback_count);
    free(cfg->auth_mode);
    free(cfg->profile_name);
    free(cfg->profile_path);
    free(cfg->school_code);
    free(cfg->service_name);
    free(cfg->static_id);
    free(cfg->self_service_url);
    free(cfg->update_url);
    free(cfg->portal_url);
    free(cfg->sam_host);
    free(cfg->dhcp_mode);
    free(cfg->ad_domain);
    free(cfg->engine_version);
    free(cfg->connectivity_url);
    free(cfg->connectivity_domain);
    free(cfg->disguise);
    free(cfg->log_level);
    for (i = 0; i < cfg->account_count; i++) {
        free(cfg->accounts[i].section);
        free(cfg->accounts[i].username);
        free(cfg->accounts[i].password);
        free(cfg->accounts[i].note);
    }
    free(cfg->accounts);
    memset(cfg, 0, sizeof *cfg);
}

static int bool_value(const char *value)
{
    char *trimmed = str_trim_dup(value);
    int result = 0;

    if (str_eq_ci(trimmed, "1") || str_eq_ci(trimmed, "true") ||
        str_eq_ci(trimmed, "yes") || str_eq_ci(trimmed, "on"))
        result = 1;
    free(trimmed);
    return result;
}

static double float_value(const char *value, double fallback)
{
    char *trimmed = str_trim_dup(value);
    double parsed;

    if (!parse_float64(trimmed, &parsed))
        parsed = fallback;
    free(trimmed);
    return parsed;
}

static int int_value(const char *value, int fallback)
{
    char *trimmed = str_trim_dup(value);
    long parsed;

    if (!parse_int(trimmed, &parsed))
        parsed = fallback;
    free(trimmed);
    return (int)parsed;
}

static void apply_auth_option(config *cfg, const char *key, const char *value)
{
    if (str_eq(key, "enabled")) {
        cfg->enabled = bool_value(value);
    } else if (str_eq(key, "device")) {
        /* `option device 'wan eth0'` splits on whitespace, like Go. */
        char *copy = xstrdup(value);
        char *save = NULL;
        char *token;

        for (token = strtok_r(copy, " \t\n\r\v\f", &save); token;
             token = strtok_r(NULL, " \t\n\r\v\f", &save)) {
            if (*token)
                list_add(&cfg->devices, &cfg->device_count, token);
        }
        free(copy);
    } else if (str_eq(key, "auth_mode")) {
        set_str(&cfg->auth_mode, value);
    } else if (str_eq(key, "profile_name")) {
        set_str(&cfg->profile_name, value);
    } else if (str_eq(key, "profile_path")) {
        set_str(&cfg->profile_path, value);
    } else if (str_eq(key, "school_code")) {
        set_str(&cfg->school_code, value);
    } else if (str_eq(key, "service_name")) {
        set_str(&cfg->service_name, value);
    } else if (str_eq(key, "static_id")) {
        set_str(&cfg->static_id, value);
    } else if (str_eq(key, "self_service_url")) {
        set_str(&cfg->self_service_url, value);
    } else if (str_eq(key, "update_url")) {
        set_str(&cfg->update_url, value);
    } else if (str_eq(key, "portal_url")) {
        set_str(&cfg->portal_url, value);
    } else if (str_eq(key, "sam_host")) {
        set_str(&cfg->sam_host, value);
    } else if (str_eq(key, "sam_port")) {
        cfg->sam_port = int_value(value, cfg->sam_port);
    } else if (str_eq(key, "dhcp_mode")) {
        set_str(&cfg->dhcp_mode, value);
    } else if (str_eq(key, "dhcp_timeout")) {
        cfg->dhcp_timeout = float_value(value, cfg->dhcp_timeout);
    } else if (str_eq(key, "dhcp_option82")) {
        cfg->dhcp_option82 = bool_value(value);
    } else if (str_eq(key, "ad_domain")) {
        set_str(&cfg->ad_domain, value);
    } else if (str_eq(key, "ad_timeout")) {
        cfg->ad_timeout = float_value(value, cfg->ad_timeout);
    } else if (str_eq(key, "engine_version")) {
        set_str(&cfg->engine_version, value);
    } else if (str_eq(key, "timeout")) {
        cfg->timeout = float_value(value, cfg->timeout);
    } else if (str_eq(key, "retries")) {
        cfg->retries = int_value(value, cfg->retries);
    } else if (str_eq(key, "repeats")) {
        cfg->repeats = int_value(value, cfg->repeats);
    } else if (str_eq(key, "start_timeout")) {
        cfg->start_timeout = float_value(value, cfg->start_timeout);
    } else if (str_eq(key, "response_delay")) {
        cfg->response_delay = float_value(value, cfg->response_delay);
    } else if (str_eq(key, "reauth_interval")) {
        cfg->reauth_interval = int_value(value, cfg->reauth_interval);
    } else if (str_eq(key, "proactive_reauth")) {
        cfg->proactive_reauth = bool_value(value);
    } else if (str_eq(key, "quiet_window")) {
        cfg->quiet_window = bool_value(value);
    } else if (str_eq(key, "quiet_start")) {
        cfg->quiet_start = int_value(value, cfg->quiet_start);
    } else if (str_eq(key, "quiet_end")) {
        cfg->quiet_end = int_value(value, cfg->quiet_end);
    } else if (str_eq(key, "check_interval")) {
        cfg->check_interval = float_value(value, cfg->check_interval);
    } else if (str_eq(key, "retry_interval")) {
        cfg->retry_interval = float_value(value, cfg->retry_interval);
    } else if (str_eq(key, "heartbeat")) {
        cfg->heartbeat = bool_value(value);
    } else if (str_eq(key, "heartbeat_interval")) {
        cfg->heartbeat_interval = float_value(value, cfg->heartbeat_interval);
    } else if (str_eq(key, "pause_on_home")) {
        cfg->pause_on_home = bool_value(value);
    } else if (str_eq(key, "connectivity_url")) {
        set_str(&cfg->connectivity_url, value);
    } else if (str_eq(key, "connectivity_domain")) {
        set_str(&cfg->connectivity_domain, value);
    } else if (str_eq(key, "connectivity_fallbacks")) {
        /* FieldsFunc(r == ',' || r == ' ' || r == '\t') */
        const char *p = value;

        while (*p) {
            const char *start;

            while (*p == ',' || *p == ' ' || *p == '\t')
                p++;
            start = p;
            while (*p && *p != ',' && *p != ' ' && *p != '\t')
                p++;
            if (p > start) {
                char *item = xstrndup(start, (size_t)(p - start));
                list_add(&cfg->connectivity_fallbacks,
                         &cfg->connectivity_fallback_count, item);
                free(item);
            }
        }
    } else if (str_eq(key, "connectivity_targets")) {
        const char *p = value;

        while (*p) {
            const char *start;

            while (*p == ',' || *p == ' ' || *p == '\t')
                p++;
            start = p;
            while (*p && *p != ',' && *p != ' ' && *p != '\t')
                p++;
            if (p > start) {
                char *item = xstrndup(start, (size_t)(p - start));
                list_add(&cfg->connectivity_targets,
                         &cfg->connectivity_target_count, item);
                free(item);
            }
        }
    } else if (str_eq(key, "connectivity_timeout")) {
        cfg->connectivity_timeout =
            float_value(value, cfg->connectivity_timeout);
    } else if (str_eq(key, "disguise")) {
        set_str(&cfg->disguise, value);
    } else if (str_eq(key, "log_level")) {
        set_str(&cfg->log_level, value);
    } else if (str_eq(key, "autoguard")) {
        cfg->autoguard = bool_value(value);
    } else if (str_eq(key, "preempt")) {
        cfg->preempt = bool_value(value);
    } else if (str_eq(key, "discovery_cache")) {
        cfg->discovery_cache = bool_value(value);
    } else if (str_eq(key, "logoff_on_stop")) {
        cfg->logoff_on_stop = bool_value(value);
    } else if (str_eq(key, "private_tail")) {
        cfg->private_tail = bool_value(value);
    } else if (str_eq(key, "logoff_first")) {
        cfg->logoff_first = bool_value(value);
    }
}

static void apply_account_option(config_account *account, const char *key,
                                 const char *value)
{
    if (str_eq(key, "username"))
        set_str(&account->username, value);
    else if (str_eq(key, "password"))
        set_str(&account->password, value);
    else if (str_eq(key, "note"))
        set_str(&account->note, value);
    else if (str_eq(key, "enabled"))
        account->enabled = bool_value(value);
    else if (str_eq(key, "active"))
        account->active = bool_value(value);
}

/* Go's unquote helper: trim, strip one matching quote pair, then unescape
 * the shell-style '\'' sequence. */
static char *unquote(const char *value)
{
    char *trimmed = str_trim_dup(value);
    size_t len = strlen(trimmed);
    char *result;

    if (len >= 2) {
        if ((trimmed[0] == '\'' && trimmed[len - 1] == '\'') ||
            (trimmed[0] == '"' && trimmed[len - 1] == '"')) {
            char *inner = xstrndup(trimmed + 1, len - 2);
            free(trimmed);
            trimmed = inner;
        }
    }
    result = str_replace_all(trimmed, "'\\''", "'");
    free(trimmed);
    return result;
}

/* strings.Fields: split on Unicode whitespace; for UCI text ASCII is
 * enough, but the Go version also splits on other Unicode spaces. */
static int split_fields(const char *line, char ***out)
{
    const uint8_t *p = (const uint8_t *)line;
    size_t len = strlen(line);
    int count = 0;

    *out = NULL;
    while (*p) {
        size_t width;
        uint32_t cp;
        const uint8_t *start;

        width = utf8_decode(p, len - (size_t)(p - (const uint8_t *)line), &cp);
        if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' ||
            cp == '\v' || cp == '\f') {
            p += width;
            continue;
        }
        start = p;
        while (*p) {
            width = utf8_decode(p, len - (size_t)(p - (const uint8_t *)line),
                                &cp);
            if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' ||
                cp == '\v' || cp == '\f')
                break;
            p += width;
        }
        *out = xrealloc(*out, (size_t)(count + 1) * sizeof **out);
        (*out)[count++] = xstrndup((const char *)start,
                                   (size_t)(p - start));
    }
    return count;
}

void config_parse(const char *data, config *cfg)
{
    const char *cursor = data ? data : "";
    config_account *current = NULL;
    int auth_section = 0;
    size_t data_len = strlen(cursor);
    (void)data_len;

    list_clear(&cfg->devices, &cfg->device_count);
    list_clear(&cfg->connectivity_targets, &cfg->connectivity_target_count);
    list_clear(&cfg->connectivity_fallbacks, &cfg->connectivity_fallback_count);

    while (*cursor) {
        const char *end = strchr(cursor, '\n');
        char *raw;
        char *line;
        char **fields;
        int count;

        if (end) {
            raw = xstrndup(cursor, (size_t)(end - cursor));
            cursor = end + 1;
        } else {
            raw = xstrdup(cursor);
            cursor += strlen(cursor);
        }
        line = str_trim_dup(raw);
        free(raw);
        if (line[0] == '\0' || line[0] == '#') {
            free(line);
            continue;
        }
        count = split_fields(line, &fields);
        if (count < 2) {
            int i;

            for (i = 0; i < count; i++)
                free(fields[i]);
            free(fields);
            free(line);
            continue;
        }
        if (str_eq(fields[0], "config")) {
            const char *type = fields[1];
            char *name;

            if (count > 2) {
                char *joined = str_join(fields + 2, count - 2, " ");
                name = unquote(joined);
                free(joined);
            } else {
                name = xstrdup("");
            }
            if (str_eq(type, "account")) {
                config_account account;

                memset(&account, 0, sizeof account);
                account.section = name;
                account.enabled = 1;
                account.username = xstrdup("");
                account.password = xstrdup("");
                account.note = xstrdup("");
                if (cfg->account_count == cfg->account_cap) {
                    cfg->account_cap = cfg->account_cap ? cfg->account_cap * 2 : 4;
                    cfg->accounts = xrealloc(
                        cfg->accounts,
                        (size_t)cfg->account_cap * sizeof *cfg->accounts);
                }
                cfg->accounts[cfg->account_count] = account;
                current = &cfg->accounts[cfg->account_count];
                cfg->account_count++;
                auth_section = 0;
            } else if (str_eq(type, "auth")) {
                free(name);
                current = NULL;
                auth_section = 1;
            } else {
                free(name);
                current = NULL;
                auth_section = 0;
            }
        } else if (str_eq(fields[0], "option") || str_eq(fields[0], "list")) {
            const char *key = fields[1];
            char *value;

            if (count > 2) {
                char *joined = str_join(fields + 2, count - 2, " ");
                value = unquote(joined);
                free(joined);
            } else {
                value = xstrdup("");
            }
            if (current) {
                apply_account_option(current, key, value);
            } else if (auth_section) {
                apply_auth_option(cfg, key, value);
            }
            free(value);
        }
        {
            int i;

            for (i = 0; i < count; i++)
                free(fields[i]);
        }
        free(fields);
        free(line);
    }

    if (cfg->device_count == 0)
        list_add(&cfg->devices, &cfg->device_count, CONFIG_AUTO_DEVICE);
    if (cfg->connectivity_target_count == 0)
        default_targets(cfg);
    if (cfg->connectivity_fallback_count == 0)
        default_fallbacks(cfg);
}

int config_load(const char *path, config *cfg, char *err, size_t errcap)
{
    uint8_t *data;
    size_t len;
    char *text;

    config_init(cfg);
    if (read_file(path, &data, &len) != 0) {
        if (errno == ENOENT)
            return 0;
        set_error(err, errcap, "open %s: %s", path, go_errno_text(errno));
        return -1;
    }
    /* Go's Load chmods the config to 0600 and ignores the error. */
    chmod(path, 0600);
    text = xmalloc(len + 1);
    memcpy(text, data, len);
    text[len] = '\0';
    free(data);
    config_parse(text, cfg);
    free(text);
    return 0;
}

char **config_device_list(const config *cfg, int *count)
{
    char **out;
    int i;

    if (cfg->device_count == 0) {
        out = xmalloc(sizeof *out);
        out[0] = (char *)CONFIG_AUTO_DEVICE;
        *count = 1;
        return out;
    }
    out = xmalloc((size_t)cfg->device_count * sizeof *out);
    for (i = 0; i < cfg->device_count; i++)
        out[i] = cfg->devices[i];
    *count = cfg->device_count;
    return out;
}

const config_account *config_active_account(const config *cfg)
{
    int i;

    for (i = 0; i < cfg->account_count; i++) {
        const config_account *account = &cfg->accounts[i];

        if (account->enabled && account->active && account->username[0] &&
            account->password[0])
            return account;
    }
    for (i = 0; i < cfg->account_count; i++) {
        const config_account *account = &cfg->accounts[i];

        if (account->enabled && account->username[0] && account->password[0])
            return account;
    }
    return NULL;
}

int config_enabled_accounts(const config *cfg, const config_account **out,
                            int max)
{
    const config_account *active = config_active_account(cfg);
    int count = 0;
    int i;

    if (max > CONFIG_MAX_ACCOUNTS)
        max = CONFIG_MAX_ACCOUNTS;
    if (active)
        out[count++] = active;
    for (i = 0; i < cfg->account_count && count < max; i++) {
        const config_account *account = &cfg->accounts[i];

        if (!account->enabled || !account->username[0] || !account->password[0])
            continue;
        if (active && str_eq(account->section, active->section))
            continue;
        out[count++] = account;
    }
    return count;
}
