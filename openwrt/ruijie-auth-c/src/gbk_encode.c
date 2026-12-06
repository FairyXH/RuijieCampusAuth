#include "gbk_encode.h"

#include "gbk_table.h"
#include "util.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint32_t rune;
    uint16_t gbk;
} reverse_entry;

static reverse_entry *reverse_table;
static size_t reverse_count;
static pthread_once_t reverse_once = PTHREAD_ONCE_INIT;
static __thread const char *last_error = "encoding: rune not supported by encoding.";

static int compare_reverse(const void *a, const void *b)
{
    const reverse_entry *left = a;
    const reverse_entry *right = b;

    if (left->rune < right->rune)
        return -1;
    if (left->rune > right->rune)
        return 1;
    return (int)left->gbk - (int)right->gbk;
}

static void build_reverse(void)
{
    size_t i;
    size_t kept = 0;

    reverse_table = xmalloc(GBK_TABLE_LEN * sizeof *reverse_table);
    for (i = 0; i < GBK_TABLE_LEN; i++) {
        reverse_table[i].gbk = (uint16_t)(GBK_TABLE[i] >> 16);
        reverse_table[i].rune = GBK_TABLE[i] & 0xFFFF;
    }
    reverse_count = GBK_TABLE_LEN;
    qsort(reverse_table, reverse_count, sizeof *reverse_table, compare_reverse);
    /* Keep one code per rune; the table is sorted by (rune, gbk), so the
     * first entry wins, matching the lowest two-byte code. */
    for (i = 0; i < reverse_count; i++) {
        if (kept > 0 && reverse_table[kept - 1].rune == reverse_table[i].rune)
            continue;
        reverse_table[kept++] = reverse_table[i];
    }
    reverse_count = kept;
}

static int lookup_gbk(uint32_t rune, uint16_t *gbk)
{
    size_t low = 0;
    size_t high = reverse_count;

    while (low < high) {
        size_t mid = (low + high) / 2;

        if (reverse_table[mid].rune == rune) {
            *gbk = reverse_table[mid].gbk;
            return 1;
        }
        if (reverse_table[mid].rune < rune)
            low = mid + 1;
        else
            high = mid;
    }
    return 0;
}

int gbk_encode(const char *text, size_t len, uint8_t *out, size_t outcap,
               size_t *outlen)
{
    const uint8_t *input = (const uint8_t *)text;
    size_t used = 0;
    size_t i = 0;

    pthread_once(&reverse_once, build_reverse);
    *outlen = 0;
    while (i < len) {
        uint32_t rune;
        size_t width = utf8_decode(input + i, len - i, &rune);
        uint16_t gbk;

        if (rune == 0xFFFD && width == 1) {
            last_error = "encoding: invalid UTF-8";
            return -1;
        }
        if (rune < 0x80) {
            if (used + 1 > outcap)
                goto too_small;
            out[used++] = (uint8_t)rune;
        } else if (lookup_gbk(rune, &gbk)) {
            if (used + 2 > outcap)
                goto too_small;
            out[used++] = (uint8_t)(gbk >> 8);
            out[used++] = (uint8_t)(gbk & 0xFF);
        } else {
            last_error = "encoding: rune not supported by encoding.";
            return -1;
        }
        i += width;
    }
    *outlen = used;
    return 0;

too_small:
    last_error = "encoding: rune not supported by encoding.";
    return -1;
}

const char *gbk_encode_error(void)
{
    return last_error;
}
