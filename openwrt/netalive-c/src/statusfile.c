#define _GNU_SOURCE
#include "netalive.h"

#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void snapshot_init(NaSnapshot *s)
{
	memset(s, 0, sizeof(*s));
}

void snapshot_free(NaSnapshot *s)
{
	int i;

	free(s->time);
	free(s->version);
	free(s->state);
	free(s->message);
	for (i = 0; i < s->egress_n; i++)
		free(s->egress[i]);
	free(s->egress);
	for (i = 0; i < 2; i++) {
		free(s->streams[i].name);
		free(s->streams[i].url);
	}
	free(s->day.key);
	free(s->week.key);
	free(s->month.key);
	free(s->total.key);
	free(s->last_yield_time);
	free(s->last_yield_reason);
	memset(s, 0, sizeof(*s));
}

/* ------------------------------------------------------------------ */
/* writer                                                              */
/* ------------------------------------------------------------------ */

static void start_field(StrBuf *b, int *first, const char *key)
{
	if (!*first)
		sb_addc(b, ',');
	*first = 0;
	json_escape_to(b, key);
	sb_addc(b, ':');
}

static void add_string_field(StrBuf *b, int *first, const char *key,
			     const char *value)
{
	start_field(b, first, key);
	json_escape_to(b, value ? value : "");
}

static void add_bool_field(StrBuf *b, int *first, const char *key, int value)
{
	start_field(b, first, key);
	sb_add(b, value ? "true" : "false");
}

static void add_double_field(StrBuf *b, int *first, const char *key,
			     double value)
{
	start_field(b, first, key);
	json_add_double(b, value);
}

static void add_u64_field(StrBuf *b, int *first, const char *key,
			  uint64_t value)
{
	start_field(b, first, key);
	sb_addf(b, "%llu", (unsigned long long)value);
}

static void add_int_field(StrBuf *b, int *first, const char *key, int value)
{
	start_field(b, first, key);
	sb_addf(b, "%d", value);
}

static void add_bucket(StrBuf *b, int *first, const char *key,
		       const NaBucket *bucket)
{
	int bf = 1;

	start_field(b, first, key);
	sb_add(b, "{");
	if (bucket->key && *bucket->key)
		add_string_field(b, &bf, "key", bucket->key);
	add_u64_field(b, &bf, "tx_bytes", bucket->tx_bytes);
	add_u64_field(b, &bf, "rx_bytes", bucket->rx_bytes);
	sb_add(b, "}");
}

static void add_stream(StrBuf *b, int *first, const char *key,
		       const NaStreamStatus *st)
{
	int sf = 1;

	start_field(b, first, key);
	sb_add(b, "{");
	add_string_field(b, &sf, "name", st->name);
	add_string_field(b, &sf, "url", st->url);
	add_double_field(b, &sf, "achieved_bps", st->achieved_bps);
	sb_add(b, "}");
}

static void status_json_compact(StrBuf *b, const NaSnapshot *s)
{
	int first = 1;
	int i;

	sb_add(b, "{");
	add_string_field(b, &first, "time", s->time);
	add_string_field(b, &first, "version", s->version);
	add_string_field(b, &first, "state", s->state);
	add_string_field(b, &first, "message", s->message);
	add_bool_field(b, &first, "enabled", s->enabled);

	start_field(b, &first, "egress");
	sb_add(b, "[");
	for (i = 0; i < s->egress_n; i++) {
		if (i)
			sb_addc(b, ',');
		json_escape_to(b, s->egress[i]);
	}
	sb_add(b, "]");

	start_field(b, &first, "rates");
	sb_add(b, "{");
	{
		int rf = 1;

		add_double_field(b, &rf, "self_tx", s->self_tx);
		add_double_field(b, &rf, "self_rx", s->self_rx);
		add_double_field(b, &rf, "other_tx", s->other_tx);
		add_double_field(b, &rf, "other_rx", s->other_rx);
	}
	sb_add(b, "}");

	add_double_field(b, &first, "other_combined_bps",
			 s->other_combined_bps);
	add_double_field(b, &first, "idle_threshold_bps",
			 s->idle_threshold_bps);
	add_double_field(b, &first, "keep_down_bps", s->keep_down_bps);
	add_double_field(b, &first, "keep_up_bps", s->keep_up_bps);

	if (s->streams[0].present || s->streams[1].present) {
		int sf = 1;

		start_field(b, &first, "streams");
		sb_add(b, "{");
		if (s->streams[0].present)
			add_stream(b, &sf, "down", &s->streams[0]);
		if (s->streams[1].present)
			add_stream(b, &sf, "up", &s->streams[1]);
		sb_add(b, "}");
	}

	start_field(b, &first, "sources_ok");
	sb_add(b, "{");
	{
		int sf = 1;

		add_int_field(b, &sf, "down", s->sources_ok[0]);
		add_int_field(b, &sf, "up", s->sources_ok[1]);
	}
	sb_add(b, "}");

	start_field(b, &first, "totals");
	sb_add(b, "{");
	{
		int tf = 1;

		add_u64_field(b, &tf, "tx_bytes", s->tot_tx_bytes);
		add_u64_field(b, &tf, "rx_bytes", s->tot_rx_bytes);
		add_u64_field(b, &tf, "sessions", s->tot_sessions);
		add_u64_field(b, &tf, "yields", s->tot_yields);
	}
	sb_add(b, "}");

	start_field(b, &first, "window");
	sb_add(b, "{");
	{
		int wf = 1;

		add_bool_field(b, &wf, "enabled", s->window_enabled);
		add_int_field(b, &wf, "start", s->window_start);
		add_int_field(b, &wf, "end", s->window_end);
		add_bool_field(b, &wf, "in_window", s->window_in);
	}
	sb_add(b, "}");

	if (s->stats_present) {
		int sf = 1;

		start_field(b, &first, "stats");
		sb_add(b, "{");
		add_bucket(b, &sf, "day", &s->day);
		add_bucket(b, &sf, "week", &s->week);
		add_bucket(b, &sf, "month", &s->month);
		add_bucket(b, &sf, "total", &s->total);
		sb_add(b, "}");
	}

	if (s->last_yield_present) {
		int yf = 1;

		start_field(b, &first, "last_yield");
		sb_add(b, "{");
		add_string_field(b, &yf, "time", s->last_yield_time);
		add_string_field(b, &yf, "reason", s->last_yield_reason);
		sb_add(b, "}");
	}

	add_bool_field(b, &first, "accounting_ok", s->accounting_ok);
	add_bool_field(b, &first, "flow_offloading", s->flow_offloading);
	sb_add(b, "}");
}

/* Re-indent a compact JSON document the way encoding/json's
 * MarshalIndent(v, "", "  ") does. Numbers are copied verbatim. */
void json_pretty_to(StrBuf *out, const char *src)
{
	int indent = 0;
	int in_str = 0;
	int esc = 0;
	const char *p = src;

	while (*p) {
		char c = *p;

		if (in_str) {
			sb_addc(out, c);
			if (esc) {
				esc = 0;
			} else if (c == '\\') {
				esc = 1;
			} else if (c == '"') {
				in_str = 0;
			}
			p++;
			continue;
		}
		if (isspace((unsigned char)c)) {
			p++;
			continue;
		}
		switch (c) {
		case '"':
			in_str = 1;
			sb_addc(out, c);
			break;
		case '{':
		case '[': {
			const char *q = p + 1;
			char close = c == '{' ? '}' : ']';

			sb_addc(out, c);
			while (*q && isspace((unsigned char)*q))
				q++;
			if (*q == close) {
				sb_addc(out, close);
				p = q;
			} else {
				indent++;
				sb_addc(out, '\n');
				for (int i = 0; i < indent; i++)
					sb_add(out, "  ");
			}
			break;
		}
		case '}':
		case ']':
			indent--;
			sb_addc(out, '\n');
			for (int i = 0; i < indent; i++)
				sb_add(out, "  ");
			sb_addc(out, c);
			break;
		case ',':
			sb_addc(out, ',');
			sb_addc(out, '\n');
			for (int i = 0; i < indent; i++)
				sb_add(out, "  ");
			break;
		case ':':
			sb_add(out, ": ");
			break;
		default:
			sb_addc(out, c);
			break;
		}
		p++;
	}
}

void status_json(StrBuf *b, const NaSnapshot *s, int pretty)
{
	StrBuf compact;

	sb_init(&compact);
	status_json_compact(&compact, s);
	if (pretty) {
		json_pretty_to(b, compact.data ? compact.data : "");
	} else {
		sb_add(b, compact.data ? compact.data : "");
	}
	sb_free(&compact);
}

/* ------------------------------------------------------------------ */
/* atomic write                                                        */
/* ------------------------------------------------------------------ */

static int ensure_dir(const char *path, char *err, size_t err_size)
{
	char *dir = xstrdup(path);
	char *slash = strrchr(dir, '/');
	struct stat st;

	if (!slash) {
		free(dir);
		return 0;
	}
	*slash = '\0';
	if (!*dir) {
		free(dir);
		return 0;
	}
	if (stat(dir, &st) == 0) {
		free(dir);
		return 0;
	}
	/* mkdir -p */
	for (char *p = dir + 1; *p; p++) {
		if (*p == '/') {
			*p = '\0';
			mkdir(dir, 0755);
			*p = '/';
		}
	}
	if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
		if (err)
			snprintf(err, err_size, "%s", strerror(errno));
		free(dir);
		return -1;
	}
	free(dir);
	return 0;
}

int status_write(const char *path, NaSnapshot *s, char *err, size_t err_size)
{
	StrBuf b;
	char *dir;
	char *tmp;
	int fd;
	size_t off = 0;
	ssize_t n;

	/* snapshot.Now(): stamp the document with the local wall clock. */
	{
		char stamp[20];

		wall_now_str(stamp);
		free(s->time);
		s->time = xstrdup(stamp);
	}

	if (ensure_dir(path, err, err_size) != 0)
		return -1;
	sb_init(&b);
	status_json(&b, s, 0);

	dir = xstrdup(path);
	char *slash = strrchr(dir, '/');

	if (slash)
		*slash = '\0';
	else {
		free(dir);
		dir = xstrdup(".");
	}
	tmp = xasprintf("%s/.status-XXXXXX", dir);
	fd = mkstemp(tmp);
	if (fd < 0) {
		if (err)
			snprintf(err, err_size, "%s", strerror(errno));
		free(tmp);
		free(dir);
		sb_free(&b);
		return -1;
	}
	while (off < b.len) {
		n = write(fd, b.data + off, b.len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (err)
				snprintf(err, err_size, "%s",
					 strerror(errno));
			close(fd);
			unlink(tmp);
			free(tmp);
			free(dir);
			sb_free(&b);
			return -1;
		}
		off += (size_t)n;
	}
	if (fchmod(fd, 0644) != 0 || close(fd) != 0 ||
	    rename(tmp, path) != 0) {
		if (err)
			snprintf(err, err_size, "%s", strerror(errno));
		unlink(tmp);
		free(tmp);
		free(dir);
		sb_free(&b);
		return -1;
	}
	free(tmp);
	free(dir);
	sb_free(&b);
	return 0;
}

/* ------------------------------------------------------------------ */
/* reader                                                              */
/* ------------------------------------------------------------------ */

static char *dup_opt(const char *s)
{
	return s ? xstrdup(s) : NULL;
}

static uint64_t bucket_u64(const JVal *obj, const char *key)
{
	return json_u64(obj, key, 0);
}

static void read_bucket(const JVal *parent, const char *key, NaBucket *out)
{
	JVal *b = json_get(parent, key);

	if (!b || b->type != J_OBJ)
		return;
	out->key = dup_opt(json_str(b, "key", NULL));
	out->tx_bytes = bucket_u64(b, "tx_bytes");
	out->rx_bytes = bucket_u64(b, "rx_bytes");
}

int status_read(const char *path, NaSnapshot *s, char *err, size_t err_size)
{
	FILE *f;
	StrBuf data;
	char buf[4096];
	size_t n;
	JVal *doc;
	JVal *v;
	int i;

	errno = 0;
	f = fopen(path, "rb");
	if (!f) {
		if (err)
			snprintf(err, err_size, "%s", strerror(errno));
		return -1;
	}
	sb_init(&data);
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		sb_addn(&data, buf, n);
	fclose(f);
	doc = json_parse(data.data ? data.data : "");
	sb_free(&data);
	if (!doc || doc->type != J_OBJ) {
		json_free(doc);
		if (err)
			snprintf(err, err_size, "invalid json");
		return -1;
	}
	snapshot_init(s);
	s->time = dup_opt(json_str(doc, "time", NULL));
	s->version = dup_opt(json_str(doc, "version", NULL));
	s->state = dup_opt(json_str(doc, "state", NULL));
	s->message = dup_opt(json_str(doc, "message", NULL));
	s->enabled = json_bool(doc, "enabled", 0);

	v = json_get(doc, "egress");
	if (v && v->type == J_ARR) {
		s->egress = xcalloc((size_t)(v->n ? v->n : 1),
				    sizeof(char *));
		for (i = 0; i < v->n; i++) {
			JVal *e = json_at(v, i);

			if (e && e->type == J_STR)
				s->egress[s->egress_n++] = xstrdup(e->str);
		}
	}

	v = json_get(doc, "rates");
	if (v && v->type == J_OBJ) {
		s->self_tx = json_num(v, "self_tx", 0);
		s->self_rx = json_num(v, "self_rx", 0);
		s->other_tx = json_num(v, "other_tx", 0);
		s->other_rx = json_num(v, "other_rx", 0);
	}
	s->other_combined_bps = json_num(doc, "other_combined_bps", 0);
	s->idle_threshold_bps = json_num(doc, "idle_threshold_bps", 0);
	s->keep_down_bps = json_num(doc, "keep_down_bps", 0);
	s->keep_up_bps = json_num(doc, "keep_up_bps", 0);

	v = json_get(doc, "streams");
	if (v && v->type == J_OBJ) {
		const char *dirs[2] = { "down", "up" };

		for (i = 0; i < 2; i++) {
			JVal *st = json_get(v, dirs[i]);

			if (!st || st->type != J_OBJ)
				continue;
			s->streams[i].present = 1;
			s->streams[i].name =
				dup_opt(json_str(st, "name", NULL));
			s->streams[i].url =
				dup_opt(json_str(st, "url", NULL));
			s->streams[i].achieved_bps =
				json_num(st, "achieved_bps", 0);
		}
	}

	v = json_get(doc, "sources_ok");
	if (v && v->type == J_OBJ) {
		s->sources_ok[0] = json_int(v, "down", 0);
		s->sources_ok[1] = json_int(v, "up", 0);
	}

	v = json_get(doc, "totals");
	if (v && v->type == J_OBJ) {
		s->tot_tx_bytes = json_u64(v, "tx_bytes", 0);
		s->tot_rx_bytes = json_u64(v, "rx_bytes", 0);
		s->tot_sessions = json_u64(v, "sessions", 0);
		s->tot_yields = json_u64(v, "yields", 0);
	}

	v = json_get(doc, "window");
	if (v && v->type == J_OBJ) {
		s->window_enabled = json_bool(v, "enabled", 0);
		s->window_start = json_int(v, "start", 0);
		s->window_end = json_int(v, "end", 0);
		s->window_in = json_bool(v, "in_window", 0);
	}

	v = json_get(doc, "stats");
	if (v && v->type == J_OBJ) {
		s->stats_present = 1;
		read_bucket(v, "day", &s->day);
		read_bucket(v, "week", &s->week);
		read_bucket(v, "month", &s->month);
		read_bucket(v, "total", &s->total);
	}

	v = json_get(doc, "last_yield");
	if (v && v->type == J_OBJ) {
		s->last_yield_present = 1;
		s->last_yield_time =
			dup_opt(json_str(v, "time", NULL));
		s->last_yield_reason =
			dup_opt(json_str(v, "reason", NULL));
	}

	s->accounting_ok = json_bool(doc, "accounting_ok", 0);
	s->flow_offloading = json_bool(doc, "flow_offloading", 0);
	json_free(doc);
	return 0;
}
