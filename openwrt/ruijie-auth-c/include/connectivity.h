/*
 * Egress probes: a direct port of internal/connectivity (Go).
 *
 * DNSOn issues real DNS queries and TCPOn performs TCP handshakes, both
 * bound to the selected device; HTTPAnyOn confirms through well-known sites
 * (HTTPS is handled by mbedTLS).
 */
#ifndef RUIJIE_CONNECTIVITY_H
#define RUIJIE_CONNECTIVITY_H

/* Any successful answer is online. */
int conn_dns_on(const char *device, char *const *servers, int server_count,
                const char *domain, int timeout_ms);
int conn_tcp_on(const char *device, char *const *targets, int target_count,
                int timeout_ms);
int conn_http_any_on(const char *device, char *const *urls, int url_count,
                     int timeout_ms);
int conn_http_on(const char *device, const char *url, int timeout_ms);

/* Plain TCP connect helper used by the legacy probe path. Returns a socket
 * fd or -1. */
int conn_connect_host(const char *device, const char *host, int port,
                      int timeout_ms);

#endif /* RUIJIE_CONNECTIVITY_H */
