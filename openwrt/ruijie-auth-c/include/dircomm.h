/*
 * SAM direct-comm heartbeat: a direct port of internal/dircomm (Go).
 *
 * After 802.1X succeeds the official client keeps a UDP channel to the SAM
 * server: one encrypted heartbeat per HELLO_INTERV, re-authenticating once
 * three consecutive rounds go unanswered.
 */
#ifndef RUIJIE_DIRCOMM_H
#define RUIJIE_DIRCOMM_H

#include <stddef.h>
#include <stdint.h>

#define DIRCOMM_DEFAULT_INTERVAL_MS 30000
#define DIRCOMM_DEFAULT_RETRY 2
#define DIRCOMM_DEFAULT_TIMEOUT_MS 2000
#define DIRCOMM_REAUTH_THRESHOLD 3

typedef struct dircomm_monitor dircomm_monitor;

typedef struct {
    int reauth;
    char message[256];
} dircomm_event;

/* ParseServerAddress converts INDICATE_SERV_IP (big-endian uint32) plus
 * INDICATE_PORT into a dialable address. */
int dircomm_parse_server_address(uint32_t server_ip, long long port, char *out,
                                 size_t cap, char *err, size_t errcap);

/* Plaintext/Encrypt/BuildHeartbeat are exposed for the selftest path. */
int dircomm_build_plaintext(const uint8_t *service_name, size_t service_len,
                            const uint8_t ip[4], const uint8_t mac[6],
                            uint32_t seq, uint8_t *out, size_t cap,
                            size_t *outlen);
int dircomm_build_heartbeat(const uint8_t *service_name, size_t service_len,
                            const uint8_t ip[4], const uint8_t mac[6],
                            const uint8_t key[8], const uint8_t iv[8],
                            uint32_t seq, uint8_t *out, size_t cap,
                            size_t *outlen);

/* Starts the heartbeat thread. wake_fd (optional) is signalled whenever an
 * event is queued so the session loop's poll wakes up. */
dircomm_monitor *dircomm_start(const uint8_t *service_name, size_t service_len,
                               const uint8_t ip[4], const uint8_t mac[6],
                               const uint8_t key[8], const uint8_t iv[8],
                               const char *server, int local_port,
                               int interval_ms,
                               void (*log)(void *ctx, const char *message),
                               void *log_ctx, int wake_fd, char *err,
                               size_t errcap);
void dircomm_stop(dircomm_monitor *monitor);
/* Non-blocking event pop: returns 1 when an event was dequeued. */
int dircomm_pop_event(dircomm_monitor *monitor, dircomm_event *event);

#endif /* RUIJIE_DIRCOMM_H */
