/*
 * PEAP / EAP-TLS driver over the EAPOL transport: a direct port of
 * internal/protocol/peap.go (RunPeap) using mbedTLS for the tunnel.
 */
#ifndef RUIJIE_PEAP_TLS_H
#define RUIJIE_PEAP_TLS_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    void *ctx;
    const char *(*source_mac)(void *ctx);
    const char *(*server_mac)(void *ctx);
    int (*outer_success)(void *ctx);
    const char *(*outer_failure)(void *ctx);
    /* Performs Start/Identity. Returns 0 with a malloc'd packet, -1 with err. */
    int (*start)(void *ctx, const char *identity, const uint8_t *tail,
                 size_t tail_len, uint8_t **packet, size_t *len, char *err,
                 size_t errcap);
    /* Sends one tunnel response and returns the next server packet. */
    int (*exchange)(void *ctx, uint8_t *packet, size_t len,
                    const uint8_t *tail, size_t tail_len, uint8_t **next,
                    size_t *nextlen, char *err, size_t errcap);
} peap_transport;

typedef struct {
    int mode; /* TUNNEL_PEAP or TUNNEL_EAPTLS */
    const char *user_name;
    const char *password;
    int max_fragment_bytes;
    double timeout; /* seconds */
    const uint8_t *identity_tail;
    size_t identity_tail_len;
} peap_options;

typedef struct {
    int ok;
    char message[256];
    char tls_protocol[32];
    char server_subject[256];
    char **steps;
    int step_count;
    char outer_failure[64];
} peap_result;

void peap_result_init(peap_result *result);
void peap_result_free(peap_result *result);

/* Runs one PEAP or EAP-TLS exchange over the supplied transport. */
void peap_run(const peap_options *options, peap_transport *transport,
              peap_result *result);

#endif /* RUIJIE_PEAP_TLS_H */
