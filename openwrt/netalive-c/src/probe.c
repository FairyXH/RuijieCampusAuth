#define _GNU_SOURCE
#include "netalive.h"

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static void probe_result_set_source(NaProbeResult *r, const char *direction,
				    const NaSource *src)
{
	r->direction = xstrdup(direction);
	r->name = xstrdup(src->name ? src->name : "");
	r->url = xstrdup(src->url ? src->url : "");
	r->method = xstrdup(src->method ? src->method : "");
}

void probe_results_free(NaProbeResult *results, int n)
{
	int i;

	if (!results)
		return;
	for (i = 0; i < n; i++) {
		free(results[i].direction);
		free(results[i].name);
		free(results[i].url);
		free(results[i].method);
	}
	free(results);
}

static void probe_report(void *ctx, uint64_t bytes, double elapsed,
			 double achieved_bps)
{
	NaProbeResult *r = ctx;

	(void)elapsed;
	(void)achieved_bps;
	r->bytes = bytes;
}

NaProbeResult probe_one(const char *direction, const NaSource *src,
			const NaProbeOpts *opts, NaCtl *ctl)
{
	NaProbeResult res;
	NaStreamOpts stream_opts;
	NaCtl local;
	NaStreamResult sr;
	double duration_sec = (double)opts->duration_ms / 1000.0;

	memset(&res, 0, sizeof(res));
	probe_result_set_source(&res, direction, src);

	memset(&stream_opts, 0, sizeof(stream_opts));
	stream_opts.direction = direction;
	stream_opts.name = src->name;
	stream_opts.url = src->url;
	stream_opts.method = src->method;
	stream_opts.bytes_per_sec = opts->bytes_per_sec;
	stream_opts.stall_ms = opts->stall_ms;
	stream_opts.block_size = 1024 * 1024;
	stream_opts.block_refresh_ms = -1; /* fixed block */

	local.cancel = ctl ? ctl->cancel : NULL;
	local.deadline_ms = mono_ms() + opts->duration_ms + 15000;
	local.sample_ms = opts->duration_ms;

	sr = stream_run(&stream_opts, &local, probe_report, &res);
	res.bytes = sr.bytes;
	res.achieved_bps = 0;
	if (res.bytes > 0 && duration_sec > 0) {
		res.achieved_bps = (double)res.bytes * 8.0 / duration_sec;
		res.ok = 1;
	}
	if (!res.ok) {
		if (sr.status == NA_STREAM_ERROR && sr.error[0])
			snprintf(res.error, sizeof(res.error), "%s",
				 sr.error);
		else if (sr.status == NA_STREAM_CANCELLED)
			snprintf(res.error, sizeof(res.error), "cancelled");
		else
			snprintf(res.error, sizeof(res.error),
				 "timeout: no data");
	}
	return res;
}

typedef struct {
	NaProbeResult *results;
	const NaSource *const *sources;
	int n;
	NaProbeOpts opts;
	NaCtl *ctl;
	atomic_int index;
	const char *direction;
} ProbePool;

static void *probe_worker(void *arg)
{
	ProbePool *pool = arg;

	for (;;) {
		int i = atomic_fetch_add(&pool->index, 1);

		if (i >= pool->n)
			break;
		if (pool->ctl && pool->ctl->cancel &&
		    atomic_load(pool->ctl->cancel)) {
			NaProbeResult *r = &pool->results[i];

			memset(r, 0, sizeof(*r));
			probe_result_set_source(r, pool->direction,
						pool->sources[i]);
			snprintf(r->error, sizeof(r->error), "cancelled");
			continue;
		}
		pool->results[i] = probe_one(pool->direction,
					     pool->sources[i], &pool->opts,
					     pool->ctl);
	}
	return NULL;
}

static int result_cmp(const NaProbeResult *a, const NaProbeResult *b)
{
	if (a->ok != b->ok)
		return a->ok ? -1 : 1;
	if (a->achieved_bps > b->achieved_bps)
		return -1;
	if (a->achieved_bps < b->achieved_bps)
		return 1;
	return 0;
}

NaProbeResult *probe_all(const char *direction,
			 const NaSource *const *sources, int n,
			 const NaProbeOpts *opts, NaCtl *ctl, int *out_n)
{
	NaProbeResult *results;
	int i;

	results = xcalloc((size_t)(n ? n : 1), sizeof(*results));
	if (opts->concurrency <= 1) {
		for (i = 0; i < n; i++) {
			if (ctl && ctl->cancel && atomic_load(ctl->cancel))
				break;
			results[i] = probe_one(direction, sources[i], opts,
					       ctl);
		}
	} else {
		ProbePool pool;
		pthread_t *threads;
		int workers = opts->concurrency;
		int t;

		if (workers > n)
			workers = n;
		memset(&pool, 0, sizeof(pool));
		pool.results = results;
		pool.sources = sources;
		pool.n = n;
		pool.opts = *opts;
		pool.ctl = ctl;
		pool.direction = direction;
		atomic_init(&pool.index, 0);
		threads = xcalloc((size_t)(workers ? workers : 1),
				  sizeof(*threads));
		for (t = 0; t < workers; t++)
			pthread_create(&threads[t], NULL, probe_worker,
				       &pool);
		for (t = 0; t < workers; t++)
			pthread_join(threads[t], NULL);
		free(threads);
	}

	/* Stable insertion sort: successes first, best rate first. */
	for (i = 1; i < n; i++) {
		NaProbeResult key = results[i];
		int j = i - 1;

		while (j >= 0 && result_cmp(&results[j], &key) > 0) {
			results[j + 1] = results[j];
			j--;
		}
		results[j + 1] = key;
	}
	*out_n = n;
	return results;
}

static NaSource source_clone(const NaProbeResult *r)
{
	NaSource s;

	s.section = NULL;
	s.name = xstrdup(r->name ? r->name : "");
	s.url = xstrdup(r->url ? r->url : "");
	s.method = xstrdup(r->method ? r->method : "");
	s.enabled = 1;
	return s;
}

int probe_usable(NaProbeResult *results, int n, double min_bps,
		 NaSource **out)
{
	NaSource *items = NULL;
	int count = 0;
	int i;

	for (i = 0; i < n; i++) {
		if (!results[i].ok || results[i].achieved_bps < min_bps)
			continue;
		items = xrealloc(items,
				 (size_t)(count + 1) * sizeof(*items));
		items[count++] = source_clone(&results[i]);
	}
	*out = items;
	return count;
}
