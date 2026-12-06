#include "dircomm.h"

#include "dircomm_table.h"
#include "proto.h"
#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define SELECTOR_HASH_MULTIPLIER 0x2d7
#define SELECTOR_MODULUS 0x35
#define SELECTOR_MAGIC_SIZE 16

struct dircomm_monitor {
    uint8_t service[256];
    size_t service_len;
    uint8_t ip[4];
    uint8_t mac[6];
    uint8_t key[8];
    uint8_t iv[8];
    struct sockaddr_in server;
    int sock;
    int stop_pipe[2];
    int interval_ms;
    int retry;
    int timeout_ms;
    pthread_t thread;
    pthread_mutex_t mutex;
    dircomm_event events[8];
    int ev_head;
    int ev_tail;
    int ev_count;
    void (*log)(void *ctx, const char *message);
    void *log_ctx;
    int wake_fd;
    volatile int stopping;
};

static int selector_index(uint32_t seq)
{
    uint8_t header[4 + SELECTOR_MAGIC_SIZE];
    int sum = 0;
    size_t i;

    memset(header, 0, sizeof header);
    header[0] = (uint8_t)(seq >> 24);
    header[1] = (uint8_t)(seq >> 16);
    header[2] = (uint8_t)(seq >> 8);
    header[3] = (uint8_t)seq;
    for (i = 0; i < sizeof header; i++)
        sum += header[i];
    return (sum * SELECTOR_HASH_MULTIPLIER) % SELECTOR_MODULUS;
}

static int tlv(uint8_t type, const uint8_t *value, size_t len, uint8_t *out,
               size_t cap, size_t *used)
{
    if (len > 255 || *used + 2 + len > cap)
        return -1;
    out[*used] = type;
    out[*used + 1] = (uint8_t)len;
    if (len)
        memcpy(out + *used + 2, value, len);
    *used += 2 + len;
    return 0;
}

int dircomm_build_plaintext(const uint8_t *service_name, size_t service_len,
                            const uint8_t ip[4], const uint8_t mac[6],
                            uint32_t seq, uint8_t *out, size_t cap,
                            size_t *outlen)
{
    uint8_t body[512];
    size_t used = 0;
    uint8_t version = 2;
    int index;
    size_t entry_start;

    if (service_len > 255)
        return -1;
    index = selector_index(seq);
    entry_start = (size_t)index * DIRCOMM_TABLE_ENTRY_SIZE;
    if (tlv(0x01, &version, 1, body, sizeof body, &used) != 0 ||
        tlv(0x03, service_name, service_len, body, sizeof body, &used) != 0 ||
        tlv(0x04, ip, 4, body, sizeof body, &used) != 0 ||
        tlv(0x05, mac, 6, body, sizeof body, &used) != 0 ||
        tlv(0x14, DIRCOMM_TABLE + entry_start, DIRCOMM_TABLE_ENTRY_SIZE, body,
            sizeof body, &used) != 0)
        return -1;
    if (used % 8) {
        size_t padding = 8 - used % 8;

        memset(body + used, 0, padding);
        used += padding;
    }
    if (used > cap)
        return -1;
    memcpy(out, body, used);
    *outlen = used;
    return 0;
}

/* DES-CBC with the chaining the official sender uses:
 * block[i] = DES(block[i-1] ^ block[i]), starting at the IV. */
static void des_cbc_encrypt(const uint8_t key[8], const uint8_t iv[8],
                            const uint8_t *plain, uint8_t *out, size_t len)
{
    uint8_t previous[8];
    size_t offset;

    memcpy(previous, iv, 8);
    for (offset = 0; offset + 8 <= len; offset += 8) {
        uint8_t block[8];
        size_t i;

        for (i = 0; i < 8; i++)
            block[i] = (uint8_t)(plain[offset + i] ^ previous[i]);
        des_encrypt_block(key, block, out + offset);
        memcpy(previous, out + offset, 8);
    }
}

int dircomm_build_heartbeat(const uint8_t *service_name, size_t service_len,
                            const uint8_t ip[4], const uint8_t mac[6],
                            const uint8_t key[8], const uint8_t iv[8],
                            uint32_t seq, uint8_t *out, size_t cap,
                            size_t *outlen)
{
    uint8_t plaintext[512];
    size_t plain_len;

    if (dircomm_build_plaintext(service_name, service_len, ip, mac, seq,
                                plaintext, sizeof plaintext, &plain_len) != 0)
        return -1;
    if (plain_len > cap)
        return -1;
    des_cbc_encrypt(key, iv, plaintext, out, plain_len);
    *outlen = plain_len;
    return 0;
}

int dircomm_parse_server_address(uint32_t server_ip, long long port, char *out,
                                 size_t cap, char *err, size_t errcap)
{
    char text[32];

    if (port <= 0 || port > 65535) {
        set_error(err, errcap, "dircomm: invalid port %lld", port);
        return -1;
    }
    snprintf(text, sizeof text, "%u.%u.%u.%u",
             (unsigned)((server_ip >> 24) & 0xFF),
             (unsigned)((server_ip >> 16) & 0xFF),
             (unsigned)((server_ip >> 8) & 0xFF),
             (unsigned)(server_ip & 0xFF));
    snprintf(out, cap, "%s:%lld", text, port);
    return 0;
}

/* ---- monitor ------------------------------------------------------- */

static void monitor_log(dircomm_monitor *monitor, const char *message)
{
    if (monitor->log)
        monitor->log(monitor->log_ctx, message);
}

static void emit_event(dircomm_monitor *monitor, const dircomm_event *event)
{
    int queued = 0;

    pthread_mutex_lock(&monitor->mutex);
    if (monitor->ev_count < 8) {
        monitor->events[monitor->ev_tail] = *event;
        monitor->ev_tail = (monitor->ev_tail + 1) % 8;
        monitor->ev_count++;
        queued = 1;
    }
    pthread_mutex_unlock(&monitor->mutex);
    if (queued && monitor->wake_fd >= 0) {
        char byte = 1;

        if (write(monitor->wake_fd, &byte, 1) < 0) {
            /* the loop already has a wakeup pending */
        }
    }
}

static int beat(dircomm_monitor *monitor, uint32_t seq)
{
    uint8_t packet[512];
    size_t packet_len;
    int attempt;

    if (dircomm_build_heartbeat(monitor->service, monitor->service_len,
                                monitor->ip, monitor->mac, monitor->key,
                                monitor->iv, seq, packet, sizeof packet,
                                &packet_len) != 0) {
        monitor_log(monitor, "SAM 心跳构建失败");
        return 0;
    }
    for (attempt = 0; attempt <= monitor->retry; attempt++) {
        struct pollfd fds[2];
        int ready;

        if (sendto(monitor->sock, packet, packet_len, 0,
                   (struct sockaddr *)&monitor->server,
                   sizeof monitor->server) < 0) {
            monitor_log(monitor, "SAM 心跳发送失败");
            return 0;
        }
        fds[0].fd = monitor->sock;
        fds[0].events = POLLIN;
        fds[1].fd = monitor->stop_pipe[0];
        fds[1].events = POLLIN;
        ready = poll(fds, 2, monitor->timeout_ms);
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return 0;
        }
        if (fds[1].revents & POLLIN)
            return 0;
        if (ready > 0 && (fds[0].revents & POLLIN)) {
            uint8_t reply[1500];
            ssize_t got = recv(monitor->sock, reply, sizeof reply, 0);

            if (got > 0) {
                sbuf text;

                sbuf_init(&text);
                sbuf_addf(&text, "SAM 推送 %d 字节（未解析）", (int)got);
                monitor_log(monitor, text.data);
                sbuf_free(&text);
                return 1;
            }
        }
    }
    return 0;
}

static void *monitor_thread(void *arg)
{
    dircomm_monitor *monitor = arg;
    uint32_t seq = 0;
    int failures = 0;
    double next = now_monotonic() + monitor->interval_ms / 1000.0;

    while (!monitor->stopping) {
        struct pollfd pfd;
        int timeout;
        int ready;
        int ok;

        timeout = (int)((next - now_monotonic()) * 1000.0);
        if (timeout < 0)
            timeout = 0;
        pfd.fd = monitor->stop_pipe[0];
        pfd.events = POLLIN;
        ready = poll(&pfd, 1, timeout);
        if (ready > 0 && (pfd.revents & POLLIN))
            return NULL;
        if (monitor->stopping)
            return NULL;
        if (ready == 0) {
            seq++;
            ok = beat(monitor, seq);
            if (ok) {
                if (failures > 0) {
                    char text[128];

                    snprintf(text, sizeof text,
                             "SAM 心跳恢复（此前连续失败 %d 次）", failures);
                    monitor_log(monitor, text);
                }
                failures = 0;
            } else {
                failures++;
                {
                    char text[128];

                    snprintf(text, sizeof text, "SAM 心跳无响应（连续 %d 次）",
                             failures);
                    monitor_log(monitor, text);
                }
                if (failures >= DIRCOMM_REAUTH_THRESHOLD) {
                    dircomm_event event;

                    memset(&event, 0, sizeof event);
                    event.reauth = 1;
                    snprintf(event.message, sizeof event.message,
                             "SAM 直通心跳超时，触发重新认证");
                    emit_event(monitor, &event);
                    return NULL;
                }
            }
            next = now_monotonic() + monitor->interval_ms / 1000.0;
        }
    }
    return NULL;
}

dircomm_monitor *dircomm_start(const uint8_t *service_name, size_t service_len,
                               const uint8_t ip[4], const uint8_t mac[6],
                               const uint8_t key[8], const uint8_t iv[8],
                               const char *server, int local_port,
                               int interval_ms,
                               void (*log)(void *ctx, const char *message),
                               void *log_ctx, int wake_fd, char *err,
                               size_t errcap)
{
    dircomm_monitor *monitor;
    char host[64];
    const char *colon;
    int port;

    if (service_len == 0) {
        set_error(err, errcap, "dircomm: service name is empty");
        return NULL;
    }
    if (service_len > 255) {
        set_error(err, errcap,
                  "dircomm: service name exceeds one length byte");
        return NULL;
    }
    if (!server || strlen(server) >= sizeof host) {
        set_error(err, errcap, "dircomm: resolve server %s", server ? server : "");
        return NULL;
    }
    snprintf(host, sizeof host, "%s", server);
    colon = strrchr(host, ':');
    if (!colon) {
        set_error(err, errcap, "dircomm: resolve server %s", server);
        return NULL;
    }
    port = atoi(colon + 1);
    host[colon - host] = '\0';

    monitor = xcalloc(1, sizeof *monitor);
    memcpy(monitor->service, service_name, service_len);
    monitor->service_len = service_len;
    memcpy(monitor->ip, ip, 4);
    memcpy(monitor->mac, mac, 6);
    memcpy(monitor->key, key, 8);
    memcpy(monitor->iv, iv, 8);
    monitor->interval_ms = interval_ms > 0 ? interval_ms
                                           : DIRCOMM_DEFAULT_INTERVAL_MS;
    monitor->retry = DIRCOMM_DEFAULT_RETRY;
    monitor->timeout_ms = DIRCOMM_DEFAULT_TIMEOUT_MS;
    monitor->log = log;
    monitor->log_ctx = log_ctx;
    monitor->wake_fd = wake_fd;
    monitor->ev_head = 0;
    monitor->ev_tail = 0;
    monitor->ev_count = 0;
    pthread_mutex_init(&monitor->mutex, NULL);
    monitor->sock = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (monitor->sock < 0) {
        set_error(err, errcap, "dircomm: bind UDP %d: %s", local_port,
                  go_errno_text(errno));
        pthread_mutex_destroy(&monitor->mutex);
        free(monitor);
        return NULL;
    }
    memset(&monitor->server, 0, sizeof monitor->server);
    monitor->server.sin_family = AF_INET;
    monitor->server.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &monitor->server.sin_addr) != 1) {
        set_error(err, errcap, "dircomm: resolve server %s", server);
        close(monitor->sock);
        pthread_mutex_destroy(&monitor->mutex);
        free(monitor);
        return NULL;
    }
    {
        struct sockaddr_in local;

        memset(&local, 0, sizeof local);
        local.sin_family = AF_INET;
        local.sin_addr.s_addr = htonl(INADDR_ANY);
        local.sin_port = htons((uint16_t)local_port);
        if (bind(monitor->sock, (struct sockaddr *)&local, sizeof local) != 0) {
            set_error(err, errcap, "dircomm: bind UDP %d: %s", local_port,
                      go_errno_text(errno));
            close(monitor->sock);
            pthread_mutex_destroy(&monitor->mutex);
            free(monitor);
            return NULL;
        }
    }
    if (pipe(monitor->stop_pipe) != 0) {
        set_error(err, errcap, "dircomm: bind UDP %d: %s", local_port,
                  go_errno_text(errno));
        close(monitor->sock);
        pthread_mutex_destroy(&monitor->mutex);
        free(monitor);
        return NULL;
    }
    if (pthread_create(&monitor->thread, NULL, monitor_thread, monitor) != 0) {
        set_error(err, errcap, "dircomm: bind UDP %d: %s", local_port,
                  go_errno_text(errno));
        close(monitor->stop_pipe[0]);
        close(monitor->stop_pipe[1]);
        close(monitor->sock);
        pthread_mutex_destroy(&monitor->mutex);
        free(monitor);
        return NULL;
    }
    return monitor;
}

void dircomm_stop(dircomm_monitor *monitor)
{
    if (!monitor)
        return;
    monitor->stopping = 1;
    {
        char byte = 1;

        if (write(monitor->stop_pipe[1], &byte, 1) < 0) {
            /* already stopping */
        }
    }
    pthread_join(monitor->thread, NULL);
    close(monitor->stop_pipe[0]);
    close(monitor->stop_pipe[1]);
    close(monitor->sock);
    pthread_mutex_destroy(&monitor->mutex);
    free(monitor);
}

int dircomm_pop_event(dircomm_monitor *monitor, dircomm_event *event)
{
    int ok = 0;

    if (!monitor)
        return 0;
    pthread_mutex_lock(&monitor->mutex);
    if (monitor->ev_count > 0) {
        *event = monitor->events[monitor->ev_head];
        monitor->ev_head = (monitor->ev_head + 1) % 8;
        monitor->ev_count--;
        ok = 1;
    }
    pthread_mutex_unlock(&monitor->mutex);
    return ok;
}
