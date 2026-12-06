#define _GNU_SOURCE
#include "netalive.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* node pool model                                                     */
/* ------------------------------------------------------------------ */

typedef struct {
	char *host;
	char *operator_name;
	char *province;
	char *city;
	char *ver;
	char *sponsor;
	char *download_url;
	char *upload_url;
} Node;

static void node_free(Node *n)
{
	free(n->host);
	free(n->operator_name);
	free(n->province);
	free(n->city);
	free(n->ver);
	free(n->sponsor);
	free(n->download_url);
	free(n->upload_url);
	memset(n, 0, sizeof(*n));
}

static void node_pool_free(Node *nodes, int n)
{
	int i;

	for (i = 0; i < n; i++)
		node_free(&nodes[i]);
	free(nodes);
}

/* ------------------------------------------------------------------ */
/* CSV parser (tolerant, RFC 4180 quotes)                              */
/* ------------------------------------------------------------------ */

typedef struct {
	char **fields;
	int n;
} CsvRecord;

static void csv_record_free(CsvRecord *r)
{
	int i;

	for (i = 0; i < r->n; i++)
		free(r->fields[i]);
	free(r->fields);
	r->fields = NULL;
	r->n = 0;
}

/* Parse one record from *pp. Returns 1 when a record was produced,
 * 0 at EOF. */
static int csv_read_record(const char **pp, CsvRecord *rec)
{
	const char *p = *pp;
	StrBuf field;
	int in_quotes = 0;
	int got_anything = 0;

	if (!*p)
		return 0;
	rec->fields = NULL;
	rec->n = 0;
	sb_init(&field);

	for (;;) {
		char c = *p;

		if (in_quotes) {
			if (c == '\0') {
				in_quotes = 0;
				break;
			}
			if (c == '"') {
				if (p[1] == '"') {
					sb_addc(&field, '"');
					p += 2;
					continue;
				}
				in_quotes = 0;
				p++;
				continue;
			}
			sb_addc(&field, c);
			p++;
			continue;
		}
		if (c == '"' && field.len == 0) {
			in_quotes = 1;
			got_anything = 1;
			p++;
			continue;
		}
		if (c == ',' || c == '\n' || c == '\r' || c == '\0') {
			rec->fields = xrealloc(rec->fields,
					       (size_t)(rec->n + 1) *
						       sizeof(char *));
			rec->fields[rec->n++] = field.data ?
							field.data :
							xstrdup("");
			sb_init(&field);
			got_anything = 1;
			if (c == ',') {
				p++;
				continue;
			}
			if (c == '\r' && p[1] == '\n')
				p++;
			if (c != '\0')
				p++;
			break;
		}
		sb_addc(&field, c);
		p++;
		got_anything = 1;
	}
	if (in_quotes) {
		/* Unterminated quote: treat the remainder as the field. */
	}
	sb_free(&field);
	*pp = p;
	if (!got_anything)
		return 0;
	return 1;
}

static int parse_csv(const char *data, const char *direction, Node **out,
		     int *out_n)
{
	const char *p = data;
	Node *nodes = NULL;
	int n = 0;
	CsvRecord rec;

	while (csv_read_record(&p, &rec)) {
		Node node;

		if (rec.n < 23 || !strcmp(rec.fields[0], "id")) {
			csv_record_free(&rec);
			continue;
		}
		if (strcmp(rec.fields[1], "1")) {
			csv_record_free(&rec);
			continue;
		}
		memset(&node, 0, sizeof(node));
		node.host = xstrdup(rec.fields[5]);
		node.operator_name = xstrdup(rec.fields[10]);
		node.province = xstrdup(rec.fields[7]);
		node.city = xstrdup(rec.fields[8]);
		node.ver = xstrdup(rec.fields[9]);
		node.sponsor = xstrdup(rec.fields[15]);
		node.download_url = xstrdup(rec.fields[20]);
		node.upload_url = xstrdup(rec.fields[21]);

		const char *target = !strcmp(direction, "up") ?
					     node.upload_url :
					     node.download_url;
		if (!*node.host || !*target) {
			node_free(&node);
			csv_record_free(&rec);
			continue;
		}
		nodes = xrealloc(nodes, (size_t)(n + 1) * sizeof(*nodes));
		nodes[n++] = node;
		csv_record_free(&rec);
	}
	*out = nodes;
	*out_n = n;
	return 0;
}

static char *node_label(const Node *node)
{
	StrBuf b;

	sb_init(&b);
	if (node->operator_name && *node->operator_name) {
		if (b.len)
			sb_addc(&b, ' ');
		sb_add(&b, node->operator_name);
	}
	if ((node->province && *node->province) ||
	    (node->city && *node->city)) {
		if (b.len)
			sb_addc(&b, ' ');
		if (node->province)
			sb_add(&b, node->province);
		if (node->city)
			sb_add(&b, node->city);
	}
	if (node->ver && !strcmp(node->ver, "1")) {
		if (b.len)
			sb_addc(&b, ' ');
		sb_add(&b, "5G");
	}
	if (node->sponsor && *node->sponsor) {
		if (b.len)
			sb_addc(&b, ' ');
		sb_add(&b, node->sponsor);
	}
	return b.data ? b.data : xstrdup("");
}

/* ------------------------------------------------------------------ */
/* parallel resolution                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
	Node *node;
	NaSource src;
	int ok;
	char *direction;
} Resolved;

typedef struct {
	Resolved *items;
	int limit;
	atomic_int index;
} ResolvePool;

static void *resolve_worker(void *arg)
{
	ResolvePool *pool = arg;

	for (;;) {
		int i = atomic_fetch_add(&pool->index, 1);
		Resolved *r;
		const char *target;
		const char *host;
		char *host_only;
		char err[128];
		char *ip;
		char *url;

		if (i >= pool->limit)
			break;
		r = &pool->items[i];
		if (!r->node)
			continue;
		host = r->node->host;
		host_only = xstrdup(host);
		{
			char *colon = strrchr(host_only, ':');
			char *close = strchr(host_only, ']');

			if (colon && (!close || colon > close))
				*colon = '\0';
		}
		target = !strcmp(r->direction, "up") ?
				 r->node->upload_url :
				 r->node->download_url;
		err[0] = '\0';
		ip = dns_resolve_public(host_only, err, sizeof(err));
		free(host_only);
		if (!ip)
			continue;
		url = url_rewrite(target, host, ip, err, sizeof(err));
		free(ip);
		if (!url)
			continue;
		free(r->src.url);
		r->src.url = url;
		r->ok = 1;
	}
	return NULL;
}

/* ------------------------------------------------------------------ */
/* import                                                              */
/* ------------------------------------------------------------------ */

void imported_free(NaImported *items, int n)
{
	int i;

	if (!items)
		return;
	for (i = 0; i < n; i++) {
		free(items[i].name);
		free(items[i].url);
		free(items[i].operator_name);
		free(items[i].province);
	}
	free(items);
}

int nodes_import(const NaConfig *cfg, const NaImportOpts *opts, NaCtl *ctl,
		 NaImported **out, int *out_n, char *err, size_t err_size)
{
	const char *direction = opts->direction && *opts->direction ?
					opts->direction :
					"up";
	int csv_n;
	char **csv_urls;
	Node *pool = NULL;
	int pool_n = 0;
	int keep = opts->keep > 0 ? opts->keep : 3;
	int seconds = opts->seconds > 0 ? opts->seconds : 2;
	int concurrency = opts->concurrency > 0 ? opts->concurrency : 6;
	double rate = opts->rate_bps;
	NaProbeOpts probe_opts;
	int limit;
	Resolved *resolved;
	int i;
	int candidate_n = 0;
	NaSource *candidates = NULL;
	const NaSource **cand_ptrs = NULL;
	NaProbeResult *results = NULL;
	int result_n = 0;
	NaSource *usable = NULL;
	int usable_n = 0;
	NaImported *items;
	int item_n = 0;

	if (opts->csv_n > 0) {
		csv_urls = opts->csv_urls;
		csv_n = opts->csv_n;
	} else {
		csv_urls = xcalloc(4, sizeof(char *));
		csv_urls[0] = xstrdup("https://cdn.jsdelivr.net/gh/spiritLHLS/speedtest.cn-CN-ID@main/CN.csv");
		csv_urls[1] = xstrdup("https://cdn.jsdelivr.net/gh/spiritLHLS/speedtest.cn-CN-ID@main/telecom.csv");
		csv_urls[2] = xstrdup("https://cdn.jsdelivr.net/gh/spiritLHLS/speedtest.cn-CN-ID@main/unicom.csv");
		csv_urls[3] = xstrdup("https://cdn.jsdelivr.net/gh/spiritLHLS/speedtest.cn-CN-ID@main/mobile.csv");
		csv_n = 4;
	}

	for (i = 0; i < csv_n; i++) {
		StrBuf data;
		Node *nodes = NULL;
		int nodes_n = 0;
		int j;
		char ferr[128];

		if (ctl && ctl->cancel && atomic_load(ctl->cancel))
			break;
		if (fetch_url(ctl, csv_urls[i], 1 << 20, &data, ferr,
			      sizeof(ferr)) != 0)
			continue;
		parse_csv(data.data ? data.data : "", direction, &nodes,
			  &nodes_n);
		sb_free(&data);
		for (j = 0; j < nodes_n; j++) {
			const char *key = !strcmp(direction, "down") ?
						  nodes[j].download_url :
						  nodes[j].upload_url;
			int seen = 0;
			int k;

			if (!*key) {
				node_free(&nodes[j]);
				continue;
			}
			for (k = 0; k < pool_n; k++) {
				const char *have =
					!strcmp(direction, "down") ?
						pool[k].download_url :
						pool[k].upload_url;

				if (!strcmp(have, key)) {
					seen = 1;
					break;
				}
			}
			if (seen) {
				node_free(&nodes[j]);
				continue;
			}
			pool = xrealloc(pool,
					(size_t)(pool_n + 1) *
						sizeof(*pool));
			pool[pool_n++] = nodes[j];
			nodes[j].host = NULL; /* ownership moved */
		}
		free(nodes);
	}
	if (opts->csv_n <= 0) {
		for (i = 0; i < csv_n; i++)
			free(csv_urls[i]);
		free(csv_urls);
	}
	if (pool_n == 0) {
		if (err)
			snprintf(err, err_size, "节点列表为空或全部拉取失败");
		return -1;
	}

	limit = opts->probe_limit;
	if (limit <= 0 || limit > pool_n)
		limit = pool_n;

	resolved = xcalloc((size_t)(limit ? limit : 1),
			   sizeof(*resolved));
	for (i = 0; i < limit; i++) {
		resolved[i].node = &pool[i];
		resolved[i].direction = xstrdup(direction);
		resolved[i].src.name = node_label(&pool[i]);
		resolved[i].src.url = NULL;
		resolved[i].src.method = NULL;
		resolved[i].src.enabled = 1;
		resolved[i].src.section = NULL;
	}

	{
		ResolvePool rp;
		pthread_t *threads;
		int workers = concurrency;

		if (workers > limit)
			workers = limit;
		memset(&rp, 0, sizeof(rp));
		rp.items = resolved;
		rp.limit = limit;
		atomic_init(&rp.index, 0);
		threads = xcalloc((size_t)(workers ? workers : 1),
				  sizeof(*threads));
		for (i = 0; i < workers; i++)
			pthread_create(&threads[i], NULL, resolve_worker, &rp);
		for (i = 0; i < workers; i++)
			pthread_join(threads[i], NULL);
		free(threads);
	}

	candidates = xcalloc((size_t)(limit ? limit : 1),
			     sizeof(*candidates));
	cand_ptrs = xcalloc((size_t)(limit ? limit : 1),
			    sizeof(*cand_ptrs));
	for (i = 0; i < limit; i++) {
		if (!resolved[i].ok)
			continue;
		candidates[candidate_n] = resolved[i].src;
		cand_ptrs[candidate_n] = &candidates[candidate_n];
		candidate_n++;
	}
	if (candidate_n == 0) {
		if (err)
			snprintf(err, err_size, "没有可解析的节点");
		goto fail;
	}

	if (rate <= 0) {
		rate = config_keep_mbps(cfg, direction) * 2e6 / 8.0;
		if (rate > 4e6 / 8.0)
			rate = 4e6 / 8.0;
		if (rate < 256e3 / 8.0)
			rate = 256e3 / 8.0;
	}
	probe_opts.bytes_per_sec = rate;
	probe_opts.duration_ms = seconds * 1000;
	probe_opts.stall_ms = 6000;
	probe_opts.concurrency = concurrency;

	results = probe_all(direction, cand_ptrs, candidate_n, &probe_opts,
			    ctl, &result_n);
	usable_n = probe_usable(results, result_n, cfg->probe_min_mbps * 1e6,
				&usable);
	if (usable_n > keep) {
		for (i = keep; i < usable_n; i++) {
			free(usable[i].name);
			free(usable[i].url);
			free(usable[i].method);
		}
		usable_n = keep;
	}

	items = xcalloc((size_t)(usable_n ? usable_n : 1),
			sizeof(*items));
	for (i = 0; i < usable_n; i++) {
		double achieved = 0;
		int j;
		Node *node = NULL;

		for (j = 0; j < result_n; j++) {
			if (!strcmp(results[j].url, usable[i].url))
				achieved = results[j].achieved_bps;
		}
		for (j = 0; j < limit; j++) {
			if (resolved[j].ok &&
			    !strcmp(resolved[j].src.url, usable[i].url)) {
				node = resolved[j].node;
				break;
			}
		}
		items[item_n].name = xstrdup(usable[i].name);
		items[item_n].url = xstrdup(usable[i].url);
		items[item_n].achieved_bps = achieved;
		items[item_n].operator_name =
			node ? xstrdup(node->operator_name) : NULL;
		items[item_n].province =
			node ? xstrdup(node->province) : NULL;
		item_n++;
	}

	*out = items;
	*out_n = item_n;
	free(usable);
	probe_results_free(results, result_n);
	free(cand_ptrs);
	free(candidates);
	for (i = 0; i < limit; i++) {
		free(resolved[i].src.name);
		free(resolved[i].src.url);
		free(resolved[i].src.method);
		free(resolved[i].direction);
	}
	free(resolved);
	node_pool_free(pool, pool_n);
	return 0;

fail:
	free(usable);
	probe_results_free(results, result_n);
	free(cand_ptrs);
	free(candidates);
	for (i = 0; i < limit; i++) {
		free(resolved[i].src.name);
		free(resolved[i].src.url);
		free(resolved[i].src.method);
		free(resolved[i].direction);
	}
	free(resolved);
	node_pool_free(pool, pool_n);
	return -1;
}

/* ------------------------------------------------------------------ */
/* UCI writeback                                                       */
/* ------------------------------------------------------------------ */

static char *uci_escape(const char *value)
{
	StrBuf b;

	sb_init(&b);
	for (const char *p = value; *p; p++) {
		if (*p == '\'')
			sb_add(&b, "'\\''");
		else
			sb_addc(&b, *p);
	}
	return b.data ? b.data : xstrdup("");
}

int nodes_write_uci(const char *direction, const NaImported *items, int n,
		    const NaConfig *cfg, char *err, size_t err_size)
{
	const SourceVec *existing = !strcmp(direction, "down") ?
					    &cfg->down :
					    &cfg->up;
	const char *section = !strcmp(direction, "down") ?
				      "downsource" :
				      "upsource";
	StrBuf batch;
	int added = 0;
	int i;

	if (n <= 0)
		return 0;
	sb_init(&batch);
	for (i = 0; i < n; i++) {
		int present = 0;
		int j;
		char *name;
		char *url;

		for (j = 0; j < existing->n; j++) {
			if (existing->items[j].url &&
			    !strcmp(existing->items[j].url, items[i].url)) {
				present = 1;
				break;
			}
		}
		if (present)
			continue;
		name = uci_escape(items[i].name ? items[i].name : "");
		url = uci_escape(items[i].url ? items[i].url : "");
		sb_addf(&batch, "add netalive %s\n", section);
		sb_addf(&batch,
			"set netalive.@%s[-1].name='%s'\n", section, name);
		sb_addf(&batch, "set netalive.@%s[-1].url='%s'\n", section,
			url);
		sb_addf(&batch, "set netalive.@%s[-1].enabled='1'\n",
			section);
		free(name);
		free(url);
		added++;
	}
	if (added == 0) {
		sb_free(&batch);
		return 0;
	}
	sb_add(&batch, "commit netalive\n");
	{
		char *argv[] = { "uci", "batch", NULL };
		StrBuf out;
		int code = -1;

		sb_init(&out);
		if (run_cmd(argv, batch.data, batch.len, &out, 1, &code) != 0 ||
		    code != 0) {
			char *msg = out.data ? str_trim_dup(out.data) :
					       xstrdup("");
			if (err)
				snprintf(err, err_size,
					 "uci batch: exit status %d: %s",
					 code, msg);
			free(msg);
			sb_free(&out);
			sb_free(&batch);
			return -1;
		}
		sb_free(&out);
	}
	sb_free(&batch);
	return added;
}
