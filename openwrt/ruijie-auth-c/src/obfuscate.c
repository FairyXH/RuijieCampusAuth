#include "proto.h"

void obfuscate(uint8_t *data, size_t len)
{
    size_t i;

    for (i = 0; i < len; i++) {
        uint8_t v = (uint8_t)~data[i];
        data[i] = (uint8_t)(((v & 0x10) >> 1) |
                            ((v & 0x20) >> 3) |
                            ((v & 0x40) >> 5) |
                            ((v & 0x80) >> 7) |
                            (uint8_t)(2 * (v & 0x08)) |
                            (uint8_t)(8 * (v & 0x04)) |
                            (uint8_t)(32 * (v & 0x02)) |
                            (uint8_t)((v & 0x01) << 7));
    }
}

size_t pad16_len(size_t len)
{
    if (len == 0)
        return 16;
    if (len % 16 == 0)
        return len;
    return len + 16 - (len % 16);
}

size_t pad16_copy(const uint8_t *in, size_t inlen, uint8_t *out, size_t outcap)
{
    size_t total = pad16_len(inlen);
    size_t i;

    if (outcap < total)
        return 0;
    for (i = 0; i < total; i++)
        out[i] = (i < inlen) ? in[i] : 0;
    return total;
}
