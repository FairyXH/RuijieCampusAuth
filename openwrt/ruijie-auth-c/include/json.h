/*
 * Minimal JSON reader/writer shaped to reproduce Go's encoding/json output
 * (MarshalIndent with two-space indentation and HTML escaping).
 */
#ifndef RUIJIE_JSON_H
#define RUIJIE_JSON_H

#include "util.h"

enum {
    JSON_NULL = 0,
    JSON_BOOL,
    JSON_NUMBER,
    JSON_STRING,
    JSON_ARRAY,
    JSON_OBJECT
};

typedef struct jval jval;

struct jval {
    int type;
    int boolean;
    double number;
    char *string;   /* JSON_STRING: NUL terminated UTF-8 */
    size_t slen;
    jval **items;   /* ARRAY/OBJECT values */
    char **keys;    /* OBJECT keys */
    size_t *keylens;
    size_t count;
};

/* Parses a document. Returns NULL on error; err (optional) carries text. */
jval *json_parse(const char *data, size_t len, char *err, size_t errcap);
void json_free(jval *value);

/* Object access: last duplicate key wins, mirroring Go's decoder. */
jval *json_get(const jval *object, const char *key);
/* Typed accessors return 1 on success. */
int json_get_string(const jval *object, const char *key, char **out);
int json_get_number(const jval *object, const char *key, double *out);
int json_get_bool(const jval *object, const char *key, int *out);

const char *json_string_value(const jval *value);   /* NULL if not a string */

/* ---- writer -------------------------------------------------------- */

typedef struct {
    sbuf *out;
    int depth;
    unsigned char first[64];
} jw;

void jw_init(jw *w, sbuf *out);
void jw_begin_object(jw *w);
void jw_end_object(jw *w);
void jw_begin_array(jw *w);
void jw_end_array(jw *w);
/* Starts an object member: comma/newline/indent then "key": */
void jw_key(jw *w, const char *key);
/* Starts an array element: comma/newline/indent. */
void jw_elem(jw *w);

void jw_string(jw *w, const char *value);
void jw_stringn(jw *w, const char *value, size_t len);
void jw_int(jw *w, long long value);
void jw_number(jw *w, double value);
void jw_bool(jw *w, int value);
void jw_null(jw *w);

#endif /* RUIJIE_JSON_H */
