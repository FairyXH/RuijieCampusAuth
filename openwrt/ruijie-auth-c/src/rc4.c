#include "proto.h"

/* RC4 keystream XOR, identical to Go's RC4Transform. */

int rc4_transform(const uint8_t *data, size_t len,
                  const uint8_t *key, size_t keylen, uint8_t *out)
{
    uint8_t state[256];
    size_t i;
    int j = 0;
    int a = 0, b = 0;

    if (keylen == 0)
        return 0;

    for (i = 0; i < 256; i++)
        state[i] = (uint8_t)i;

    for (i = 0; i < 256; i++) {
        uint8_t tmp;
        j = (j + (int)state[i] + (int)key[i % keylen]) & 0xFF;
        tmp = state[i];
        state[i] = state[j];
        state[j] = tmp;
    }

    for (i = 0; i < len; i++) {
        uint8_t tmp;
        a = (a + 1) & 0xFF;
        b = (b + (int)state[a]) & 0xFF;
        tmp = state[a];
        state[a] = state[b];
        state[b] = tmp;
        out[i] = data[i] ^ state[((int)state[a] + (int)state[b]) & 0xFF];
    }

    /* Scrub the key schedule from the stack. */
    for (i = 0; i < 256; i++)
        state[i] = 0;
    return 1;
}
