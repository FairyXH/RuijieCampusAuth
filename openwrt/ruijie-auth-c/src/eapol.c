#include "proto.h"
#include <stdlib.h>
#include <string.h>

/* ---- helpers ------------------------------------------------------- */

static int mac_bytes(const char *mac, uint8_t out[6])
{
    char norm[18];
    int i;

    if (!normalize_mac(mac, norm))
        return -1;
    for (i = 0; i < 6; i++) {
        int hi = norm[i * 3] <= '9' ? norm[i * 3] - '0' : norm[i * 3] - 'a' + 10;
        int lo = norm[i * 3 + 1] <= '9' ? norm[i * 3 + 1] - '0' : norm[i * 3 + 1] - 'a' + 10;
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return 0;
}

static int is_trim_byte(uint8_t c)
{
    return c == 0x00 || c == 0x20 || c == 0x0D || c == 0x0A || c == 0x09;
}

/* Decodes one UTF-8 sequence. Returns the byte width; *cp is U+FFFD when the
 * sequence is invalid, matching Go's RuneError behaviour byte for byte. */
static size_t utf8_one(const uint8_t *s, size_t len, uint32_t *cp)
{
    uint8_t b = s[0];

    if (b < 0x80) { *cp = b; return 1; }
    if ((b & 0xE0) == 0xC0 && len >= 2 && (s[1] & 0xC0) == 0x80) {
        *cp = (uint32_t)((b & 0x1F) << 6) | (s[1] & 0x3F);
        return 2;
    }
    if ((b & 0xF0) == 0xE0 && len >= 3 && (s[1] & 0xC0) == 0x80 && (s[2] & 0xC0) == 0x80) {
        *cp = (uint32_t)((b & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        return 3;
    }
    if ((b & 0xF8) == 0xF0 && len >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        *cp = (uint32_t)((b & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
              ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        return 4;
    }
    *cp = 0xFFFD;
    return 1;
}

static int contains_cjk(const uint8_t *text, size_t len)
{
    size_t i = 0;
    while (i < len) {
        uint32_t cp;
        i += utf8_one(text + i, len - i, &cp);
        if (cp >= 0x4E00 && cp <= 0x9FFF)
            return 1;
    }
    return 0;
}

static double printable_ratio(const uint8_t *text, size_t len)
{
    size_t i = 0;
    long total = 0, printable = 0;

    if (len == 0)
        return 0.0;
    while (i < len) {
        uint32_t cp;
        i += utf8_one(text + i, len - i, &cp);
        total++;
        if (cp == 0xFFFD)
            continue;
        if (cp >= 0x20 && cp != 0x7F)
            printable++;
    }
    if (total == 0)
        return 0.0;
    return (double)printable / (double)total;
}

/* ---- framing ------------------------------------------------------- */

int build_frame(const char *source, const char *destination,
                const uint8_t *eap, size_t eap_len,
                const uint8_t *tail, size_t tail_len,
                uint8_t *out, size_t outcap, size_t *outlen)
{
    uint8_t src[6], dst[6];
    size_t eap_length = eap_len;
    size_t total = 18 + eap_len + tail_len;

    if (mac_bytes(source, src) != 0 || mac_bytes(destination, dst) != 0)
        return -1;
    if (outcap < total)
        return -1;

    if (eap_len >= 4) {
        size_t declared = ((size_t)eap[2] << 8) | eap[3];
        if (declared > 0 && declared <= eap_len)
            eap_length = declared;
    }

    memcpy(out, dst, 6);
    memcpy(out + 6, src, 6);
    out[12] = (uint8_t)(EAPOL_ETHERTYPE >> 8);
    out[13] = (uint8_t)(EAPOL_ETHERTYPE & 0xFF);
    out[14] = 1;
    out[15] = 0;
    out[16] = (uint8_t)(eap_length >> 8);
    out[17] = (uint8_t)eap_length;
    if (eap_len)
        memcpy(out + 18, eap, eap_len);
    if (tail_len)
        memcpy(out + 18 + eap_len, tail, tail_len);

    *outlen = total;
    return 0;
}

int build_control(const char *source, const char *destination, uint8_t type,
                  const uint8_t *tail, size_t tail_len,
                  uint8_t *out, size_t outcap, size_t *outlen)
{
    uint8_t src[6], dst[6];
    size_t total = 18 + tail_len;

    if (mac_bytes(source, src) != 0 || mac_bytes(destination, dst) != 0)
        return -1;
    if (outcap < total)
        return -1;

    memcpy(out, dst, 6);
    memcpy(out + 6, src, 6);
    out[12] = (uint8_t)(EAPOL_ETHERTYPE >> 8);
    out[13] = (uint8_t)(EAPOL_ETHERTYPE & 0xFF);
    out[14] = 1;
    out[15] = type;
    out[16] = 0;
    out[17] = 0;
    if (tail_len)
        memcpy(out + 18, tail, tail_len);

    *outlen = total;
    return 0;
}

size_t identity_response(uint8_t identifier,
                         const uint8_t *identity, size_t identity_len,
                         uint8_t *out, size_t outcap)
{
    size_t length = 5 + identity_len;

    if (outcap < length)
        return 0;
    out[0] = EAP_RESPONSE;
    out[1] = identifier;
    out[2] = (uint8_t)(length >> 8);
    out[3] = (uint8_t)length;
    out[4] = EAP_IDENTITY;
    if (identity_len)
        memcpy(out + 5, identity, identity_len);
    return length;
}

size_t md5_response(uint8_t identifier,
                    const uint8_t *password, size_t password_len,
                    const uint8_t *challenge, size_t challenge_len,
                    const uint8_t *identity, size_t identity_len,
                    uint8_t *out, size_t outcap)
{
    uint8_t *seed;
    uint8_t digest[16];
    size_t seed_len = 1 + password_len + challenge_len;
    size_t length = 6 + 16 + identity_len;

    if (outcap < length)
        return 0;
    seed = (uint8_t *)malloc(seed_len ? seed_len : 1);
    if (!seed)
        return 0;

    seed[0] = identifier;
    if (password_len)
        memcpy(seed + 1, password, password_len);
    if (challenge_len)
        memcpy(seed + 1 + password_len, challenge, challenge_len);
    md5_digest(seed, seed_len, digest);
    free(seed);

    out[0] = EAP_RESPONSE;
    out[1] = identifier;
    out[2] = (uint8_t)(length >> 8);
    out[3] = (uint8_t)length;
    out[4] = EAP_MD5;
    out[5] = 16;
    memcpy(out + 6, digest, 16);
    if (identity_len)
        memcpy(out + 22, identity, identity_len);
    return length;
}

int try_parse_eap(const uint8_t *frame, size_t len,
                  uint8_t *code, uint8_t *identifier,
                  const uint8_t **eap, size_t *eap_len)
{
    const uint8_t *payload;
    size_t payload_len, declared;

    if (len < 18)
        return -1;
    if (frame[12] != (uint8_t)(EAPOL_ETHERTYPE >> 8) ||
        frame[13] != (uint8_t)(EAPOL_ETHERTYPE & 0xFF))
        return -1;
    if (frame[15] != 0)
        return -1;

    payload = frame + 18;
    payload_len = len - 18;
    if (payload_len < 4)
        return -1;

    declared = ((size_t)payload[2] << 8) | payload[3];
    if (declared < 4 || declared > payload_len)
        return -1;

    *code = payload[0];
    *identifier = payload[1];
    *eap = payload;
    *eap_len = declared;
    return 0;
}

int extract_server_messages(const uint8_t *eap, size_t len,
                            char out[][MESSAGE_MAX], int cap)
{
    static const uint8_t marker[4] = { 0x00, 0x00, 0x13, 0x11 };
    size_t positions[64];
    int npos = 0;
    const uint8_t *data;
    size_t data_len, start = 0;
    int count = 0;
    int i;

    if (len <= 4)
        return 0;
    data = eap + 4;
    data_len = len - 4;

    while (start < data_len && npos < 64) {
        size_t pos = start;
        int found = 0;
        while (pos + 4 <= data_len) {
            if (memcmp(data + pos, marker, 4) == 0) {
                found = 1;
                break;
            }
            pos++;
        }
        if (!found)
            break;
        positions[npos++] = pos;
        start = pos + 4;
    }

    for (i = 0; i < npos && count < cap; i++) {
        size_t pos = positions[i];
        size_t end = (i + 1 < npos) ? positions[i + 1] : data_len;
        const uint8_t *chunk;
        size_t chunk_len;
        int declared;
        int attempt;

        if (pos + 6 > data_len)
            continue;
        if (data[pos + 4] != 0)
            continue;

        chunk = data + pos + 6;
        chunk_len = end - (pos + 6);
        while (chunk_len > 0 && chunk[chunk_len - 1] == 0x00)
            chunk_len--;
        if (chunk_len == 0)
            continue;

        declared = data[pos + 5];
        for (attempt = 0; attempt < 2; attempt++) {
            const uint8_t *cand = chunk;
            size_t cand_len = chunk_len;
            uint8_t *utf8;
            size_t utf8_len = 0;
            size_t l, r;
            int dup = 0, k;

            if (attempt == 0) {
                if (declared <= 0 || chunk_len < (size_t)declared)
                    continue;
                cand_len = (size_t)declared;
            }

            utf8 = (uint8_t *)malloc(cand_len * 3 + 1);
            if (!utf8)
                break;
            if (gbk_decode(cand, cand_len, utf8, cand_len * 3 + 1, &utf8_len) != 0) {
                free(utf8);
                continue;
            }

            l = 0;
            r = utf8_len;
            while (l < r && is_trim_byte(utf8[l]))
                l++;
            while (r > l && is_trim_byte(utf8[r - 1]))
                r--;
            utf8_len = r - l;

            if (!contains_cjk(utf8 + l, utf8_len) ||
                printable_ratio(utf8 + l, utf8_len) < 0.8) {
                free(utf8);
                continue;
            }

            if (utf8_len + 1 > MESSAGE_MAX)
                utf8_len = MESSAGE_MAX - 1;

            for (k = 0; k < count; k++) {
                if (strlen(out[k]) == utf8_len &&
                    memcmp(out[k], utf8 + l, utf8_len) == 0) {
                    dup = 1;
                    break;
                }
            }
            if (!dup) {
                memcpy(out[count], utf8 + l, utf8_len);
                out[count][utf8_len] = '\0';
                count++;
            }
            free(utf8);
            break; /* first candidate that survives wins, like Go */
        }
    }

    return count;
}
