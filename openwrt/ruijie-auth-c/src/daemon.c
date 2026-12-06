#include "daemon.h"

#include "config.h"
#include "connectivity.h"
#include "control.h"
#include "logging.h"
#include "net.h"
#include "servers.h"
#include "status.h"
#include "supplicant.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

void daemon_default_paths(daemon_paths *paths)
{
    memset(paths, 0, sizeof *paths);
    paths->config = xstrdup(CONFIG_DEFAULT_PATH);
    paths->socket = xstrdup(CONTROL_DEFAULT_SOCKET);
    paths->status = xstrdup(STATUS_DEFAULT_PATH);
    paths->data_dir = xstrdup("/etc/ruijie-auth");
    paths->log = xstrdup("/var/log/ruijie-auth.log");
}

void daemon_paths_free(daemon_paths *paths)
{
    free(paths->config);
    free(paths->socket);
    free(paths->status);
    free(paths->data_dir);
    free(paths->log);
    memset(paths, 0, sizeof *paths);
}

typedef struct {
    daemon_paths paths;
    logger log;
    control_queue *queue;
    control_server server;

    int wake_pipe[2];
    int cancel_pipe[2];

    pthread_mutex_t mutex;
    char *auth_mode;
    char *profile_name;
    char **devices;
    int device_count;
    status_property *properties;
    int property_count;
    char **messages;
    int message_count;
    int reauth;

    int quiet_forced;
} runner;

typedef struct {
    runner *r;
    config *cfg;
    char *device;
    char *username;
} session_ctx;

static volatile sig_atomic_t cancel_fd = -1;

static void cancel_handler(int signo)
{
    int saved = errno;
    char byte = 1;

    (void)signo;
    if (cancel_fd >= 0) {
        ssize_t ignored = write((int)cancel_fd, &byte, 1);

        (void)ignored;
    }
    errno = saved;
}

/* ---- status -------------------------------------------------------- */

static char *dup_or_empty(const char *value)
{
    return xstrdup(value ? value : "");
}

static void set_status(runner *r, const char *state, const char *message,
                       const char *account, const char *iface,
                       const char *server)
{
    status_snapshot snapshot;
    int i;

    status_snapshot_init(&snapshot);
    pthread_mutex_lock(&r->mutex);
    free(snapshot.state);
    snapshot.state = xstrdup(state);
    free(snapshot.message);
    snapshot.message = xstrdup(message ? message : "");
    free(snapshot.account);
    snapshot.account = dup_or_empty(account);
    free(snapshot.interface);
    snapshot.interface = dup_or_empty(iface);
    free(snapshot.server);
    snapshot.server = dup_or_empty(server);
    free(snapshot.auth_mode);
    snapshot.auth_mode = dup_or_empty(r->auth_mode);
    free(snapshot.profile);
    snapshot.profile = dup_or_empty(r->profile_name);
    snapshot.reauth_interval = r->reauth;
    if (r->device_count > 0) {
        snapshot.devices = xmalloc((size_t)r->device_count *
                                   sizeof *snapshot.devices);
        for (i = 0; i < r->device_count; i++)
            snapshot.devices[i] = xstrdup(r->devices[i]);
        snapshot.device_count = r->device_count;
    }
    if (r->message_count > 0) {
        snapshot.messages = xmalloc((size_t)r->message_count *
                                    sizeof *snapshot.messages);
        for (i = 0; i < r->message_count; i++)
            snapshot.messages[i] = xstrdup(r->messages[i]);
        snapshot.message_count = r->message_count;
    }
    if (r->property_count > 0) {
        snapshot.properties = xcalloc((size_t)r->property_count,
                                      sizeof *snapshot.properties);
        snapshot.property_count = r->property_count;
        for (i = 0; i < r->property_count; i++) {
            snapshot.properties[i].name = xstrdup(r->properties[i].name);
            snapshot.properties[i].type = r->properties[i].type;
            snapshot.properties[i].value = xstrdup(r->properties[i].value);
            snapshot.properties[i].hex = xstrdup(r->properties[i].hex);
        }
    }
    {
        int rc = status_write(r->paths.status, &snapshot);

        pthread_mutex_unlock(&r->mutex);
        if (rc != 0)
            logger_errorf(&r->log, "写入状态失败: open %.400s.tmp: %s", r->paths.status, go_errno_text(errno));
    }
    status_snapshot_free(&snapshot);
    if (str_eq(state, "error"))
        logger_errorf(&r->log, "%s | %s", state, message ? message : "");
    else
        logger_infof(&r->log, "%s | %s | %s | %s", state,
                     message ? message : "", account ? account : "",
                     server ? server : "");
}

static void set_context(runner *r, const config *cfg, char **devices,
                        int device_count)
{
    int i;

    pthread_mutex_lock(&r->mutex);
    free(r->auth_mode);
    r->auth_mode = xstrdup(cfg->auth_mode);
    free(r->profile_name);
    r->profile_name = xstrdup(cfg->profile_name);
    for (i = 0; i < r->device_count; i++)
        free(r->devices[i]);
    free(r->devices);
    r->devices = devices;
    r->device_count = device_count;
    pthread_mutex_unlock(&r->mutex);
}

static void clear_properties(runner *r)
{
    int i;

    for (i = 0; i < r->property_count; i++) {
        free(r->properties[i].name);
        free(r->properties[i].value);
        free(r->properties[i].hex);
    }
    free(r->properties);
    r->properties = NULL;
    r->property_count = 0;
}

static void set_result(runner *r, const config *cfg, const supp_result *result)
{
    int i;

    pthread_mutex_lock(&r->mutex);
    if (result->has_properties) {
        clear_properties(r);
        if (result->properties.property_count > 0) {
            r->properties = xcalloc((size_t)result->properties.property_count,
                                    sizeof *r->properties);
            r->property_count = result->properties.property_count;
            for (i = 0; i < r->property_count; i++) {
                const priv_property *property =
                    &result->properties.properties[i];
                char *value = private_prop_display(property);

                r->properties[i].name = xstrdup(property->name);
                r->properties[i].type = property->type;
                r->properties[i].value = value;
                r->properties[i].hex = xstrdup(property->hex);
            }
        }
    }
    if (result->message_count > 0) {
        for (i = 0; i < r->message_count; i++)
            free(r->messages[i]);
        free(r->messages);
        r->messages = xmalloc((size_t)result->message_count *
                              sizeof *r->messages);
        for (i = 0; i < result->message_count; i++)
            r->messages[i] = xstrdup(result->messages[i]);
        r->message_count = result->message_count;
    }
    if (!cfg->proactive_reauth)
        r->reauth = 0;
    else if (result->reauth_interval > 0)
        r->reauth = result->reauth_interval;
    else if (result->has_properties)
        r->reauth = 0;
    pthread_mutex_unlock(&r->mutex);
}

/* ---- quiet window -------------------------------------------------- */

static int in_quiet_window(const config *cfg, struct tm *now_tm)
{
    int minute;
    int start;
    int end;

    if (!cfg->quiet_window || cfg->quiet_start == cfg->quiet_end)
        return 0;
    minute = now_tm->tm_hour * 60 + now_tm->tm_min;
    start = ((cfg->quiet_start % 1440) + 1440) % 1440;
    end = ((cfg->quiet_end % 1440) + 1440) % 1440;
    if (start < end)
        return minute >= start && minute < end;
    return minute >= start || minute < end;
}

static int quiet_window_now(const config *cfg)
{
    time_t now = time(NULL);
    struct tm tm;

    if (!localtime_r(&now, &tm))
        return 0;
    return in_quiet_window(cfg, &tm);
}

static void quiet_clock(int minutes, char *out, size_t cap)
{
    minutes = ((minutes % 1440) + 1440) % 1440;
    snprintf(out, cap, "%02d:%02d", minutes / 60, minutes % 60);
}

/* ---- device and probe ---------------------------------------------- */

static char *resolve_device(runner *r, config *cfg, char ***names_out,
                            int *name_count)
{
    char **configured;
    int configured_count = 0;
    char **configured_copy;
    iface_info *candidates = NULL;
    int candidate_count = 0;
    char **names = NULL;
    int name_total = 0;
    char *device = NULL;
    int i;

    (void)r;
    configured = config_device_list(cfg, &configured_count);
    configured_copy = xmalloc((size_t)configured_count * sizeof *configured);
    for (i = 0; i < configured_count; i++)
        configured_copy[i] = xstrdup(configured[i]);
    iface_resolve_candidates(configured, configured_count, &candidates,
                             &candidate_count);
    if (candidate_count == 0) {
        names = xmalloc((size_t)configured_count * sizeof *names);
        for (i = 0; i < configured_count; i++)
            names[i] = xstrdup(configured_copy[i]);
        name_total = configured_count;
        device = xstrdup(configured_count > 0 ? configured_copy[0]
                                              : CONFIG_AUTO_DEVICE);
    } else {
        int chosen = 0;

        names = xmalloc((size_t)candidate_count * sizeof *names);
        for (i = 0; i < candidate_count; i++)
            names[i] = xstrdup(candidates[i].name);
        name_total = candidate_count;
        for (i = 0; i < candidate_count; i++) {
            if (candidates[i].carrier) {
                chosen = i;
                break;
            }
        }
        device = xstrdup(candidates[chosen].name);
        {
            char *resolved = NULL;
            char err[256];

            if (net_resolve_device(device, &resolved, err, sizeof err) == 0) {
                free(device);
                device = resolved;
            }
        }
    }
    iface_info_array_free(candidates, candidate_count);
    free(configured);
    for (i = 0; i < configured_count; i++)
        free(configured_copy[i]);
    free(configured_copy);
    *names_out = names;
    *name_count = name_total;
    return device;
}

static int is_http_probe_url(const char *raw)
{
    char *trimmed = str_trim_dup(raw ? raw : "");
    int ok = str_starts_with(trimmed, "http://") ||
             str_starts_with(trimmed, "https://");

    free(trimmed);
    return ok;
}

typedef struct {
    const char *device;
    char **items;
    int count;
    const char *domain;
    int result;
    double deadline;
} probe_job;

static void *dns_domain_job(void *arg)
{
    probe_job *job = arg;
    int timeout = (int)((job->deadline - now_monotonic()) * 1000.0);

    if (timeout < 0)
        timeout = 0;
    job->result = conn_dns_on(job->device, job->items, job->count, job->domain,
                              timeout);
    return NULL;
}

static void *tcp_job(void *arg)
{
    probe_job *job = arg;
    int timeout = (int)((job->deadline - now_monotonic()) * 1000.0);

    if (timeout < 0)
        timeout = 0;
    job->result = conn_tcp_on(job->device, job->items, job->count, timeout);
    return NULL;
}

static int probe_legacy_url(const char *raw_url)
{
    char *trimmed = str_trim_dup(raw_url ? raw_url : "");
    char *scheme;
    char *host;
    char *path;
    char *port_text;
    int port;
    int fd;
    int result;

    if (trimmed[0] == '\0') {
        free(trimmed);
        return 1;
    }
    scheme = strstr(trimmed, "://");
    if (!scheme) {
        free(trimmed);
        return 1;
    }
    host = scheme + 3;
    path = strchr(host, '/');
    if (path)
        *path = '\0';
    if (host[0] == '\0') {
        free(trimmed);
        return 1;
    }
    if (host[0] == '[') {
        char *closing = strchr(host, ']');

        if (closing) {
            *closing = '\0';
            host++;
            if (closing[1] == ':')
                port_text = closing + 2;
            else
                port_text = NULL;
        } else {
            port_text = NULL;
        }
    } else {
        port_text = strchr(host, ':');
        if (port_text)
            *port_text++ = '\0';
    }
    if (str_eq(host, "localhost") || str_eq(host, "127.0.0.1") ||
        str_eq(host, "::1")) {
        free(trimmed);
        return 1;
    }
    if (port_text && *port_text)
        port = atoi(port_text);
    else
        port = str_starts_with(trimmed, "https://") ? 443 : 80;
    fd = conn_connect_host(NULL, host, port, 3000);
    result = fd >= 0;
    if (fd >= 0)
        close(fd);
    free(trimmed);
    return result;
}

static int daemon_probe(runner *r, config *cfg, const char *device)
{
    double timeout = cfg->connectivity_timeout;
    int timeout_ms;
    int online = 0;

    (void)r;
    if (timeout <= 0)
        timeout = 2;
    timeout_ms = (int)(timeout * 1000.0);
    if (cfg->connectivity_target_count > 0) {
        probe_job dns;
        probe_job tcp;
        pthread_t dns_thread;
        pthread_t tcp_thread;

        memset(&dns, 0, sizeof dns);
        dns.device = device;
        dns.items = cfg->connectivity_targets;
        dns.count = cfg->connectivity_target_count;
        dns.domain = cfg->connectivity_domain;
        dns.deadline = now_monotonic() + timeout;
        tcp = dns;
        pthread_create(&dns_thread, NULL, dns_domain_job, &dns);
        pthread_create(&tcp_thread, NULL, tcp_job, &tcp);
        pthread_join(dns_thread, NULL);
        pthread_join(tcp_thread, NULL);
        if (dns.result || tcp.result)
            return 1;

        {
            char **urls = NULL;
            int url_count = 0;
            int i;

            if (is_http_probe_url(cfg->connectivity_url)) {
                urls = xrealloc(urls, (size_t)(url_count + 1) * sizeof *urls);
                urls[url_count++] = cfg->connectivity_url;
            }
            for (i = 0; i < cfg->connectivity_fallback_count; i++) {
                urls = xrealloc(urls, (size_t)(url_count + 1) * sizeof *urls);
                urls[url_count++] = cfg->connectivity_fallbacks[i];
            }
            online = conn_http_any_on(device, urls, url_count, timeout_ms);
            free(urls);
        }
        return online;
    }
    return probe_legacy_url(cfg->connectivity_url);
}

/* ---- servers / discovery ------------------------------------------- */

static char *servers_path(runner *r)
{
    sbuf path;

    sbuf_init(&path);
    sbuf_addf(&path, "%s/%s", r->paths.data_dir, SERVERS_FILE);
    return path.data;
}

static char *discovery_path(runner *r)
{
    sbuf path;

    sbuf_init(&path);
    sbuf_addf(&path, "%s/%s", r->paths.data_dir, DISCOVERY_FILE);
    return path.data;
}

static void record_result(runner *r, config *cfg, const supp_result *result,
                          const char *device)
{
    server_store store;
    char err[256];
    char *path;
    char *dpath;

    if (!result->connected || result->server_mac[0] == '\0') {
        if (cfg->discovery_cache &&
            (result->kind == SUPP_NOSERVER || result->kind == SUPP_TRANSPORT)) {
            dpath = discovery_path(r);
            server_discovery_clear(dpath);
            free(dpath);
        }
        return;
    }
    path = servers_path(r);
    if (server_store_load(path, &store, err, sizeof err) != 0) {
        logger_errorf(&r->log, "读取服务器列表失败: %s", err);
        free(path);
        return;
    }
    server_store_upsert(&store, result->server_mac, device, device,
                        result->authenticated);
    if (server_store_save(path, &store) != 0)
        logger_errorf(&r->log, "写入服务器列表失败: open %.300s.tmp: %s", path, go_errno_text(errno));
    server_store_free(&store);
    free(path);
    if (cfg->discovery_cache) {
        server_discovery discovery;
        char stamp[64];

        server_discovery_init(&discovery);
        free(discovery.interface);
        discovery.interface = xstrdup(device);
        free(discovery.description);
        discovery.description = xstrdup(device);
        free(discovery.mac);
        discovery.mac = xstrdup(result->source_mac);
        free(discovery.server_mac);
        discovery.server_mac = xstrdup(result->server_mac);
        format_rfc3339(now_wall(), stamp, sizeof stamp);
        free(discovery.updated_at);
        discovery.updated_at = xstrdup(stamp);
        dpath = discovery_path(r);
        if (server_discovery_save(dpath, &discovery) != 0)
            logger_errorf(&r->log, "写入探测缓存失败: open %.300s.tmp: %s", dpath, go_errno_text(errno));
        free(dpath);
        server_discovery_free(&discovery);
    }
}

/* ---- waiting ------------------------------------------------------- */

static int command_is(const char *command, const char *name)
{
    return command && command[0] && str_eq(command, name);
}

static char *messages_join(char *const *messages, int count)
{
    sbuf out;
    int i;

    sbuf_init(&out);
    for (i = 0; i < count; i++) {
        if (i)
            sbuf_add(&out, " | ");
        sbuf_add(&out, messages[i] ? messages[i] : "");
    }
    return out.data ? out.data : xstrdup("");
}

/* Waits for a control command or the timer. Returns 0 when the daemon is
 * shutting down, 1 otherwise (command may hold "timeout"). */
static int wait_for_command(runner *r, double seconds, char *command,
                            size_t cap)
{
    struct pollfd fds[2];
    double deadline;

    if (seconds < 0)
        seconds = 0;
    if (seconds > 3600)
        seconds = 3600;
    deadline = now_monotonic() + seconds;
    fds[0].fd = r->wake_pipe[0];
    fds[0].events = POLLIN;
    fds[1].fd = r->cancel_pipe[0];
    fds[1].events = POLLIN;
    snprintf(command, cap, "%s", "timeout");
    for (;;) {
        int remaining = (int)((deadline - now_monotonic()) * 1000.0);
        int ready;

        if (remaining < 0)
            remaining = 0;
        ready = poll(fds, 2, remaining);
        if (ready < 0) {
            if (errno == EINTR)
                continue; /* the signal handler already wrote the cancel pipe */
            return 1;
        }
        if (ready == 0)
            return 1; /* timeout */
        if (fds[0].revents & POLLIN) {
            char buffer[64];
            char popped[24];

            while (read(fds[0].fd, buffer, sizeof buffer) > 0)
                ;
            if (control_queue_pop(r->queue, popped, sizeof popped)) {
                snprintf(command, cap, "%s", popped);
                control_queue_rearm(r->queue);
                return 1;
            }
        }
        if (fds[1].revents & POLLIN) {
            char buffer[64];

            while (read(fds[1].fd, buffer, sizeof buffer) > 0)
                ;
            return 0;
        }
    }
}

static int wait_retry(runner *r, config *cfg, double seconds,
                      const char *device, const char *account);

static int idle_loop(runner *r, config *cfg, const char *device,
                     const char *account)
{
    char command[24];

    (void)cfg;

    set_status(r, "idle", "已注销，等待操作", account, device, "");
    for (;;) {
        if (!wait_for_command(r, 10, command, sizeof command))
            return 0;
        if (command_is(command, "auth") || command_is(command, "resume") ||
            command_is(command, "reload"))
            return 1;
    }
}

static int manual_pause_loop(runner *r, config *cfg, const char *device,
                             const char *account)
{
    char command[24];

    (void)cfg;
    for (;;) {
        set_status(r, "paused", "认证已暂停", account, device, "");
        if (!wait_for_command(r, 10, command, sizeof command))
            return 0;
        if (command_is(command, "resume") || command_is(command, "auth"))
            return 1;
        if (command_is(command, "reload"))
            return 2;
        if (command_is(command, "logoff"))
            return 3;
    }
}

static int pause_loop(runner *r, config *cfg, const char *device,
                      const char *account)
{
    char command[24];

    for (;;) {
        set_status(r, "paused", "未检测到认证服务器，当前网络在线，暂停认证",
                   account, device, "");
        if (!wait_for_command(r, 30, command, sizeof command))
            return 0;
        if (command_is(command, "resume") || command_is(command, "auth"))
            return 1;
        if (command_is(command, "reload"))
            return 2;
        if (command_is(command, "logoff"))
            return 3;
        if (command_is(command, "timeout")) {
            if (!daemon_probe(r, cfg, device))
                return 1;
        }
    }
}

static int quiet_loop(runner *r, config *cfg, const char *device,
                      const char *account)
{
    char command[24];
    char start[8];
    char end[8];

    quiet_clock(cfg->quiet_start, start, sizeof start);
    quiet_clock(cfg->quiet_end, end, sizeof end);
    for (;;) {
        sbuf message;

        sbuf_init(&message);
        sbuf_addf(&message, "校园网认证关闭时段（%s-%s），暂停认证", start, end);
        set_status(r, "paused", message.data, account, device, "");
        sbuf_free(&message);
        if (!wait_for_command(r, 30, command, sizeof command))
            return 0;
        if (command_is(command, "auth") || command_is(command, "resume")) {
            r->quiet_forced = 1;
            return 1;
        }
        if (command_is(command, "reload")) {
            r->quiet_forced = 0;
            return 2;
        }
        if (command_is(command, "logoff") || command_is(command, "pause"))
            return 3;
        if (!quiet_window_now(cfg))
            return 1;
    }
}

static int wait_retry(runner *r, config *cfg, double seconds,
                      const char *device, const char *account)
{
    char command[24];

    if (!wait_for_command(r, seconds, command, sizeof command))
        return 0;
    if (command_is(command, "pause") || command_is(command, "logoff"))
        return idle_loop(r, cfg, device, account);
    return 1;
}

/* ---- session callbacks --------------------------------------------- */

static void cb_collect(void *ctx, network_info *info)
{
    session_ctx *sc = ctx;

    net_collect(sc->device, info);
}

static int cb_probe(void *ctx)
{
    session_ctx *sc = ctx;

    return daemon_probe(sc->r, sc->cfg, sc->device);
}

static int cb_quiet(void *ctx)
{
    session_ctx *sc = ctx;
    config live;
    config *use = sc->cfg;
    int loaded = 0;

    if (config_load(sc->r->paths.config, &live, NULL, 0) == 0) {
        loaded = 1;
        if (!quiet_window_now(&live)) {
            config_free(&live);
            sc->r->quiet_forced = 0;
            return 0;
        }
        use = &live;
    }
    {
        int quiet = quiet_window_now(use) && !sc->r->quiet_forced;

        if (loaded)
            config_free(&live);
        return quiet;
    }
}

static void cb_status(void *ctx, const char *state, const char *message,
                      const char *server)
{
    session_ctx *sc = ctx;

    set_status(sc->r, state, message, sc->username, sc->device, server);
}

static void cb_log(void *ctx, const char *message)
{
    session_ctx *sc = ctx;

    logger_infof(&sc->r->log, "%s", message);
}

/* ---- accounts ------------------------------------------------------ */

static int is_policy_failure(char *const *messages, int count)
{
    int i;

    for (i = 0; i < count; i++) {
        if (str_contains(messages[i], "时段") ||
            str_contains(messages[i], "不在认证"))
            return 1;
    }
    return 0;
}

static double retry_interval(const config *cfg)
{
    return cfg->retry_interval > 0 ? cfg->retry_interval : 3;
}

static double configured_reauth_interval(const config *cfg)
{
    if (!cfg->proactive_reauth || !cfg->preempt || cfg->reauth_interval <= 0)
        return 0;
    return (double)cfg->reauth_interval;
}

static const char *active_name(const config *cfg)
{
    const config_account *account = config_active_account(cfg);

    return account ? account->username : "";
}

static void run_accounts(runner *r, config *cfg, const config_account **accounts,
                         int account_count, const char *device,
                         supp_result *last)
{
    server_store store;
    char err[256];
    char *path = servers_path(r);
    char *locked = NULL;
    int i;

    memset(last, 0, sizeof *last);
    if (server_store_load(path, &store, err, sizeof err) == 0) {
        char *locked_mac = server_store_locked_mac(&store);

        if (locked_mac)
            locked = xstrdup(locked_mac);
    }
    free(path);

    for (i = 0; i < account_count; i++) {
        session_ctx sc;
        supp_options options;
        sbuf message;

        /* A cancel request between accounts ends the run. */
        {
            struct pollfd pfd;

            pfd.fd = r->cancel_pipe[0];
            pfd.events = POLLIN;
            if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
                supp_result_free(last);
                memset(last, 0, sizeof *last);
                last->kind = SUPP_CANCELED;
                server_store_free(&store);
                free(locked);
                return;
            }
        }
        sbuf_init(&message);
        sbuf_addf(&message, "尝试账号: %s", accounts[i]->username);
        set_status(r, "authenticating", message.data, accounts[i]->username,
                   device, "");
        sbuf_free(&message);

        memset(&sc, 0, sizeof sc);
        sc.r = r;
        sc.cfg = cfg;
        sc.device = (char *)device;
        sc.username = accounts[i]->username;

        memset(&options, 0, sizeof options);
        options.device = device;
        options.username = accounts[i]->username;
        options.password = accounts[i]->password;
        options.auth_mode = cfg->auth_mode;
        options.service_name = cfg->service_name;
        options.static_id = cfg->static_id;
        options.timeout = cfg->timeout;
        options.start_timeout = cfg->start_timeout;
        options.response_delay = cfg->response_delay;
        options.check_interval = cfg->check_interval;
        options.heartbeat_interval = cfg->heartbeat_interval;
        options.reauth_interval = configured_reauth_interval(cfg);
        options.retries = cfg->retries;
        options.repeats = cfg->repeats;
        options.proactive_reauth = cfg->proactive_reauth;
        options.heartbeat = cfg->heartbeat;
        options.disable_tail = !cfg->private_tail;
        options.no_logoff_first = !cfg->logoff_first;
        options.preempt = cfg->preempt;
        options.autoguard = cfg->autoguard;
        options.logoff_on_stop = cfg->logoff_on_stop;
        options.locked_server = locked;
        options.commands = r->queue;
        options.wake_fd = r->wake_pipe[0];
        options.cancel_fd = r->cancel_pipe[0];
        options.collect = cb_collect;
        options.probe = cb_probe;
        options.quiet = cb_quiet;
        options.status = cb_status;
        options.log = cb_log;
        options.ctx = &sc;

        supp_run(&options, last);
        set_result(r, cfg, last);
        record_result(r, cfg, last, device);

        if (last->kind == SUPP_FAILURE && last->connected &&
            i + 1 < account_count &&
            !is_policy_failure(last->messages, last->message_count)) {
            logger_infof(&r->log, "账号 %s 认证失败，尝试下一个账号",
                         accounts[i]->username);
            supp_result_free(last);
            continue;
        }
        break;
    }
    server_store_free(&store);
    free(locked);
}

/* ---- main loop ----------------------------------------------------- */

static void loop(runner *r)
{
    for (;;) {
        config cfg;
        char *device = NULL;
        char **devices = NULL;
        int device_count = 0;
        const char *account_name;
        const config_account *accounts[CONFIG_MAX_ACCOUNTS];
        int account_count;
        char err[512];
        int load_rc;

        load_rc = config_load(r->paths.config, &cfg, err, sizeof err);
        if (load_rc != 0) {
            sbuf message;

            sbuf_init(&message);
            sbuf_addf(&message, "配置读取失败: %s", err);
            set_status(r, "error", message.data, "", "", "");
            sbuf_free(&message);
            if (!wait_retry(r, &cfg, 5, "", "")) {
                config_free(&cfg);
                return;
            }
            config_free(&cfg);
            continue;
        }
        logger_set_level(&r->log, cfg.log_level);
        device = resolve_device(r, &cfg, &devices, &device_count);
        set_context(r, &cfg, devices, device_count);
        account_name = active_name(&cfg);

        if (!cfg.enabled) {
            set_status(r, "disabled", "认证已停用", account_name, device, "");
            if (!wait_retry(r, &cfg, 5, device, account_name)) {
                free(device);
                config_free(&cfg);
                return;
            }
            free(device);
            config_free(&cfg);
            continue;
        }

        account_count = config_enabled_accounts(&cfg, accounts,
                                                CONFIG_MAX_ACCOUNTS);
        logger_infof(&r->log, "账号池加载: %d 个可用账号", account_count);
        if (account_count == 0) {
            set_status(r, "error", "没有可用账号", "", device, "");
            if (!wait_retry(r, &cfg, retry_interval(&cfg), device, "")) {
                free(device);
                config_free(&cfg);
                return;
            }
            free(device);
            config_free(&cfg);
            continue;
        }

        if (quiet_window_now(&cfg)) {
            int outcome = quiet_loop(r, &cfg, device, account_name);

            if (outcome == 0) {
                free(device);
                config_free(&cfg);
                return;
            }
            if (outcome == 2) {
                free(device);
                config_free(&cfg);
                continue;
            }
            if (outcome == 3) {
                if (!idle_loop(r, &cfg, device, account_name)) {
                    free(device);
                    config_free(&cfg);
                    return;
                }
                free(device);
                config_free(&cfg);
                continue;
            }
            /* outcome 1 falls through into authentication. */
        }

        {
            supp_result result;

            run_accounts(r, &cfg, accounts, account_count, device, &result);
            /* The Go loop records the returned session once more, so a
             * successful exchange bumps SuccessCount/LastSeen twice. */
            record_result(r, &cfg, &result, device);
            switch (result.kind) {
            case SUPP_CANCELED:
                supp_result_free(&result);
                free(device);
                config_free(&cfg);
                return;
            case SUPP_RELOAD:
                supp_result_free(&result);
                free(device);
                config_free(&cfg);
                continue;
            case SUPP_QUIET:
                supp_result_free(&result);
                free(device);
                config_free(&cfg);
                continue;
            case SUPP_PAUSED: {
                int outcome = manual_pause_loop(r, &cfg, device, account_name);

                if (outcome == 0) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                if (outcome == 3) {
                    if (!idle_loop(r, &cfg, device, account_name)) {
                        supp_result_free(&result);
                        free(device);
                        config_free(&cfg);
                        return;
                    }
                }
                supp_result_free(&result);
                free(device);
                config_free(&cfg);
                continue;
            }
            case SUPP_LOGOFF:
                if (!idle_loop(r, &cfg, device, account_name)) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                supp_result_free(&result);
                free(device);
                config_free(&cfg);
                continue;
            case SUPP_NOSERVER:
                if (cfg.pause_on_home && daemon_probe(r, &cfg, device)) {
                    int outcome;

                    set_status(r, "paused",
                               "未检测到认证服务器，当前网络在线，暂停认证",
                               active_name(&cfg), device, "");
                    outcome = pause_loop(r, &cfg, device, account_name);
                    if (outcome == 0) {
                        supp_result_free(&result);
                        free(device);
                        config_free(&cfg);
                        return;
                    }
                    if (outcome == 3) {
                        if (!idle_loop(r, &cfg, device, account_name)) {
                            supp_result_free(&result);
                            free(device);
                            config_free(&cfg);
                            return;
                        }
                    }
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    continue;
                }
                set_status(r, "retrying", "未找到认证服务器，等待重试",
                           active_name(&cfg), device, "");
                if (!wait_retry(r, &cfg, retry_interval(&cfg), device, account_name)) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                break;
            case SUPP_TIMEOUT:
                set_status(r, "retrying", "认证超时，等待重试",
                           active_name(&cfg), device, "");
                if (!wait_retry(r, &cfg, retry_interval(&cfg), device, account_name)) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                break;
            case SUPP_TRANSPORT: {
                sbuf message;

                sbuf_init(&message);
                sbuf_add(&message, "网卡/传输错误");
                if (result.err[0]) {
                    sbuf_add(&message, ": ");
                    sbuf_add(&message, result.err);
                }
                set_status(r, "error", message.data, active_name(&cfg), device,
                           "");
                sbuf_free(&message);
                if (!wait_retry(r, &cfg, retry_interval(&cfg), device, account_name)) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                break;
            }
            case SUPP_FAILURE: {
                sbuf message;
                int policy = is_policy_failure(result.messages,
                                               result.message_count);

                sbuf_init(&message);
                sbuf_add(&message, "认证失败");
                if (result.message_count > 0) {
                    char *joined = messages_join(result.messages,
                                                    result.message_count);

                    sbuf_addf(&message, ": %s", joined);
                    free(joined);
                }
                if (policy) {
                    sbuf_add(&message, "（等待认证时段）");
                    set_status(r, "paused", message.data, active_name(&cfg),
                               device, result.server_mac);
                    sbuf_free(&message);
                    if (!wait_retry(r, &cfg, 1800, device, account_name)) {
                        supp_result_free(&result);
                        free(device);
                        config_free(&cfg);
                        return;
                    }
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    continue;
                }
                sbuf_add(&message, "，等待重试");
                set_status(r, "retrying", message.data, active_name(&cfg),
                           device, result.server_mac);
                sbuf_free(&message);
                if (!wait_retry(r, &cfg, retry_interval(&cfg), device, account_name)) {
                    supp_result_free(&result);
                    free(device);
                    config_free(&cfg);
                    return;
                }
                break;
            }
            default:
                break;
            }
            supp_result_free(&result);
        }
        free(device);
        config_free(&cfg);
    }
}

/* ---- entry --------------------------------------------------------- */

int daemon_run(const daemon_paths *paths)
{
    runner r;
    daemon_paths local;
    config initial;
    int rc = 0;

    memset(&r, 0, sizeof r);
    r.wake_pipe[0] = r.wake_pipe[1] = -1;
    r.cancel_pipe[0] = r.cancel_pipe[1] = -1;
    if (!paths || !paths->config) {
        daemon_default_paths(&local);
    } else {
        local.config = xstrdup(paths->config);
        local.socket = xstrdup(paths->socket);
        local.status = xstrdup(paths->status);
        local.data_dir = xstrdup(paths->data_dir);
        local.log = xstrdup(paths->log);
    }
    r.paths = local;
    pthread_mutex_init(&r.mutex, NULL);

    memset(&initial, 0, sizeof initial);
    config_load(r.paths.config, &initial, NULL, 0);
    logger_init(&r.log, r.paths.log, initial.log_level);
    config_free(&initial);

    if (pipe(r.wake_pipe) != 0 || pipe(r.cancel_pipe) != 0) {
        logger_errorf(&r.log, "初始化管道失败: %s", go_errno_text(errno));
        rc = 1;
        goto cleanup_logger;
    }
    /* The wakeup pipes are drained without blocking, so a spurious byte
     * never stalls the loop. */
    fcntl(r.wake_pipe[0], F_SETFL, fcntl(r.wake_pipe[0], F_GETFL, 0) | O_NONBLOCK);
    fcntl(r.cancel_pipe[0], F_SETFL,
          fcntl(r.cancel_pipe[0], F_GETFL, 0) | O_NONBLOCK);
    cancel_fd = r.cancel_pipe[1];
    {
        struct sigaction action;

        memset(&action, 0, sizeof action);
        action.sa_handler = cancel_handler;
        sigemptyset(&action.sa_mask);
        sigaction(SIGINT, &action, NULL);
        sigaction(SIGTERM, &action, NULL);
    }
    r.queue = control_queue_new(r.wake_pipe[1]);
    set_status(&r, "starting", "正在启动", "", "", "");
    if (control_serve_start(&r.server, r.paths.socket, r.queue, &r.log) != 0)
        logger_errorf(&r.log, "控制接口启动失败: %s", go_errno_text(errno));

    loop(&r);

    set_status(&r, "stopped", "服务停止", "", "", "");
    logger_infof(&r.log, "认证服务停止");
    control_serve_stop(&r.server);
    cancel_fd = -1;

cleanup_logger:
    if (r.device_count > 0 || r.devices) {
        int i;

        pthread_mutex_lock(&r.mutex);
        for (i = 0; i < r.device_count; i++)
            free(r.devices[i]);
        free(r.devices);
        r.devices = NULL;
        r.device_count = 0;
        pthread_mutex_unlock(&r.mutex);
    }
    clear_properties(&r);
    {
        int i;

        for (i = 0; i < r.message_count; i++)
            free(r.messages[i]);
        free(r.messages);
    }
    free(r.auth_mode);
    free(r.profile_name);
    if (r.queue)
        control_queue_free(r.queue);
    if (r.wake_pipe[0] >= 0 && r.wake_pipe[1] >= 0) {
        close(r.wake_pipe[0]);
        close(r.wake_pipe[1]);
    }
    if (r.cancel_pipe[0] >= 0 && r.cancel_pipe[1] >= 0) {
        close(r.cancel_pipe[0]);
        close(r.cancel_pipe[1]);
    }
    pthread_mutex_destroy(&r.mutex);
    logger_close(&r.log);
    daemon_paths_free(&r.paths);
    return rc;
}
