#include "proto.h"
#include <string.h>

#include "gbk_table.h"

/* Two-byte GBK -> Unicode. The table is sorted by GBK code. */
static int lookup(uint16_t code, uint32_t *rune)
{
    int lo = 0, hi = GBK_TABLE_LEN - 1;

    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        uint16_t c = (uint16_t)(GBK_TABLE[mid] >> 16);
        if (c == code) {
            *rune = GBK_TABLE[mid] & 0xFFFFu;
            return 0;
        }
        if (c < code)
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return -1;
}

static size_t put_utf8(uint32_t cp, uint8_t *out)
{
    if (cp < 0x80) {
        out[0] = (uint8_t)cp;
        return 1;
    }
    if (cp < 0x800) {
        out[0] = (uint8_t)(0xC0 | (cp >> 6));
        out[1] = (uint8_t)(0x80 | (cp & 0x3F));
        return 2;
    }
    out[0] = (uint8_t)(0xE0 | (cp >> 12));
    out[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    out[2] = (uint8_t)(0x80 | (cp & 0x3F));
    return 3;
}

int gbk_decode(const uint8_t *in, size_t len,
               uint8_t *out, size_t outcap, size_t *outlen)
{
    size_t i = 0, n = 0;

    while (i < len) {
        uint32_t cp;
        size_t width;

        if (in[i] < 0x80) {
            cp = in[i];
            i += 1;
        } else if (in[i] >= 0x81 && in[i] <= 0xFE && i + 1 < len &&
                   in[i + 1] >= 0x40 && in[i + 1] <= 0xFE && in[i + 1] != 0x7F) {
            uint16_t code = (uint16_t)(((uint16_t)in[i] << 8) | in[i + 1]);
            if (lookup(code, &cp) != 0)
                return -1;
            i += 2;
        } else {
            /* Four-byte GB18030 and stray bytes are not in the table. */
            return -1;
        }

        width = put_utf8(cp, out + n);
        if (n + width > outcap)
            return -1;
        n += width;
    }

    *outlen = n;
    return 0;
}
