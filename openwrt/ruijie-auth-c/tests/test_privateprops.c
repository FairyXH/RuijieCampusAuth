#include "test.h"

#include "privateprops.h"
#include "proto.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>

static size_t append_marker(uint8_t *out, size_t used, uint8_t a, uint8_t b)
{
    out[used++] = 0x00;
    out[used++] = 0x00;
    out[used++] = 0x13;
    out[used++] = 0x11;
    out[used++] = a;
    out[used++] = b;
    return used;
}

static void test_parse(void)
{
    uint8_t block[512];
    size_t used = 0;
    uint8_t plain[15] = {0x00, 0x00, 0x13, 0x11, 0x0A, 0x00, 0x19, 0x59,
                         0x4C, 0x7A, 0x00, 0x00, 0x00, 0x14, 0x00};
    uint8_t key_plain[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    uint8_t key_cipher[8];
    static const uint8_t rc4_key[] = "com.ruijie.www";
    private_props props;
    int i;

    used = append_marker(block, used, 0x00, 0x02);
    block[used++] = 'O';
    block[used++] = 'K';
    used = append_marker(block, used, 0x00, 0x00);
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    for (i = 0; i < 0x64; i++)
        block[used++] = 0x00;
    block[used++] = 0x00;
    used = append_marker(block, used, 0x01, 0x00);
    used = append_marker(block, used, 0x01, 0x01);
    obfuscate(plain, 15);
    memcpy(block + used, plain, 15);
    used += 15;
    used = append_marker(block, used, 0x56, 0x06);
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x3C;
    rc4_transform(key_plain, 8, rc4_key, sizeof rc4_key - 1, key_cipher);
    used = append_marker(block, used, 0x5C, 0x0A);
    memcpy(block + used, key_cipher, 8);
    used += 8;

    private_props_parse(block, used, &props);
    T_INT(props.error_count, 0);
    T_INT(props.consumed_bytes, (int)used);
    T_CHECK(props.has_section5_interval);
    T_INT(props.section5_interval_ms, 20000);
    T_CHECK(props.has_section5_hash);
    T_INT(props.section5_hash, 0x19594C7A);
    T_INT(props.message_count, 1);
    T_STREQ(props.messages[0], "OK");
    T_INT(props.property_count, 2);
    T_STREQ(props.properties[0].name, "SU_REAUTH_INTERV");
    T_INT(props.properties[0].type, 86);
    T_CHECK(props.properties[0].has_number);
    T_INT(props.properties[0].number, 60);
    T_STREQ(props.properties[0].hex, "0000003c");
    T_STREQ(props.properties[1].name, "ENCRYPT_KEY");
    T_CHECK(props.properties[1].raw_len == 8);
    T_CHECK(memcmp(props.properties[1].raw, key_plain, 8) == 0);
    {
        char *display = private_prop_display(&props.properties[0]);

        T_STREQ(display, "60");
        free(display);
    }
    private_props_free(&props);
}

static void test_errors(void)
{
    private_props props;
    uint8_t block[8] = {0x00, 0x00, 0x13, 0x11, 0x00, 0x02, 'O', 'K'};
    uint8_t bad[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};

    private_props_parse(block, sizeof block, &props);
    /* Section 1 alone is a valid (short) document: no properties, no
     * errors, and the parser stops after the message. */
    T_INT(props.error_count, 0);
    T_INT(props.message_count, 1);
    T_STREQ(props.messages[0], "OK");
    T_INT(props.consumed_bytes, (int)sizeof block);
    private_props_free(&props);

    private_props_parse(bad, sizeof bad, &props);
    T_CHECK(props.error_count > 0);
    T_STREQ(props.errors[0], "缺少段 1 标记");
    private_props_free(&props);
}

static void test_copy(void)
{
    private_props first;
    private_props second;
    uint8_t block[256];
    size_t used = 0;

    used = append_marker(block, used, 0x00, 0x02);
    block[used++] = 'H';
    block[used++] = 'i';
    used = append_marker(block, used, 0x00, 0x00);
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    {
        int i;

        for (i = 0; i < 0x64; i++)
            block[used++] = 0x00;
    }
    block[used++] = 0x00;
    used = append_marker(block, used, 0x01, 0x00);
    used = append_marker(block, used, 0x01, 0x01);
    {
        uint8_t plain[15] = {0x00, 0x00, 0x13, 0x11, 0x0A, 0x00, 0x19, 0x59,
                             0x4C, 0x7A, 0x00, 0x00, 0x00, 0x14, 0x00};

        obfuscate(plain, 15);
        memcpy(block + used, plain, 15);
        used += 15;
    }
    used = append_marker(block, used, 0x56, 0x06);
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x00;
    block[used++] = 0x3C;

    private_props_parse(block, used, &first);
    private_props_copy(&second, &first);
    T_INT(second.property_count, first.property_count);
    T_INT(second.message_count, 1);
    T_STREQ(second.messages[0], "Hi");
    T_INT(second.section5_interval_ms, 20000);
    private_props_free(&first);
    T_INT(second.property_count, 1);
    private_props_free(&second);
}

void test_privateprops_run(void)
{
    test_parse();
    test_errors();
    test_copy();
}
