#include "proto.h"
#include <stdlib.h>
#include <string.h>

/* ---- UTF-16LE (Go's Encoding.Unicode) ------------------------------ */

static size_t utf8_decode(const uint8_t *s, size_t len, size_t i, uint32_t *cp)
{
    uint8_t b = s[i];
    if (b < 0x80) { *cp = b; return 1; }
    if ((b & 0xE0) == 0xC0 && i + 1 < len) {
        *cp = (uint32_t)((b & 0x1F) << 6) | (s[i + 1] & 0x3F);
        return 2;
    }
    if ((b & 0xF0) == 0xE0 && i + 2 < len) {
        *cp = (uint32_t)((b & 0x0F) << 12) | ((s[i + 1] & 0x3F) << 6) | (s[i + 2] & 0x3F);
        return 3;
    }
    if ((b & 0xF8) == 0xF0 && i + 3 < len) {
        *cp = (uint32_t)((b & 0x07) << 18) | ((s[i + 1] & 0x3F) << 12) |
              ((s[i + 2] & 0x3F) << 6) | (s[i + 3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

static uint8_t *utf16le(const char *text, size_t *outlen)
{
    const uint8_t *s = (const uint8_t *)text;
    size_t len = strlen(text), i = 0, n = 0;
    uint8_t *out = (uint8_t *)malloc(len * 2 + 2);

    if (!out)
        return NULL;

    while (i < len) {
        uint32_t cp;
        i += utf8_decode(s, len, i, &cp);
        if (cp > 0xFFFF) {
            uint32_t v = cp - 0x10000;
            uint16_t high = (uint16_t)(0xD800 + (v >> 10));
            uint16_t low = (uint16_t)(0xDC00 + (v & 0x3FF));
            out[n++] = (uint8_t)(high & 0xFF);
            out[n++] = (uint8_t)(high >> 8);
            out[n++] = (uint8_t)(low & 0xFF);
            out[n++] = (uint8_t)(low >> 8);
        } else {
            out[n++] = (uint8_t)(cp & 0xFF);
            out[n++] = (uint8_t)((cp >> 8) & 0xFF);
        }
    }
    *outlen = n;
    return out;
}

/* ---- key derivation ------------------------------------------------ */

static void expand_des_key(const uint8_t k7[7], uint8_t k8[8])
{
    k8[0] = k7[0];
    k8[1] = (uint8_t)((k7[0] << 7) | (k7[1] >> 1));
    k8[2] = (uint8_t)((k7[1] << 6) | (k7[2] >> 2));
    k8[3] = (uint8_t)((k7[2] << 5) | (k7[3] >> 3));
    k8[4] = (uint8_t)((k7[3] << 4) | (k7[4] >> 4));
    k8[5] = (uint8_t)((k7[4] << 3) | (k7[5] >> 5));
    k8[6] = (uint8_t)((k7[5] << 2) | (k7[6] >> 6));
    k8[7] = (uint8_t)(k7[6] << 1);
}

static void set_odd_parity(uint8_t key[8])
{
    int i, bit;
    for (i = 0; i < 8; i++) {
        uint8_t value = (uint8_t)(key[i] & 0xFE);
        int parity = 0;
        for (bit = 0; bit < 8; bit++)
            parity += (value >> bit) & 1;
        if (parity % 2 == 0)
            value |= 1;
        key[i] = value;
    }
}

/* ---- MSCHAPv2 ------------------------------------------------------ */

void challenge_hash(const uint8_t peer[16], const uint8_t auth[16],
                    const char *user, uint8_t out[8])
{
    /* Go splits on '\' and keeps the last segment (UTF-8 bytes). */
    const char *name = user ? user : "";
    const char *slash = strrchr(name, '\\');
    size_t name_len;
    uint8_t *seed;
    uint8_t digest[16];
    size_t i;

    if (slash)
        name = slash + 1;
    name_len = strlen(name);

    seed = (uint8_t *)malloc(32 + name_len + 1);
    if (!seed) {
        memset(out, 0, 8);
        return;
    }
    memcpy(seed, peer, 16);
    memcpy(seed + 16, auth, 16);
    memcpy(seed + 32, name, name_len);

    /* SHA-1 of the seed; keep the first 8 bytes. */
    {
        /* Minimal SHA-1, only used here. */
        uint32_t h0 = 0x67452301u, h1 = 0xEFCDAB89u, h2 = 0x98BADCFEu,
                 h3 = 0x10325476u, h4 = 0xC3D2E1F0u;
        size_t total = 32 + name_len;
        size_t padded = ((total + 8) / 64 + 1) * 64;
        uint8_t *msg = (uint8_t *)calloc(1, padded);
        uint64_t bits = (uint64_t)total * 8u;
        size_t off;

        if (!msg) {
            free(seed);
            memset(out, 0, 8);
            return;
        }
        memcpy(msg, seed, total);
        msg[total] = 0x80;
        for (i = 0; i < 8; i++)
            msg[padded - 8 + i] = (uint8_t)(bits >> (8 * (7 - i)));

        for (off = 0; off < padded; off += 64) {
            uint32_t w[80];
            uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
            int t;
            for (t = 0; t < 16; t++)
                w[t] = ((uint32_t)msg[off + t * 4] << 24) |
                       ((uint32_t)msg[off + t * 4 + 1] << 16) |
                       ((uint32_t)msg[off + t * 4 + 2] << 8) |
                       (uint32_t)msg[off + t * 4 + 3];
            for (t = 16; t < 80; t++) {
                uint32_t v = w[t - 3] ^ w[t - 8] ^ w[t - 14] ^ w[t - 16];
                w[t] = (v << 1) | (v >> 31);
            }
            for (t = 0; t < 80; t++) {
                uint32_t f, k, temp;
                if (t < 20) { f = (b & c) | (~b & d); k = 0x5A827999u; }
                else if (t < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1u; }
                else if (t < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDCu; }
                else { f = b ^ c ^ d; k = 0xCA62C1D6u; }
                temp = ((a << 5) | (a >> 27)) + f + e + k + w[t];
                e = d; d = c;
                c = (b << 30) | (b >> 2);
                b = a; a = temp;
            }
            h0 += a; h1 += b; h2 += c; h3 += d; h4 += e;
        }
        digest[0] = (uint8_t)(h0 >> 24); digest[1] = (uint8_t)(h0 >> 16);
        digest[2] = (uint8_t)(h0 >> 8);  digest[3] = (uint8_t)h0;
        digest[4] = (uint8_t)(h1 >> 24); digest[5] = (uint8_t)(h1 >> 16);
        digest[6] = (uint8_t)(h1 >> 8);  digest[7] = (uint8_t)h1;
        free(msg);
    }

    memcpy(out, digest, 8);
    free(seed);
}

void generate_nt_response(const uint8_t auth[16], const uint8_t peer[16],
                          const char *user, const char *pass, uint8_t out[24])
{
    uint8_t challenge[8];
    uint8_t *pw16 = NULL;
    size_t pw16_len = 0;
    uint8_t hash[16];
    uint8_t zhash[24];
    int i;

    memset(out, 0, 24);
    if (!pass)
        return;

    challenge_hash(peer, auth, user, challenge);
    pw16 = utf16le(pass, &pw16_len);
    if (!pw16)
        return;
    md4_digest(pw16, pw16_len, hash);
    free(pw16);

    memset(zhash, 0, sizeof zhash);
    memcpy(zhash, hash, 16);

    for (i = 0; i < 3; i++) {
        uint8_t key[8];
        expand_des_key(zhash + i * 7, key);
        set_odd_parity(key);
        des_encrypt_block(key, challenge, out + i * 8);
        memset(key, 0, sizeof key);
    }
    memset(zhash, 0, sizeof zhash);
    memset(hash, 0, sizeof hash);
}

int try_parse_challenge(const uint8_t *eap, size_t len, mschap_challenge *out)
{
    const uint8_t *data;

    if (len < 5 + 21 || eap[0] != 1 || eap[4] != EAP_MSCHAPV2)
        return -1;
    data = eap + 5;
    if (data[0] != 1 || data[4] != 16)
        return -1;
    /* data_len >= 21 is guaranteed by the length check above. */
    out->identifier = eap[1];
    out->mschap_identifier = data[1];
    memcpy(out->challenge, data + 5, 16);
    return 0;
}

int build_mschap_response(const mschap_challenge *ch,
                          const char *user, const char *pass,
                          const uint8_t peer[16],
                          uint8_t *out, size_t outcap, size_t *outlen)
{
    uint8_t nt[24];
    size_t name_len;
    size_t ms_len;
    size_t total;

    if (!ch || !user)
        return -1;

    generate_nt_response(ch->challenge, peer, user, pass, nt);

    name_len = strlen(user);
    ms_len = 5 + 49 + name_len;
    total = 5 + ms_len;
    if (outcap < total)
        return -1;

    memset(out, 0, total);
    out[0] = EAP_RESPONSE;
    out[1] = ch->identifier;
    out[2] = (uint8_t)(total >> 8);
    out[3] = (uint8_t)(total & 0xFF);
    out[4] = EAP_MSCHAPV2;
    out[5] = 2; /* MSCHAPv2 Response */
    out[6] = ch->mschap_identifier;
    out[7] = (uint8_t)(ms_len >> 8);
    out[8] = (uint8_t)(ms_len & 0xFF);
    out[9] = 49;
    memcpy(out + 10, peer, 16);
    /* 26..33 reserved, already zero */
    memcpy(out + 34, nt, 24);
    out[58] = 0;
    memcpy(out + 59, user, name_len);

    *outlen = total;
    return 0;
}
