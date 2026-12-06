#include "supplicant.h"

#include "authmode.h"
#include "dircomm.h"
#include "gbk_encode.h"
#include "peap_tls.h"
#include "proto.h"
#include "transport.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define RUIJIE_GROUP "01:d0:f8:00:00:03"
#define STANDARD_GROUP "01:80:c2:00:00:03"

typedef struct {
    const supp_options *opt;
    transport *raw;
    char source[18];
    uint8_t *identity;
    size_t identity_len;
    uint8_t *password;
    size_t password_len;
    uint8_t *service;
    size_t service_len;
    network_info network;
    char locked[18];
    uint8_t *session_nonce;
    size_t session_nonce_len;
} supp_setup;

typedef struct {
    supp_setup setup;
    supp_options opt;
    supp_result *result;
} session;

/* ---- small helpers ------------------------------------------------- */

static void session_log(session *s, const char *fmt, ...)
{
    char text[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    if (s->opt.log)
        s->opt.log(s->opt.ctx, text);
}

static void session_status(session *s, const char *state, const char *message,
                           const char *server)
{
    if (s->opt.status)
        s->opt.status(s->opt.ctx, state, message, server ? server : "");
}

static int session_quiet(session *s)
{
    return s->opt.quiet ? s->opt.quiet(s->opt.ctx) : 0;
}

static int session_probe(session *s)
{
    return s->opt.probe ? s->opt.probe(s->opt.ctx) : 0;
}

/* Go time.Duration.String for the values a heartbeat interval takes. */
static void format_duration_go(double seconds, char *out, size_t cap)
{
    long long total_ms = (long long)(seconds * 1000.0 + 0.5);
    long long hours;
    long long minutes;
    double rest;

    if (total_ms < 0)
        total_ms = 0;
    if (total_ms < 60000) {
        if (total_ms % 1000 == 0)
            snprintf(out, cap, "%llds", total_ms / 1000);
        else
            snprintf(out, cap, "%.3gs", (double)total_ms / 1000.0);
        return;
    }
    hours = total_ms / 3600000;
    minutes = (total_ms % 3600000) / 60000;
    rest = (double)(total_ms % 60000) / 1000.0;
    if (hours > 0) {
        if (rest == 0)
            snprintf(out, cap, "%lldh%lldm0s", hours, minutes);
        else
            snprintf(out, cap, "%lldh%lldm%.3gs", hours, minutes, rest);
        return;
    }
    if (rest == 0)
        snprintf(out, cap, "%lldm0s", minutes);
    else
        snprintf(out, cap, "%lldm%.3gs", minutes, rest);
}

static int reauth_from_server(const private_props *props, int configured)
{
    long long seconds;

    if (props && private_prop_number(props, 86, &seconds) && seconds > 0)
        return (int)seconds;
    return configured;
}

/* ---- timers -------------------------------------------------------- */

typedef struct {
    int active;
    double when;
} supp_timer;

static void timer_arm(supp_timer *timer, double seconds)
{
    timer->active = 1;
    timer->when = now_monotonic() + (seconds > 0 ? seconds : 0);
}

static void timer_arm_ms(supp_timer *timer, int ms)
{
    timer->active = 1;
    timer->when = now_monotonic() + ms / 1000.0;
}

static void timer_cancel(supp_timer *timer)
{
    timer->active = 0;
    timer->when = 0;
}

static int timer_expired(supp_timer *timer, double now)
{
    if (!timer->active || now < timer->when)
        return 0;
    timer->active = 0;
    return 1;
}

/* ---- messages / properties ---------------------------------------- */

static char **copy_messages(char *const *messages, int count, int *out_count)
{
    char **out = NULL;
    int i;

    *out_count = 0;
    if (!messages || count <= 0)
        return NULL;
    out = xmalloc((size_t)count * sizeof *out);
    for (i = 0; i < count; i++)
        out[i] = xstrdup(messages[i] ? messages[i] : "");
    *out_count = count;
    return out;
}

static void free_messages(char **messages, int count)
{
    int i;

    for (i = 0; i < count; i++)
        free(messages[i]);
    free(messages);
}

/* messagesFrom: section-1 messages, else the GBK extractor over the packet. */
static char **messages_from(const uint8_t *eap, size_t len,
                            private_props *props, int *count)
{
    char buffer[MESSAGE_CAP][MESSAGE_MAX];
    int found;
    int i;

    *count = 0;
    if (len <= 4)
        return NULL;
    if (props && props->message_count > 0)
        return copy_messages(props->messages, props->message_count, count);
    found = extract_server_messages(eap, len, buffer, MESSAGE_CAP);
    if (found <= 0)
        return NULL;
    {
        char **out = xmalloc((size_t)found * sizeof *out);

        for (i = 0; i < found; i++)
            out[i] = xstrdup(buffer[i]);
        *count = found;
        return out;
    }
}

static char *messages_joined(char *const *messages, int count)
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

static void log_server_properties(session *s, private_props *props)
{
    int i;

    for (i = 0; i < props->property_count; i++) {
        priv_property *property = &props->properties[i];

        switch (property->type) {
        case 86:
        case 55:
        case 60:
        case 61:
        case 82:
        case 83:
        case 89:
        case 90:
        case 91:
        case 110:
        case 117: {
            char *value = private_prop_display(property);

            session_log(s, "服务器属性: %s=%s", property->name, value);
            free(value);
            break;
        }
        default:
            break;
        }
    }
    if (props->error_count > 0) {
        sbuf joined;
        int j;

        sbuf_init(&joined);
        for (j = 0; j < props->error_count; j++) {
            if (j)
                sbuf_add(&joined, "; ");
            sbuf_add(&joined, props->errors[j]);
        }
        session_log(s, "服务器私有属性解析告警: %s", joined.data);
        sbuf_free(&joined);
    }
}

/* Returns a heap private_props when the packet carries private properties. */
static private_props *capture_properties(const uint8_t *eap, size_t len)
{
    private_props *props;

    if (len <= 4)
        return NULL;
    props = xmalloc(sizeof *props);
    private_props_parse(eap + 4, len - 4, props);
    return props;
}

/* ---- setup --------------------------------------------------------- */

static int gbk_encode_text(const char *text, uint8_t **out, size_t *outlen,
                           char *err, size_t errcap)
{
    size_t len = text ? strlen(text) : 0;
    uint8_t *buffer = xmalloc(len * 2 + 8);
    size_t written = 0;

    if (gbk_encode(text ? text : "", len, buffer, len * 2 + 8, &written) != 0) {
        set_error(err, errcap, "%s", gbk_encode_error());
        free(buffer);
        return -1;
    }
    *out = buffer;
    *outlen = written;
    return 0;
}

static void setup_free(supp_setup *st)
{
    transport_close(st->raw);
    st->raw = NULL;
    free(st->identity);
    free(st->password);
    free(st->service);
    free(st->session_nonce);
    memset(st, 0, sizeof *st);
}

static int setup_open(supp_setup *st, const supp_options *opt, char *err,
                      size_t errcap)
{
    char *transport_err = NULL;
    char *trimmed;

    memset(st, 0, sizeof *st);
    st->raw = transport_open(opt->device, &transport_err);
    if (!st->raw) {
        set_error(err, errcap, "%s",
                  transport_err ? transport_err : "打开网卡失败");
        free(transport_err);
        return -1;
    }
    free(transport_err);
    sleep_ms(300);
    if (!normalize_mac(transport_mac(st->raw), st->source)) {
        set_error(err, errcap, "接口没有有效 MAC: %s", opt->device);
        setup_free(st);
        return -1;
    }
    if (gbk_encode_text(opt->username, &st->identity, &st->identity_len, err,
                        errcap) != 0) {
        setup_free(st);
        return -1;
    }
    if (gbk_encode_text(opt->password, &st->password, &st->password_len, err,
                        errcap) != 0) {
        setup_free(st);
        return -1;
    }
    trimmed = str_trim_dup(opt->service_name ? opt->service_name : "");
    if (gbk_encode_text(trimmed, &st->service, &st->service_len, err, errcap) !=
        0) {
        free(trimmed);
        setup_free(st);
        return -1;
    }
    free(trimmed);
    memset(&st->network, 0, sizeof st->network);
    if (opt->collect)
        opt->collect(opt->ctx, &st->network);
    if (normalize_mac(opt->locked_server ? opt->locked_server : "",
                      st->locked))
        ; /* st->locked is set, otherwise already the empty string */
    else
        st->locked[0] = '\0';
    st->session_nonce = random_hex(16, &st->session_nonce_len);
    return 0;
}

/* ---- tail / frame sending ----------------------------------------- */

static int build_tail_for(session *s, const uint8_t *iv, size_t iv_len,
                          const uint8_t *nonce, size_t nonce_len,
                          const uint8_t *fingerprint, size_t fingerprint_len,
                          uint8_t **out, size_t *outlen, char *err,
                          size_t errcap)
{
    supp_setup *st = &s->setup;
    uint8_t zero_iv[16];
    uint8_t *default_nonce = NULL;
    size_t default_nonce_len = 0;
    uint8_t *default_fp = NULL;
    size_t default_fp_len = 0;
    uint8_t *tail;
    size_t tail_len = 0;
    tail_options options;
    net_info net;
    char *trimmed_static;
    uint8_t static_bytes[256];
    size_t static_len = 0;

    (void)iv_len;
    *out = NULL;
    *outlen = 0;
    if (s->opt.disable_tail)
        return 0;
    memset(zero_iv, 0, sizeof zero_iv);
    if (!iv) {
        iv = zero_iv;
        iv_len = sizeof zero_iv;
    }
    if (!nonce) {
        default_nonce = random_hex(16, &default_nonce_len);
        nonce = default_nonce;
        nonce_len = default_nonce_len;
    }
    if (!fingerprint) {
        default_fp = random_hex(64, &default_fp_len);
        fingerprint = default_fp;
        fingerprint_len = default_fp_len;
    }
    trimmed_static = str_trim_dup(s->opt.static_id ? s->opt.static_id : "");
    if (trimmed_static[0]) {
        static_len = strlen(trimmed_static);
        if (static_len > sizeof static_bytes)
            static_len = sizeof static_bytes;
        memcpy(static_bytes, trimmed_static, static_len);
    }
    free(trimmed_static);

    memset(&net, 0, sizeof net);
    net.ip = st->network.ip;
    net.netmask = st->network.netmask;
    net.gateway = st->network.gateway;
    net.dhcp = st->network.dhcp;
    net.ip_string = st->network.ip_string;
    net.static_id = static_len ? static_bytes : NULL;
    net.static_id_len = static_len;

    memset(&options, 0, sizeof options);
    options.header_flag = 1;
    options.nonce = nonce;
    options.nonce_len = nonce_len;
    options.fingerprint = fingerprint;
    options.fingerprint_len = fingerprint_len;
    options.service_name = st->service;
    options.service_name_len = st->service_len;

    tail = xmalloc(1024);
    if (build_tail(st->identity, st->identity_len, st->password,
                   st->password_len, st->source, &net, iv, &options, tail,
                   1024, &tail_len) != 0) {
        free(tail);
        set_error(err, errcap, "生成私有尾失败");
        free(default_nonce);
        free(default_fp);
        return -1;
    }
    free(default_nonce);
    free(default_fp);
    *out = tail;
    *outlen = tail_len;
    return 0;
}

static int send_burst(supp_setup *st, const uint8_t *frame, size_t len,
                      int repeats)
{
    int i;

    for (i = 0; i < repeats; i++) {
        if (transport_send(st->raw, frame, len) != 0)
            return -1;
    }
    return 0;
}

static int send_control(session *s, uint8_t type, const char *destination,
                        char *err, size_t errcap)
{
    uint8_t *tail = NULL;
    size_t tail_len = 0;
    uint8_t frame[2048];
    size_t frame_len = 0;
    uint8_t zero_iv[16];
    uint8_t zero_fp[128];
    int repeats = s->opt.repeats > 0 ? s->opt.repeats : 3;

    memset(zero_iv, 0, sizeof zero_iv);
    memset(zero_fp, 0, sizeof zero_fp);
    if (build_tail_for(s, zero_iv, sizeof zero_iv, s->setup.session_nonce,
                       s->setup.session_nonce_len, zero_fp, sizeof zero_fp,
                       &tail, &tail_len, err, errcap) != 0)
        return -1;
    if (build_control(s->setup.source, destination, type, tail, tail_len, frame,
                      sizeof frame, &frame_len) != 0) {
        free(tail);
        set_error(err, errcap, "构建控制帧失败");
        return -1;
    }
    free(tail);
    if (send_burst(&s->setup, frame, frame_len, repeats) != 0) {
        set_error(err, errcap, "sendto: %s", go_errno_text(errno));
        return -1;
    }
    return 0;
}

static const char *start_destination(session *s)
{
    return s->setup.locked[0] ? s->setup.locked : RUIJIE_GROUP;
}

/* ---- handled-set --------------------------------------------------- */

typedef struct {
    char **keys;
    int count;
    int cap;
} handled_set;

static void handled_init(handled_set *set)
{
    memset(set, 0, sizeof *set);
}

static void handled_free(handled_set *set)
{
    int i;

    for (i = 0; i < set->count; i++)
        free(set->keys[i]);
    free(set->keys);
    memset(set, 0, sizeof *set);
}

static void handled_reset(handled_set *set)
{
    handled_free(set);
}

static int handled_has(handled_set *set, const char *key)
{
    int i;

    for (i = 0; i < set->count; i++) {
        if (str_eq(set->keys[i], key))
            return 1;
    }
    return 0;
}

static void handled_add(handled_set *set, const char *key)
{
    if (set->count == set->cap) {
        set->cap = set->cap ? set->cap * 2 : 16;
        set->keys = xrealloc(set->keys, (size_t)set->cap * sizeof *set->keys);
    }
    set->keys[set->count++] = xstrdup(key);
}

/* ---- result -------------------------------------------------------- */

static void result_set(session *s, supp_result *result, int kind,
                       const char *server, int connected, int authenticated,
                       const private_props *props, char *const *messages,
                       int message_count, const char *err)
{
    memset(result, 0, sizeof *result);
    result->kind = kind;
    snprintf(result->server_mac, sizeof result->server_mac, "%s",
             server ? server : "");
    snprintf(result->source_mac, sizeof result->source_mac, "%s",
             s->setup.source);
    result->connected = connected;
    result->authenticated = authenticated;
    result->messages = copy_messages(messages, message_count,
                                     &result->message_count);
    if (props) {
        private_props_copy(&result->properties, props);
        result->has_properties = 1;
        result->reauth_interval =
            reauth_from_server(props, (int)s->opt.reauth_interval);
    } else {
        result->reauth_interval = (int)s->opt.reauth_interval;
    }
    if (err)
        snprintf(result->err, sizeof result->err, "%s", err);
}

void supp_result_free(supp_result *result)
{
    free_messages(result->messages, result->message_count);
    if (result->has_properties)
        private_props_free(&result->properties);
    memset(result, 0, sizeof *result);
}

/* ---- event waiting ------------------------------------------------- */

typedef struct {
    int canceled;
    int frame_ready;
    int frame_closed;
    int command_ready;
    char command[24];
    uint8_t frame[4096];
    size_t frame_len;
} wait_outcome;

static void drain_fd(int fd)
{
    char buffer[64];

    while (read(fd, buffer, sizeof buffer) > 0)
        ;
}

/* Polls the raw socket, the control wake pipe and the cancel pipe. */
static void wait_activity(session *s, double timeout_s, wait_outcome *out)
{
    struct pollfd fds[3];
    int count = 0;
    int ready;
    int timeout;

    memset(out, 0, sizeof *out);
    if (timeout_s < 0)
        timeout_s = 0;
    if (timeout_s > 3600)
        timeout_s = 3600;
    timeout = (int)(timeout_s * 1000.0);
    fds[count].fd = transport_fd(s->setup.raw);
    fds[count].events = POLLIN;
    count++;
    if (s->opt.wake_fd >= 0) {
        fds[count].fd = s->opt.wake_fd;
        fds[count].events = POLLIN;
        count++;
    }
    if (s->opt.cancel_fd >= 0) {
        fds[count].fd = s->opt.cancel_fd;
        fds[count].events = POLLIN;
        count++;
    }
    ready = poll(fds, (nfds_t)count, timeout);
    if (ready <= 0)
        return;
    for (int i = 0; i < count; i++) {
        if (!(fds[i].revents & (POLLIN | POLLHUP | POLLERR)))
            continue;
        if (fds[i].fd == s->opt.cancel_fd) {
            out->canceled = 1;
            drain_fd(fds[i].fd);
        } else if (fds[i].fd == s->opt.wake_fd) {
            drain_fd(fds[i].fd);
            if (s->opt.commands &&
                control_queue_pop(s->opt.commands, out->command,
                                  sizeof out->command)) {
                out->command_ready = 1;
                control_queue_rearm(s->opt.commands);
            }
        } else if (fds[i].fd == transport_fd(s->setup.raw)) {
            int rc = transport_recv(s->setup.raw, out->frame,
                                    sizeof out->frame, &out->frame_len, 0);
            if (rc == 1)
                out->frame_ready = 1;
            else if (rc < 0)
                out->frame_closed = 1;
        }
    }
}

static int command_is(const char *command, const char *name)
{
    return command && command[0] && str_eq(command, name);
}

/* ---- heartbeat ----------------------------------------------------- */

static int mac_to_bytes(const char *mac, uint8_t out[6])
{
    char normalized[18];
    int i;

    if (!normalize_mac(mac, normalized))
        return -1;
    for (i = 0; i < 6; i++) {
        int hi = normalized[i * 3] <= '9' ? normalized[i * 3] - '0'
                                          : normalized[i * 3] - 'a' + 10;
        int lo = normalized[i * 3 + 1] <= '9' ? normalized[i * 3 + 1] - '0'
                                              : normalized[i * 3 + 1] - 'a' + 10;

        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

typedef struct {
    session *s;
} dircomm_log_ctx;

static void dircomm_log(void *ctx, const char *message)
{
    session *s = ctx;

    session_log(s, "%s", message);
}

static void heartbeat_stop(session *s, dircomm_monitor **monitor)
{
    (void)s;
    if (*monitor) {
        dircomm_stop(*monitor);
        *monitor = NULL;
    }
}

static void heartbeat_start(session *s, dircomm_monitor **monitor,
                            const private_props *props, int has_props,
                            const network_info *network)
{
    const uint8_t *key;
    const uint8_t *iv;
    size_t key_len = 0;
    size_t iv_len = 0;
    long long server_ip = 0;
    long long port = 0;
    long long hello = 0;
    long long client_port = 0;
    double interval_seconds;
    int interval_ms;
    uint8_t mac[6];
    uint8_t ip[4];
    char server[64];
    char err[256];
    struct in_addr address;

    heartbeat_stop(s, monitor);
    if (!s->opt.heartbeat || !has_props || !props)
        return;
    key = private_prop_raw(props, 92, &key_len);
    iv = private_prop_raw(props, 93, &iv_len);
    if (!key || key_len != 8 || !iv || iv_len != 8 ||
        !private_prop_number(props, 91, &server_ip) ||
        !private_prop_number(props, 90, &port))
        return;
    if (dircomm_parse_server_address((uint32_t)server_ip, port, server,
                                     sizeof server, err, sizeof err) != 0) {
        session_log(s, "SAM 心跳未启动: %s", err);
        return;
    }
    if (mac_to_bytes(s->setup.source, mac) != 0) {
        session_log(s, "SAM 心跳未启动: MAC \"%s\": 地址无效",
                    s->setup.source);
        return;
    }
    if (inet_pton(AF_INET, network->ip, &address) != 1) {
        session_log(s, "SAM 心跳未启动: IP \"%s\" 不可用", network->ip);
        return;
    }
    memcpy(ip, &address.s_addr, 4);

    interval_seconds = s->opt.heartbeat_interval;
    if (private_prop_number(props, 89, &hello) && hello > 0)
        interval_seconds = (double)hello;
    if (interval_seconds <= 0)
        interval_seconds = DIRCOMM_DEFAULT_INTERVAL_MS / 1000.0;
    interval_ms = (int)(interval_seconds * 1000.0);
    {
        int local_port = 0;

        if (private_prop_number(props, 110, &client_port))
            local_port = (int)client_port;
        *monitor = dircomm_start(s->setup.service, s->setup.service_len, ip,
                                 mac, key, iv, server, local_port, interval_ms,
                                 dircomm_log, s, s->opt.wake_fd, err,
                                 sizeof err);
        if (!*monitor) {
            session_log(s, "SAM 心跳未启动: %s", err);
            return;
        }
    }
    {
        char duration[32];

        format_duration_go(interval_seconds, duration, sizeof duration);
        session_log(s, "SAM 心跳已启动: %s 每 %s", server, duration);
    }
}

/* ---- EAP-MD5 ------------------------------------------------------- */

typedef struct {
    session *s;
    supp_timer auth;
    supp_timer start;
    supp_timer reauth;
    supp_timer check;
    supp_timer quiet;
    int authenticated;
    int connected;
    char server[18];
    private_props props;
    int has_props;
    int start_sent;
    handled_set handled;
    dircomm_monitor *heartbeat;
    int stop_kind; /* -1 while running */
    char stop_err[256];
} md5_state;

static void md5_set_props(md5_state *ms, private_props *props)
{
    if (ms->has_props) {
        private_props_free(&ms->props);
        ms->has_props = 0;
    }
    if (props) {
        ms->props = *props;
        ms->has_props = 1;
        free(props);
    }
}

static void md5_clear_props(md5_state *ms)
{
    if (ms->has_props) {
        private_props_free(&ms->props);
        ms->has_props = 0;
    }
}

/* sendStart announces the discovery state, exactly like Go's closure. */
static int md5_start_with_status(md5_state *ms)
{
    session *s = ms->s;
    char err[256];

    if (send_control(s, 1, start_destination(s), err, sizeof err) != 0) {
        ms->stop_kind = SUPP_TRANSPORT;
        snprintf(ms->stop_err, sizeof ms->stop_err, "%s", err);
        return -1;
    }
    if (!s->setup.locked[0])
        session_status(s, "authenticating", "正在寻找认证服务器...", "");
    else {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "正在请求锁定的认证服务器 %s ...", s->setup.locked);
        session_status(s, "authenticating", text.data, "");
        sbuf_free(&text);
    }
    return 0;
}

static void md5_start_reauth_timer(md5_state *ms)
{
    session *s = ms->s;
    int interval = reauth_from_server(ms->has_props ? &ms->props : NULL,
                                      (int)s->opt.reauth_interval);

    if (s->opt.proactive_reauth && s->opt.preempt && interval > 0)
        timer_arm(&ms->reauth, interval);
    else
        timer_cancel(&ms->reauth);
}

static void md5_start_check_timer(md5_state *ms)
{
    session *s = ms->s;

    if (s->opt.autoguard && s->opt.probe && s->opt.check_interval > 0)
        timer_arm(&ms->check, s->opt.check_interval);
    else
        timer_cancel(&ms->check);
}

static int md5_restart(md5_state *ms, const char *message)
{
    session *s = ms->s;
    char err[256];

    heartbeat_stop(s, &ms->heartbeat);
    ms->authenticated = 0;
    ms->connected = 0;
    ms->server[0] = '\0';
    ms->start_sent = 1;
    timer_cancel(&ms->reauth);
    handled_reset(&ms->handled);
    md5_clear_props(ms);
    /* Go skips the logoff here when logoff_first=0 (NoLogoffFirst);
     * sending it unconditionally deauthorizes the port on every retry. */
    if (!s->opt.no_logoff_first) {
        if (send_control(s, 2, STANDARD_GROUP, err, sizeof err) != 0) {
            ms->stop_kind = SUPP_TRANSPORT;
            snprintf(ms->stop_err, sizeof ms->stop_err, "%s", err);
            return -1;
        }
        sleep_ms(100);
    }
    if (send_control(s, 1, start_destination(s), err, sizeof err) != 0) {
        ms->stop_kind = SUPP_TRANSPORT;
        snprintf(ms->stop_err, sizeof ms->stop_err, "%s", err);
        return -1;
    }
    timer_arm(&ms->auth, s->opt.timeout);
    timer_arm(&ms->start, s->opt.start_timeout);
    session_status(s, "authenticating", message, "");
    return 0;
}

/* Handles one inbound frame; returns 0, or sets stop_kind and returns 1. */
static int md5_handle_frame(md5_state *ms, const uint8_t *frame, size_t len)
{
    session *s = ms->s;
    char from[18];
    uint8_t code = 0;
    uint8_t identifier = 0;
    const uint8_t *eap = NULL;
    size_t eap_len = 0;

    if (len < 18)
        return 0;
    snprintf(from, sizeof from, "%02x:%02x:%02x:%02x:%02x:%02x", frame[6],
             frame[7], frame[8], frame[9], frame[10], frame[11]);
    /* try_parse_eap returns 0 on success (Go's TryParseEAP returns ok=true);
     * the inverted Go-style !ok check here silently dropped every inbound
     * frame, which is why MD5 never saw the server's Request/Identity. */
    if (try_parse_eap(frame, len, &code, &identifier, &eap, &eap_len) != 0)
        return 0;
    ms->connected = 1;
    snprintf(ms->server, sizeof ms->server, "%s", from);

    switch (code) {
    case 3: { /* EAP-Success */
        private_props *props = capture_properties(eap, eap_len);
        char **messages;
        int message_count = 0;
        char message[1024] = "认证成功";

        md5_set_props(ms, props);
        if (ms->has_props)
            log_server_properties(s, &ms->props);
        messages = messages_from(eap, eap_len, &ms->props, &message_count);
        {
            int i;

            for (i = 0; i < message_count; i++)
                session_log(s, "服务器消息: %s", messages[i]);
        }
        ms->authenticated = 1;
        handled_reset(&ms->handled);
        timer_cancel(&ms->auth);
        timer_cancel(&ms->start);
        md5_start_reauth_timer(ms);
        md5_start_check_timer(ms);
        heartbeat_start(s, &ms->heartbeat, &ms->props, ms->has_props,
                        &s->setup.network);
        if (message_count > 0) {
            char *joined = messages_joined(messages, message_count);

            snprintf(message, sizeof message, "认证成功: %s", joined);
            free(joined);
        }
        session_status(s, "authenticated", message, from);
        free_messages(messages, message_count);
        return 0;
    }
    case 4: { /* EAP-Failure */
        private_props *props = capture_properties(eap, eap_len);
        char **messages;
        int message_count = 0;
        char message[1024];

        md5_set_props(ms, props);
        if (ms->has_props)
            log_server_properties(s, &ms->props);
        messages = messages_from(eap, eap_len, &ms->props, &message_count);
        if (message_count > 0) {
            char *joined = messages_joined(messages, message_count);

            snprintf(message, sizeof message, "%s", joined);
            free(joined);
        } else {
            snprintf(message, sizeof message, "认证失败（服务器未返回可读原因）");
        }
        session_status(s, "error", message, from);
        result_set(s, s->result, SUPP_FAILURE, from, 1, ms->authenticated,
                   ms->has_props ? &ms->props : NULL, messages, message_count,
                   NULL);
        free_messages(messages, message_count);
        ms->stop_kind = SUPP_FAILURE;
        return 1;
    }
    case 1: { /* EAP-Request */
        uint8_t eap_type;
        char key[4096];
        size_t key_len;
        uint8_t response[1024 + 1024];
        size_t response_len = 0;
        uint8_t *tail = NULL;
        size_t tail_len = 0;
        char err[256];
        uint8_t out_frame[4096];
        size_t out_len = 0;

        if (eap_len < 5)
            return 0;
        eap_type = eap[4];
        snprintf(key, sizeof key, "%d:%d:", identifier, eap_type);
        key_len = strlen(key);
        {
            size_t i;
            size_t body = eap_len - 5;

            if (key_len + body * 2 + 1 >= sizeof key)
                body = (sizeof key - key_len - 1) / 2;
            for (i = 0; i < body; i++)
                snprintf(key + key_len + i * 2, 3, "%02x", eap[5 + i]);
            key[key_len + body * 2] = '\0';
        }
        if (handled_has(&ms->handled, key))
            return 0;
        if (ms->authenticated) {
            ms->authenticated = 0;
            timer_arm(&ms->auth, s->opt.timeout);
            session_status(s, "authenticating", "服务器发起重认证...", from);
        }
        if (eap_type == EAP_IDENTITY) {
            uint8_t zero_iv[16];

            memset(zero_iv, 0, sizeof zero_iv);
            if (build_tail_for(s, zero_iv, sizeof zero_iv,
                               s->setup.session_nonce,
                               s->setup.session_nonce_len, NULL, 0, &tail,
                               &tail_len, err, sizeof err) != 0) {
                result_set(s, s->result, SUPP_FAILURE, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, err);
                ms->stop_kind = SUPP_FAILURE;
                return 1;
            }
            session_status(s, "authenticating", "已连接认证服务器，提交用户身份...",
                           from);
            response_len = identity_response(
                identifier, s->setup.identity, s->setup.identity_len, response,
                sizeof response);
        } else if (eap_type == EAP_MD5) {
            if (eap_len < 6 || eap[5] != 16 || eap_len < 6 + 16) {
                session_status(s, "error", "服务器 MD5 Challenge 格式不完整",
                               from);
                result_set(s, s->result, SUPP_FAILURE, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, "服务器 MD5 Challenge 格式不完整");
                ms->stop_kind = SUPP_FAILURE;
                return 1;
            }
            if (build_tail_for(s, eap + 6, 16, NULL, 0, NULL, 0, &tail,
                               &tail_len, err, sizeof err) != 0) {
                result_set(s, s->result, SUPP_FAILURE, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, err);
                ms->stop_kind = SUPP_FAILURE;
                return 1;
            }
            session_status(s, "authenticating", "正在进行 EAP-MD5 认证...", from);
            response_len = md5_response(identifier, s->setup.password,
                                        s->setup.password_len, eap + 6, 16,
                                        s->setup.identity,
                                        s->setup.identity_len, response,
                                        sizeof response);
        } else {
            char text[128];

            snprintf(text, sizeof text, "服务器请求了未实现的 EAP 类型: %d",
                     eap_type);
            session_status(s, "error", text, from);
            result_set(s, s->result, SUPP_FAILURE, from, 1, ms->authenticated,
                       ms->has_props ? &ms->props : NULL, NULL, 0, text);
            ms->stop_kind = SUPP_FAILURE;
            return 1;
        }
        if (response_len == 0) {
            free(tail);
            result_set(s, s->result, SUPP_FAILURE, from, 1, ms->authenticated,
                       ms->has_props ? &ms->props : NULL, NULL, 0,
                       "构建响应失败");
            ms->stop_kind = SUPP_FAILURE;
            return 1;
        }
        handled_add(&ms->handled, key);
        sleep_ms((int)(s->opt.response_delay * 1000.0));
        {
            size_t total = response_len + tail_len;

            if (total > sizeof response) {
                free(tail);
                result_set(s, s->result, SUPP_FAILURE, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, "构建响应失败");
                ms->stop_kind = SUPP_FAILURE;
                return 1;
            }
            if (tail_len)
                memcpy(response + response_len, tail, tail_len);
            free(tail);
            if (build_frame(s->setup.source, from, response, total, NULL, 0,
                            out_frame, sizeof out_frame, &out_len) != 0) {
                result_set(s, s->result, SUPP_FAILURE, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, "构建认证帧失败");
                ms->stop_kind = SUPP_FAILURE;
                return 1;
            }
        }
        {
            int repeats = s->opt.repeats > 0 ? s->opt.repeats : 3;

            if (send_burst(&s->setup, out_frame, out_len, repeats) != 0) {
                result_set(s, s->result, SUPP_TRANSPORT, from, 1,
                           ms->authenticated, ms->has_props ? &ms->props : NULL,
                           NULL, 0, "sendto: 发送失败");
                ms->stop_kind = SUPP_TRANSPORT;
                return 1;
            }
        }
        return 0;
    }
    default:
        return 0;
    }
}

static void run_eapmd5(session *s)
{
    supp_setup *st = &s->setup;
    md5_state ms;
    char err[256];
    int quiet_enabled;

    memset(&ms, 0, sizeof ms);
    ms.s = s;
    ms.stop_kind = -1;
    if (setup_open(st, &s->opt, err, sizeof err) != 0) {
        result_set(s, s->result, SUPP_TRANSPORT, "", 0, 0, NULL, NULL, 0, err);
        return;
    }
    handled_init(&ms.handled);

    if (!s->opt.no_logoff_first) {
        session_status(s, "authenticating", "正在清理可能存在的旧会话...", "");
        if (send_control(s, 2, STANDARD_GROUP, err, sizeof err) != 0) {
            result_set(s, s->result, SUPP_TRANSPORT, "", 0, 0, NULL, NULL, 0,
                       err);
            goto done;
        }
        sleep_ms(100);
    }
    if (md5_start_with_status(&ms) != 0) {
        result_set(s, s->result, SUPP_TRANSPORT, "", 0, 0, NULL, NULL, 0,
                   ms.stop_err);
        goto done;
    }
    ms.start_sent = 1;
    timer_arm(&ms.auth, s->opt.timeout);
    timer_arm(&ms.start, s->opt.start_timeout);
    quiet_enabled = s->opt.quiet != NULL;
    if (quiet_enabled)
        timer_arm_ms(&ms.quiet, 30000);

    while (ms.stop_kind < 0) {
        wait_outcome outcome;
        double now;
        double next = 3600.0;
        double wait_s;

        now = now_monotonic();
        if (ms.auth.active && ms.auth.when - now < next)
            next = ms.auth.when - now;
        if (ms.start.active && ms.start.when - now < next)
            next = ms.start.when - now;
        if (ms.reauth.active && ms.reauth.when - now < next)
            next = ms.reauth.when - now;
        if (ms.check.active && ms.check.when - now < next)
            next = ms.check.when - now;
        if (quiet_enabled && ms.quiet.active && ms.quiet.when - now < next)
            next = ms.quiet.when - now;
        if (next < 0)
            next = 0;
        if (next > 60)
            next = 60;
        wait_s = next;

        wait_activity(s, wait_s, &outcome);
        if (outcome.canceled && !outcome.command_ready) {
            if (s->opt.logoff_on_stop)
                send_control(s, 2, STANDARD_GROUP, err, sizeof err);
            result_set(s, s->result, SUPP_CANCELED, ms.server, ms.connected,
                       ms.authenticated, ms.has_props ? &ms.props : NULL, NULL,
                       0, NULL);
            break;
        }
        if (outcome.command_ready) {
            if (command_is(outcome.command, "auth") ||
                command_is(outcome.command, "resume")) {
                if (md5_restart(&ms, "正在重新认证...") != 0) {
                    result_set(s, s->result, SUPP_TRANSPORT, ms.server,
                               ms.connected, ms.authenticated,
                               ms.has_props ? &ms.props : NULL, NULL, 0,
                               ms.stop_err);
                    break;
                }
            } else if (command_is(outcome.command, "logoff")) {
                send_control(s, 2, STANDARD_GROUP, err, sizeof err);
                session_status(s, "idle", "已发送 EAPOL-Logoff", ms.server);
                result_set(s, s->result, SUPP_LOGOFF, ms.server, ms.connected,
                           ms.authenticated, ms.has_props ? &ms.props : NULL,
                           NULL, 0, NULL);
                break;
            } else if (command_is(outcome.command, "pause")) {
                send_control(s, 2, STANDARD_GROUP, err, sizeof err);
                session_status(s, "paused", "认证已暂停", ms.server);
                result_set(s, s->result, SUPP_PAUSED, ms.server, ms.connected,
                           ms.authenticated, ms.has_props ? &ms.props : NULL,
                           NULL, 0, NULL);
                break;
            } else if (command_is(outcome.command, "reload")) {
                result_set(s, s->result, SUPP_RELOAD, ms.server, ms.connected,
                           ms.authenticated, ms.has_props ? &ms.props : NULL,
                           NULL, 0, NULL);
                break;
            }
        }

        now = now_monotonic();
        if (quiet_enabled && timer_expired(&ms.quiet, now)) {
            timer_arm_ms(&ms.quiet, 30000);
            if (session_quiet(s)) {
                session_status(s, "paused", "校园网认证关闭时段，暂停认证",
                               ms.server);
                result_set(s, s->result, SUPP_QUIET, ms.server, ms.connected,
                           ms.authenticated, ms.has_props ? &ms.props : NULL,
                           NULL, 0, NULL);
                break;
            }
        }
        if (timer_expired(&ms.auth, now)) {
            if (!ms.authenticated) {
                if (ms.server[0] == '\0') {
                    session_status(s, "retrying", "未找到认证服务器", "");
                    result_set(s, s->result, SUPP_NOSERVER, "", 0, 0,
                               ms.has_props ? &ms.props : NULL, NULL, 0, NULL);
                    break;
                }
                session_status(s, "retrying", "认证超时，服务器未返回最终结果",
                               ms.server);
                result_set(s, s->result, SUPP_TIMEOUT, ms.server, 1, 0,
                           ms.has_props ? &ms.props : NULL, NULL, 0, NULL);
                break;
            }
        }
        if (timer_expired(&ms.start, now)) {
            if (!ms.authenticated && ms.server[0] == '\0') {
                int retries = s->opt.retries > 0 ? s->opt.retries : 4;

                if (ms.start_sent >= retries) {
                    session_status(s, "retrying", "未找到认证服务器", "");
                    result_set(s, s->result, SUPP_NOSERVER, "", 0, 0,
                               ms.has_props ? &ms.props : NULL, NULL, 0, NULL);
                    break;
                }
                if (send_control(s, 1, start_destination(s), err, sizeof err) !=
                    0) {
                    result_set(s, s->result, SUPP_TRANSPORT, ms.server,
                               ms.connected, ms.authenticated,
                               ms.has_props ? &ms.props : NULL, NULL, 0, err);
                    break;
                }
                ms.start_sent++;
                timer_arm(&ms.start, s->opt.start_timeout);
            }
        }
        if (timer_expired(&ms.reauth, now)) {
            if (ms.authenticated && s->opt.preempt) {
                if (md5_restart(&ms, "定时重认证...") != 0) {
                    result_set(s, s->result, SUPP_TRANSPORT, ms.server,
                               ms.connected, ms.authenticated,
                               ms.has_props ? &ms.props : NULL, NULL, 0,
                               ms.stop_err);
                    break;
                }
            }
            timer_cancel(&ms.reauth);
        }
        if (timer_expired(&ms.check, now)) {
            if (s->opt.autoguard && s->opt.probe && !session_probe(s)) {
                if (md5_restart(&ms, "检测到掉线，重新认证...") != 0) {
                    result_set(s, s->result, SUPP_TRANSPORT, ms.server,
                               ms.connected, ms.authenticated,
                               ms.has_props ? &ms.props : NULL, NULL, 0,
                               ms.stop_err);
                    break;
                }
            }
            md5_start_check_timer(&ms);
        }
        if (ms.heartbeat) {
            dircomm_event event;

            if (dircomm_pop_event(ms.heartbeat, &event)) {
                if (event.reauth) {
                    session_log(s, "%s", event.message);
                    if (md5_restart(&ms, "SAM 直通心跳超时，重新认证...") != 0) {
                        result_set(s, s->result, SUPP_TRANSPORT, ms.server,
                                   ms.connected, ms.authenticated,
                                   ms.has_props ? &ms.props : NULL, NULL, 0,
                                   ms.stop_err);
                        break;
                    }
                }
            }
        }
        if (outcome.frame_closed) {
            result_set(s, s->result, SUPP_TRANSPORT, ms.server, ms.connected,
                       ms.authenticated, ms.has_props ? &ms.props : NULL, NULL,
                       0, "网卡读取结束");
            break;
        }
        if (outcome.frame_ready) {
            if (md5_handle_frame(&ms, outcome.frame, outcome.frame_len) != 0)
                break;
        }
    }

done:
    heartbeat_stop(s, &ms.heartbeat);
    handled_free(&ms.handled);
    md5_clear_props(&ms);
    setup_free(st);
}

/* ---- PEAP / EAP-TLS ------------------------------------------------ */

typedef struct {
    session *s;
    char server[18];
    int connected;
    int outer_success;
    char outer_failure[64];
    uint8_t last_identifier;
    char **messages;
    int message_count;
    private_props properties;
    int has_properties;
    int have_command;
    char command[24];
    int canceled;
} tunnel_state;

static int tunnel_send_control(tunnel_state *ts, uint8_t type, char *err,
                               size_t errcap)
{
    const char *destination = RUIJIE_GROUP;
    char local_err[256];

    if (type == 2)
        destination = STANDARD_GROUP;
    else if (type == 1 && ts->s->setup.locked[0])
        destination = ts->s->setup.locked;
    if (send_control(ts->s, type, destination, local_err, sizeof local_err) !=
        0) {
        set_error(err, errcap, "%s", local_err);
        return -1;
    }
    return 0;
}

static int tunnel_send_eap(tunnel_state *ts, const uint8_t *eap, size_t len,
                           const uint8_t *tail, size_t tail_len, char *err,
                           size_t errcap)
{
    uint8_t frame[4096];
    size_t frame_len = 0;
    int repeats = ts->s->opt.repeats > 0 ? ts->s->opt.repeats : 3;
    int i;

    if (!ts->server[0]) {
        set_error(err, errcap, "传输通道尚未启动");
        return -1;
    }
    if (build_frame(ts->s->setup.source, ts->server, eap, len, tail, tail_len,
                    frame, sizeof frame, &frame_len) != 0) {
        set_error(err, errcap, "构建认证帧失败");
        return -1;
    }
    for (i = 0; i < repeats; i++) {
        if (transport_send(ts->s->setup.raw, frame, frame_len) != 0) {
            set_error(err, errcap, "sendto: %s", go_errno_text(errno));
            return -1;
        }
    }
    return 0;
}

static void tunnel_record_outer(tunnel_state *ts, const uint8_t *packet,
                                size_t len)
{
    session *s = ts->s;
    private_props *props = capture_properties(packet, len);
    char **messages;
    int message_count = 0;

    messages = messages_from(packet, len, props, &message_count);
    if (packet[0] == 3) {
        ts->outer_success = 1;
    } else {
        snprintf(ts->outer_failure, sizeof ts->outer_failure, "EAP-Failure");
    }
    if (message_count > 0) {
        free_messages(ts->messages, ts->message_count);
        ts->messages = copy_messages(messages, message_count,
                                     &ts->message_count);
    }
    free_messages(messages, message_count);
    if (props) {
        if (ts->has_properties)
            private_props_free(&ts->properties);
        ts->properties = *props;
        ts->has_properties = 1;
        free(props);
        {
            int i;

            for (i = 0; i < ts->properties.property_count; i++) {
                priv_property *property = &ts->properties.properties[i];

                if (property->type == 86 || property->type == 83 ||
                    property->type == 82) {
                    char *value = private_prop_display(property);
                    sbuf text;

                    sbuf_init(&text);
                    sbuf_addf(&text, "服务器属性: %s=%s", property->name,
                              value);
                    session_status(s, "authenticating", text.data, "");
                    sbuf_free(&text);
                    free(value);
                }
            }
        }
        if (ts->properties.error_count > 0) {
            sbuf joined;
            int i;

            sbuf_init(&joined);
            for (i = 0; i < ts->properties.error_count; i++) {
                if (i)
                    sbuf_add(&joined, "; ");
                sbuf_add(&joined, ts->properties.errors[i]);
            }
            {
                sbuf text;

                sbuf_init(&text);
                sbuf_addf(&text, "服务器私有属性解析告警: %s", joined.data);
                session_status(s, "authenticating", text.data, "");
                sbuf_free(&text);
            }
            sbuf_free(&joined);
        }
    }
}

/* Returns 0 with a malloc'd packet, or -1 with err set. A timeout yields
 * *packet == NULL and a successful return (the callers translate it). */
static int tunnel_next_eap(tunnel_state *ts, double deadline, uint8_t **packet,
                           size_t *packet_len, char *err, size_t errcap)
{
    session *s = ts->s;

    *packet = NULL;
    *packet_len = 0;
    for (;;) {
        wait_outcome outcome;
        double remaining;

        if (ts->canceled) {
            set_error(err, errcap, "context canceled");
            return -1;
        }
        remaining = deadline - now_monotonic();
        if (remaining <= 0)
            return 0;
        wait_activity(s, remaining, &outcome);
        if (outcome.canceled && !outcome.command_ready) {
            ts->canceled = 1;
            set_error(err, errcap, "context canceled");
            return -1;
        }
        if (outcome.frame_closed) {
            set_error(err, errcap, "网卡读取结束");
            return -1;
        }
        if (outcome.command_ready) {
            ts->have_command = 1;
            snprintf(ts->command, sizeof ts->command, "%s", outcome.command);
            ts->canceled = 1;
            set_error(err, errcap, "context canceled");
            return -1;
        }
        if (!outcome.frame_ready)
            continue;
        if (outcome.frame_len < 18)
            continue;
        {
            char from[18];
            uint8_t code = 0;
            uint8_t identifier = 0;
            const uint8_t *eap = NULL;
            size_t eap_len = 0;

            snprintf(from, sizeof from, "%02x:%02x:%02x:%02x:%02x:%02x",
                     outcome.frame[6], outcome.frame[7], outcome.frame[8],
                     outcome.frame[9], outcome.frame[10], outcome.frame[11]);
            if (str_eq(from, s->setup.source))
                continue;
            if (s->setup.locked[0] && !str_eq(from, s->setup.locked))
                continue;
            if (try_parse_eap(outcome.frame, outcome.frame_len, &code,
                              &identifier, &eap, &eap_len) != 0)
                continue;
            if (!ts->server[0])
                snprintf(ts->server, sizeof ts->server, "%s", from);
            ts->connected = 1;
            ts->last_identifier = identifier;
            *packet = xmalloc(eap_len ? eap_len : 1);
            memcpy(*packet, eap, eap_len);
            *packet_len = eap_len;
            return 0;
        }
    }
}

static int tunnel_start(void *ctx, const char *identity, const uint8_t *tail,
                        size_t tail_len, uint8_t **packet, size_t *len,
                        char *err, size_t errcap)
{
    tunnel_state *ts = ctx;
    session *s = ts->s;
    double deadline = now_monotonic() + s->opt.timeout;

    *packet = NULL;
    *len = 0;
    if (!s->opt.no_logoff_first) {
        if (tunnel_send_control(ts, 2, err, errcap) != 0)
            return -1;
        sleep_ms(100);
    }
    if (tunnel_send_control(ts, 1, err, errcap) != 0)
        return -1;
    if (!s->setup.locked[0])
        session_status(s, "authenticating", "正在寻找认证服务器...", "");
    else {
        sbuf text;

        sbuf_init(&text);
        sbuf_addf(&text, "正在请求锁定的认证服务器 %s ...", s->setup.locked);
        session_status(s, "authenticating", text.data, "");
        sbuf_free(&text);
    }
    for (;;) {
        uint8_t *incoming = NULL;
        size_t incoming_len = 0;

        if (tunnel_next_eap(ts, deadline, &incoming, &incoming_len, err,
                            errcap) != 0)
            return -1;
        if (!incoming) {
            set_error(err, errcap, "未收到 EAP Identity 请求");
            return -1;
        }
        if (incoming[0] == 3 || incoming[0] == 4) {
            int outer_ok = incoming[0] == 3;

            tunnel_record_outer(ts, incoming, incoming_len);
            free(incoming);
            set_error(err, errcap, "%s",
                      outer_ok ? "服务器在 PEAP 开始前返回 EAP-Success"
                               : "服务器在 PEAP 开始前返回 EAP-Failure");
            return -1;
        }
        if (incoming[0] == 1 && incoming_len >= 5 &&
            incoming[4] == EAP_IDENTITY) {
            uint8_t response[512];
            size_t response_len;

            session_status(s, "authenticating", "收到 Identity 请求，提交用户身份",
                           ts->server);
            response_len = identity_response(incoming[1], (const uint8_t *)identity,
                                             strlen(identity), response,
                                             sizeof response);
            free(incoming);
            if (response_len == 0) {
                set_error(err, errcap, "构建身份响应失败");
                return -1;
            }
            if (tunnel_send_eap(ts, response, response_len, tail, tail_len, err,
                                errcap) != 0)
                return -1;
            break;
        }
        free(incoming);
    }
    for (;;) {
        if (tunnel_next_eap(ts, deadline, packet, len, err, errcap) != 0)
            return -1;
        if (!*packet) {
            set_error(err, errcap, "未收到 PEAP/EAP-TLS 请求");
            return -1;
        }
        if ((*packet)[0] == 3 || (*packet)[0] == 4) {
            tunnel_record_outer(ts, *packet, *len);
            return 0;
        }
        if ((*packet)[0] == 1 && *len >= 5)
            return 0;
        free(*packet);
        *packet = NULL;
    }
}

static int tunnel_exchange(void *ctx, uint8_t *packet, size_t len,
                           const uint8_t *tail, size_t tail_len,
                           uint8_t **next, size_t *nextlen, char *err,
                           size_t errcap)
{
    tunnel_state *ts = ctx;
    double deadline;

    *next = NULL;
    *nextlen = 0;
    if (len >= 2)
        packet[1] = ts->last_identifier;
    if (tunnel_send_eap(ts, packet, len, tail, tail_len, err, errcap) != 0)
        return -1;
    deadline = now_monotonic() + ts->s->opt.timeout;
    if (tunnel_next_eap(ts, deadline, next, nextlen, err, errcap) != 0)
        return -1;
    if (!*next) {
        set_error(err, errcap, "未收到服务器 EAP 响应");
        return -1;
    }
    if ((*next)[0] == 3 || (*next)[0] == 4)
        tunnel_record_outer(ts, *next, *nextlen);
    return 0;
}

static const char *tunnel_source_mac(void *ctx)
{
    tunnel_state *ts = ctx;

    return ts->s->setup.source;
}

static const char *tunnel_server_mac(void *ctx)
{
    tunnel_state *ts = ctx;

    return ts->server;
}

static int tunnel_outer_success(void *ctx)
{
    tunnel_state *ts = ctx;

    return ts->outer_success;
}

static const char *tunnel_outer_failure(void *ctx)
{
    tunnel_state *ts = ctx;

    return ts->outer_failure;
}

typedef struct {
    peap_result session;
    int connected;
    char server[18];
    char **messages;
    int message_count;
    private_props properties;
    int has_properties;
    int canceled;
    int have_command;
    char command[24];
} tunnel_attempt;

static void attempt_free(tunnel_attempt *attempt)
{
    free_messages(attempt->messages, attempt->message_count);
    if (attempt->has_properties)
        private_props_free(&attempt->properties);
    peap_result_free(&attempt->session);
    memset(attempt, 0, sizeof *attempt);
}

static void attempt_tunnel(session *s, const uint8_t *identity_tail,
                           size_t identity_tail_len, tunnel_attempt *attempt)
{
    tunnel_state ts;
    peap_options options;
    peap_transport transport;
    double tunnel_timeout;
    int i;

    memset(&ts, 0, sizeof ts);
    ts.s = s;
    memset(&options, 0, sizeof options);
    options.mode = auth_method_tunnel_mode(auth_method_parse(s->opt.auth_mode));
    options.user_name = s->opt.username;
    options.password = s->opt.password;
    options.max_fragment_bytes = 1200;
    tunnel_timeout = 2 * s->opt.timeout;
    if (tunnel_timeout < 5)
        tunnel_timeout = 5;
    options.timeout = tunnel_timeout;
    options.identity_tail = identity_tail;
    options.identity_tail_len = identity_tail_len;

    memset(&transport, 0, sizeof transport);
    transport.ctx = &ts;
    transport.source_mac = tunnel_source_mac;
    transport.server_mac = tunnel_server_mac;
    transport.outer_success = tunnel_outer_success;
    transport.outer_failure = tunnel_outer_failure;
    transport.start = tunnel_start;
    transport.exchange = tunnel_exchange;

    memset(attempt, 0, sizeof *attempt);
    peap_result_init(&attempt->session);
    peap_run(&options, &transport, &attempt->session);
    for (i = 0; i < attempt->session.step_count; i++)
        session_log(s, "[PEAP] %s", attempt->session.steps[i]);

    attempt->connected = ts.connected;
    snprintf(attempt->server, sizeof attempt->server, "%s", ts.server);
    if (ts.message_count > 0) {
        attempt->messages = ts.messages;
        attempt->message_count = ts.message_count;
        ts.messages = NULL;
        ts.message_count = 0;
    }
    if (ts.has_properties) {
        attempt->properties = ts.properties;
        attempt->has_properties = 1;
        memset(&ts.properties, 0, sizeof ts.properties);
        ts.has_properties = 0;
    }
    attempt->canceled = ts.canceled;
    if (ts.have_command) {
        attempt->have_command = 1;
        snprintf(attempt->command, sizeof attempt->command, "%s", ts.command);
    }
    free_messages(ts.messages, ts.message_count);
    if (ts.has_properties)
        private_props_free(&ts.properties);
}

static void run_tunnel(session *s)
{
    char err[256];

    if (setup_open(&s->setup, &s->opt, err, sizeof err) != 0) {
        result_set(s, s->result, SUPP_TRANSPORT, "", 0, 0, NULL, NULL, 0, err);
        return;
    }
    for (;;) {
        uint8_t *identity_tail = NULL;
        size_t identity_tail_len = 0;
        tunnel_attempt attempt;
        uint8_t zero_iv[16];
        int interval;

        if (session_quiet(s)) {
            session_status(s, "paused", "校园网认证关闭时段，暂停认证", "");
            result_set(s, s->result, SUPP_QUIET, "", 0, 0, NULL, NULL, 0, NULL);
            break;
        }
        memset(zero_iv, 0, sizeof zero_iv);
        if (build_tail_for(s, zero_iv, sizeof zero_iv, NULL, 0, NULL, 0,
                           &identity_tail, &identity_tail_len, err,
                           sizeof err) != 0) {
            result_set(s, s->result, SUPP_FAILURE, "", 0, 0, NULL, NULL, 0, err);
            break;
        }
        {
            sbuf text;
            sbuf_init(&text);
            sbuf_addf(&text, "认证方式: %s（auth_mode 配置驱动）",
                      auth_method_display(
                          auth_method_parse(s->opt.auth_mode)));
            session_status(s, "authenticating", text.data, "");
            sbuf_free(&text);
        }
        attempt_tunnel(s, identity_tail, identity_tail_len, &attempt);
        free(identity_tail);

        if (attempt.have_command) {
            if (command_is(attempt.command, "pause")) {
                char local_err[256];

                send_control(s, 2, STANDARD_GROUP, local_err,
                             sizeof local_err);
                session_status(s, "paused", "认证已暂停", attempt.server);
                result_set(s, s->result, SUPP_PAUSED, attempt.server,
                           attempt.connected, 0, NULL, NULL, 0, NULL);
                attempt_free(&attempt);
                break;
            }
            if (command_is(attempt.command, "logoff")) {
                char local_err[256];

                send_control(s, 2, STANDARD_GROUP, local_err,
                             sizeof local_err);
                session_status(s, "idle", "已发送 EAPOL-Logoff", attempt.server);
                result_set(s, s->result, SUPP_LOGOFF, attempt.server,
                           attempt.connected, 0, NULL, NULL, 0, NULL);
                attempt_free(&attempt);
                break;
            }
            if (command_is(attempt.command, "reload")) {
                result_set(s, s->result, SUPP_RELOAD, attempt.server,
                           attempt.connected, 0, NULL, NULL, 0, NULL);
                attempt_free(&attempt);
                break;
            }
        }
        if (!attempt.session.ok) {
            /* A queued auth/resume command also cancels the attempt, but Go
             * only reports KindCanceled for daemon shutdown; the command
             * case falls through to the ordinary failure path. */
            if (attempt.canceled && !attempt.have_command) {
                char local_err[256];

                if (s->opt.logoff_on_stop)
                    send_control(s, 2, STANDARD_GROUP, local_err,
                                 sizeof local_err);
                result_set(s, s->result, SUPP_CANCELED, attempt.server,
                           attempt.connected, 0, NULL, NULL, 0, NULL);
                attempt_free(&attempt);
                break;
            }
            {
                sbuf message;

                sbuf_init(&message);
                sbuf_add(&message, attempt.session.message);
                if (attempt.session.outer_failure[0])
                    sbuf_addf(&message, "（%s）",
                              attempt.session.outer_failure);
                session_status(s, "error", message.data, attempt.server);
                result_set(
                    s, s->result, SUPP_FAILURE, attempt.server,
                    attempt.connected, 0,
                    attempt.has_properties ? &attempt.properties : NULL,
                    attempt.messages, attempt.message_count,
                    attempt.session.message);
                sbuf_free(&message);
                attempt_free(&attempt);
                break;
            }
        }
        interval = reauth_from_server(
            attempt.has_properties ? &attempt.properties : NULL,
            (int)s->opt.reauth_interval);
        session_status(s, "authenticated", attempt.session.message,
                       attempt.server);

        {
            supp_timer reauth;
            supp_timer check;
            supp_timer quiet;
            int quiet_timeout_ms = 0;
            int holding = 1;
            int abandoned = 0;

            memset(&reauth, 0, sizeof reauth);
            memset(&check, 0, sizeof check);
            memset(&quiet, 0, sizeof quiet);
            if (s->opt.proactive_reauth && s->opt.preempt && interval > 0)
                timer_arm(&reauth, interval);
            if (s->opt.autoguard && s->opt.probe && s->opt.check_interval > 0)
                timer_arm(&check, s->opt.check_interval);
            if (s->opt.quiet) {
                quiet_timeout_ms = 30000;
                timer_arm_ms(&quiet, quiet_timeout_ms);
            }
            while (holding) {
                wait_outcome outcome;
                double now;
                double next = 3600.0;

                now = now_monotonic();
                if (reauth.active && reauth.when - now < next)
                    next = reauth.when - now;
                if (check.active && check.when - now < next)
                    next = check.when - now;
                if (quiet.active && quiet.when - now < next)
                    next = quiet.when - now;
                if (next < 0)
                    next = 0;
                if (next > 60)
                    next = 60;
                wait_activity(s, next, &outcome);
                if (outcome.canceled && !outcome.command_ready) {
                    if (s->opt.logoff_on_stop) {
                        char local_err[256];

                        send_control(s, 2, STANDARD_GROUP, local_err,
                                     sizeof local_err);
                    }
                    result_set(s, s->result, SUPP_CANCELED, attempt.server, 1,
                               1, NULL, NULL, 0, NULL);
                    holding = 0;
                    break;
                }
                if (outcome.command_ready) {
                    if (command_is(outcome.command, "auth") ||
                        command_is(outcome.command, "resume")) {
                        holding = 0;
                        break;
                    }
                    if (command_is(outcome.command, "logoff")) {
                        char local_err[256];

                        send_control(s, 2, STANDARD_GROUP, local_err,
                                     sizeof local_err);
                        session_status(s, "idle", "已发送 EAPOL-Logoff",
                                       attempt.server);
                        result_set(s, s->result, SUPP_LOGOFF, attempt.server,
                                   1, 0, NULL, NULL, 0, NULL);
                        holding = 0;
                        break;
                    }
                    if (command_is(outcome.command, "pause")) {
                        char local_err[256];

                        send_control(s, 2, STANDARD_GROUP, local_err,
                                     sizeof local_err);
                        session_status(s, "paused", "认证已暂停",
                                       attempt.server);
                        result_set(s, s->result, SUPP_PAUSED, attempt.server,
                                   1, 0, NULL, NULL, 0, NULL);
                        holding = 0;
                        break;
                    }
                    if (command_is(outcome.command, "reload")) {
                        result_set(s, s->result, SUPP_RELOAD, attempt.server,
                                   1, 0, NULL, NULL, 0, NULL);
                        holding = 0;
                        break;
                    }
                }
                now = now_monotonic();
                if (quiet.active && timer_expired(&quiet, now)) {
                    if (session_quiet(s)) {
                        session_status(s, "paused",
                                       "校园网认证关闭时段，暂停认证",
                                       attempt.server);
                        result_set(s, s->result, SUPP_QUIET, attempt.server, 1,
                                   1, NULL, NULL, 0, NULL);
                        holding = 0;
                        break;
                    }
                    timer_arm_ms(&quiet, quiet_timeout_ms);
                }
                if (reauth.active && timer_expired(&reauth, now)) {
                    session_log(s, "定时重认证...");
                    abandoned = 1;
                    holding = 0;
                    break;
                }
                if (check.active && timer_expired(&check, now)) {
                    if (s->opt.autoguard && s->opt.probe &&
                        !session_probe(s)) {
                        session_log(s, "检测到掉线，重新认证...");
                        abandoned = 1;
                        holding = 0;
                        break;
                    }
                    if (s->opt.autoguard && s->opt.probe &&
                        s->opt.check_interval > 0)
                        timer_arm(&check, s->opt.check_interval);
                    else
                        timer_cancel(&check);
                }
            }
            attempt_free(&attempt);
            if (!abandoned)
                break;
        }
    }
    setup_free(&s->setup);
}

/* ---- entry --------------------------------------------------------- */

static void normalize_options(supp_options *options)
{
    if (options->timeout <= 0)
        options->timeout = 20;
    if (options->start_timeout <= 0)
        options->start_timeout = 3;
    if (options->retries <= 0)
        options->retries = 4;
    if (options->repeats <= 0)
        options->repeats = 3;
    if (options->response_delay <= 0)
        options->response_delay = 0.04;
}

void supp_run(const supp_options *options, supp_result *result)
{
    session s;

    memset(&s, 0, sizeof s);
    s.opt = *options;
    normalize_options(&s.opt);
    s.result = result;
    memset(result, 0, sizeof *result);

    if (auth_method_parse(s.opt.auth_mode) != AUTH_EAPMD5)
        run_tunnel(&s);
    else
        run_eapmd5(&s);
}
