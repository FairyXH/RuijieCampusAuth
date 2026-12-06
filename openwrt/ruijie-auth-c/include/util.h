/*
 * Shared helpers for the ruijie-auth daemon layer.
 *
 * The Go reference uses runtime semantics (Go strings, time.Duration,
 * encoding/json, os.WriteFile+rename); these helpers reproduce the parts the
 * daemon depends on.
 */
#ifndef RUIJIE_UTIL_H
#define RUIJIE_UTIL_H

#include <stddef.h>
#include <stdint.h>

/* ---- memory -------------------------------------------------------- */

void *xmalloc(size_t size);
void *xcalloc(size_t count, size_t size);
void *xrealloc(void *ptr, size_t size);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t len);

/* ---- strings ------------------------------------------------------- */

int str_eq(const char *a, const char *b);
int str_eq_ci(const char *a, const char *b);
int str_starts_with(const char *s, const char *prefix);
int str_starts_with_ci(const char *s, const char *prefix);
int str_contains(const char *s, const char *needle);
int str_has_suffix_ci(const char *s, const char *suffix);
char *str_trim_dup(const char *s);            /* Go strings.TrimSpace */
char *str_replace_all(const char *s, const char *old, const char *new_);
char *str_lower_dup(const char *s);
char *str_upper_dup(const char *s);

/* Go strconv.ParseFloat / Atoi. Return 1 on success, 0 on failure (the
 * caller keeps its fallback value). */
int parse_float64(const char *s, double *out);
int parse_int(const char *s, long *out);

/* Go fmt "%s" style join of n strings with sep. Caller frees. */
char *str_join(char *const *items, int n, const char *sep);

/* ---- growable byte buffer ------------------------------------------ */

typedef struct {
    char *data;
    size_t len;
    size_t cap;
} sbuf;

void sbuf_init(sbuf *b);
void sbuf_free(sbuf *b);
void sbuf_clear(sbuf *b);
void sbuf_add(sbuf *b, const char *text);
void sbuf_addn(sbuf *b, const void *data, size_t len);
void sbuf_addc(sbuf *b, char c);
void sbuf_addf(sbuf *b, const char *fmt, ...);

/* ---- files --------------------------------------------------------- */

/* Reads a whole file. Returns 0 on success, -1 on error (errno set). */
int read_file(const char *path, uint8_t **out, size_t *len);

/* os.WriteFile + os.Rename with the parent directory created first. */
int write_file_atomic(const char *path, const void *data, size_t len,
                      unsigned mode, unsigned dir_mode);
int mkdir_parents(const char *path, unsigned mode);
int remove_file_quiet(const char *path);

/* ---- time ---------------------------------------------------------- */

double now_monotonic(void);          /* seconds, CLOCK_MONOTONIC */
double now_wall(void);               /* seconds since epoch */
void sleep_ms(int ms);

/* time.Now().Format(time.RFC3339) with the local zone offset. */
void format_rfc3339(double wall, char *out, size_t cap);
/* log.LstdFlags: "2006/01/02 15:04:05". */
void format_log_stamp(double wall, char *out, size_t cap);
/* POSIX TZ string ("CST-8") to east-of-UTC seconds; used when the image
 * has no zoneinfo for the named zone. */
long util_posix_tz_offset(const char *spec);

/* ---- random -------------------------------------------------------- */

int random_bytes(uint8_t *out, size_t len);
/* RandomHex: uppercase ASCII hex of byte_count random bytes. Caller frees. */
uint8_t *random_hex(size_t byte_count, size_t *outlen);

/* ---- hex ----------------------------------------------------------- */

char *hex_encode_lower(const uint8_t *data, size_t len);
char *hex_encode_upper(const uint8_t *data, size_t len);

/* ---- UTF-8 --------------------------------------------------------- */

/* Decodes one rune the way Go's utf8.DecodeRune does (invalid bytes become
 * U+FFFD, width 1). */
size_t utf8_decode(const uint8_t *s, size_t len, uint32_t *cp);
size_t utf8_encode(uint32_t cp, uint8_t out[4]);
char *utf8_trim_spaces(const char *s);

/* Appends s as a Go encoding/json string literal (HTML escaping included). */
void json_escape_into(sbuf *out, const char *s, size_t len);

/* ---- errors -------------------------------------------------------- */

/* snprintf-style error text into a fixed buffer. */
void set_error(char *err, size_t cap, const char *fmt, ...);

/* Go syscall.Errno.Error() text (lowercase, e.g. "no such file or
 * directory"). */
const char *go_errno_text(int error_number);

#endif /* RUIJIE_UTIL_H */
