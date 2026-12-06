#define _GNU_SOURCE
#include "netalive.h"

#include <stdlib.h>
#include <string.h>

static const char *const kCounterNames[4] = {
	"self_tx", "other_tx", "self_rx", "other_rx"
};

static const char kRuleset[] =
	"add table inet netalive\n"
	"add set inet netalive egress { type ifname; }\n"
	"add counter inet netalive self_tx\n"
	"add counter inet netalive other_tx\n"
	"add counter inet netalive self_rx\n"
	"add counter inet netalive other_rx\n"
	"add chain inet netalive mkct { type filter hook output priority filter; policy accept; }\n"
	"add chain inet netalive acct_tx { type filter hook postrouting priority filter; policy accept; }\n"
	"add chain inet netalive acct_rx { type filter hook prerouting priority filter; policy accept; }\n"
	"add rule inet netalive mkct meta mark 0x4e41 ct mark set 0x4e41\n"
	"add rule inet netalive acct_tx oifname @egress meta mark 0x4e41 counter name \"self_tx\" return\n"
	"add rule inet netalive acct_tx oifname @egress counter name \"other_tx\"\n"
	"add rule inet netalive acct_rx iifname @egress ct mark 0x4e41 counter name \"self_rx\" return\n"
	"add rule inet netalive acct_rx iifname @egress counter name \"other_rx\"\n";

static int nft_run(char *const argv[], StrBuf *out, int *code)
{
	return run_cmd(argv, NULL, 0, out, 1, code);
}

int acc_ensure(char *err, size_t err_size)
{
	char *del[] = { "nft", "delete", "table", "inet", "netalive", NULL };
	char *load[] = { "nft", "-f", "-", NULL };
	StrBuf out;
	int code = -1;
	int rc;

	sb_init(&out);
	(void)nft_run(del, &out, &code);
	out.len = 0;
	if (out.data)
		out.data[0] = '\0';
	rc = run_cmd(load, kRuleset, sizeof(kRuleset) - 1, &out, 1, &code);
	if (rc != 0) {
		if (err)
			snprintf(err, err_size, "nft load ruleset: exec failed");
		sb_free(&out);
		return -1;
	}
	if (code != 0) {
		char *msg = out.data ? str_trim_dup(out.data) : xstrdup("");
		if (err)
			snprintf(err, err_size,
				 "nft load ruleset: exit status %d: %s", code,
				 msg);
		free(msg);
		sb_free(&out);
		return -1;
	}
	sb_free(&out);
	return 0;
}

int acc_destroy(void)
{
	char *argv[] = { "nft", "delete", "table", "inet", "netalive", NULL };
	StrBuf out;
	int code = -1;

	sb_init(&out);
	(void)nft_run(argv, &out, &code);
	sb_free(&out);
	return code == 0 ? 0 : -1;
}

int acc_has_table(void)
{
	char *argv[] = { "nft", "list", "table", "inet", "netalive", NULL };
	StrBuf out;
	int code = -1;

	sb_init(&out);
	(void)run_cmd(argv, NULL, 0, &out, 0, &code);
	sb_free(&out);
	return code == 0;
}

int acc_sync_egress(char *const *devices, int n)
{
	char *flush[] = { "nft", "flush", "set", "inet", "netalive", "egress",
			  NULL };
	StrBuf out;
	StrBuf elems;
	int code = -1;
	int i;
	int rc;

	sb_init(&out);
	rc = nft_run(flush, &out, &code);
	sb_free(&out);
	if (rc != 0 || code != 0)
		return -1;
	if (n == 0)
		return 0;

	/* nft quotes ifname set elements; sort the quoted strings. */
	char **quoted = xcalloc((size_t)n, sizeof(char *));
	for (i = 0; i < n; i++)
		quoted[i] = xasprintf("\"%s\"", devices[i]);
	for (i = 1; i < n; i++) {
		char *key = quoted[i];
		int j = i - 1;

		while (j >= 0 && strcmp(quoted[j], key) > 0) {
			quoted[j + 1] = quoted[j];
			j--;
		}
		quoted[j + 1] = key;
	}
	sb_init(&elems);
	sb_add(&elems, "{ ");
	for (i = 0; i < n; i++) {
		if (i > 0)
			sb_add(&elems, ", ");
		sb_add(&elems, quoted[i]);
		free(quoted[i]);
	}
	sb_add(&elems, " }");
	free(quoted);

	char *argv[] = { "nft", "add", "element", "inet", "netalive", "egress",
			 elems.data, NULL };
	sb_init(&out);
	rc = nft_run(argv, &out, &code);
	sb_free(&out);
	sb_free(&elems);
	return (rc == 0 && code == 0) ? 0 : -1;
}

/* ------------------------------------------------------------------ */
/* nft JSON counter extraction                                         */
/* ------------------------------------------------------------------ */

typedef struct {
	char *names[16];
	uint64_t bytes[16];
	int n;
} CounterMap;

static void counter_map_add(CounterMap *map, const char *name, uint64_t bytes)
{
	if (map->n >= 16)
		return;
	map->names[map->n] = xstrdup(name);
	map->bytes[map->n] = bytes;
	map->n++;
}

static void counter_map_free(CounterMap *map)
{
	int i;

	for (i = 0; i < map->n; i++)
		free(map->names[i]);
	map->n = 0;
}

static void walk_json(const JVal *v, CounterMap *map)
{
	int i;

	if (!v)
		return;
	if (v->type == J_OBJ) {
		JVal *name = json_get(v, "name");

		if (name && name->type == J_STR) {
			int has_bytes = json_has(v, "bytes");
			int has_pkts = json_has(v, "packets") ||
				       json_has(v, "pkts");
			JVal *bytes = json_get(v, "bytes");
			uint64_t b = 0;

			if (bytes && bytes->type == J_NUM)
				b = (uint64_t)bytes->num;
			/* Go: a zero byte counter is only accepted when the
			 * "bytes" key is actually present, and the object
			 * must carry a packet counter too. */
			if ((b != 0 || has_bytes) && has_pkts)
				counter_map_add(map, name->str, b);
		}
		for (i = 0; i < v->n; i++)
			walk_json(v->items[i], map);
	} else if (v->type == J_ARR) {
		for (i = 0; i < v->n; i++)
			walk_json(v->items[i], map);
	}
}

int acc_read(NaCounters *out, char *err, size_t err_size)
{
	char *argv[] = { "nft", "-j", "list", "table", "inet", "netalive",
			 NULL };
	StrBuf outbuf;
	int code = -1;
	JVal *doc;
	CounterMap map;
	int i;
	int found = 0;
	NaCounters c;

	sb_init(&outbuf);
	if (run_cmd(argv, NULL, 0, &outbuf, 0, &code) != 0) {
		sb_free(&outbuf);
		if (err)
			snprintf(err, err_size, "nft list table: exec failed");
		return -1;
	}
	if (code != 0) {
		sb_free(&outbuf);
		if (err)
			snprintf(err, err_size,
				 "nft list table: exit status %d", code);
		return -1;
	}
	doc = json_parse(outbuf.data ? outbuf.data : "");
	sb_free(&outbuf);
	if (!doc) {
		if (err)
			snprintf(err, err_size, "nft json: invalid document");
		return -1;
	}
	memset(&map, 0, sizeof(map));
	walk_json(doc, &map);
	json_free(doc);

	memset(&c, 0, sizeof(c));
	for (i = 0; i < 4; i++) {
		int j;
		int matched = 0;

		for (j = map.n - 1; j >= 0; j--) {
			if (!strcmp(map.names[j], kCounterNames[i])) {
				uint64_t b = map.bytes[j];

				if (i == 0)
					c.self_tx = b;
				else if (i == 1)
					c.other_tx = b;
				else if (i == 2)
					c.self_rx = b;
				else
					c.other_rx = b;
				matched = 1;
				break;
			}
		}
		if (matched)
			found++;
	}
	if (found < 4) {
		counter_map_free(&map);
		if (err)
			snprintf(err, err_size,
				 "netalive: nft table missing counters (have %d of 4)",
				 found);
		return -1;
	}
	counter_map_free(&map);
	*out = c;
	return 0;
}

/* ------------------------------------------------------------------ */
/* rate window                                                         */
/* ------------------------------------------------------------------ */

void window_init(NaWindow *w)
{
	memset(w, 0, sizeof(*w));
}

void window_push(NaWindow *w, int64_t at_ms, NaCounters counters)
{
	int reset = counters.self_tx < w->last.self_tx ||
		    counters.other_tx < w->last.other_tx ||
		    counters.self_rx < w->last.self_rx ||
		    counters.other_rx < w->last.other_rx;

	if (reset)
		w->n = 0;
	w->last = counters;
	if (w->n == 4) {
		memmove(&w->samples[0], &w->samples[1],
			3 * sizeof(w->samples[0]));
		w->n = 3;
	}
	w->samples[w->n].at_ms = at_ms;
	w->samples[w->n].counters = counters;
	w->n++;
}

static int window_span(const NaWindow *w, const NaSample **first,
		       const NaSample **last, double *elapsed)
{
	if (w->n < 2)
		return 0;
	*first = &w->samples[0];
	*last = &w->samples[w->n - 1];
	*elapsed = (double)((*last)->at_ms - (*first)->at_ms) / 1000.0;
	return *elapsed > 0;
}

void window_rates(const NaWindow *w, double *self_tx, double *self_rx,
		  double *other_tx, double *other_rx)
{
	const NaSample *first;
	const NaSample *last;
	double elapsed;
	double scale;

	*self_tx = *self_rx = *other_tx = *other_rx = 0;
	if (!window_span(w, &first, &last, &elapsed))
		return;
	scale = 8.0 / elapsed;
	*self_tx = (double)(last->counters.self_tx - first->counters.self_tx) *
		   scale;
	*self_rx = (double)(last->counters.self_rx - first->counters.self_rx) *
		   scale;
	*other_tx = (double)(last->counters.other_tx - first->counters.other_tx) *
		    scale;
	*other_rx = (double)(last->counters.other_rx - first->counters.other_rx) *
		    scale;
}

double window_other_combined(const NaWindow *w)
{
	double st, sr, ot, orr;

	window_rates(w, &st, &sr, &ot, &orr);
	return ot + orr;
}

double window_other_instant(const NaWindow *w)
{
	const NaSample *last;
	const NaSample *prev;
	double elapsed;
	double scale;

	if (w->n < 2)
		return 0;
	last = &w->samples[w->n - 1];
	prev = &w->samples[w->n - 2];
	elapsed = (double)(last->at_ms - prev->at_ms) / 1000.0;
	if (elapsed <= 0)
		return 0;
	scale = 8.0 / elapsed;
	return (double)(last->counters.other_tx - prev->counters.other_tx) *
		       scale +
	       (double)(last->counters.other_rx - prev->counters.other_rx) *
		       scale;
}

uint64_t window_self_bytes(const NaWindow *w)
{
	const NaSample *first;
	const NaSample *last;
	double elapsed;

	if (!window_span(w, &first, &last, &elapsed))
		return 0;
	return (last->counters.self_tx - first->counters.self_tx) +
	       (last->counters.self_rx - first->counters.self_rx);
}
