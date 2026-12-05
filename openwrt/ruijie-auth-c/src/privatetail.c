#include "proto.h"
#include <arpa/inet.h>
#include <stdlib.h>
#include <string.h>

/* ---- helpers ------------------------------------------------------- */

static int is_space(int c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

static const char *trim_left(const char *s)
{
    while (s && *s && is_space((unsigned char)*s))
        s++;
    return s ? s : "";
}

/* Copies at most cap bytes into out and zero-fills the rest. */
static size_t padded_copy(const uint8_t *src, size_t srclen,
                          uint8_t *out, size_t cap)
{
    size_t n = srclen < cap ? srclen : cap;
    memset(out, 0, cap);
    if (n && src)
        memcpy(out, src, n);
    return n;
}

static void ip_bytes(const char *value, uint8_t out[4])
{
    struct in_addr addr;
    const char *s;

    memset(out, 0, 4);
    if (!value)
        return;
    s = trim_left(value);
    if (*s == '\0')
        return;
    if (inet_pton(AF_INET, s, &addr) != 1) {
        memset(out, 0, 4);
        return;
    }
    memcpy(out, &addr.s_addr, 4);
}

/* ---- MAC ----------------------------------------------------------- */

int normalize_mac(const char *input, char out[18])
{
    char buf[32];
    size_t n = 0, i;
    const char *p;

    if (!input)
        return 0;

    p = trim_left(input);
    while (*p && *p != '\0') {
        if (n + 1 >= sizeof buf)
            return 0;
        buf[n++] = *p++;
    }
    /* Trim trailing whitespace. */
    while (n > 0 && is_space((unsigned char)buf[n - 1]))
        n--;
    buf[n] = '\0';

    for (i = 0; i < n; i++) {
        if (buf[i] >= 'A' && buf[i] <= 'F')
            buf[i] = (char)(buf[i] - 'A' + 'a');
        else if (buf[i] == '-')
            buf[i] = ':';
    }

    if (n == 12) {
        char tmp[18];
        int ok = 1;
        for (i = 0; i < 12; i++) {
            char c = buf[i];
            if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
                ok = 0;
                break;
            }
        }
        if (!ok)
            return 0;
        for (i = 0; i < 6; i++) {
            tmp[i * 3] = buf[i * 2];
            tmp[i * 3 + 1] = buf[i * 2 + 1];
            tmp[i * 3 + 2] = (i == 5) ? '\0' : ':';
        }
        memcpy(out, tmp, 18);
        return 1;
    }

    if (n != 17)
        return 0;
    for (i = 0; i < 17; i++) {
        if (i % 3 == 2) {
            if (buf[i] != ':')
                return 0;
        } else if (!((buf[i] >= '0' && buf[i] <= '9') ||
                     (buf[i] >= 'a' && buf[i] <= 'f'))) {
            return 0;
        }
    }
    memcpy(out, buf, 18);
    return 1;
}

/* ---- credentials --------------------------------------------------- */

int encrypt_credentials(const uint8_t *user, size_t userlen,
                        const uint8_t *pass, size_t passlen,
                        const uint8_t iv[16],
                        uint8_t *out, size_t outcap, size_t *outlen)
{
    uint8_t plain[512];
    size_t plain_len, offset;
    uint8_t previous[16];
    uint8_t *seed;
    size_t seed_cap;

    plain_len = pad16_len(passlen);
    if (plain_len > sizeof plain)
        return -1;
    if (!pad16_copy(pass, passlen, plain, sizeof plain))
        return -1;
    if (outcap < plain_len)
        return -1;

    memcpy(previous, iv, 16);

    seed_cap = userlen + 16;
    seed = (uint8_t *)malloc(seed_cap ? seed_cap : 1);
    if (!seed)
        return -1;

    for (offset = 0; offset < plain_len; offset += 16) {
        uint8_t digest[16];
        int i;

        memcpy(seed, user, userlen);
        memcpy(seed + userlen, previous, 16);
        md5_digest(seed, seed_cap, digest);

        for (i = 0; i < 16; i++)
            out[offset + i] = (uint8_t)(plain[offset + i] ^ digest[i]);
        memcpy(previous, out + offset, 16);
    }

    free(seed);
    memset(plain, 0, sizeof plain);
    memset(previous, 0, sizeof previous);
    *outlen = plain_len;
    return 0;
}

/* ---- tail ---------------------------------------------------------- */

static int put_attribute(uint8_t *attrs, size_t cap, size_t *len,
                         uint8_t type, const uint8_t *payload, size_t payload_len)
{
    size_t total = 8 + payload_len;

    if (total > 0xFF)
        return -1;
    if (*len + total > cap)
        return -1;

    attrs[*len + 0] = 0x1A;
    attrs[*len + 1] = (uint8_t)total;
    attrs[*len + 2] = 0x00;
    attrs[*len + 3] = 0x00;
    attrs[*len + 4] = 0x13;
    attrs[*len + 5] = 0x11;
    attrs[*len + 6] = type;
    attrs[*len + 7] = (uint8_t)(2 + payload_len);
    if (payload_len)
        memcpy(attrs + *len + 8, payload, payload_len);
    *len += total;
    return 0;
}

int build_tail(const uint8_t *user, size_t userlen,
               const uint8_t *pass, size_t passlen,
               const char *mac, const net_info *net, const uint8_t iv[16],
               const tail_options *opt,
               uint8_t *out, size_t outcap, size_t *outlen)
{
    char mac_norm[18];
    uint8_t mac_bytes[6];
    uint8_t encrypted[512];
    size_t encrypted_len = 0;
    uint8_t attrs[1024];
    size_t attrs_len = 0;
    uint8_t header_raw[23];
    uint8_t preamble[128];
    size_t preamble_len = 0;
    uint16_t crc;
    const uint8_t *name;
    size_t name_len;
    const uint8_t *version;
    size_t version_len;
    const uint8_t *flag;
    size_t flag_len;
    int header_flag;
    const char *ip_string;
    uint8_t zero4[4] = { 0, 0, 0, 0 };
    uint8_t zero16[16] = { 0 };
    int i;

    if (!normalize_mac(mac, mac_norm))
        return -1;
    if (!iv || !opt || !opt->nonce || opt->nonce_len == 0 ||
        !opt->fingerprint || opt->fingerprint_len == 0)
        return -1;

    for (i = 0; i < 6; i++) {
        unsigned int hi, lo;
        hi = (unsigned int)(mac_norm[i * 3] <= '9' ? mac_norm[i * 3] - '0'
                                                   : mac_norm[i * 3] - 'a' + 10);
        lo = (unsigned int)(mac_norm[i * 3 + 1] <= '9' ? mac_norm[i * 3 + 1] - '0'
                                                       : mac_norm[i * 3 + 1] - 'a' + 10);
        mac_bytes[i] = (uint8_t)((hi << 4) | lo);
    }

    if (encrypt_credentials(user, userlen, pass, passlen, iv,
                            encrypted, sizeof encrypted, &encrypted_len) != 0)
        return -1;

    name = opt->client_name;
    name_len = opt->client_name_len;
    if (!name || name_len == 0) {
        name = (const uint8_t *)"8021x.exe";
        name_len = 9;
    }
    version = opt->client_version;
    version_len = opt->client_version_len;
    if (!version || version_len == 0) {
        static const uint8_t v[4] = { 0x06, 0x56, 0x00, 0x00 };
        version = v;
        version_len = 4;
    }
    flag = opt->client_flag;
    flag_len = opt->client_flag_len;
    if (!flag || flag_len == 0) {
        static const uint8_t f[1] = { 0x01 };
        flag = f;
        flag_len = 1;
    }
    header_flag = opt->header_flag ? opt->header_flag : 1;

    /* --- header: marker, flag, ip/mask/gw/dhcp, CRC16, obfuscate --- */
    header_raw[0] = 0x00; header_raw[1] = 0x00;
    header_raw[2] = 0x13; header_raw[3] = 0x11;
    header_raw[4] = (uint8_t)(header_flag & 0xFF);
    ip_bytes(net ? net->ip : NULL, header_raw + 5);
    ip_bytes(net ? net->netmask : NULL, header_raw + 9);
    ip_bytes(net ? net->gateway : NULL, header_raw + 13);
    ip_bytes(net ? net->dhcp : NULL, header_raw + 17);
    crc = crc16_xmodem(header_raw, 21);
    header_raw[21] = (uint8_t)(crc >> 8);
    header_raw[22] = (uint8_t)(crc & 0xFF);
    obfuscate(header_raw, 23);

    /* --- preamble: marker, name(32), version, flag, marker, attrs len --- */
    preamble[preamble_len++] = 0x00;
    preamble[preamble_len++] = 0x00;
    preamble[preamble_len++] = 0x13;
    preamble[preamble_len++] = 0x11;
    padded_copy(name, name_len, preamble + preamble_len, 32);
    preamble_len += 32;
    memcpy(preamble + preamble_len, version, version_len);
    preamble_len += version_len;
    memcpy(preamble + preamble_len, flag, flag_len);
    preamble_len += flag_len;
    preamble[preamble_len++] = 0x00;
    preamble[preamble_len++] = 0x00;
    preamble[preamble_len++] = 0x13;
    preamble[preamble_len++] = 0x11;
    preamble_len += 2; /* attribute length, filled after the attributes */

    /* --- attributes, in the same order as the Go implementation --- */
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x17,
                      opt->nonce, opt->nonce_len) != 0)
        return -1;
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x18, zero4, 4) != 0)
        return -1;
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x2D, mac_bytes, 6) != 0)
        return -1;
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x2F,
                      encrypted, encrypted_len) != 0)
        return -1;
    {
        static const uint8_t one = 0x01;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x35, &one, 1) != 0)
            return -1;
    }
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x36, zero16, 16) != 0)
        return -1;
    {
        uint8_t ipv6[16];
        padded_copy(net ? net->ipv6 : NULL, net ? net->ipv6_len : 0, ipv6, 16);
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x38, ipv6, 16) != 0)
            return -1;
    }
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x4E, zero16, 16) != 0)
        return -1;
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x4D,
                      opt->fingerprint, opt->fingerprint_len) != 0)
        return -1;
    {
        uint8_t svc[32];
        padded_copy(opt->service_name, opt->service_name_len, svc, 32);
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x39, svc, 32) != 0)
            return -1;
    }
    {
        uint8_t sid[64];
        padded_copy(net ? net->static_id : NULL, net ? net->static_id_len : 0, sid, 64);
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x54, sid, 64) != 0)
            return -1;
    }
    {
        static const uint8_t zero1 = 0x00;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x62, &zero1, 1) != 0)
            return -1;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x6B, &zero1, 1) != 0)
            return -1;
    }
    {
        static const uint8_t v[8] = { 0x00, 0x00, 0x01, 0x00, 0x00, 0x0C, 0x00, 0x00 };
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x7E, v, 8) != 0)
            return -1;
    }
    {
        static const uint8_t v40 = 0x40, v00 = 0x00, v02 = 0x02;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x70, &v40, 1) != 0)
            return -1;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x6F, &v00, 1) != 0)
            return -1;
        if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x79, &v02, 1) != 0)
            return -1;
    }

    /* 0x76 carries the IP string, exactly as Go's ipString logic. */
    ip_string = NULL;
    if (net) {
        if (net->ip_string) {
            ip_string = trim_left(net->ip_string);
            if (*ip_string == '\0')
                ip_string = NULL;
        }
        if (!ip_string && net->ip) {
            ip_string = trim_left(net->ip);
            if (*ip_string == '\0')
                ip_string = NULL;
        }
    }
    if (!ip_string)
        ip_string = "0.0.0.0";
    if (put_attribute(attrs, sizeof attrs, &attrs_len, 0x76,
                      (const uint8_t *)ip_string, strlen(ip_string)) != 0)
        return -1;

    preamble[preamble_len - 2] = (uint8_t)((attrs_len >> 8) & 0xFF);
    preamble[preamble_len - 1] = (uint8_t)(attrs_len & 0xFF);

    if (outcap < 23 + preamble_len + attrs_len)
        return -1;

    memcpy(out, header_raw, 23);
    memcpy(out + 23, preamble, preamble_len);
    memcpy(out + 23 + preamble_len, attrs, attrs_len);
    *outlen = 23 + preamble_len + attrs_len;
    return 0;
}
