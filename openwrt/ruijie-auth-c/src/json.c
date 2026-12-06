#include "json.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- parser -------------------------------------------------------- */

typedef struct {
    const char *data;
    size_t len;
    size_t pos;
    char *err;
    size_t errcap;
    int failed;
} parser;

static void fail(parser *p, const char *fmt, ...)
{
    va_list ap;

    if (p->failed)
        return;
    p->failed = 1;
    if (p->err && p->errcap) {
        va_start(ap, fmt);
        vsnprintf(p->err, p->errcap, fmt, ap);
        va_end(ap);
    }
}

static void skip_space(parser *p)
{
    while (p->pos < p->len) {
        char c = p->data[p->pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
            p->pos++;
        else
            break;
    }
}

static jval *parse_value(parser *p);

static jval *new_value(int type)
{
    jval *value = xcalloc(1, sizeof *value);

    value->type = type;
    return value;
}

static int hex_digit(int c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

static int parse_hex4(parser *p, uint32_t *out)
{
    uint32_t value = 0;
    int i;

    if (p->pos + 4 > p->len) {
        fail(p, "unexpected end of JSON input");
        return 0;
    }
    for (i = 0; i < 4; i++) {
        int digit = hex_digit((unsigned char)p->data[p->pos + i]);
        if (digit < 0) {
            fail(p, "invalid character in \\u escape");
            return 0;
        }
        value = (value << 4) | (uint32_t)digit;
    }
    p->pos += 4;
    *out = value;
    return 1;
}

static char *parse_string(parser *p, size_t *outlen)
{
    sbuf out;

    sbuf_init(&out);
    p->pos++; /* opening quote */
    while (p->pos < p->len) {
        unsigned char c = (unsigned char)p->data[p->pos];

        if (c == '"') {
            p->pos++;
            if (!out.data)
                out.data = xstrdup("");
            *outlen = out.len;
            return out.data;
        }
        if (c < 0x20) {
            fail(p, "invalid character %#02x in string literal", c);
            sbuf_free(&out);
            return NULL;
        }
        if (c != '\\') {
            sbuf_addc(&out, (char)c);
            p->pos++;
            continue;
        }
        p->pos++;
        if (p->pos >= p->len) {
            fail(p, "unexpected end of JSON input");
            sbuf_free(&out);
            return NULL;
        }
        switch (p->data[p->pos]) {
        case '"':
            sbuf_addc(&out, '"');
            p->pos++;
            break;
        case '\\':
            sbuf_addc(&out, '\\');
            p->pos++;
            break;
        case '/':
            sbuf_addc(&out, '/');
            p->pos++;
            break;
        case 'b':
            sbuf_addc(&out, '\b');
            p->pos++;
            break;
        case 'f':
            sbuf_addc(&out, '\f');
            p->pos++;
            break;
        case 'n':
            sbuf_addc(&out, '\n');
            p->pos++;
            break;
        case 'r':
            sbuf_addc(&out, '\r');
            p->pos++;
            break;
        case 't':
            sbuf_addc(&out, '\t');
            p->pos++;
            break;
        case 'u': {
            uint32_t cp, low;
            uint8_t encoded[4];
            size_t width;

            p->pos++;
            if (!parse_hex4(p, &cp)) {
                sbuf_free(&out);
                return NULL;
            }
            if (cp >= 0xD800 && cp <= 0xDBFF) {
                if (p->pos + 1 < p->len && p->data[p->pos] == '\\' &&
                    p->data[p->pos + 1] == 'u') {
                    p->pos += 2;
                    if (!parse_hex4(p, &low)) {
                        sbuf_free(&out);
                        return NULL;
                    }
                    if (low >= 0xDC00 && low <= 0xDFFF)
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                    else
                        cp = 0xFFFD;
                } else {
                    cp = 0xFFFD;
                }
            } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                cp = 0xFFFD;
            }
            width = utf8_encode(cp, encoded);
            sbuf_addn(&out, encoded, width);
            break;
        }
        default:
            fail(p, "invalid character in string escape");
            sbuf_free(&out);
            return NULL;
        }
    }
    fail(p, "unexpected end of JSON input");
    sbuf_free(&out);
    return NULL;
}

static jval *parse_number(parser *p)
{
    size_t start = p->pos;
    int has_digit = 0;
    char *text;
    jval *value;

    if (p->pos < p->len && p->data[p->pos] == '-')
        p->pos++;
    while (p->pos < p->len && p->data[p->pos] >= '0' && p->data[p->pos] <= '9') {
        p->pos++;
        has_digit = 1;
    }
    if (!has_digit) {
        fail(p, "invalid number literal");
        return NULL;
    }
    if (p->pos < p->len && p->data[p->pos] == '.') {
        p->pos++;
        has_digit = 0;
        while (p->pos < p->len && p->data[p->pos] >= '0' &&
               p->data[p->pos] <= '9') {
            p->pos++;
            has_digit = 1;
        }
        if (!has_digit) {
            fail(p, "invalid number literal");
            return NULL;
        }
    }
    if (p->pos < p->len && (p->data[p->pos] == 'e' || p->data[p->pos] == 'E')) {
        p->pos++;
        if (p->pos < p->len && (p->data[p->pos] == '+' || p->data[p->pos] == '-'))
            p->pos++;
        has_digit = 0;
        while (p->pos < p->len && p->data[p->pos] >= '0' &&
               p->data[p->pos] <= '9') {
            p->pos++;
            has_digit = 1;
        }
        if (!has_digit) {
            fail(p, "invalid number literal");
            return NULL;
        }
    }
    text = xstrndup(p->data + start, p->pos - start);
    value = new_value(JSON_NUMBER);
    value->number = strtod(text, NULL);
    free(text);
    return value;
}

static jval *parse_literal(parser *p, const char *text, int type, int boolean)
{
    size_t n = strlen(text);

    if (p->pos + n > p->len || strncmp(p->data + p->pos, text, n) != 0) {
        fail(p, "invalid character looking for literal");
        return NULL;
    }
    p->pos += n;
    if (type == JSON_NULL)
        return new_value(JSON_NULL);
    {
        jval *value = new_value(JSON_BOOL);
        value->boolean = boolean;
        return value;
    }
}

static jval *parse_array(parser *p)
{
    jval *value = new_value(JSON_ARRAY);
    size_t cap = 0;

    p->pos++; /* [ */
    skip_space(p);
    if (p->pos < p->len && p->data[p->pos] == ']') {
        p->pos++;
        return value;
    }
    for (;;) {
        jval *item = parse_value(p);
        if (!item) {
            json_free(value);
            return NULL;
        }
        if (value->count == cap) {
            cap = cap ? cap * 2 : 8;
            value->items = xrealloc(value->items, cap * sizeof *value->items);
        }
        value->items[value->count++] = item;
        skip_space(p);
        if (p->pos < p->len && p->data[p->pos] == ',') {
            p->pos++;
            skip_space(p);
            continue;
        }
        if (p->pos < p->len && p->data[p->pos] == ']') {
            p->pos++;
            return value;
        }
        fail(p, "invalid character after array element");
        json_free(value);
        return NULL;
    }
}

static jval *parse_object(parser *p)
{
    jval *value = new_value(JSON_OBJECT);
    size_t cap = 0;

    p->pos++; /* { */
    skip_space(p);
    if (p->pos < p->len && p->data[p->pos] == '}') {
        p->pos++;
        return value;
    }
    for (;;) {
        char *key;
        size_t keylen;
        jval *item;

        skip_space(p);
        if (p->pos >= p->len || p->data[p->pos] != '"') {
            fail(p, "invalid character looking for object key");
            json_free(value);
            return NULL;
        }
        key = parse_string(p, &keylen);
        if (!key) {
            json_free(value);
            return NULL;
        }
        skip_space(p);
        if (p->pos >= p->len || p->data[p->pos] != ':') {
            fail(p, "invalid character after object key");
            free(key);
            json_free(value);
            return NULL;
        }
        p->pos++;
        item = parse_value(p);
        if (!item) {
            free(key);
            json_free(value);
            return NULL;
        }
        if (value->count == cap) {
            cap = cap ? cap * 2 : 8;
            value->items = xrealloc(value->items, cap * sizeof *value->items);
            value->keys = xrealloc(value->keys, cap * sizeof *value->keys);
            value->keylens = xrealloc(value->keylens, cap * sizeof *value->keylens);
        }
        value->keys[value->count] = key;
        value->keylens[value->count] = keylen;
        value->items[value->count] = item;
        value->count++;
        skip_space(p);
        if (p->pos < p->len && p->data[p->pos] == ',') {
            p->pos++;
            continue;
        }
        if (p->pos < p->len && p->data[p->pos] == '}') {
            p->pos++;
            return value;
        }
        fail(p, "invalid character after object value");
        json_free(value);
        return NULL;
    }
}

static jval *parse_value(parser *p)
{
    skip_space(p);
    if (p->pos >= p->len) {
        fail(p, "unexpected end of JSON input");
        return NULL;
    }
    switch (p->data[p->pos]) {
    case '{':
        return parse_object(p);
    case '[':
        return parse_array(p);
    case '"': {
        size_t len = 0;
        char *text = parse_string(p, &len);
        jval *value;

        if (!text)
            return NULL;
        value = new_value(JSON_STRING);
        value->string = text;
        value->slen = len;
        return value;
    }
    case 't':
        return parse_literal(p, "true", JSON_BOOL, 1);
    case 'f':
        return parse_literal(p, "false", JSON_BOOL, 0);
    case 'n':
        return parse_literal(p, "null", JSON_NULL, 0);
    default:
        if (p->data[p->pos] == '-' ||
            (p->data[p->pos] >= '0' && p->data[p->pos] <= '9'))
            return parse_number(p);
        fail(p, "invalid character '%c' looking for beginning of value",
             p->data[p->pos]);
        return NULL;
    }
}

jval *json_parse(const char *data, size_t len, char *err, size_t errcap)
{
    parser p;
    jval *value;

    memset(&p, 0, sizeof p);
    p.data = data ? data : "";
    p.len = data ? len : 0;
    p.err = err;
    p.errcap = errcap;
    if (err && errcap)
        err[0] = '\0';
    value = parse_value(&p);
    if (!value)
        return NULL;
    skip_space(&p);
    if (p.pos != p.len) {
        fail(&p, "invalid character after top-level value");
        json_free(value);
        return NULL;
    }
    return value;
}

void json_free(jval *value)
{
    size_t i;

    if (!value)
        return;
    for (i = 0; i < value->count; i++) {
        json_free(value->items[i]);
        if (value->keys && value->keys[i])
            free(value->keys[i]);
    }
    free(value->items);
    free(value->keys);
    free(value->keylens);
    free(value->string);
    free(value);
}

jval *json_get(const jval *object, const char *key)
{
    size_t i;
    size_t keylen;

    if (!object || object->type != JSON_OBJECT || !key)
        return NULL;
    keylen = strlen(key);
    for (i = object->count; i > 0; i--) {
        if (object->keylens[i - 1] == keylen &&
            memcmp(object->keys[i - 1], key, keylen) == 0)
            return object->items[i - 1];
    }
    return NULL;
}

int json_get_string(const jval *object, const char *key, char **out)
{
    jval *value = json_get(object, key);

    if (!value || value->type != JSON_STRING)
        return 0;
    *out = value->string ? value->string : "";
    return 1;
}

int json_get_number(const jval *object, const char *key, double *out)
{
    jval *value = json_get(object, key);

    if (!value || value->type != JSON_NUMBER)
        return 0;
    *out = value->number;
    return 1;
}

int json_get_bool(const jval *object, const char *key, int *out)
{
    jval *value = json_get(object, key);

    if (!value || value->type != JSON_BOOL)
        return 0;
    *out = value->boolean;
    return 1;
}

const char *json_string_value(const jval *value)
{
    if (!value || value->type != JSON_STRING)
        return NULL;
    return value->string ? value->string : "";
}

/* ---- writer -------------------------------------------------------- */

void jw_init(jw *w, sbuf *out)
{
    memset(w, 0, sizeof *w);
    w->out = out;
    w->depth = 0;
    w->first[0] = 1;
}

static void indent(jw *w)
{
    int i;

    for (i = 0; i < w->depth; i++)
        sbuf_add(w->out, "  ");
}

/* Emits the separator before a member/element and marks the container. */
static void separator(jw *w)
{
    if (w->depth <= 0) {
        sbuf_addc(w->out, '\n');
        return;
    }
    if (!w->first[w->depth]) {
        sbuf_addc(w->out, ',');
    } else {
        w->first[w->depth] = 0;
    }
    sbuf_addc(w->out, '\n');
    indent(w);
}

void jw_begin_object(jw *w)
{
    sbuf_addc(w->out, '{');
    w->depth++;
    if (w->depth < (int)sizeof w->first)
        w->first[w->depth] = 1;
}

void jw_end_object(jw *w)
{
    int had_entries = w->depth > 0 &&
                      w->depth < (int)sizeof w->first && !w->first[w->depth];

    if (had_entries) {
        sbuf_addc(w->out, '\n');
        w->depth--;
        indent(w);
    } else if (w->depth > 0) {
        w->depth--;
    }
    sbuf_addc(w->out, '}');
}

void jw_begin_array(jw *w)
{
    sbuf_addc(w->out, '[');
    w->depth++;
    if (w->depth < (int)sizeof w->first)
        w->first[w->depth] = 1;
}

void jw_end_array(jw *w)
{
    int had_entries = w->depth > 0 &&
                      w->depth < (int)sizeof w->first && !w->first[w->depth];

    if (had_entries) {
        sbuf_addc(w->out, '\n');
        w->depth--;
        indent(w);
    } else if (w->depth > 0) {
        w->depth--;
    }
    sbuf_addc(w->out, ']');
}

void jw_key(jw *w, const char *key)
{
    separator(w);
    json_escape_into(w->out, key, strlen(key));
    sbuf_add(w->out, ": ");
}

void jw_elem(jw *w)
{
    separator(w);
}

void jw_string(jw *w, const char *value)
{
    json_escape_into(w->out, value ? value : "", value ? strlen(value) : 0);
}

void jw_stringn(jw *w, const char *value, size_t len)
{
    json_escape_into(w->out, value ? value : "", value ? len : 0);
}

void jw_int(jw *w, long long value)
{
    sbuf_addf(w->out, "%lld", value);
}

void jw_number(jw *w, double value)
{
    char text[64];
    int precision;

    if (value == 0) {
        sbuf_add(w->out, "0");
        return;
    }
    /* encoding/json uses 'f' for |v| in [1e-6, 1e21) and 'e' outside it. */
    if (fabs(value) < 1e-6 || fabs(value) >= 1e21) {
        for (precision = 0; precision <= 17; precision++) {
            snprintf(text, sizeof text, "%.*e", precision, value);
            if (strtod(text, NULL) == value)
                break;
        }
    } else {
        for (precision = 0; precision <= 17; precision++) {
            snprintf(text, sizeof text, "%.*f", precision, value);
            if (strtod(text, NULL) == value)
                break;
        }
    }
    sbuf_add(w->out, text);
}

void jw_bool(jw *w, int value)
{
    sbuf_add(w->out, value ? "true" : "false");
}

void jw_null(jw *w)
{
    sbuf_add(w->out, "null");
}
