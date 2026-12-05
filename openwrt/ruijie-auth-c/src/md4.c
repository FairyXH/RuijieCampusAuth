#include "proto.h"
#include <stdlib.h>
#include <string.h>

/* RFC 1320 MD4, mirroring Go's implementation operation for operation. */

static uint32_t rotl32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }
static uint32_t F(uint32_t x, uint32_t y, uint32_t z) { return (x & y) | (~x & z); }
static uint32_t G(uint32_t x, uint32_t y, uint32_t z) { return (x & y) | (x & z) | (y & z); }
static uint32_t H(uint32_t x, uint32_t y, uint32_t z) { return x ^ y ^ z; }

void md4_digest(const uint8_t *input, size_t length, uint8_t out[16])
{
    uint32_t a = 0x67452301u, b = 0xefcdab89u,
             c = 0x98badcfeu, d = 0x10325476u;
    size_t padded = ((length + 8) / 64 + 1) * 64;
    uint64_t bitlen = (uint64_t)length * 8u;
    size_t offset;

    /* Go pads to ((len+8)/64+1)*64 and encodes the bit length little-endian;
     * arbitrary lengths are supported, so the working buffer is allocated. */
    uint8_t *buffer = (uint8_t *)calloc(1, padded ? padded : 1);

    if (!buffer)
        return;

    memcpy(buffer, input, length);
    buffer[length] = 0x80;
    for (int i = 0; i < 8; i++)
        buffer[padded - 8 + i] = (uint8_t)(bitlen >> (8 * i));

    for (offset = 0; offset < padded; offset += 64) {
        uint32_t x[16];
        uint32_t aa = a, bb = b, cc = c, dd = d;
        int i;

        for (i = 0; i < 16; i++)
            x[i] = (uint32_t)buffer[offset + i * 4] |
                   ((uint32_t)buffer[offset + i * 4 + 1] << 8) |
                   ((uint32_t)buffer[offset + i * 4 + 2] << 16) |
                   ((uint32_t)buffer[offset + i * 4 + 3] << 24);

        for (i = 0; i < 16; i++) {
            switch (i % 4) {
            case 0: a = rotl32(a + F(b, c, d) + x[i], 3); break;
            case 1: d = rotl32(d + F(a, b, c) + x[i], 7); break;
            case 2: c = rotl32(c + F(d, a, b) + x[i], 11); break;
            default: b = rotl32(b + F(c, d, a) + x[i], 19); break;
            }
        }
        for (i = 0; i < 16; i++) {
            static const int r2[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
            static const int s2[4] = { 3, 5, 9, 13 };
            uint32_t sum = x[r2[i]] + 0x5a827999u;
            int shift = s2[i % 4];
            switch (i % 4) {
            case 0: a = rotl32(a + G(b, c, d) + sum, shift); break;
            case 1: d = rotl32(d + G(a, b, c) + sum, shift); break;
            case 2: c = rotl32(c + G(d, a, b) + sum, shift); break;
            default: b = rotl32(b + G(c, d, a) + sum, shift); break;
            }
        }
        for (i = 0; i < 16; i++) {
            static const int r3[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
            static const int s3[4] = { 3, 9, 11, 15 };
            uint32_t sum = x[r3[i]] + 0x6ed9eba1u;
            int shift = s3[i % 4];
            switch (i % 4) {
            case 0: a = rotl32(a + H(b, c, d) + sum, shift); break;
            case 1: d = rotl32(d + H(a, b, c) + sum, shift); break;
            case 2: c = rotl32(c + H(d, a, b) + sum, shift); break;
            default: b = rotl32(b + H(c, d, a) + sum, shift); break;
            }
        }

        a += aa; b += bb; c += cc; d += dd;
    }

    for (int i = 0; i < 4; i++) {
        out[i]      = (uint8_t)(a >> (8 * i));
        out[4 + i]  = (uint8_t)(b >> (8 * i));
        out[8 + i]  = (uint8_t)(c >> (8 * i));
        out[12 + i] = (uint8_t)(d >> (8 * i));
    }
    free(buffer);
}
