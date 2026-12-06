/*
 * AF_PACKET EAPOL endpoint: a direct port of internal/transport/linux.go.
 */
#ifndef RUIJIE_TRANSPORT_H
#define RUIJIE_TRANSPORT_H

#include <stddef.h>
#include <stdint.h>

typedef struct transport transport;

/* Opens an AF_PACKET socket bound to ETH_P_PAE with promiscuous mode (or the
 * PAE multicast group as a fallback). */
transport *transport_open(const char *device, char **err);
int transport_send(transport *t, const uint8_t *frame, size_t len);
/* Waits up to timeout_ms for one inbound frame (PACKET_OUTGOING filtered).
 * Returns 1 on a frame, 0 on timeout, -1 on a socket error. */
int transport_recv(transport *t, uint8_t *buffer, size_t cap, size_t *len,
                   int timeout_ms);
int transport_fd(const transport *t);
const char *transport_mac(const transport *t);
void transport_close(transport *t);

char *transport_error_text(int saved_errno);

#endif /* RUIJIE_TRANSPORT_H */
