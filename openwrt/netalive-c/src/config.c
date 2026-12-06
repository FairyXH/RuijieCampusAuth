#define _GNU_SOURCE
#include "netalive.h"

#include <ctype.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* defaults                                                            */
/* ------------------------------------------------------------------ */

static void source_free(NaSource *s)
{
	free(s->section);
	free(s->name);
	free(s->url);
	free(s->method);
	memset(s, 0, sizeof(*s));
}

void sources_free(NaSource *items, int n)
{
	int i;

	for (i = 0; i < n; i++)
		source_free(&items[i]);
	free(items);
}

static void sourcevec_free(SourceVec *v)
{
	sources_free(v->items, v->n);
	v->items = NULL;
	v->n = 0;
	v->cap = 0;
}

static void sourcevec_push(SourceVec *v, NaSource src)
{
	if (v->n == v->cap) {
		v->cap = v->cap ? v->cap * 2 : 8;
		v->items = xrealloc(v->items,
				    (size_t)v->cap * sizeof(*v->items));
	}
	v->items[v->n++] = src;
}

void config_default(NaConfig *cfg)
{
	memset(cfg, 0, sizeof(*cfg));
	cfg->enabled = 0;
	cfg->idle_mbps = 1;
	cfg->keep_down_mbps = 2;
	cfg->keep_up_mbps = 1;
	cfg->enable_down = 1;
	cfg->enable_up = 1;
	cfg->window_enabled = 0;
	cfg->window_start = 0;
	cfg->window_end = 1440;
	cfg->probe_min_mbps = 0.5;
	cfg->backoff_base = 2;
	cfg->backoff_max = 64;
	cfg->egress = xmalloc(sizeof(char *));
	cfg->egress[0] = xstrdup("wan");
	cfg->egress_n = 1;
}

void config_free(NaConfig *cfg)
{
	int i;

	for (i = 0; i < cfg->egress_n; i++)
		free(cfg->egress[i]);
	free(cfg->egress);
	cfg->egress = NULL;
	cfg->egress_n = 0;
	sourcevec_free(&cfg->down);
	sourcevec_free(&cfg->up);
	memset(cfg, 0, sizeof(*cfg));
}

static void source_clone_into(const NaSource *src, NaSource *dst)
{
	dst->section = xstrdup(src->section ? src->section : "");
	dst->name = xstrdup(src->name ? src->name : "");
	dst->url = xstrdup(src->url ? src->url : "");
	dst->method = xstrdup(src->method ? src->method : "");
	dst->enabled = src->enabled;
}

void config_clone_into(const NaConfig *src, NaConfig *dst)
{
	int i;

	memset(dst, 0, sizeof(*dst));
	dst->enabled = src->enabled;
	dst->idle_mbps = src->idle_mbps;
	dst->keep_down_mbps = src->keep_down_mbps;
	dst->keep_up_mbps = src->keep_up_mbps;
	dst->enable_down = src->enable_down;
	dst->enable_up = src->enable_up;
	dst->window_enabled = src->window_enabled;
	dst->window_start = src->window_start;
	dst->window_end = src->window_end;
	dst->backoff_base = src->backoff_base;
	dst->backoff_max = src->backoff_max;
	dst->probe_min_mbps = src->probe_min_mbps;

	dst->egress = xcalloc((size_t)(src->egress_n ? src->egress_n : 1),
			      sizeof(char *));
	for (i = 0; i < src->egress_n; i++)
		dst->egress[i] = xstrdup(src->egress[i]);
	dst->egress_n = src->egress_n;

	dst->down.items = xcalloc((size_t)(src->down.n ? src->down.n : 1),
				  sizeof(NaSource));
	dst->down.cap = src->down.n;
	for (i = 0; i < src->down.n; i++)
		source_clone_into(&src->down.items[i], &dst->down.items[i]);
	dst->down.n = src->down.n;

	dst->up.items = xcalloc((size_t)(src->up.n ? src->up.n : 1),
				sizeof(NaSource));
	dst->up.cap = src->up.n;
	for (i = 0; i < src->up.n; i++)
		source_clone_into(&src->up.items[i], &dst->up.items[i]);
	dst->up.n = src->up.n;
}

/* ------------------------------------------------------------------ */
/* UCI line parser (mirrors internal/config/config.go)                 */
/* ------------------------------------------------------------------ */

/* strings.Fields: split on whitespace runs. Caller frees tokens. */
static char **split_fields(const char *line, int *out_n)
{
	char **tokens = NULL;
	int n = 0;
	int cap = 0;
	const char *p = line;

	while (*p) {
		const char *start;

		while (*p && isspace((unsigned char)*p))
			p++;
		if (!*p)
			break;
		start = p;
		while (*p && !isspace((unsigned char)*p))
			p++;
		if (n == cap) {
			cap = cap ? cap * 2 : 8;
			tokens = xrealloc(tokens,
					  (size_t)cap * sizeof(*tokens));
		}
		tokens[n++] = strndup(start, (size_t)(p - start));
	}
	*out_n = n;
	return tokens;
}

static void free_fields(char **tokens, int n)
{
	int i;

	for (i = 0; i < n; i++)
		free(tokens[i]);
	free(tokens);
}

/* join(tokens[from..], " ") */
static char *join_fields(char **tokens, int n, int from)
{
	StrBuf b;
	int i;

	sb_init(&b);
	for (i = from; i < n; i++) {
		if (i > from)
			sb_addc(&b, ' ');
		sb_add(&b, tokens[i]);
	}
	if (!b.data)
		return xstrdup("");
	return b.data;
}

/* unquote: trim, strip one matching quote pair, unescape '\''. */
static char *unquote(const char *value)
{
	char *trimmed = str_trim_dup(value);
	size_t len = strlen(trimmed);
	StrBuf b;

	if (len >= 2) {
		if ((trimmed[0] == '\'' && trimmed[len - 1] == '\'') ||
		    (trimmed[0] == '"' && trimmed[len - 1] == '"')) {
			memmove(trimmed, trimmed + 1, len - 2);
			trimmed[len - 2] = '\0';
		}
	}
	/* Replace the four-character UCI escape '\'' with a single quote. */
	sb_init(&b);
	for (const char *p = trimmed; *p; p++) {
		if (p[0] == '\'' && p[1] == '\\' && p[2] == '\'' &&
		    p[3] == '\'') {
			sb_addc(&b, '\'');
			p += 3;
		} else {
			sb_addc(&b, *p);
		}
	}
	free(trimmed);
	return b.data ? b.data : xstrdup("");
}

static void apply_global(NaConfig *cfg, const char *key, const char *value)
{
	if (!strcmp(key, "enabled")) {
		cfg->enabled = parse_bool(value);
	} else if (!strcmp(key, "idle")) {
		cfg->idle_mbps = parse_float(value, cfg->idle_mbps);
	} else if (!strcmp(key, "keep_down")) {
		cfg->keep_down_mbps = parse_float(value,
						  cfg->keep_down_mbps);
	} else if (!strcmp(key, "keep_up")) {
		cfg->keep_up_mbps = parse_float(value, cfg->keep_up_mbps);
	} else if (!strcmp(key, "enable_down")) {
		cfg->enable_down = parse_bool(value);
	} else if (!strcmp(key, "enable_up")) {
		cfg->enable_up = parse_bool(value);
	} else if (!strcmp(key, "window_enabled")) {
		cfg->window_enabled = parse_bool(value);
	} else if (!strcmp(key, "window_start")) {
		cfg->window_start = config_clamp_minutes(
			parse_int(value, cfg->window_start));
	} else if (!strcmp(key, "window_end")) {
		cfg->window_end = config_clamp_minutes(
			parse_int(value, cfg->window_end));
	} else if (!strcmp(key, "backoff_base")) {
		cfg->backoff_base = parse_float(value, cfg->backoff_base);
	} else if (!strcmp(key, "backoff_max")) {
		cfg->backoff_max = parse_float(value, cfg->backoff_max);
	} else if (!strcmp(key, "probe_min")) {
		cfg->probe_min_mbps = parse_float(value,
						  cfg->probe_min_mbps);
	} else if (!strcmp(key, "egress")) {
		int n = 0;
		char **items = split_fields(value, &n);
		int i;

		for (i = 0; i < n; i++) {
			if (!*items[i])
				continue;
			cfg->egress = xrealloc(cfg->egress,
					       (size_t)(cfg->egress_n + 1) *
						       sizeof(char *));
			cfg->egress[cfg->egress_n++] = xstrdup(items[i]);
		}
		free_fields(items, n);
	}
}

static void apply_source(NaSource *s, const char *key, const char *value)
{
	if (!strcmp(key, "name")) {
		free(s->name);
		s->name = xstrdup(value);
	} else if (!strcmp(key, "url")) {
		free(s->url);
		s->url = xstrdup(value);
	} else if (!strcmp(key, "method")) {
		char *t = str_trim_dup(value);
		char *p;

		for (p = t; *p; p++)
			*p = (char)toupper((unsigned char)*p);
		free(s->method);
		s->method = t;
	} else if (!strcmp(key, "enabled")) {
		s->enabled = parse_bool(value);
	}
}

int config_parse(const char *data, NaConfig *cfg)
{
	int global = 0;
	NaSource *current = NULL;
	const char *line_start = data;
	char *line = NULL;

	config_default(cfg);
	/* Parse starts with a nil egress list, the default is applied
	 * only when the file never names one. */
	for (int i = 0; i < cfg->egress_n; i++)
		free(cfg->egress[i]);
	free(cfg->egress);
	cfg->egress = NULL;
	cfg->egress_n = 0;

	while (line_start) {
		const char *nl = strchr(line_start, '\n');
		size_t len = nl ? (size_t)(nl - line_start) : strlen(line_start);
		char **fields;
		int nf;

		free(line);
		line = strndup(line_start, len);
		{
			char *trimmed = str_trim_dup(line);

			free(line);
			line = trimmed;
		}
		if (!*line || line[0] == '#') {
			line_start = nl ? nl + 1 : NULL;
			continue;
		}
		fields = split_fields(line, &nf);
		if (nf < 2) {
			free_fields(fields, nf);
			line_start = nl ? nl + 1 : NULL;
			continue;
		}
		if (!strcmp(fields[0], "config")) {
			const char *typ = fields[1];
			char *name = NULL;
			NaSource src;

			if (nf > 2) {
				char *joined = join_fields(fields, nf, 2);
				name = unquote(joined);
				free(joined);
			}
			global = 0;
			current = NULL;
			if (!strcmp(typ, "netalive")) {
				global = 1;
			} else if (!strcmp(typ, "downsource") ||
				   !strcmp(typ, "upsource")) {
				SourceVec *vec = !strcmp(typ, "upsource") ?
							 &cfg->up :
							 &cfg->down;

				memset(&src, 0, sizeof(src));
				src.section = name ? name : xstrdup("");
				src.enabled = 1;
				name = NULL;
				sourcevec_push(vec, src);
				current = &vec->items[vec->n - 1];
			}
			free(name);
		} else if (!strcmp(fields[0], "option") ||
			   !strcmp(fields[0], "list")) {
			char *key = fields[1];
			char *value;
			char *joined;

			joined = nf > 2 ? join_fields(fields, nf, 2) :
					  xstrdup("");
			value = unquote(joined);
			free(joined);
			if (current) {
				apply_source(current, key, value);
			} else if (global) {
				apply_global(cfg, key, value);
			}
			free(value);
		}
		free_fields(fields, nf);
		line_start = nl ? nl + 1 : NULL;
	}
	free(line);

	if (cfg->egress_n == 0) {
		cfg->egress = xmalloc(sizeof(char *));
		cfg->egress[0] = xstrdup("wan");
		cfg->egress_n = 1;
	}
	return 0;
}

int config_load(const char *path, NaConfig *cfg, char *err, size_t err_size)
{
	FILE *f;
	StrBuf data;
	char buf[4096];
	size_t n;
	NaConfig fresh;

	errno = 0;
	f = fopen(path, "rb");
	if (!f) {
		if (errno == ENOENT) {
			config_free(cfg);
			config_default(cfg);
			return 0;
		}
		if (err)
			snprintf(err, err_size, "%s", strerror(errno));
		config_free(cfg);
		config_default(cfg);
		return -1;
	}
	sb_init(&data);
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		sb_addn(&data, buf, n);
	fclose(f);
	memset(&fresh, 0, sizeof(fresh));
	config_parse(data.data ? data.data : "", &fresh);
	sb_free(&data);
	config_free(cfg);
	*cfg = fresh;
	return 0;
}

int64_t config_mtime(const char *path, int *ok)
{
	struct stat st;

	if (stat(path, &st) != 0) {
		if (ok)
			*ok = 0;
		return 0;
	}
	if (ok)
		*ok = 1;
	return (int64_t)st.st_mtim.tv_sec * 1000000000LL +
	       st.st_mtim.tv_nsec;
}

int config_enabled_sources(const NaConfig *cfg, const char *direction,
			   const NaSource **out, int cap)
{
	const SourceVec *vec = !strcmp(direction, "up") ? &cfg->up :
							&cfg->down;
	int count = 0;
	int i;

	for (i = 0; i < vec->n; i++) {
		if (!vec->items[i].enabled)
			continue;
		if (out && count < cap)
			out[count] = &vec->items[i];
		count++;
	}
	return count;
}

int config_direction_enabled(const NaConfig *cfg, const char *direction)
{
	if (!strcmp(direction, "up"))
		return cfg->enable_up;
	return cfg->enable_down;
}

double config_keep_mbps(const NaConfig *cfg, const char *direction)
{
	if (!strcmp(direction, "up"))
		return cfg->keep_up_mbps;
	return cfg->keep_down_mbps;
}

int config_clamp_minutes(int v)
{
	if (v < 0)
		return 0;
	if (v > 1440)
		return 1440;
	return v;
}

void config_format_clock(int minutes, char *out, size_t out_size)
{
	if (minutes >= 1440) {
		snprintf(out, out_size, "24:00");
		return;
	}
	if (minutes < 0)
		minutes = 0;
	snprintf(out, out_size, "%02d:%02d", minutes / 60, minutes % 60);
}

void config_window_text(const NaConfig *cfg, char *out, size_t out_size)
{
	char a[16];
	char b[16];

	config_format_clock(cfg->window_start, a, sizeof(a));
	config_format_clock(cfg->window_end, b, sizeof(b));
	snprintf(out, out_size, "%s-%s", a, b);
}

int config_complement_window(int pause_start, int pause_end,
			     int *start, int *end)
{
	pause_start = config_clamp_minutes(pause_start);
	pause_end = config_clamp_minutes(pause_end);
	if (pause_start == pause_end) {
		*start = 0;
		*end = 1440;
		return 1;
	}
	if (pause_start == 0 && pause_end >= 1440) {
		*start = 0;
		*end = 0;
		return 0;
	}
	if (pause_start == 0) {
		*start = pause_end;
		*end = 1440;
		return 1;
	}
	if (pause_end == 0) {
		*start = 0;
		*end = pause_start;
		return 1;
	}
	*start = pause_end;
	*end = pause_start;
	return 1;
}
