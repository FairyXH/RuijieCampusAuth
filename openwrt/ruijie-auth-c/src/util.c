#include "util.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

/* ---- memory -------------------------------------------------------- */

void *xmalloc(size_t size)
{
    void *p = malloc(size ? size : 1);

    if (!p) {
        fputs("out of memory\n", stderr);
        exit(1);
    }
    return p;
}

void *xcalloc(size_t count, size_t size)
{
    void *p = calloc(count ? count : 1, size ? size : 1);

    if (!p) {
        fputs("out of memory\n", stderr);
        exit(1);
    }
    return p;
}

void *xrealloc(void *ptr, size_t size)
{
    void *p = realloc(ptr, size ? size : 1);

    if (!p) {
        fputs("out of memory\n", stderr);
        exit(1);
    }
    return p;
}

char *xstrdup(const char *s)
{
    size_t len = s ? strlen(s) : 0;
    char *out = xmalloc(len + 1);

    if (len)
        memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

char *xstrndup(const char *s, size_t len)
{
    char *out = xmalloc(len + 1);

    if (len)
        memcpy(out, s, len);
    out[len] = '\0';
    return out;
}

/* ---- strings ------------------------------------------------------- */

int str_eq(const char *a, const char *b)
{
    return strcmp(a ? a : "", b ? b : "") == 0;
}

int str_eq_ci(const char *a, const char *b)
{
    if (!a)
        a = "";
    if (!b)
        b = "";
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return 0;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

int str_starts_with(const char *s, const char *prefix)
{
    size_t n;

    if (!s || !prefix)
        return 0;
    n = strlen(prefix);
    return strncmp(s, prefix, n) == 0;
}

int str_starts_with_ci(const char *s, const char *prefix)
{
    size_t n, i;

    if (!s || !prefix)
        return 0;
    n = strlen(prefix);
    if (strlen(s) < n)
        return 0;
    for (i = 0; i < n; i++) {
        if (tolower((unsigned char)s[i]) != tolower((unsigned char)prefix[i]))
            return 0;
    }
    return 1;
}

int str_contains(const char *s, const char *needle)
{
    return s && needle && strstr(s, needle) != NULL;
}

int str_has_suffix_ci(const char *s, const char *suffix)
{
    size_t slen, n;

    if (!s || !suffix)
        return 0;
    slen = strlen(s);
    n = strlen(suffix);
    if (n > slen)
        return 0;
    return str_eq_ci(s + slen - n, suffix);
}

/* Unicode whitespace as Go's unicode.IsSpace sees it for the code points
 * that appear in configuration text. */
static int is_space_cp(uint32_t cp)
{
    if (cp == ' ' || cp == '\t' || cp == '\n' || cp == '\r' ||
        cp == '\v' || cp == '\f')
        return 1;
    if (cp == 0x85 || cp == 0xA0 || cp == 0x1680)
        return 1;
    if (cp >= 0x2000 && cp <= 0x200A)
        return 1;
    if (cp == 0x2028 || cp == 0x2029 || cp == 0x202F || cp == 0x205F ||
        cp == 0x3000)
        return 1;
    return 0;
}


char *str_trim_dup(const char *s)
{
    const uint8_t *start, *end;
    uint32_t cp;
    size_t width;

    if (!s)
        return xstrdup("");
    start = (const uint8_t *)s;
    end = (const uint8_t *)s + strlen(s);

    while (start < end) {
        width = utf8_decode(start, (size_t)(end - start), &cp);
        if (!is_space_cp(cp))
            break;
        start += width;
    }
    while (end > start) {
        /* Walk back to the last rune boundary. */
        const uint8_t *p = end - 1;
        size_t back = 1;

        while (p > start && (*p & 0xC0) == 0x80 && back < 4) {
            p--;
            back++;
        }
        width = utf8_decode(p, (size_t)(end - p), &cp);
        if (!is_space_cp(cp))
            break;
        end = p;
    }
    return xstrndup((const char *)start, (size_t)(end - start));
}

char *str_replace_all(const char *s, const char *old, const char *new_)
{
    sbuf out;
    size_t oldlen, i = 0, slen;

    if (!s)
        return xstrdup("");
    if (!old || !*old)
        return xstrdup(s);
    oldlen = strlen(old);
    slen = strlen(s);
    sbuf_init(&out);
    while (i < slen) {
        if (strncmp(s + i, old, oldlen) == 0) {
            sbuf_add(&out, new_ ? new_ : "");
            i += oldlen;
        } else {
            sbuf_addc(&out, s[i]);
            i++;
        }
    }
    return out.data ? out.data : xstrdup("");
}

char *str_lower_dup(const char *s)
{
    char *out = xstrdup(s ? s : "");
    char *p;

    for (p = out; *p; p++)
        *p = (char)tolower((unsigned char)*p);
    return out;
}

char *str_upper_dup(const char *s)
{
    char *out = xstrdup(s ? s : "");
    char *p;

    for (p = out; *p; p++)
        *p = (char)toupper((unsigned char)*p);
    return out;
}

int parse_float64(const char *s, double *out)
{
    char *end = NULL;
    double value;

    if (!s || !*s)
        return 0;
    errno = 0;
    value = strtod(s, &end);
    if (end == s || (end && *end != '\0'))
        return 0;
    if (errno == ERANGE && (value == HUGE_VAL || value == -HUGE_VAL))
        return 0;
    *out = value;
    return 1;
}

int parse_int(const char *s, long *out)
{
    char *end = NULL;
    long value;

    if (!s || !*s)
        return 0;
    errno = 0;
    value = strtol(s, &end, 10);
    if (end == s || (end && *end != '\0'))
        return 0;
    if (errno == ERANGE)
        return 0;
    *out = value;
    return 1;
}

char *str_join(char *const *items, int n, const char *sep)
{
    sbuf out;
    int i;

    sbuf_init(&out);
    for (i = 0; i < n; i++) {
        if (i && sep)
            sbuf_add(&out, sep);
        sbuf_add(&out, items[i] ? items[i] : "");
    }
    return out.data ? out.data : xstrdup("");
}

/* ---- growable buffer ----------------------------------------------- */

void sbuf_init(sbuf *b)
{
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void sbuf_free(sbuf *b)
{
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

void sbuf_clear(sbuf *b)
{
    b->len = 0;
    if (b->data)
        b->data[0] = '\0';
}

static void sbuf_reserve(sbuf *b, size_t extra)
{
    size_t need = b->len + extra + 1;

    if (need <= b->cap)
        return;
    if (b->cap == 0)
        b->cap = 128;
    while (b->cap < need)
        b->cap *= 2;
    b->data = xrealloc(b->data, b->cap);
}

void sbuf_addn(sbuf *b, const void *data, size_t len)
{
    sbuf_reserve(b, len);
    if (len)
        memcpy(b->data + b->len, data, len);
    b->len += len;
    b->data[b->len] = '\0';
}

void sbuf_add(sbuf *b, const char *text)
{
    if (text)
        sbuf_addn(b, text, strlen(text));
}

void sbuf_addc(sbuf *b, char c)
{
    sbuf_addn(b, &c, 1);
}

void sbuf_addf(sbuf *b, const char *fmt, ...)
{
    va_list ap, copy;
    int needed;

    va_start(ap, fmt);
    va_copy(copy, ap);
    needed = vsnprintf(NULL, 0, fmt, copy);
    va_end(copy);
    if (needed < 0) {
        va_end(ap);
        return;
    }
    sbuf_reserve(b, (size_t)needed);
    vsnprintf(b->data + b->len, (size_t)needed + 1, fmt, ap);
    b->len += (size_t)needed;
    va_end(ap);
}

/* ---- files --------------------------------------------------------- */

int read_file(const char *path, uint8_t **out, size_t *len)
{
    FILE *file;
    sbuf buffer;
    char chunk[4096];
    size_t got;

    *out = NULL;
    *len = 0;
    file = fopen(path, "rb");
    if (!file)
        return -1;
    sbuf_init(&buffer);
    while ((got = fread(chunk, 1, sizeof chunk, file)) > 0)
        sbuf_addn(&buffer, chunk, got);
    if (ferror(file)) {
        fclose(file);
        sbuf_free(&buffer);
        errno = EIO;
        return -1;
    }
    fclose(file);
    if (!buffer.data)
        buffer.data = xstrdup("");
    *out = (uint8_t *)buffer.data;
    *len = buffer.len;
    return 0;
}

int mkdir_parents(const char *path, unsigned mode)
{
    char *copy = xstrdup(path);
    char *slash = strrchr(copy, '/');
    char *p;
    int rc = 0;

    if (!slash) {
        free(copy);
        return 0;
    }
    *slash = '\0';
    if (copy[0] == '\0') {
        free(copy);
        return 0;
    }
    for (p = copy + 1; *p; p++) {
        if (*p != '/')
            continue;
        *p = '\0';
        if (mkdir(copy, (mode_t)mode) != 0 && errno != EEXIST)
            rc = -1;
        *p = '/';
    }
    if (mkdir(copy, (mode_t)mode) != 0 && errno != EEXIST)
        rc = -1;
    free(copy);
    return rc;
}

int remove_file_quiet(const char *path)
{
    if (unlink(path) != 0 && errno != ENOENT)
        return -1;
    return 0;
}

int write_file_atomic(const char *path, const void *data, size_t len,
                      unsigned mode, unsigned dir_mode)
{
    sbuf temp;
    FILE *file;
    int rc = 0;

    if (mkdir_parents(path, dir_mode) != 0)
        return -1;
    temp.data = NULL; /* silence -Wmaybe-uninitialized */
    sbuf_init(&temp);
    sbuf_addf(&temp, "%s.tmp", path);
    file = fopen(temp.data, "wb");
    if (!file) {
        rc = -1;
        goto done;
    }
    if (len && fwrite(data, 1, len, file) != len) {
        rc = -1;
        fclose(file);
        unlink(temp.data);
        goto done;
    }
    if (fflush(file) != 0) {
        rc = -1;
        fclose(file);
        unlink(temp.data);
        goto done;
    }
    fclose(file);
    if (chmod(temp.data, (mode_t)mode) != 0) {
        rc = -1;
        unlink(temp.data);
        goto done;
    }
    if (rename(temp.data, path) != 0) {
        rc = -1;
        unlink(temp.data);
        goto done;
    }
done:
    sbuf_free(&temp);
    return rc;
}

/* ---- time ---------------------------------------------------------- */

double now_monotonic(void)
{
    struct timespec ts;

    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0.0;
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

double now_wall(void)
{
    struct timeval tv;

    gettimeofday(&tv, NULL);
    return (double)tv.tv_sec + (double)tv.tv_usec / 1e6;
}

void sleep_ms(int ms)
{
    struct timespec ts;

    if (ms <= 0)
        return;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}

/* OpenWrt images often ship without /usr/share/zoneinfo; the Go reference
 * embeds tzdata so TZ=Asia/Shanghai still resolves. Reproduce that by
 * falling back to the POSIX TZ string in /etc/TZ (for example "CST-8").
 * Returns the east-of-UTC offset in seconds. */
long util_posix_tz_offset(const char *spec)
{
    const char *p = spec;
    long hours = 0, minutes = 0, seconds = 0;
    int negative = 0;
    long value;

    if (!p || !*p)
        return 0;
    if (*p == '<') {
        while (*p && *p != '>')
            p++;
        if (*p == '>')
            p++;
    } else {
        while ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z'))
            p++;
    }
    if (*p == '+' || *p == '-') {
        negative = *p == '-';
        p++;
    }
    if (*p < '0' || *p > '9')
        return 0;
    hours = strtol(p, (char **)&p, 10);
    if (*p == ':') {
        minutes = strtol(p + 1, (char **)&p, 10);
        if (*p == ':')
            seconds = strtol(p + 1, (char **)&p, 10);
    }
    value = hours * 3600 + minutes * 60 + seconds;
    if (negative)
        value = -value;
    /* POSIX offsets are "add to local to get UTC"; negate for east. */
    return -value;
}

static long etc_tz_offset(void)
{
    uint8_t *data;
    size_t len;
    char spec[64];
    long offset;

    if (read_file("/etc/TZ", &data, &len) != 0)
        return 0;
    if (len >= sizeof spec)
        len = sizeof spec - 1;
    memcpy(spec, data, len);
    spec[len] = '\0';
    free(data);
    {
        char *trimmed = str_trim_dup(spec);
        char *newline = strchr(trimmed, '\n');

        if (newline)
            *newline = '\0';
        offset = util_posix_tz_offset(trimmed);
        free(trimmed);
    }
    return offset;
}

/* True when TZ names a zoneinfo file this system cannot load. */
static int tz_name_unresolved(void)
{
    const char *tz = getenv("TZ");
    char path[512];
    const char *name;

    if (!tz || !*tz)
        return 0;
    name = tz;
    if (*name == ':')
        name++;
    if (*name == '/')
        return access(name, R_OK) != 0;
    if (!strchr(name, '/'))
        return 0; /* POSIX TZ string: libc handles it */
    snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", name);
    return access(path, R_OK) != 0;
}

static void local_time(time_t seconds, struct tm *tm, long *offset)
{
    if (tz_name_unresolved()) {
        long east = etc_tz_offset();

        gmtime_r(&(time_t){seconds + east}, tm);
        *offset = east;
        return;
    }
    if (!localtime_r(&seconds, tm)) {
        memset(tm, 0, sizeof *tm);
        *offset = 0;
        return;
    }
    *offset = tm->tm_gmtoff;
}

void format_rfc3339(double wall, char *out, size_t cap)
{
    time_t seconds = (time_t)wall;
    struct tm tm;
    char date[64];
    long offset;
    char sign;
    int hours, minutes;

    local_time(seconds, &tm, &offset);
    strftime(date, sizeof date, "%Y-%m-%dT%H:%M:%S", &tm);
    if (offset == 0) {
        snprintf(out, cap, "%sZ", date);
        return;
    }
    sign = offset < 0 ? '-' : '+';
    if (offset < 0)
        offset = -offset;
    hours = (int)(offset / 3600);
    minutes = (int)((offset % 3600) / 60);
    snprintf(out, cap, "%s%c%02d:%02d", date, sign, hours, minutes);
}

void format_log_stamp(double wall, char *out, size_t cap)
{
    time_t seconds = (time_t)wall;
    struct tm tm;
    long offset;

    local_time(seconds, &tm, &offset);
    strftime(out, cap, "%Y/%m/%d %H:%M:%S", &tm);
}

/* ---- random -------------------------------------------------------- */

int random_bytes(uint8_t *out, size_t len)
{
    size_t done = 0;
    int fd;

#ifdef SYS_getrandom
    {
        extern long syscall(long, ...);

        while (done < len) {
            long got = syscall(SYS_getrandom, out + done, len - done, 0);
            if (got < 0) {
                if (errno == EINTR)
                    continue;
                break;
            }
            done += (size_t)got;
        }
        if (done == len)
            return 0;
    }
#endif

    fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
    if (fd < 0)
        return -1;
    while (done < len) {
        ssize_t got = read(fd, out + done, len - done);
        if (got < 0) {
            if (errno == EINTR)
                continue;
            close(fd);
            return -1;
        }
        if (got == 0)
            break;
        done += (size_t)got;
    }
    close(fd);
    return done == len ? 0 : -1;
}

uint8_t *random_hex(size_t byte_count, size_t *outlen)
{
    uint8_t *raw = xmalloc(byte_count ? byte_count : 1);
    uint8_t *out = xmalloc(byte_count * 2 + 1);
    size_t i;

    if (random_bytes(raw, byte_count) != 0) {
        fputs("crypto/rand: 随机数生成失败\n", stderr);
        exit(1);
    }
    for (i = 0; i < byte_count; i++)
        snprintf((char *)out + i * 2, 3, "%02X", raw[i]);
    out[byte_count * 2] = '\0';
    free(raw);
    *outlen = byte_count * 2;
    return out;
}

/* ---- hex ----------------------------------------------------------- */

static char *hex_encode(const uint8_t *data, size_t len, int upper)
{
    const char *digits = upper ? "0123456789ABCDEF" : "0123456789abcdef";
    char *out = xmalloc(len * 2 + 1);
    size_t i;

    for (i = 0; i < len; i++) {
        out[i * 2] = digits[data[i] >> 4];
        out[i * 2 + 1] = digits[data[i] & 0x0F];
    }
    out[len * 2] = '\0';
    return out;
}

char *hex_encode_lower(const uint8_t *data, size_t len)
{
    return hex_encode(data, len, 0);
}

char *hex_encode_upper(const uint8_t *data, size_t len)
{
    return hex_encode(data, len, 1);
}

/* ---- UTF-8 --------------------------------------------------------- */

size_t utf8_decode(const uint8_t *s, size_t len, uint32_t *cp)
{
    uint8_t b;

    *cp = 0xFFFD;
    if (!len)
        return 0;
    b = s[0];
    if (b < 0x80) {
        *cp = b;
        return 1;
    }
    if ((b & 0xE0) == 0xC0 && len >= 2 && (s[1] & 0xC0) == 0x80) {
        uint32_t v = (uint32_t)((b & 0x1F) << 6) | (s[1] & 0x3F);
        if (v < 0x80)
            return 1; /* overlong */
        *cp = v;
        return 2;
    }
    if ((b & 0xF0) == 0xE0 && len >= 3 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80) {
        uint32_t v = (uint32_t)((b & 0x0F) << 12) |
                     (uint32_t)(s[1] & 0x3F) << 6 | (s[2] & 0x3F);
        if (v < 0x800 || (v >= 0xD800 && v <= 0xDFFF))
            return 1;
        *cp = v;
        return 3;
    }
    if ((b & 0xF8) == 0xF0 && len >= 4 && (s[1] & 0xC0) == 0x80 &&
        (s[2] & 0xC0) == 0x80 && (s[3] & 0xC0) == 0x80) {
        uint32_t v = (uint32_t)((b & 0x07) << 18) |
                     (uint32_t)(s[1] & 0x3F) << 12 |
                     (uint32_t)(s[2] & 0x3F) << 6 | (s[3] & 0x3F);
        if (v < 0x10000 || v > 0x10FFFF)
            return 1;
        *cp = v;
        return 4;
    }
    return 1;
}

size_t utf8_encode(uint32_t cp, uint8_t out[4])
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
    if (cp < 0x10000) {
        out[0] = (uint8_t)(0xE0 | (cp >> 12));
        out[1] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (uint8_t)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (uint8_t)(0xF0 | (cp >> 18));
    out[1] = (uint8_t)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (uint8_t)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (uint8_t)(0x80 | (cp & 0x3F));
    return 4;
}

char *utf8_trim_spaces(const char *s)
{
    return str_trim_dup(s);
}

void json_escape_into(sbuf *out, const char *s, size_t len)
{
    const uint8_t *p = (const uint8_t *)(s ? s : "");
    size_t i = 0;

    sbuf_addc(out, '"');
    while (i < len) {
        uint32_t cp;
        size_t width;

        if (p[i] < 0x80) {
            unsigned char b = p[i];

            switch (b) {
            case '"':
                sbuf_add(out, "\\\"");
                break;
            case '\\':
                sbuf_add(out, "\\\\");
                break;
            case '\n':
                sbuf_add(out, "\\n");
                break;
            case '\r':
                sbuf_add(out, "\\r");
                break;
            case '\t':
                sbuf_add(out, "\\t");
                break;
            case '<':
                sbuf_add(out, "\\u003c");
                break;
            case '>':
                sbuf_add(out, "\\u003e");
                break;
            case '&':
                sbuf_add(out, "\\u0026");
                break;
            default:
                if (b < 0x20)
                    sbuf_addf(out, "\\u%04x", (unsigned)b);
                else
                    sbuf_addc(out, (char)b);
                break;
            }
            i++;
            continue;
        }
        width = utf8_decode(p + i, len - i, &cp);
        if (cp == 0xFFFD && width == 1) {
            sbuf_add(out, "\\ufffd");
            i++;
            continue;
        }
        if (cp == 0x2028)
            sbuf_add(out, "\\u2028");
        else if (cp == 0x2029)
            sbuf_add(out, "\\u2029");
        else
            sbuf_addn(out, p + i, width);
        i += width;
    }
    sbuf_addc(out, '"');
}

/* ---- errors -------------------------------------------------------- */

void set_error(char *err, size_t cap, const char *fmt, ...)
{
    va_list ap;

    if (!err || cap == 0)
        return;
    va_start(ap, fmt);
    vsnprintf(err, cap, fmt, ap);
    va_end(ap);
}

/* ---- Go errno text ------------------------------------------------- */

const char *go_errno_text(int error_number)
{
    switch (error_number) {
    case EPERM:
        return "operation not permitted";
    case ENOENT:
        return "no such file or directory";
    case EIO:
        return "input/output error";
    case ENXIO:
        return "no such device or address";
    case EAGAIN:
        return "resource temporarily unavailable";
    case ENOMEM:
        return "cannot allocate memory";
    case EACCES:
        return "permission denied";
    case EEXIST:
        return "file exists";
    case ENODEV:
        return "no such device";
    case ENOTDIR:
        return "not a directory";
    case EISDIR:
        return "is a directory";
    case EINVAL:
        return "invalid argument";
    case EMFILE:
        return "too many open files";
    case ENOSPC:
        return "no space left on device";
    case EPIPE:
        return "broken pipe";
    case EINTR:
        return "interrupted system call";
    case ENETUNREACH:
        return "network is unreachable";
    case EHOSTUNREACH:
        return "no route to host";
    case ECONNREFUSED:
        return "connection refused";
    case ECONNRESET:
        return "connection reset by peer";
    case EADDRINUSE:
        return "address already in use";
    case ETIMEDOUT:
        return "connection timed out";
    case ENOTCONN:
        return "transport endpoint is not connected";
    default:
        return strerror(error_number);
    }
}
