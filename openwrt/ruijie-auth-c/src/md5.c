#include "proto.h"
#include <string.h>

/* RFC 1321 MD5, one-shot digest. */

static uint32_t rol32(uint32_t v, int n) { return (v << n) | (v >> (32 - n)); }

static const uint32_t K[64] = {
    0xd76aa478u, 0xe8c7b756u, 0x242070dbu, 0xc1bdceeeu,
    0xf57c0fafu, 0x4787c62au, 0xa8304613u, 0xfd469501u,
    0x698098d8u, 0x8b44f7afu, 0xffff5bb1u, 0x895cd7beu,
    0x6b901122u, 0xfd987193u, 0xa679438eu, 0x49b40821u,
    0xf61e2562u, 0xc040b340u, 0x265e5a51u, 0xe9b6c7aau,
    0xd62f105du, 0x02441453u, 0xd8a1e681u, 0xe7d3fbc8u,
    0x21e1cde6u, 0xc33707d6u, 0xf4d50d87u, 0x455a14edu,
    0xa9e3e905u, 0xfcefa3f8u, 0x676f02d9u, 0x8d2a4c8au,
    0xfffa3942u, 0x8771f681u, 0x6d9d6122u, 0xfde5380cu,
    0xa4beea44u, 0x4bdecfa9u, 0xf6bb4b60u, 0xbebfbc70u,
    0x289b7ec6u, 0xeaa127fau, 0xd4ef3085u, 0x04881d05u,
    0xd9d4d039u, 0xe6db99e5u, 0x1fa27cf8u, 0xc4ac5665u,
    0xf4292244u, 0x432aff97u, 0xab9423a7u, 0xfc93a039u,
    0x655b59c3u, 0x8f0ccc92u, 0xffeff47du, 0x85845dd1u,
    0x6fa87e4fu, 0xfe2ce6e0u, 0xa3014314u, 0x4e0811a1u,
    0xf7537e82u, 0xbd3af235u, 0x2ad7d2bbu, 0xeb86d391u,
};

static const int S[64] = {
    7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
    5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20, 5, 9, 14, 20,
    4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
    6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21,
};

static void md5_block(uint32_t h[4], const uint8_t p[64])
{
    uint32_t M[16];
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    int i;

    for (i = 0; i < 16; i++)
        M[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
               ((uint32_t)p[i * 4 + 2] << 16) | ((uint32_t)p[i * 4 + 3] << 24);

    for (i = 0; i < 64; i++) {
        uint32_t f, g, tmp;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = (uint32_t)i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (uint32_t)((5 * i + 1) & 15);
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (uint32_t)((3 * i + 5) & 15);
        } else {
            f = c ^ (b | ~d);
            g = (uint32_t)((7 * i) & 15);
        }
        tmp = d;
        d = c;
        c = b;
        b = b + rol32(a + f + K[i] + M[g], S[i]);
        a = tmp;
    }

    h[0] += a; h[1] += b; h[2] += c; h[3] += d;
}

void md5_digest(const uint8_t *data, size_t len, uint8_t out[16])
{
    uint32_t h[4] = { 0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u };
    uint64_t bitlen = (uint64_t)len * 8u;
    uint8_t block[64];
    size_t pos = 0;

    while (len - pos >= 64) {
        md5_block(h, data + pos);
        pos += 64;
    }

    {
        size_t rem = len - pos;
        int i;
        memset(block, 0, sizeof block);
        memcpy(block, data + pos, rem);
        block[rem] = 0x80;
        if (rem >= 56) {
            md5_block(h, block);
            memset(block, 0, sizeof block);
        }
        for (i = 0; i < 8; i++)
            block[56 + i] = (uint8_t)(bitlen >> (8 * i));
        md5_block(h, block);
    }

    for (int i = 0; i < 4; i++) {
        out[i]      = (uint8_t)(h[0] >> (8 * i));
        out[4 + i]  = (uint8_t)(h[1] >> (8 * i));
        out[8 + i]  = (uint8_t)(h[2] >> (8 * i));
        out[12 + i] = (uint8_t)(h[3] >> (8 * i));
    }
}
