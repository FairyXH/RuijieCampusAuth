#define _GNU_SOURCE
#include "netalive.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void bucket_set_key(NaStatsBucket *b, const char *key)
{
	free(b->key);
	b->key = key ? xstrdup(key) : NULL;
}

static void stats_roll(NaTracker *t, time_t now)
{
	struct tm tm;
	char key[16];

	if (!wall_localtime(now, &tm))
		memset(&tm, 0, sizeof tm);
	strftime(key, sizeof(key), "%Y-%m-%d", &tm);
	if (!t->day.key || strcmp(t->day.key, key)) {
		bucket_set_key(&t->day, key);
		t->day.tx = 0;
		t->day.rx = 0;
	}

	/* Monday of the week; struct tm's Sunday is 0. */
	{
		int days_from_monday = (tm.tm_wday + 6) % 7;
		time_t monday = now - (time_t)days_from_monday * 86400;
		struct tm mtm;

		if (!wall_localtime(monday, &mtm))
			memset(&mtm, 0, sizeof mtm);
		strftime(key, sizeof(key), "%Y-%m-%d", &mtm);
	}
	if (!t->week.key || strcmp(t->week.key, key)) {
		bucket_set_key(&t->week, key);
		t->week.tx = 0;
		t->week.rx = 0;
	}

	strftime(key, sizeof(key), "%Y-%m", &tm);
	if (!t->month.key || strcmp(t->month.key, key)) {
		bucket_set_key(&t->month, key);
		t->month.tx = 0;
		t->month.rx = 0;
	}
}

static NaStatsBucket parse_bucket(const JVal *obj, const char *key)
{
	NaStatsBucket b = { NULL, 0, 0 };
	JVal *v = json_get(obj, key);

	if (v && v->type == J_OBJ) {
		b.key = xstrdup(json_str(v, "key", ""));
		b.tx = json_u64(v, "tx", 0);
		b.rx = json_u64(v, "rx", 0);
	}
	return b;
}

void tracker_load(NaTracker *t, const char *path)
{
	FILE *f;
	StrBuf data;
	char buf[4096];
	size_t n;
	JVal *doc;

	memset(t, 0, sizeof(*t));
	pthread_mutex_init(&t->mu, NULL);
	t->path = xstrdup(path);
	f = fopen(path, "rb");
	if (!f)
		return;
	sb_init(&data);
	while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
		sb_addn(&data, buf, n);
	fclose(f);
	doc = json_parse(data.data ? data.data : "");
	sb_free(&data);
	if (!doc || doc->type != J_OBJ) {
		json_free(doc);
		return;
	}
	t->day = parse_bucket(doc, "day");
	t->week = parse_bucket(doc, "week");
	t->month = parse_bucket(doc, "month");
	t->total = parse_bucket(doc, "total");
	free(t->total.key); /* the total bucket carries no key */
	t->total.key = NULL;
	t->saved_at = xstrdup(json_str(doc, "saved_at", ""));
	json_free(doc);
}

void tracker_free(NaTracker *t)
{
	free(t->path);
	free(t->day.key);
	free(t->week.key);
	free(t->month.key);
	free(t->total.key);
	free(t->saved_at);
	pthread_mutex_destroy(&t->mu);
	memset(t, 0, sizeof(*t));
}

void tracker_add(NaTracker *t, uint64_t tx, uint64_t rx, time_t now)
{
	pthread_mutex_lock(&t->mu);
	stats_roll(t, now);
	t->day.tx += tx;
	t->day.rx += rx;
	t->week.tx += tx;
	t->week.rx += rx;
	t->month.tx += tx;
	t->month.rx += rx;
	t->total.tx += tx;
	t->total.rx += rx;
	if (tx > 0 || rx > 0)
		t->dirty = 1;
	pthread_mutex_unlock(&t->mu);
}

static int ensure_parent(const char *path, char *err, size_t err_size)
{
	char *dir = xstrdup(path);
	char *slash = strrchr(dir, '/');

	if (slash) {
		*slash = '\0';
		for (char *p = dir + 1; *p; p++) {
			if (*p == '/') {
				*p = '\0';
				mkdir(dir, 0755);
				*p = '/';
			}
		}
		if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
			if (err)
				snprintf(err, err_size, "%s",
					 strerror(errno));
			free(dir);
			return -1;
		}
	}
	free(dir);
	return 0;
}

static void add_u64_key(StrBuf *b, const char *key, uint64_t v, int first)
{
	if (!first)
		sb_addc(b, ',');
	json_escape_to(b, key);
	sb_addf(b, ":%llu", (unsigned long long)v);
}

static void add_stats_bucket(StrBuf *b, const char *key,
			     const NaStatsBucket *bucket)
{
	json_escape_to(b, key);
	sb_add(b, ":{");
	if (bucket->key && *bucket->key) {
		json_escape_to(b, "key");
		sb_addc(b, ':');
		json_escape_to(b, bucket->key);
		add_u64_key(b, "tx", bucket->tx, 0);
		add_u64_key(b, "rx", bucket->rx, 0);
	} else {
		add_u64_key(b, "tx", bucket->tx, 1);
		add_u64_key(b, "rx", bucket->rx, 0);
	}
	sb_addc(b, '}');
}

int tracker_save(NaTracker *t)
{
	NaStatsBucket day;
	NaStatsBucket week;
	NaStatsBucket month;
	NaStatsBucket total;
	char saved[20];
	char *path;
	StrBuf b;
	char *dir;
	char *tmp;
	int fd = -1;
	size_t off = 0;
	ssize_t n;
	int rc = 0;

	pthread_mutex_lock(&t->mu);
	day.key = t->day.key ? xstrdup(t->day.key) : NULL;
	day.tx = t->day.tx;
	day.rx = t->day.rx;
	week.key = t->week.key ? xstrdup(t->week.key) : NULL;
	week.tx = t->week.tx;
	week.rx = t->week.rx;
	month.key = t->month.key ? xstrdup(t->month.key) : NULL;
	month.tx = t->month.tx;
	month.rx = t->month.rx;
	total.key = NULL;
	total.tx = t->total.tx;
	total.rx = t->total.rx;
	path = xstrdup(t->path);
	wall_now_str(saved);
	free(t->saved_at);
	t->saved_at = xstrdup(saved);
	pthread_mutex_unlock(&t->mu);

	sb_init(&b);
	sb_add(&b, "{");
	add_stats_bucket(&b, "day", &day);
	sb_addc(&b, ',');
	add_stats_bucket(&b, "week", &week);
	sb_addc(&b, ',');
	add_stats_bucket(&b, "month", &month);
	sb_addc(&b, ',');
	add_stats_bucket(&b, "total", &total);
	sb_add(&b, ",\"saved_at\":");
	json_escape_to(&b, saved);
	sb_add(&b, "}");

	char err[128] = "";
	ensure_parent(path, err, sizeof(err));
	dir = xstrdup(path);
	char *slash = strrchr(dir, '/');

	if (slash)
		*slash = '\0';
	else {
		free(dir);
		dir = xstrdup(".");
	}
	tmp = xasprintf("%s/.stats-XXXXXX", dir);
	fd = mkstemp(tmp);
	if (fd < 0) {
		rc = -1;
		goto out;
	}
	while (off < b.len) {
		n = write(fd, b.data + off, b.len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			rc = -1;
			break;
		}
		off += (size_t)n;
	}
	if (rc == 0 && fchmod(fd, 0644) != 0)
		rc = -1;
	if (close(fd) != 0)
		rc = -1;
	fd = -1;
	if (rc == 0 && rename(tmp, path) != 0)
		rc = -1;
	if (rc != 0) {
		unlink(tmp);
	} else {
		pthread_mutex_lock(&t->mu);
		t->dirty = 0;
		t->last_save_mono = mono_ms();
		pthread_mutex_unlock(&t->mu);
	}
out:
	if (fd >= 0)
		close(fd);
	free(tmp);
	free(dir);
	sb_free(&b);
	free(path);
	free(day.key);
	free(week.key);
	free(month.key);
	return rc;
}

void tracker_maybe_save(NaTracker *t, int64_t min_interval_ms)
{
	int dirty;
	int64_t since;

	pthread_mutex_lock(&t->mu);
	dirty = t->dirty;
	since = mono_ms() - t->last_save_mono;
	pthread_mutex_unlock(&t->mu);
	if (!dirty || since < min_interval_ms)
		return;
	(void)tracker_save(t);
}

void tracker_snapshot(NaTracker *t, time_t now, NaStatsBucket *day,
		      NaStatsBucket *week, NaStatsBucket *month,
		      NaStatsBucket *total)
{
	pthread_mutex_lock(&t->mu);
	stats_roll(t, now);
	day->key = t->day.key ? xstrdup(t->day.key) : NULL;
	day->tx = t->day.tx;
	day->rx = t->day.rx;
	week->key = t->week.key ? xstrdup(t->week.key) : NULL;
	week->tx = t->week.tx;
	week->rx = t->week.rx;
	month->key = t->month.key ? xstrdup(t->month.key) : NULL;
	month->tx = t->month.tx;
	month->rx = t->month.rx;
	total->key = NULL;
	total->tx = t->total.tx;
	total->rx = t->total.rx;
	pthread_mutex_unlock(&t->mu);
}
