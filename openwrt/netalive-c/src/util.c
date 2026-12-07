#define _GNU_SOURCE
#include "netalive.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* memory                                                              */
/* ------------------------------------------------------------------ */

static void oom(void)
{
	fputs("netalive: out of memory\n", stderr);
	abort();
}

void *xmalloc(size_t n)
{
	void *p = malloc(n ? n : 1);
	if (!p)
		oom();
	return p;
}

void *xcalloc(size_t n, size_t size)
{
	void *p = calloc(n ? n : 1, size ? size : 1);
	if (!p)
		oom();
	return p;
}

void *xrealloc(void *p, size_t n)
{
	void *q = realloc(p, n ? n : 1);
	if (!q)
		oom();
	return q;
}

char *xstrdup(const char *s)
{
	size_t n;
	char *p;

	if (!s)
		return NULL;
	n = strlen(s) + 1;
	p = xmalloc(n);
	memcpy(p, s, n);
	return p;
}

char *xasprintf(const char *fmt, ...)
{
	va_list ap;
	va_list ap2;
	int n;
	char *p;

	va_start(ap, fmt);
	va_copy(ap2, ap);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		oom();
	}
	p = xmalloc((size_t)n + 1);
	vsnprintf(p, (size_t)n + 1, fmt, ap2);
	va_end(ap2);
	return p;
}

/* ------------------------------------------------------------------ */
/* StrBuf                                                              */
/* ------------------------------------------------------------------ */

void sb_init(StrBuf *b)
{
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

void sb_free(StrBuf *b)
{
	free(b->data);
	b->data = NULL;
	b->len = 0;
	b->cap = 0;
}

static void sb_reserve(StrBuf *b, size_t extra)
{
	size_t need = b->len + extra + 1;

	if (need <= b->cap)
		return;
	if (b->cap == 0)
		b->cap = 64;
	while (b->cap < need)
		b->cap *= 2;
	b->data = xrealloc(b->data, b->cap);
}

void sb_addn(StrBuf *b, const char *s, size_t n)
{
	sb_reserve(b, n);
	memcpy(b->data + b->len, s, n);
	b->len += n;
	b->data[b->len] = '\0';
}

void sb_add(StrBuf *b, const char *s)
{
	if (s)
		sb_addn(b, s, strlen(s));
}

void sb_addc(StrBuf *b, char c)
{
	sb_addn(b, &c, 1);
}

void sb_addf(StrBuf *b, const char *fmt, ...)
{
	va_list ap;
	va_list ap2;
	int n;

	va_start(ap, fmt);
	va_copy(ap2, ap);
	n = vsnprintf(NULL, 0, fmt, ap);
	va_end(ap);
	if (n < 0) {
		va_end(ap2);
		return;
	}
	sb_reserve(b, (size_t)n);
	vsnprintf(b->data + b->len, (size_t)n + 1, fmt, ap2);
	b->len += (size_t)n;
	va_end(ap2);
}

/* ------------------------------------------------------------------ */
/* strings                                                             */
/* ------------------------------------------------------------------ */

char *str_trim_dup(const char *s)
{
	const char *start = s;
	const char *end;

	while (*start && isspace((unsigned char)*start))
		start++;
	end = start + strlen(start);
	while (end > start && isspace((unsigned char)end[-1]))
		end--;
	return strndup(start, (size_t)(end - start));
}

int str_eq_ci(const char *a, const char *b)
{
	if (!a || !b)
		return a == b;
	while (*a && *b) {
		if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
			return 0;
		a++;
		b++;
	}
	return *a == *b;
}

int parse_bool(const char *v)
{
	char *t = str_trim_dup(v ? v : "");
	char *p;
	int out = 0;

	for (p = t; *p; p++)
		*p = (char)tolower((unsigned char)*p);
	if (!strcmp(t, "1") || !strcmp(t, "true") || !strcmp(t, "yes") ||
	    !strcmp(t, "on"))
		out = 1;
	free(t);
	return out;
}

double parse_float(const char *v, double fallback)
{
	char *t;
	char *end = NULL;
	double d;

	if (!v)
		return fallback;
	t = str_trim_dup(v);
	if (!*t) {
		free(t);
		return fallback;
	}
	errno = 0;
	d = strtod(t, &end);
	if (end == t || (end && *end) || errno == ERANGE) {
		free(t);
		return fallback;
	}
	free(t);
	return d;
}

int parse_int(const char *v, int fallback)
{
	char *t;
	char *end = NULL;
	long n;

	if (!v)
		return fallback;
	t = str_trim_dup(v);
	if (!*t) {
		free(t);
		return fallback;
	}
	errno = 0;
	n = strtol(t, &end, 10);
	if (end == t || (end && *end) || errno == ERANGE) {
		free(t);
		return fallback;
	}
	free(t);
	return (int)n;
}

/* ------------------------------------------------------------------ */
/* process execution                                                   */
/* ------------------------------------------------------------------ */

int run_cmd(char *const argv[], const char *input, size_t input_len,
	    StrBuf *out, int combined, int *exit_code)
{
	int opipe[2] = { -1, -1 };
	int ipipe[2] = { -1, -1 };
	pid_t pid;
	char buf[4096];
	ssize_t n;
	int status = 0;

	if (exit_code)
		*exit_code = -1;
	if (out) {
		out->len = 0;
		if (out->data)
			out->data[0] = '\0';
	}
	if (pipe(opipe) != 0)
		return -1;
	if (input && pipe(ipipe) != 0) {
		close(opipe[0]);
		close(opipe[1]);
		return -1;
	}

	pid = fork();
	if (pid < 0) {
		close(opipe[0]);
		close(opipe[1]);
		if (input) {
			close(ipipe[0]);
			close(ipipe[1]);
		}
		return -1;
	}
	if (pid == 0) {
		int devnull;
		close(opipe[0]);
		dup2(opipe[1], STDOUT_FILENO);
		if (combined) {
			dup2(opipe[1], STDERR_FILENO);
		} else {
			devnull = open("/dev/null", O_WRONLY);
			if (devnull >= 0) {
				dup2(devnull, STDERR_FILENO);
				close(devnull);
			}
		}
		close(opipe[1]);
		if (input) {
			close(ipipe[1]);
			dup2(ipipe[0], STDIN_FILENO);
			close(ipipe[0]);
		}
		execvp(argv[0], argv);
		_exit(127);
	}

	close(opipe[1]);
	if (input) {
		size_t off = 0;
		close(ipipe[0]);
		while (off < input_len) {
			n = write(ipipe[1], input + off, input_len - off);
			if (n < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			off += (size_t)n;
		}
		close(ipipe[1]);
	}
	for (;;) {
		n = read(opipe[0], buf, sizeof(buf));
		if (n > 0) {
			if (out)
				sb_addn(out, buf, (size_t)n);
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		break;
	}
	close(opipe[0]);

	while (waitpid(pid, &status, 0) < 0) {
		if (errno != EINTR)
			return -1;
	}
	if (exit_code)
		*exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* time                                                                */
/* ------------------------------------------------------------------ */

int64_t mono_ms(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* OpenWrt images often ship without /usr/share/zoneinfo; the Go reference
 * embeds tzdata so TZ=Asia/Shanghai still resolves. Reproduce that by
 * falling back to the POSIX TZ string in /etc/TZ (for example "<+08>-8").
 * Returns the east-of-UTC offset in seconds. */
static long posix_tz_offset(const char *spec)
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
		while ((*p >= 'A' && *p <= 'Z') ||
		       (*p >= 'a' && *p <= 'z'))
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
	char spec[64];
	ssize_t n;
	int fd;
	char *trimmed;
	char *newline;
	long offset;

	fd = open("/etc/TZ", O_RDONLY);
	if (fd < 0)
		return 0;
	n = read(fd, spec, sizeof spec - 1);
	close(fd);
	if (n <= 0)
		return 0;
	spec[n] = '\0';
	trimmed = str_trim_dup(spec);
	newline = strchr(trimmed, '\n');
	if (newline)
		*newline = '\0';
	offset = posix_tz_offset(trimmed);
	free(trimmed);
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

int wall_localtime(time_t seconds, struct tm *out)
{
	if (tz_name_unresolved()) {
		long east = etc_tz_offset();
		time_t shifted = seconds + east;

		return gmtime_r(&shifted, out) != NULL;
	}
	return localtime_r(&seconds, out) != NULL;
}

void wall_now_tm(struct tm *out)
{
	time_t now = time(NULL);

	if (!wall_localtime(now, out))
		memset(out, 0, sizeof *out);
}

void wall_now_str(char out[20])
{
	struct tm tm;

	wall_now_tm(&tm);
	strftime(out, 20, "%Y-%m-%d %H:%M:%S", &tm);
}

void format_go_duration(int64_t ms, char *out, size_t out_size)
{
	int64_t total = ms < 0 ? -ms : ms;
	int64_t hours, minutes, seconds;
	char frac[8] = "";

	if (ms < 0)
		snprintf(out, out_size, "-");
	else
		out[0] = '\0';

	if (total < 1000) {
		if (ms < 0)
			snprintf(out, out_size, "-%lldms", (long long)total);
		else
			snprintf(out, out_size, "%lldms", (long long)total);
		return;
	}
	seconds = total / 1000;
	hours = seconds / 3600;
	minutes = (seconds % 3600) / 60;
	seconds %= 60;
	if (total % 1000) {
		snprintf(frac, sizeof(frac), ".%03lld",
			 (long long)(total % 1000));
		/* trim trailing zeroes like Go's duration formatting */
		while (frac[0] && frac[strlen(frac) - 1] == '0')
			frac[strlen(frac) - 1] = '\0';
		if (!strcmp(frac, "."))
			frac[0] = '\0';
	}
	if (hours > 0) {
		snprintf(out, out_size, "%s%lldh%lldm%lld%s" , ms < 0 ? "-" : "",
			 (long long)hours, (long long)minutes,
			 (long long)seconds, frac);
	} else if (minutes > 0) {
		snprintf(out, out_size, "%s%lldm%lld%s", ms < 0 ? "-" : "",
			 (long long)minutes, (long long)seconds, frac);
	} else {
		snprintf(out, out_size, "%s%lld%s", ms < 0 ? "-" : "",
			 (long long)seconds, frac);
	}
}

static int utf8_runes(const char *s)
{
	int n = 0;

	while (*s) {
		if (((unsigned char)*s & 0xC0) != 0x80)
			n++;
		s++;
	}
	return n;
}

void print_padded(FILE *f, const char *s, int width)
{
	int n = utf8_runes(s ? s : "");
	int i;

	fputs(s ? s : "", f);
	for (i = n; i < width; i++)
		fputc(' ', f);
}

/* ------------------------------------------------------------------ */
/* logging                                                             */
/* ------------------------------------------------------------------ */

static void vlog(const char *tag, const char *fmt, va_list ap)
{
	fputs(tag, stdout);
	vprintf(fmt, ap);
	fputc('\n', stdout);
	fflush(stdout);
}

void log_info(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog("[info] ", fmt, ap);
	va_end(ap);
}

void log_warn(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog("[warn] ", fmt, ap);
	va_end(ap);
}

void log_err(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	vlog("[err] ", fmt, ap);
	va_end(ap);
}

/* ------------------------------------------------------------------ */
/* JSON parser                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
	const char *p;
	int depth;
} JParser;

static JVal *jparse_value(JParser *jp);

static JVal *jnew(JType type)
{
	JVal *v = xcalloc(1, sizeof(*v));

	v->type = type;
	return v;
}

static void jskip_ws(JParser *jp)
{
	while (*jp->p && isspace((unsigned char)*jp->p))
		jp->p++;
}

static int jhex(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static int jparse_hex4(const char *p, unsigned *out)
{
	unsigned v = 0;
	int i;

	for (i = 0; i < 4; i++) {
		int h = jhex(p[i]);

		if (h < 0)
			return -1;
		v = (v << 4) | (unsigned)h;
	}
	*out = v;
	return 0;
}

static void sb_add_utf8(StrBuf *b, unsigned cp)
{
	if (cp < 0x80) {
		sb_addc(b, (char)cp);
	} else if (cp < 0x800) {
		sb_addc(b, (char)(0xC0 | (cp >> 6)));
		sb_addc(b, (char)(0x80 | (cp & 0x3F)));
	} else if (cp < 0x10000) {
		sb_addc(b, (char)(0xE0 | (cp >> 12)));
		sb_addc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		sb_addc(b, (char)(0x80 | (cp & 0x3F)));
	} else {
		sb_addc(b, (char)(0xF0 | (cp >> 18)));
		sb_addc(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
		sb_addc(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
		sb_addc(b, (char)(0x80 | (cp & 0x3F)));
	}
}

static char *jparse_string(JParser *jp)
{
	StrBuf b;

	if (*jp->p != '"')
		return NULL;
	jp->p++;
	sb_init(&b);
	while (*jp->p) {
		unsigned char c = (unsigned char)*jp->p;

		if (c == '"') {
			jp->p++;
			if (!b.data)
				return xstrdup("");
			return b.data;
		}
		if (c == '\\') {
			jp->p++;
			switch (*jp->p) {
			case '"':
				sb_addc(&b, '"');
				jp->p++;
				break;
			case '\\':
				sb_addc(&b, '\\');
				jp->p++;
				break;
			case '/':
				sb_addc(&b, '/');
				jp->p++;
				break;
			case 'b':
				sb_addc(&b, '\b');
				jp->p++;
				break;
			case 'f':
				sb_addc(&b, '\f');
				jp->p++;
				break;
			case 'n':
				sb_addc(&b, '\n');
				jp->p++;
				break;
			case 'r':
				sb_addc(&b, '\r');
				jp->p++;
				break;
			case 't':
				sb_addc(&b, '\t');
				jp->p++;
				break;
			case 'u': {
				unsigned cp;
				unsigned lo;

				if (jparse_hex4(jp->p + 1, &cp) < 0)
					goto fail;
				jp->p += 5;
				if (cp >= 0xD800 && cp <= 0xDBFF &&
				    jp->p[0] == '\\' && jp->p[1] == 'u' &&
				    jparse_hex4(jp->p + 2, &lo) == 0 &&
				    lo >= 0xDC00 && lo <= 0xDFFF) {
					cp = 0x10000 + ((cp - 0xD800) << 10) +
					     (lo - 0xDC00);
					jp->p += 6;
				}
				sb_add_utf8(&b, cp);
				break;
			}
			default:
				goto fail;
			}
			continue;
		}
		sb_addc(&b, (char)c);
		jp->p++;
	}
fail:
	sb_free(&b);
	return NULL;
}

static void jpush_item(JVal *v, char *key, JVal *item)
{
	if (v->n == v->cap) {
		v->cap = v->cap ? v->cap * 2 : 8;
		v->items = xrealloc(v->items,
				    (size_t)v->cap * sizeof(*v->items));
		if (v->type == J_OBJ)
			v->keys = xrealloc(v->keys,
					   (size_t)v->cap * sizeof(*v->keys));
	}
	v->items[v->n] = item;
	if (v->type == J_OBJ)
		v->keys[v->n] = key;
	v->n++;
}

static JVal *jparse_array(JParser *jp)
{
	JVal *v = jnew(J_ARR);

	jp->p++; /* [ */
	jskip_ws(jp);
	if (*jp->p == ']') {
		jp->p++;
		return v;
	}
	for (;;) {
		JVal *item = jparse_value(jp);

		if (!item)
			goto fail;
		jpush_item(v, NULL, item);
		jskip_ws(jp);
		if (*jp->p == ',') {
			jp->p++;
			jskip_ws(jp);
			continue;
		}
		if (*jp->p == ']') {
			jp->p++;
			return v;
		}
		goto fail;
	}
fail:
	json_free(v);
	return NULL;
}

static JVal *jparse_object(JParser *jp)
{
	JVal *v = jnew(J_OBJ);

	jp->p++; /* { */
	jskip_ws(jp);
	if (*jp->p == '}') {
		jp->p++;
		return v;
	}
	for (;;) {
		char *key;
		JVal *item;

		if (*jp->p != '"')
			goto fail;
		key = jparse_string(jp);
		if (!key)
			goto fail;
		jskip_ws(jp);
		if (*jp->p != ':') {
			free(key);
			goto fail;
		}
		jp->p++;
		jskip_ws(jp);
		item = jparse_value(jp);
		if (!item) {
			free(key);
			goto fail;
		}
		jpush_item(v, key, item);
		jskip_ws(jp);
		if (*jp->p == ',') {
			jp->p++;
			jskip_ws(jp);
			continue;
		}
		if (*jp->p == '}') {
			jp->p++;
			return v;
		}
		goto fail;
	}
fail:
	json_free(v);
	return NULL;
}

static JVal *jparse_value(JParser *jp)
{
	JVal *v;

	jskip_ws(jp);
	if (jp->depth > 128 || !*jp->p)
		return NULL;
	switch (*jp->p) {
	case '{':
		jp->depth++;
		v = jparse_object(jp);
		jp->depth--;
		return v;
	case '[':
		jp->depth++;
		v = jparse_array(jp);
		jp->depth--;
		return v;
	case '"': {
		char *s = jparse_string(jp);

		if (!s)
			return NULL;
		v = jnew(J_STR);
		v->str = s;
		return v;
	}
	case 't':
		if (!strncmp(jp->p, "true", 4)) {
			jp->p += 4;
			v = jnew(J_BOOL);
			v->bval = 1;
			return v;
		}
		return NULL;
	case 'f':
		if (!strncmp(jp->p, "false", 5)) {
			jp->p += 5;
			v = jnew(J_BOOL);
			return v;
		}
		return NULL;
	case 'n':
		if (!strncmp(jp->p, "null", 4)) {
			jp->p += 4;
			return jnew(J_NULL);
		}
		return NULL;
	default: {
		char *end = NULL;
		double d;

		errno = 0;
		d = strtod(jp->p, &end);
		if (end == jp->p)
			return NULL;
		jp->p = end;
		v = jnew(J_NUM);
		v->num = d;
		return v;
	}
	}
}

JVal *json_parse(const char *text)
{
	JParser jp;
	JVal *v;

	jp.p = text;
	jp.depth = 0;
	v = jparse_value(&jp);
	if (!v)
		return NULL;
	jskip_ws(&jp);
	if (*jp.p) {
		json_free(v);
		return NULL;
	}
	return v;
}

void json_free(JVal *v)
{
	int i;

	if (!v)
		return;
	for (i = 0; i < v->n; i++) {
		json_free(v->items[i]);
		if (v->keys)
			free(v->keys[i]);
	}
	free(v->items);
	free(v->keys);
	free(v->str);
	free(v);
}

JVal *json_get(const JVal *obj, const char *key)
{
	int i;

	if (!obj || obj->type != J_OBJ)
		return NULL;
	for (i = 0; i < obj->n; i++) {
		if (!strcmp(obj->keys[i], key))
			return obj->items[i];
	}
	return NULL;
}

JVal *json_at(const JVal *arr, int index)
{
	if (!arr || arr->type != J_ARR || index < 0 || index >= arr->n)
		return NULL;
	return arr->items[index];
}

int json_has(const JVal *obj, const char *key)
{
	return json_get(obj, key) != NULL;
}

const char *json_str(const JVal *obj, const char *key, const char *fallback)
{
	JVal *v = json_get(obj, key);

	if (!v || v->type != J_STR)
		return fallback;
	return v->str;
}

double json_num(const JVal *obj, const char *key, double fallback)
{
	JVal *v = json_get(obj, key);

	if (!v || v->type != J_NUM)
		return fallback;
	return v->num;
}

int json_bool(const JVal *obj, const char *key, int fallback)
{
	JVal *v = json_get(obj, key);

	if (!v || v->type != J_BOOL)
		return fallback;
	return v->bval;
}

int json_int(const JVal *obj, const char *key, int fallback)
{
	JVal *v = json_get(obj, key);

	if (!v || v->type != J_NUM)
		return fallback;
	return (int)v->num;
}

uint64_t json_u64(const JVal *obj, const char *key, uint64_t fallback)
{
	JVal *v = json_get(obj, key);

	if (!v || v->type != J_NUM)
		return fallback;
	return (uint64_t)v->num;
}

void json_escape_to(StrBuf *b, const char *s)
{
	const unsigned char *p = (const unsigned char *)(s ? s : "");

	sb_addc(b, '"');
	while (*p) {
		switch (*p) {
		case '"':
			sb_add(b, "\\\"");
			break;
		case '\\':
			sb_add(b, "\\\\");
			break;
		case '\b':
			sb_add(b, "\\b");
			break;
		case '\f':
			sb_add(b, "\\f");
			break;
		case '\n':
			sb_add(b, "\\n");
			break;
		case '\r':
			sb_add(b, "\\r");
			break;
		case '\t':
			sb_add(b, "\\t");
			break;
		default:
			if (*p < 0x20)
				sb_addf(b, "\\u%04x", *p);
			else if (*p == '<')
				sb_add(b, "\\u003c");
			else if (*p == '>')
				sb_add(b, "\\u003e");
			else if (*p == '&')
				sb_add(b, "\\u0026");
			else
				sb_addc(b, (char)*p);
		}
		p++;
	}
	sb_addc(b, '"');
}

void json_add_double(StrBuf *b, double v)
{
	char buf[64];
	size_t len;

	if (v != v) { /* NaN */
		sb_add(b, "0");
		return;
	}
	if (v == (double)(int64_t)v && v > -1e18 && v < 1e18) {
		sb_addf(b, "%lld", (long long)v);
		return;
	}
	snprintf(buf, sizeof(buf), "%.9f", v);
	len = strlen(buf);
	while (len > 0 && buf[len - 1] == '0')
		buf[--len] = '\0';
	if (len > 0 && buf[len - 1] == '.')
		buf[--len] = '\0';
	if (len == 0 || !strcmp(buf, "-0"))
		sb_add(b, "0");
	else
		sb_add(b, buf);
}

/* ------------------------------------------------------------------ */
/* /etc/hosts lookup (Go LookupHost files-first precedence)            */
/* ------------------------------------------------------------------ */

/*
 * Scans a hosts file for `host` and returns the first IPv4 address in
 * file order, or else the first address of any family. Go's LookupHost
 * returns every matching address and nodes.go picks the first IPv4, so
 * the effective result is the same.
 */
char *hosts_lookup_file(const char *path, const char *host)
{
	FILE *f;
	char line[1024];
	char *first_any = NULL;
	char *first_v4 = NULL;

	if (!path || !host || !*host)
		return NULL;
	f = fopen(path, "r");
	if (!f)
		return NULL;
	while (fgets(line, sizeof(line), f)) {
		char *hash = strchr(line, '#');
		char *save = NULL;
		char *tok;
		unsigned char addr[16];
		int family;
		int matched = 0;
		char canon[INET6_ADDRSTRLEN];

		if (hash)
			*hash = '\0';
		tok = strtok_r(line, " \t\r\n", &save);
		if (!tok)
			continue;
		if (inet_pton(AF_INET, tok, addr) == 1)
			family = AF_INET;
		else if (inet_pton(AF_INET6, tok, addr) == 1)
			family = AF_INET6;
		else
			continue;
		while ((tok = strtok_r(NULL, " \t\r\n", &save))) {
			if (str_eq_ci(tok, host)) {
				matched = 1;
				break;
			}
		}
		if (!matched)
			continue;
		if (!inet_ntop(family, addr, canon, sizeof(canon)))
			continue;
		if (!first_any)
			first_any = xstrdup(canon);
		if (family == AF_INET && !first_v4) {
			first_v4 = xstrdup(canon);
			break;
		}
	}
	fclose(f);
	if (first_v4) {
		free(first_any);
		return first_v4;
	}
	return first_any;
}
