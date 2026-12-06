#include "connectivity.h"

#include "util.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

static int remaining_ms(double deadline)
{
    double left = deadline - now_monotonic();

    if (left <= 0)
        return 0;
    if (left > 3600)
        left = 3600;
    return (int)(left * 1000.0);
}

static int bind_device(int fd, const char *device)
{
    if (!device || !*device)
        return 0;
    if (setsockopt(fd, SOL_SOCKET, SO_BINDTODEVICE, device,
                   (socklen_t)(strlen(device) + 1)) != 0)
        return -1;
    return 0;
}

/* ---- DNS ----------------------------------------------------------- */

static int dns_query(const char *device, const char *server, const char *domain,
                     int qtype, double deadline)
{
    struct sockaddr_in address;
    int fd;
    uint8_t query[512];
    size_t qlen = 12;
    char host[256];
    char port[16] = "53";
    const char *colon;
    const char *label;
    int timeout;
    uint16_t id;
    uint8_t response[1024];

    if (strlen(server) >= sizeof host)
        return 0;
    snprintf(host, sizeof host, "%s", server);
    colon = strrchr(host, ':');
    if (colon && strchr(host, ':') == colon) {
        snprintf(port, sizeof port, "%s", colon + 1);
        host[colon - host] = '\0';
    }
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)atoi(port));
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        struct addrinfo hints, *result = NULL;

        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if (getaddrinfo(host, NULL, &hints, &result) != 0 || !result)
            return 0;
        address.sin_addr = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
        freeaddrinfo(result);
    }
    timeout = remaining_ms(deadline);
    if (timeout <= 0)
        return 0;
    fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;
    if (bind_device(fd, device) != 0) {
        close(fd);
        return 0;
    }
    {
        struct timeval tv;

        tv.tv_sec = 0;
        tv.tv_usec = 0;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    }
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0) {
        close(fd);
        return 0;
    }

    if (random_bytes((uint8_t *)&id, sizeof id) != 0)
        id = (uint16_t)(now_monotonic() * 1000);
    memset(query, 0, sizeof query);
    query[0] = (uint8_t)(id >> 8);
    query[1] = (uint8_t)id;
    query[2] = 0x01; /* recursion desired */
    query[4] = 0x00;
    query[5] = 0x01; /* QDCOUNT = 1 */
    label = domain;
    while (*label) {
        const char *dot = strchr(label, '.');
        size_t len = dot ? (size_t)(dot - label) : strlen(label);

        if (len == 0 || len > 63 || qlen + len + 5 >= sizeof query)
            break;
        query[qlen++] = (uint8_t)len;
        memcpy(query + qlen, label, len);
        qlen += len;
        if (!dot)
            break;
        label = dot + 1;
    }
    query[qlen++] = 0;
    query[qlen++] = (uint8_t)(qtype >> 8);
    query[qlen++] = (uint8_t)qtype;
    query[qlen++] = 0x00;
    query[qlen++] = 0x01;

    if (send(fd, query, qlen, 0) != (ssize_t)qlen) {
        close(fd);
        return 0;
    }
    for (;;) {
        struct pollfd pfd;
        int ready;
        ssize_t got;

        timeout = remaining_ms(deadline);
        if (timeout <= 0)
            break;
        pfd.fd = fd;
        pfd.events = POLLIN;
        ready = poll(&pfd, 1, timeout);
        if (ready <= 0)
            break;
        got = recv(fd, response, sizeof response, 0);
        if (got < 12)
            continue;
        if (response[0] != (uint8_t)(id >> 8) || response[1] != (uint8_t)id)
            continue;
        if (!(response[2] & 0x80))
            continue;
        {
            int rcode = response[3] & 0x0F;
            int answers = response[6] << 8 | response[7];

            close(fd);
            return rcode == 0 && answers > 0;
        }
    }
    close(fd);
    return 0;
}

typedef struct {
    const char *device;
    const char *server;
    const char *domain;
    double deadline;
    int result;
} dns_task;

static void *dns_worker(void *arg)
{
    dns_task *task = arg;

    task->result = dns_query(task->device, task->server, task->domain, 1,
                             task->deadline);
    if (!task->result && remaining_ms(task->deadline) > 0)
        task->result = dns_query(task->device, task->server, task->domain, 28,
                                 task->deadline);
    return NULL;
}

int conn_dns_on(const char *device, char *const *servers, int server_count,
                const char *domain, int timeout_ms)
{
    double deadline;
    dns_task *tasks;
    pthread_t *threads;
    int i;
    int online = 0;

    if (server_count <= 0 || !domain || !*domain)
        return 0;
    if (timeout_ms <= 0)
        timeout_ms = 2000;
    deadline = now_monotonic() + timeout_ms / 1000.0;
    tasks = xcalloc((size_t)server_count, sizeof *tasks);
    threads = xcalloc((size_t)server_count, sizeof *threads);
    for (i = 0; i < server_count; i++) {
        tasks[i].device = device;
        tasks[i].server = servers[i];
        tasks[i].domain = domain;
        tasks[i].deadline = deadline;
        pthread_create(&threads[i], NULL, dns_worker, &tasks[i]);
    }
    for (i = 0; i < server_count; i++) {
        pthread_join(threads[i], NULL);
        if (tasks[i].result)
            online = 1;
    }
    free(threads);
    free(tasks);
    return online;
}

/* ---- TCP ----------------------------------------------------------- */

static int tcp_probe(const char *device, const char *target, double deadline)
{
    char host[256];
    char port[16];
    const char *colon;
    struct sockaddr_in address;
    int fd;
    int timeout;
    int flags;
    int error = 0;
    socklen_t length = sizeof error;
    struct pollfd pfd;

    if (!target || strlen(target) >= sizeof host)
        return 0;
    snprintf(host, sizeof host, "%s", target);
    colon = strrchr(host, ':');
    if (!colon)
        return 0;
    snprintf(port, sizeof port, "%s", colon + 1);
    host[colon - host] = '\0';
    if (host[0] == '[') {
        char *close_bracket = strchr(host, ']');

        if (close_bracket) {
            memmove(host, host + 1, (size_t)(close_bracket - host - 1));
            host[close_bracket - host - 1] = '\0';
        }
    }
    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)atoi(port));
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        struct addrinfo hints, *result = NULL;

        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, NULL, &hints, &result) != 0 || !result)
            return 0;
        address.sin_addr = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
        freeaddrinfo(result);
    }
    timeout = remaining_ms(deadline);
    if (timeout <= 0)
        return 0;
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;
    if (bind_device(fd, device) != 0) {
        close(fd);
        return 0;
    }
    flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0) {
        if (errno != EINPROGRESS) {
            int err = errno;

            close(fd);
            return err == ECONNREFUSED || err == ECONNRESET;
        }
    }
    pfd.fd = fd;
    pfd.events = POLLOUT;
    if (poll(&pfd, 1, timeout) <= 0) {
        close(fd);
        return 0;
    }
    if (getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0)
        error = errno;
    close(fd);
    return error == 0 || error == ECONNREFUSED || error == ECONNRESET;
}

typedef struct {
    const char *device;
    const char *target;
    double deadline;
    int result;
} tcp_task;

static void *tcp_worker(void *arg)
{
    tcp_task *task = arg;

    task->result = tcp_probe(task->device, task->target, task->deadline);
    return NULL;
}

int conn_tcp_on(const char *device, char *const *targets, int target_count,
                int timeout_ms)
{
    double deadline;
    tcp_task *tasks;
    pthread_t *threads;
    int i;
    int online = 0;

    if (target_count <= 0)
        return 0;
    if (timeout_ms <= 0)
        timeout_ms = 2000;
    deadline = now_monotonic() + timeout_ms / 1000.0;
    tasks = xcalloc((size_t)target_count, sizeof *tasks);
    threads = xcalloc((size_t)target_count, sizeof *threads);
    for (i = 0; i < target_count; i++) {
        tasks[i].device = device;
        tasks[i].target = targets[i];
        tasks[i].deadline = deadline;
        pthread_create(&threads[i], NULL, tcp_worker, &tasks[i]);
    }
    for (i = 0; i < target_count; i++) {
        pthread_join(threads[i], NULL);
        if (tasks[i].result)
            online = 1;
    }
    free(threads);
    free(tasks);
    return online;
}

/* ---- HTTP over TLS ------------------------------------------------- */

typedef struct {
    int https;
    char host[256];
    int port;
    char path[1024];
} url_parts;

static int parse_url(const char *raw, url_parts *out)
{
    char *trimmed = str_trim_dup(raw);
    const char *authority;
    const char *slash;
    const char *colon;
    size_t host_len;

    memset(out, 0, sizeof *out);
    if (str_starts_with(trimmed, "https://")) {
        out->https = 1;
        out->port = 443;
        authority = trimmed + 8;
    } else if (str_starts_with(trimmed, "http://")) {
        out->https = 0;
        out->port = 80;
        authority = trimmed + 7;
    } else {
        free(trimmed);
        return 0;
    }
    slash = strchr(authority, '/');
    if (!slash)
        slash = authority + strlen(authority);
    {
        const char *question = strchr(authority, '?');

        if (question && question < slash)
            slash = question;
    }
    host_len = (size_t)(slash - authority);
    if (host_len == 0 || host_len >= sizeof out->host) {
        free(trimmed);
        return 0;
    }
    memcpy(out->host, authority, host_len);
    out->host[host_len] = '\0';
    colon = strrchr(out->host, ':');
    if (colon && strchr(out->host, ':') == colon) {
        out->port = atoi(colon + 1);
        out->host[colon - out->host] = '\0';
    }
    if (*slash == '\0')
        snprintf(out->path, sizeof out->path, "/");
    else
        snprintf(out->path, sizeof out->path, "%s", slash);
    free(trimmed);
    return out->host[0] != '\0';
}

int conn_connect_host(const char *device, const char *host, int port,
                        int timeout_ms)
{
    struct sockaddr_in address;
    int fd;
    int flags;
    struct pollfd pfd;
    int error = 0;
    socklen_t length = sizeof error;

    memset(&address, 0, sizeof address);
    address.sin_family = AF_INET;
    address.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &address.sin_addr) != 1) {
        struct addrinfo hints, *result = NULL;

        memset(&hints, 0, sizeof hints);
        hints.ai_family = AF_INET;
        hints.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host, NULL, &hints, &result) != 0 || !result)
            return -1;
        address.sin_addr = ((struct sockaddr_in *)result->ai_addr)->sin_addr;
        freeaddrinfo(result);
    }
    fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    if (bind_device(fd, device) != 0) {
        close(fd);
        return -1;
    }
    flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    if (connect(fd, (struct sockaddr *)&address, sizeof address) != 0 &&
        errno != EINPROGRESS) {
        close(fd);
        return -1;
    }
    pfd.fd = fd;
    pfd.events = POLLOUT;
    if (poll(&pfd, 1, timeout_ms) <= 0 ||
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &length) != 0 ||
        error != 0) {
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFL, flags);
    return fd;
}

typedef struct {
    int fd;
    double deadline;
} tls_bio;

static int tls_send(void *ctx, const unsigned char *buf, size_t len)
{
    tls_bio *bio = ctx;
    size_t sent = 0;

    while (sent < len) {
        ssize_t n;

        if (remaining_ms(bio->deadline) <= 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        n = send(bio->fd, buf + sent, len - sent, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                struct pollfd pfd;

                pfd.fd = bio->fd;
                pfd.events = POLLOUT;
                poll(&pfd, 1, remaining_ms(bio->deadline));
                continue;
            }
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        if (n == 0)
            break;
        sent += (size_t)n;
    }
    return (int)sent;
}

static int tls_recv(void *ctx, unsigned char *buf, size_t len)
{
    tls_bio *bio = ctx;

    for (;;) {
        struct pollfd pfd;
        int ready;
        ssize_t n;

        if (remaining_ms(bio->deadline) <= 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        pfd.fd = bio->fd;
        pfd.events = POLLIN;
        ready = poll(&pfd, 1, remaining_ms(bio->deadline));
        if (ready == 0)
            return MBEDTLS_ERR_SSL_TIMEOUT;
        if (ready < 0) {
            if (errno == EINTR)
                continue;
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        n = recv(bio->fd, buf, len, 0);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK)
                continue;
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        if (n == 0)
            return 0;
        return (int)n;
    }
}

static int read_plain_line(int fd, double deadline, char *out, size_t cap)
{
    size_t used = 0;

    while (used + 1 < cap) {
        struct pollfd pfd;
        int ready;
        ssize_t n;

        if (remaining_ms(deadline) <= 0)
            break;
        pfd.fd = fd;
        pfd.events = POLLIN;
        ready = poll(&pfd, 1, remaining_ms(deadline));
        if (ready <= 0)
            break;
        n = recv(fd, out + used, 1, 0);
        if (n <= 0)
            break;
        used++;
        if (used >= 2 && out[used - 2] == '\r' && out[used - 1] == '\n')
            break;
    }
    out[used] = '\0';
    return used > 0;
}

static int tls_read_into(mbedtls_ssl_context *ssl, char *out, size_t cap)
{
    size_t used = 0;

    while (used + 1 < cap) {
        int n = mbedtls_ssl_read(ssl, (unsigned char *)out + used,
                                 cap - used - 1);

        if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE)
            continue;
        if (n <= 0)
            break;
        used += (size_t)n;
        if (used >= 2 && out[used - 2] == '\r' && out[used - 1] == '\n')
            break;
    }
    out[used] = '\0';
    return used > 0;
}

static int http_status_code(const char *line)
{
    const char *space = strchr(line, ' ');

    if (!space)
        return -1;
    return atoi(space + 1);
}

int conn_http_on(const char *device, const char *url, int timeout_ms)
{
    url_parts parts;
    double deadline;
    int fd;
    int status = -1;
    char header[1024];
    sbuf request;

    if (!url || !*url)
        return 0;
    if (timeout_ms <= 0)
        timeout_ms = 2000;
    if (!parse_url(url, &parts))
        return 0;
    deadline = now_monotonic() + timeout_ms / 1000.0;
    fd = conn_connect_host(device, parts.host, parts.port, remaining_ms(deadline));
    if (fd < 0)
        return 0;

    sbuf_init(&request);
    sbuf_addf(&request,
              "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: Go-http-client/1.1\r\n"
              "Accept-Encoding: gzip\r\nConnection: close\r\n\r\n",
              parts.path, parts.host);

    if (!parts.https) {
        if (send(fd, request.data, request.len, MSG_NOSIGNAL) < 0) {
            sbuf_free(&request);
            close(fd);
            return 0;
        }
        if (read_plain_line(fd, deadline, header, sizeof header))
            status = http_status_code(header);
    } else {
        mbedtls_entropy_context entropy;
        mbedtls_ctr_drbg_context drbg;
        mbedtls_ssl_config conf;
        mbedtls_ssl_context ssl;
        mbedtls_x509_crt ca;
        tls_bio bio;
        const char *pers = "ruijie-auth-http";
        int ok = 0;

        mbedtls_entropy_init(&entropy);
        mbedtls_ctr_drbg_init(&drbg);
        mbedtls_ssl_config_init(&conf);
        mbedtls_ssl_init(&ssl);
        mbedtls_x509_crt_init(&ca);
        memset(&bio, 0, sizeof bio);
        bio.fd = fd;
        bio.deadline = deadline;

        if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                  (const unsigned char *)pers,
                                  strlen(pers)) == 0 &&
            mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT,
                                        MBEDTLS_SSL_TRANSPORT_STREAM,
                                        MBEDTLS_SSL_PRESET_DEFAULT) == 0) {
            mbedtls_ssl_conf_max_tls_version(&conf,
                                             MBEDTLS_SSL_VERSION_TLS1_2);
            mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
            if (mbedtls_x509_crt_parse_file(
                    &ca, "/etc/ssl/certs/ca-certificates.crt") == 0 ||
                mbedtls_x509_crt_parse_file(&ca, "/etc/ssl/cert.pem") == 0) {
                mbedtls_ssl_conf_ca_chain(&conf, &ca, NULL);
                mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_REQUIRED);
            } else {
                mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
            }
            if (mbedtls_ssl_setup(&ssl, &conf) == 0) {
                mbedtls_ssl_set_hostname(&ssl, parts.host);
                mbedtls_ssl_set_bio(&ssl, &bio, tls_send, tls_recv, NULL);
                if (mbedtls_ssl_handshake(&ssl) == 0 &&
                    mbedtls_ssl_write(&ssl, (const unsigned char *)request.data,
                                      request.len) > 0 &&
                    tls_read_into(&ssl, header, sizeof header))
                    status = http_status_code(header);
                mbedtls_ssl_close_notify(&ssl);
            }
            ok = 1;
        }
        (void)ok;
        mbedtls_ssl_free(&ssl);
        mbedtls_ssl_config_free(&conf);
        mbedtls_x509_crt_free(&ca);
        mbedtls_ctr_drbg_free(&drbg);
        mbedtls_entropy_free(&entropy);
    }
    sbuf_free(&request);
    close(fd);
    if (status < 0)
        return 0;
    if (str_contains(url, "generate_204"))
        return status == 204;
    return status >= 200 && status < 300;
}

typedef struct {
    const char *device;
    const char *url;
    double deadline;
    int result;
} http_task;

static void *http_worker(void *arg)
{
    http_task *task = arg;
    int timeout = remaining_ms(task->deadline);

    if (timeout <= 0) {
        task->result = 0;
        return NULL;
    }
    task->result = conn_http_on(task->device, task->url, timeout);
    return NULL;
}

int conn_http_any_on(const char *device, char *const *urls, int url_count,
                     int timeout_ms)
{
    double deadline;
    http_task *tasks;
    pthread_t *threads;
    int i;
    int online = 0;

    if (url_count <= 0)
        return 0;
    if (timeout_ms <= 0)
        timeout_ms = 2000;
    deadline = now_monotonic() + timeout_ms / 1000.0;
    tasks = xcalloc((size_t)url_count, sizeof *tasks);
    threads = xcalloc((size_t)url_count, sizeof *threads);
    for (i = 0; i < url_count; i++) {
        tasks[i].device = device;
        tasks[i].url = urls[i];
        tasks[i].deadline = deadline;
        pthread_create(&threads[i], NULL, http_worker, &tasks[i]);
    }
    for (i = 0; i < url_count; i++) {
        pthread_join(threads[i], NULL);
        if (tasks[i].result)
            online = 1;
    }
    free(threads);
    free(tasks);
    return online;
}
