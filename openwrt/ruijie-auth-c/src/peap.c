#include "proto.h"
#include <string.h>

/* EAP tunnel framing shared by PEAP and EAP-TLS. The TLS engine itself is
 * out of scope for this layer; only the byte layout is ported here. */

static uint8_t tunnel_type(int mode)
{
    return mode == TUNNEL_EAPTLS ? EAP_TLS : EAP_PEAP;
}

int build_tunnel_response(int mode, const uint8_t *payload, size_t len,
                          uint8_t *out, size_t outcap, size_t *outlen)
{
    size_t length = 5 + len;

    if (outcap < length)
        return -1;
    out[0] = EAP_RESPONSE;
    out[1] = 0; /* the transport substitutes the server identifier */
    out[2] = (uint8_t)(length >> 8);
    out[3] = (uint8_t)length;
    out[4] = tunnel_type(mode);
    if (len)
        memcpy(out + 5, payload, len);
    *outlen = length;
    return 0;
}

int is_tunnel_request(const uint8_t *packet, size_t len, int mode)
{
    return len >= 5 && packet[0] == EAP_REQUEST &&
           packet[4] == tunnel_type(mode);
}

int try_parse_tunnel(const uint8_t *packet, size_t len, int mode,
                     uint8_t *flags, const uint8_t **payload, size_t *payload_len)
{
    size_t offset = 6;

    if (len < 6 || packet[0] != EAP_REQUEST || packet[4] != tunnel_type(mode))
        return -1;
    *flags = packet[5];
    if ((*flags & 0x80u) != 0)
        offset += 4;
    if (offset > len)
        return -1;
    *payload = packet + offset;
    *payload_len = len - offset;
    return 0;
}
