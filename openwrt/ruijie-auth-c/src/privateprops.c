#include "privateprops.h"

#include "proto.h"
#include "util.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAXIMUM_PRIVATE_PROPERTY_PACKET 0x578
#define MESSAGE_MAX 192

static const uint8_t marker[4] = {0x00, 0x00, 0x13, 0x11};

typedef struct {
    const char *name;
    uint8_t type;
} name_entry;

static const name_entry property_names[] = {
    {"SU_NEWEST_VER", 5},
    {"PROXY_AVOID", 20},
    {"DIALUP_AVOID", 21},
    {"SU_UPGRADE_URL", 55},
    {"ACCOUNT_INFO", 60},
    {"PERSIONAL_INFO", 61},
    {"SERVER_LIST_UPDATE", 66},
    {"BROADCASE_INFO", 82},
    {"REJECT_REASON", 83},
    {"SU_REAUTH_INTERV", 86},
    {"HELLO_INTERV", 89},
    {"INDICATE_PORT", 90},
    {"INDICATE_SERV_IP", 91},
    {"ENCRYPT_KEY", 92},
    {"ENCRYPT_IV", 93},
    {"SERVER_UTC_TIME", 94},
    {"RADIUS_SERV_TYPE", 97},
    {"SERVER_LIST_UPDATE_LEGACY", 102},
    {"USER_LOGIN_URL", 104},
    {"MSG_CLIENT_PORT", 110},
    {"UTRUST_URL", 114},
    {"SMP_IPADDRESS", 115},
    {"PROXY_DECTECT_KINDS", 116},
    {"CLIENT_MSG_PERIOD", 117},
    {"AUTO_OPEN_SSO_URL", 119},
    {"DIRECT_COMM_HIGHEST_VERSION", 121},
    {"DIRECT_COMM_HEARTBEAT_FLAGS", 128},
    {"WIFI_CNNT_NUM_FLAGS", 152},
};

static int string_property_type(uint8_t type)
{
    switch (type) {
    case 55:
    case 60:
    case 61:
    case 66:
    case 82:
    case 83:
    case 102:
    case 104:
    case 114:
        return 1;
    default:
        return 0;
    }
}

static const char *property_name(uint8_t type)
{
    static char unknown[PRIVATE_PROPERTY_NAME_MAX];
    size_t i;

    for (i = 0; i < sizeof property_names / sizeof property_names[0]; i++) {
        if (property_names[i].type == type)
            return property_names[i].name;
    }
    snprintf(unknown, sizeof unknown, "UNKNOWN_0x%02X", type);
    return unknown;
}

static int marker_at(const uint8_t *data, size_t len, size_t offset)
{
    return offset + 4 <= len && memcmp(data + offset, marker, 4) == 0;
}

static uint16_t read_u16(const uint8_t *data, size_t offset)
{
    return (uint16_t)((uint16_t)data[offset] << 8 | data[offset + 1]);
}

static int32_t read_u32(const uint8_t *data, size_t offset)
{
    return (int32_t)((uint32_t)data[offset] << 24 |
                     (uint32_t)data[offset + 1] << 16 |
                     (uint32_t)data[offset + 2] << 8 | data[offset + 3]);
}

static char *latin1_string(const uint8_t *value, size_t len)
{
    sbuf out;
    size_t i;

    sbuf_init(&out);
    for (i = 0; i < len; i++) {
        uint8_t encoded[4];
        size_t width = utf8_encode(value[i], encoded);

        sbuf_addn(&out, encoded, width);
    }
    return out.data ? out.data : xstrdup("");
}

/* decodePrivateText: GB18030 when possible, otherwise latin-1, then trim
 * NUL bytes from both ends (strings.Trim(s, "\x00")). */
static char *decode_private_text(const uint8_t *value, size_t len)
{
    char *text = NULL;

    if (len == 0)
        return xstrdup("");
    {
        uint8_t *buffer = xmalloc(len * 4 + 1);
        size_t outlen = 0;

        if (gbk_decode(value, len, buffer, len * 4, &outlen) == 0)
            text = xstrndup((const char *)buffer, outlen);
        free(buffer);
    }
    if (!text)
        text = latin1_string(value, len);
    {
        size_t start = 0;
        size_t end = strlen(text);

        while (start < end && text[start] == '\0')
            start++;
        while (end > start && text[end - 1] == '\0')
            end--;
        {
            char *trimmed = xstrndup(text + start, end - start);

            free(text);
            text = trimmed;
        }
    }
    return text;
}

static void add_message(private_props *props, const char *message)
{
    props->messages = xrealloc(props->messages,
                               (size_t)(props->message_count + 1) *
                                   sizeof *props->messages);
    props->messages[props->message_count++] = xstrdup(message);
}

static void add_error(private_props *props, const char *fmt, ...)
{
    char text[256];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof text, fmt, ap);
    va_end(ap);
    props->errors = xrealloc(props->errors,
                             (size_t)(props->error_count + 1) *
                                 sizeof *props->errors);
    props->errors[props->error_count++] = xstrdup(text);
}

static void decode_property(uint8_t type, const uint8_t *value, size_t len,
                            priv_property *property)
{
    memset(property, 0, sizeof *property);
    property->type = type;
    snprintf(property->name, sizeof property->name, "%s", property_name(type));
    property->raw = xmalloc(len ? len : 1);
    if (len)
        memcpy(property->raw, value, len);
    property->raw_len = len;
    if (type == 92 || type == 93) {
        uint8_t *decoded = xmalloc(len ? len : 1);
        size_t outlen = len;
        static const uint8_t rc4_key[] = "com.ruijie.www";

        if (len && rc4_transform(value, len, rc4_key, sizeof rc4_key - 1,
                                 decoded)) {
            memcpy(property->raw, decoded, len);
        }
        free(decoded);
        (void)outlen;
        property->hex = hex_encode_lower(property->raw, property->raw_len);
        return;
    }
    if (string_property_type(type)) {
        property->text = decode_private_text(value, len);
        property->has_text = 1;
        property->hex = hex_encode_lower(property->raw, property->raw_len);
        return;
    }
    switch (len) {
    case 1:
        property->number = value[0];
        property->has_number = 1;
        break;
    case 2:
        property->number = (long long)((uint16_t)value[0] << 8 | value[1]);
        property->has_number = 1;
        break;
    case 4:
        property->number = (long long)((uint32_t)value[0] << 24 |
                                       (uint32_t)value[1] << 16 |
                                       (uint32_t)value[2] << 8 | value[3]);
        property->has_number = 1;
        break;
    case 8:
        property->number =
            (long long)((uint64_t)value[0] << 56 | (uint64_t)value[1] << 48 |
                        (uint64_t)value[2] << 40 | (uint64_t)value[3] << 32 |
                        (uint64_t)value[4] << 24 | (uint64_t)value[5] << 16 |
                        (uint64_t)value[6] << 8 | value[7]);
        property->has_number = 1;
        break;
    default:
        break;
    }
    property->hex = hex_encode_lower(property->raw, property->raw_len);
}

void private_props_parse(const uint8_t *payload, size_t len,
                         private_props *out)
{
    const uint8_t *data = payload;
    size_t total = len;
    size_t pos = 0;

    memset(out, 0, sizeof *out);
    if (total > MAXIMUM_PRIVATE_PROPERTY_PACKET) {
        add_error(out, "私有属性长度 %d 超过上限 %d", (int)total,
                  MAXIMUM_PRIVATE_PROPERTY_PACKET);
        return;
    }
    /* Section 1: marker + 2B length + GBK message. */
    if (total < 6 || !marker_at(data, total, 0)) {
        add_error(out, "缺少段 1 标记");
        return;
    }
    {
        int message_length = read_u16(data, 4);

        if ((size_t)message_length + 6 > total) {
            add_error(out, "段 1 长度 %d 超出数据范围", message_length);
            return;
        }
        {
            char *message = decode_private_text(data + 6, (size_t)message_length);
            char *trimmed = str_trim_dup(message);

            if (trimmed[0] != '\0')
                add_message(out, message);
            free(trimmed);
            free(message);
        }
        pos = 6 + (size_t)message_length;
    }

    /* Section 2: fixed 0x6F layout with a count of 32-byte entries. */
    if (pos + 0x6F <= total) {
        if (!marker_at(data, total, pos)) {
            add_error(out, "偏移 %d 处缺少段 2 标记", (int)pos);
            out->consumed_bytes = (int)pos;
            return;
        }
        pos += 6;
        out->has_section2 = 1;
        out->section2_value = read_u32(data, pos);
        {
            int count = data[pos + 0x68];

            pos += 0x69;
            if ((size_t)count * 0x20 + pos <= total) {
                pos += (size_t)count * 0x20;
            } else {
                add_error(out, "段 2 条目数 %d 超出数据范围", count);
                out->consumed_bytes = (int)pos;
                return;
            }
        }
    } else {
        out->consumed_bytes = (int)pos;
        return;
    }

    /* Sections 3/4: marker + version + sub, version must be 1 and sub < 2. */
    {
        int section;

        for (section = 3; section <= 4; section++) {
            uint8_t version;
            uint8_t sub;

            if (pos + 6 > total) {
                out->consumed_bytes = (int)pos;
                return;
            }
            if (!marker_at(data, total, pos)) {
                add_error(out, "偏移 %d 处缺少段 %d 标记", (int)pos, section);
                out->consumed_bytes = (int)pos;
                return;
            }
            version = data[pos + 4];
            sub = data[pos + 5];
            if (version == 1 && sub < 2) {
                pos += 6;
            } else {
                add_error(out, "段 %d 版本 %d/%d 被拒绝", section, version, sub);
                out->consumed_bytes = (int)pos;
                return;
            }
        }
    }

    /* Section 5: 15 obfuscated bytes, de-obfuscated in place. */
    if (pos + 15 > total) {
        out->consumed_bytes = (int)pos;
        return;
    }
    {
        uint8_t plain[15];

        memcpy(plain, data + pos, 15);
        obfuscate(plain, 15);
        if (!marker_at(plain, 15, 0)) {
            char *hex = hex_encode_upper(plain, 15);

            add_error(out, "段 5 解混淆后标记不匹配: %s", hex);
            free(hex);
            out->consumed_bytes = (int)pos;
            return;
        }
        if (plain[4] != 0x0A) {
            add_error(out, "段 5 门控字节 %02X != 0x0A", plain[4]);
            out->consumed_bytes = (int)pos;
            return;
        }
        out->has_section5_hash = 1;
        out->section5_hash = read_u32(plain, 6);
        out->has_section5_interval = 1;
        /* The Go parser multiplies in 32 bits before widening. */
        out->section5_interval_ms =
            (long long)((uint32_t)read_u32(plain, 10) * (uint32_t)1000);
        pos += 15;
    }

    /* Property TLV loop: [1311][type][len=value+2][value]. */
    while (pos + 6 <= total) {
        uint8_t type;
        int declared;
        size_t value_length;
        priv_property property;

        if (!marker_at(data, total, pos))
            break;
        type = data[pos + 4];
        declared = data[pos + 5];
        if (declared < 2) {
            add_error(out, "偏移 %d 处类型 %d 长度 %d 过小", (int)pos, type,
                      declared);
            break;
        }
        value_length = (size_t)(declared - 2);
        if (pos + 6 + value_length > total) {
            add_error(out, "偏移 %d 处类型 %d 超出数据范围", (int)pos, type);
            break;
        }
        decode_property(type, data + pos + 6, value_length, &property);
        out->properties = xrealloc(out->properties,
                                   (size_t)(out->property_count + 1) *
                                       sizeof *out->properties);
        out->properties[out->property_count++] = property;
        pos += 6 + value_length;
    }

    if (pos != total)
        add_error(out, "尾部残留 %d 字节", (int)(total - pos));
    out->consumed_bytes = (int)pos;
}

void private_props_free(private_props *props)
{
    int i;

    for (i = 0; i < props->property_count; i++) {
        free(props->properties[i].raw);
        free(props->properties[i].text);
        free(props->properties[i].hex);
    }
    free(props->properties);
    for (i = 0; i < props->message_count; i++)
        free(props->messages[i]);
    free(props->messages);
    for (i = 0; i < props->error_count; i++)
        free(props->errors[i]);
    free(props->errors);
    memset(props, 0, sizeof *props);
}

char *private_prop_display(const priv_property *property)
{
    char text[64];

    if (property->has_text)
        return xstrdup(property->text ? property->text : "");
    if (property->has_number) {
        snprintf(text, sizeof text, "%lld", property->number);
        return xstrdup(text);
    }
    return xstrdup(property->hex ? property->hex : "");
}

const uint8_t *private_prop_raw(const private_props *props, uint8_t type,
                                size_t *len)
{
    int i;

    for (i = 0; i < props->property_count; i++) {
        if (props->properties[i].type == type) {
            *len = props->properties[i].raw_len;
            return props->properties[i].raw;
        }
    }
    return NULL;
}

int private_prop_number(const private_props *props, uint8_t type,
                        long long *out)
{
    int i;

    for (i = 0; i < props->property_count; i++) {
        if (props->properties[i].type == type &&
            props->properties[i].has_number) {
            *out = props->properties[i].number;
            return 1;
        }
    }
    return 0;
}

void private_props_copy(private_props *dst, const private_props *src)
{
    int i;

    memset(dst, 0, sizeof *dst);
    dst->has_section2 = src->has_section2;
    dst->section2_value = src->section2_value;
    dst->has_section5_hash = src->has_section5_hash;
    dst->section5_hash = src->section5_hash;
    dst->has_section5_interval = src->has_section5_interval;
    dst->section5_interval_ms = src->section5_interval_ms;
    dst->consumed_bytes = src->consumed_bytes;
    if (src->property_count > 0) {
        dst->properties = xcalloc((size_t)src->property_count,
                                  sizeof *dst->properties);
        dst->property_count = src->property_count;
        for (i = 0; i < src->property_count; i++) {
            priv_property *out = &dst->properties[i];
            const priv_property *in = &src->properties[i];

            *out = *in;
            out->raw = xmalloc(in->raw_len ? in->raw_len : 1);
            if (in->raw_len)
                memcpy(out->raw, in->raw, in->raw_len);
            out->text = in->text ? xstrdup(in->text) : NULL;
            out->hex = in->hex ? xstrdup(in->hex) : NULL;
        }
    }
    if (src->message_count > 0) {
        dst->messages = xcalloc((size_t)src->message_count,
                                sizeof *dst->messages);
        dst->message_count = src->message_count;
        for (i = 0; i < src->message_count; i++)
            dst->messages[i] = xstrdup(src->messages[i]);
    }
    if (src->error_count > 0) {
        dst->errors =
            xcalloc((size_t)src->error_count, sizeof *dst->errors);
        dst->error_count = src->error_count;
        for (i = 0; i < src->error_count; i++)
            dst->errors[i] = xstrdup(src->errors[i]);
    }
}
