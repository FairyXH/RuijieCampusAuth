#define _GNU_SOURCE
#include "netalive.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum {
	DIR_DOWN = 0,
	DIR_UP = 1
};

static const char *const kDirName[2] = { "down", "up" };

enum {
	ST_DISABLED = 0,
	ST_WATCH,
	ST_PROBING,
	ST_ACTIVE,
	ST_COOLDOWN,
	ST_BACKOFF,
	ST_NOEGRESS,
	ST_ERROR,
	ST_PAUSED
};

static const char *const kStateName[] = {
	"disabled", "watch", "probing", "active", "cooldown",
	"backoff", "noegress", "error", "paused"
};

/* ------------------------------------------------------------------ */
/* direction runner                                                    */
/* ------------------------------------------------------------------ */

typedef struct Runner Runner;

struct Runner {
	char *direction;
	NaSource *sources;
	int n;
	double keep_bps;
	int idx;
	double achieved;
	atomic_int dead;
	atomic_int cancel;
	pthread_t th;
	int started;
	int detached;
	int joined;
	int done;
	pthread_mutex_t mu;
	pthread_cond_t cv;
};

static void report_runner(void *ctx, uint64_t bytes, double elapsed,
			  double achieved_bps)
{
	Runner *r = ctx;

	(void)bytes;
	(void)elapsed;
	pthread_mutex_lock(&r->mu);
	r->achieved = achieved_bps;
	pthread_mutex_unlock(&r->mu);
}

static void *runner_main(void *arg)
{
	Runner *r = arg;
	int i;

	for (;;) {
		for (i = 0; i < r->n; i++) {
			for (;;) {
				NaStreamOpts opts;
				NaCtl ctl;
				NaStreamResult sr;

				if (atomic_load(&r->cancel))
					goto out;
				pthread_mutex_lock(&r->mu);
				r->idx = i;
				pthread_mutex_unlock(&r->mu);

				memset(&opts, 0, sizeof(opts));
				memset(&ctl, 0, sizeof(ctl));
				opts.direction = r->direction;
				opts.name = r->sources[i].name;
				opts.url = r->sources[i].url;
				opts.method = r->sources[i].method;
				opts.bytes_per_sec = r->keep_bps;
				opts.stall_ms = 60000;
				opts.block_size = 0;
				opts.block_refresh_ms = 0;
				ctl.cancel = &r->cancel;

				sr = stream_run(&opts, &ctl, report_runner, r);
				if (atomic_load(&r->cancel))
					goto out;
				if (sr.status == NA_STREAM_OK)
					continue; /* clean completion: retry */
				log_warn("源失败并轮换（%s %s）: %s",
					 r->direction,
					 r->sources[i].name ?
						 r->sources[i].name : "",
					 sr.error[0] ? sr.error : "error");
				break;
			}
		}
		pthread_mutex_lock(&r->mu);
		atomic_store(&r->dead, 1);
		pthread_mutex_unlock(&r->mu);
		log_err("方向 %s 的全部测速源已耗尽", r->direction);
		goto out;
	}
out:
	pthread_mutex_lock(&r->mu);
	r->done = 1;
	pthread_cond_broadcast(&r->cv);
	pthread_mutex_unlock(&r->mu);
	return NULL;
}

static Runner *runner_new(const char *direction, NaSource *sources, int n,
			  double keep_bps)
{
	Runner *r = xcalloc(1, sizeof(*r));
	pthread_condattr_t attr;

	r->direction = xstrdup(direction);
	r->sources = sources;
	r->n = n;
	r->keep_bps = keep_bps;
	r->idx = 0;
	r->achieved = 0;
	atomic_init(&r->dead, 0);
	atomic_init(&r->cancel, 0);
	pthread_mutex_init(&r->mu, NULL);
	pthread_condattr_init(&attr);
	pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
	pthread_cond_init(&r->cv, &attr);
	pthread_condattr_destroy(&attr);
	return r;
}

static void runner_start(Runner *r)
{
	if (pthread_create(&r->th, NULL, runner_main, r) != 0) {
		pthread_mutex_lock(&r->mu);
		r->done = 1;
		pthread_mutex_unlock(&r->mu);
		r->started = 0;
		return;
	}
	r->started = 1;
}

static void runner_join(Runner *r, int64_t deadline_ms)
{
	int done;

	pthread_mutex_lock(&r->mu);
	while (!r->done) {
		int64_t remain = deadline_ms - mono_ms();

		if (remain <= 0)
			break;
		struct timespec ts;

		ts.tv_sec = (time_t)(remain / 1000);
		ts.tv_nsec = (long)((remain % 1000) * 1000000);
		pthread_cond_timedwait(&r->cv, &r->mu, &ts);
	}
	done = r->done;
	pthread_mutex_unlock(&r->mu);
	if (done) {
		if (r->started && !r->joined) {
			pthread_join(r->th, NULL);
			r->joined = 1;
		}
	} else if (r->started && !r->joined) {
		pthread_detach(r->th);
		r->detached = 1;
	}
}

static void runner_free(Runner *r)
{
	if (!r)
		return;
	if (r->detached) {
		/* The thread may still touch these; leak instead of a
		 * use-after-free during a slow shutdown. */
		return;
	}
	/* runner_join may already have reaped the thread; joining twice is
	 * undefined on musl and SEGVs inside the freed thread block. */
	if (r->started && r->done && !r->joined) {
		pthread_join(r->th, NULL);
		r->joined = 1;
	}
	sources_free(r->sources, r->n);
	free(r->direction);
	pthread_mutex_destroy(&r->mu);
	pthread_cond_destroy(&r->cv);
	free(r);
}

static void runner_progress(Runner *r, const char **name, const char **url,
			    double *bps)
{
	pthread_mutex_lock(&r->mu);
	*name = r->sources[r->idx].name;
	*url = r->sources[r->idx].url;
	*bps = r->achieved;
	pthread_mutex_unlock(&r->mu);
}

/* ------------------------------------------------------------------ */
/* probe outcomes                                                      */
/* ------------------------------------------------------------------ */

typedef struct {
	NaSource *items[2];
	int n[2];
} Outcome;

static void outcome_clear(Outcome *o)
{
	int d;

	for (d = 0; d < 2; d++) {
		sources_free(o->items[d], o->n[d]);
		o->items[d] = NULL;
		o->n[d] = 0;
	}
}

/* ------------------------------------------------------------------ */
/* engine                                                              */
/* ------------------------------------------------------------------ */

struct NaEngine {
	char *cfg_path;
	char *status_path;
	NaTracker stats;

	NaConfig cfg;
	int64_t cfg_mtime;
	int cfg_mtime_ok;

	NaWindow window;
	NaCounters last_count;
	char **egress;
	int egress_n;
	char *egress_sync;

	int state;
	int64_t state_until;
	int idle_streak;
	char *message;

	atomic_int active_cancel;
	int active_running;
	Runner *runners[2];
	NaStreamStatus stream_status[2];

	int attempts;
	int dir_attempts[2];
	int64_t dir_next[2];
	int dir_next_set[2];

	pthread_t probe_th;
	int probe_running;
	atomic_int probe_cancel;
	Outcome probe_out;
	int probe_done;
	pthread_mutex_t probe_mu;

	pthread_t repair_th;
	int repair_running;
	atomic_int repair_cancel;
	Outcome repair_out;
	int repair_done;
	pthread_mutex_t repair_mu;
	int repair_dir;

	uint64_t sessions;
	uint64_t yields;
	int last_yield_present;
	char *last_yield_time;
	char *last_yield_reason;

	int accounting_ok;
	int flow_offloading;
	int64_t err_retry;
	int err_retry_set;

	int poll_ms;
	int idle_confirm;
	int64_t cooldown_ms;
	int64_t base_backoff_ms;
	int64_t max_backoff_ms;
};

static int64_t backoff_for(NaEngine *e, int attempt)
{
	int64_t base = e->base_backoff_ms > 0 ? e->base_backoff_ms : 2000;
	int64_t max = e->max_backoff_ms > 0 ? e->max_backoff_ms : 64000;
	int64_t d;
	int i;

	if (attempt < 1)
		attempt = 1;
	d = base;
	for (i = 1; i < attempt; i++) {
		if (d >= max)
			return max;
		d *= 2;
	}
	if (d > max)
		d = max;
	return d;
}

static void set_message(NaEngine *e, const char *msg)
{
	free(e->message);
	e->message = xstrdup(msg ? msg : "");
}

static void enter_state(NaEngine *e, int state, const char *message)
{
	if (e->state != state)
		log_info("状态 %s → %s：%s", kStateName[e->state],
			 kStateName[state], message);
	e->state = state;
	set_message(e, message);
	e->state_until = mono_ms() + e->cooldown_ms;
	if (state == ST_BACKOFF) {
		int64_t delay;
		char dur[32];

		e->attempts++;
		delay = backoff_for(e, e->attempts);
		e->state_until = mono_ms() + delay;
		format_go_duration(delay, dur, sizeof(dur));
		{
			char maxdur[32];

			format_go_duration(e->max_backoff_ms > 0 ?
						   e->max_backoff_ms :
						   64000,
					   maxdur, sizeof(maxdur));
			log_warn("重试 %d 次未成功，%s 后再试（上限 %s，无次数限制）",
				 e->attempts, dur, maxdur);
		}
	}
	if (state == ST_WATCH)
		e->idle_streak = 0;
}

/* ------------------------------------------------------------------ */
/* flow offloading detection                                           */
/* ------------------------------------------------------------------ */

static int detect_flow_offloading(void)
{
	FILE *f = fopen("/etc/config/firewall", "r");
	char line[1024];
	int in_defaults = 0;

	if (!f)
		return 0;
	while (fgets(line, sizeof(line), f)) {
		char *trimmed = str_trim_dup(line);
		int is_config = !strncmp(trimmed, "config", 6);
		int matches = 0;

		if (!*trimmed) {
			free(trimmed);
			continue;
		}
		if (is_config) {
			in_defaults = strstr(trimmed, "defaults") != NULL;
			free(trimmed);
			continue;
		}
		if (in_defaults && !strncmp(trimmed, "option", 6)) {
			if (strstr(trimmed, "flow_offloading") &&
			    (strstr(trimmed, "'1'") ||
			     strstr(trimmed, "\"1\"")))
				matches = 1;
		}
		free(trimmed);
		if (matches) {
			fclose(f);
			return 1;
		}
	}
	fclose(f);
	return 0;
}

/* ------------------------------------------------------------------ */
/* window helper                                                       */
/* ------------------------------------------------------------------ */

static int in_window(int start, int end)
{
	struct tm tm;
	int m;

	if (start == end)
		return 1;
	wall_now_tm(&tm);
	m = tm.tm_hour * 60 + tm.tm_min;
	if (start < end)
		return m >= start && m < end;
	return m >= start || m < end;
}

/* ------------------------------------------------------------------ */
/* probe threads                                                       */
/* ------------------------------------------------------------------ */

typedef struct {
	NaEngine *engine;
	/* Private value snapshot, mirroring Go's `cfg := e.cfg` copy. */
	NaConfig cfg;
	int mask;
	int dir;
	int repair;
} ProbeArg;

static void probe_task_run(NaEngine *e, const NaConfig *cfg, int mask,
			   atomic_int *cancel, Outcome *out)
{
	int d;

	(void)e;
	memset(out, 0, sizeof(*out));
	for (d = 0; d < 2; d++) {
		const NaSource **ptrs;
		int count;
		double keep_bps;
		double probe_bps;
		NaProbeOpts opts;
		NaProbeResult *results;
		int result_n = 0;
		NaSource *usable;
		int usable_n;
		NaCtl ctl;

		if (!(mask & (1 << d)))
			continue;
		count = config_enabled_sources(cfg, kDirName[d], NULL, 0);
		if (count == 0)
			continue;
		ptrs = xcalloc((size_t)count, sizeof(*ptrs));
		count = config_enabled_sources(cfg, kDirName[d], ptrs, count);
		if (count == 0) {
			free(ptrs);
			continue;
		}
		keep_bps = config_keep_mbps(cfg, kDirName[d]) * 1e6;
		probe_bps = keep_bps * 2;
		if (probe_bps > 10e6)
			probe_bps = 10e6;
		opts.bytes_per_sec = probe_bps;
		opts.duration_ms = 2000;
		opts.stall_ms = 6000;
		opts.concurrency = 4;
		memset(&ctl, 0, sizeof(ctl));
		ctl.cancel = cancel;

		results = probe_all(kDirName[d], ptrs, count, &opts, &ctl,
				    &result_n);
		usable_n = probe_usable(results, result_n,
					cfg->probe_min_mbps * 1e6, &usable);
		out->items[d] = usable;
		out->n[d] = usable_n;
		probe_results_free(results, result_n);
		free(ptrs);
	}
}

static void *probe_thread_main(void *arg)
{
	ProbeArg *pa = arg;
	NaEngine *e = pa->engine;
	Outcome out;

	if (pa->repair) {
		probe_task_run(e, &pa->cfg, 1 << pa->dir,
			       &e->repair_cancel, &out);
		pthread_mutex_lock(&e->repair_mu);
		outcome_clear(&e->repair_out);
		e->repair_out = out;
		e->repair_done = 1;
		pthread_mutex_unlock(&e->repair_mu);
	} else {
		probe_task_run(e, &pa->cfg, pa->mask, &e->probe_cancel, &out);
		pthread_mutex_lock(&e->probe_mu);
		outcome_clear(&e->probe_out);
		e->probe_out = out;
		e->probe_done = 1;
		pthread_mutex_unlock(&e->probe_mu);
	}
	config_free(&pa->cfg);
	free(pa);
	return NULL;
}

static void start_probe(NaEngine *e)
{
	ProbeArg *pa = xmalloc(sizeof(*pa));
	int d;
	int mask = 0;

	for (d = 0; d < 2; d++) {
		if (config_direction_enabled(&e->cfg, kDirName[d]))
			mask |= 1 << d;
	}
	atomic_store(&e->probe_cancel, 0);
	pthread_mutex_lock(&e->probe_mu);
	outcome_clear(&e->probe_out);
	e->probe_done = 0;
	pthread_mutex_unlock(&e->probe_mu);
	pa->engine = e;
	pa->mask = mask;
	pa->dir = 0;
	pa->repair = 0;
	config_clone_into(&e->cfg, &pa->cfg);
	if (pthread_create(&e->probe_th, NULL, probe_thread_main, pa) != 0) {
		config_free(&pa->cfg);
		free(pa);
		enter_state(e, ST_BACKOFF, "全部测速源不可用，等待重试");
		return;
	}
	e->probe_running = 1;
	enter_state(e, ST_PROBING, "探测测速源…");
}

static void abort_probe(NaEngine *e)
{
	if (e->probe_running) {
		atomic_store(&e->probe_cancel, 1);
		pthread_join(e->probe_th, NULL);
		e->probe_running = 0;
	}
	pthread_mutex_lock(&e->probe_mu);
	outcome_clear(&e->probe_out);
	e->probe_done = 0;
	pthread_mutex_unlock(&e->probe_mu);
}

static void start_repair(NaEngine *e, int dir)
{
	if (!config_direction_enabled(&e->cfg, kDirName[dir]))
		return;
	ProbeArg *pa = xmalloc(sizeof(*pa));

	atomic_store(&e->repair_cancel, 0);
	pthread_mutex_lock(&e->repair_mu);
	outcome_clear(&e->repair_out);
	e->repair_done = 0;
	pthread_mutex_unlock(&e->repair_mu);
	e->repair_dir = dir;
	pa->engine = e;
	pa->mask = 1 << dir;
	pa->dir = dir;
	pa->repair = 1;
	/* Go's startRepair passes a value copy of the config, so a reload
	 * that lands mid-probe does not change this probe's sources. */
	config_clone_into(&e->cfg, &pa->cfg);
	if (pthread_create(&e->repair_th, NULL, probe_thread_main, pa) != 0) {
		config_free(&pa->cfg);
		free(pa);
		return;
	}
	e->repair_running = 1;
	log_info("方向 %s 开始重试探测", kDirName[dir]);
}

static void abort_repair(NaEngine *e)
{
	if (e->repair_running) {
		atomic_store(&e->repair_cancel, 1);
		pthread_join(e->repair_th, NULL);
		e->repair_running = 0;
	}
	pthread_mutex_lock(&e->repair_mu);
	outcome_clear(&e->repair_out);
	e->repair_done = 0;
	pthread_mutex_unlock(&e->repair_mu);
}

/* ------------------------------------------------------------------ */
/* stream control                                                      */
/* ------------------------------------------------------------------ */

static void stop_streams(NaEngine *e)
{
	int d;
	int64_t deadline;

	if (!e->active_running)
		return;
	atomic_store(&e->active_cancel, 1);
	/* Runners only watch their own cancel flag through ctl; without
	 * this they never stop, so every yield leaked a detached thread
	 * that kept streaming against the released config. */
	for (d = 0; d < 2; d++) {
		if (e->runners[d])
			atomic_store(&e->runners[d]->cancel, 1);
	}
	deadline = mono_ms() + 3000;
	for (d = 0; d < 2; d++) {
		if (!e->runners[d])
			continue;
		runner_join(e->runners[d], deadline);
		runner_free(e->runners[d]);
		e->runners[d] = NULL;
	}
	for (d = 0; d < 2; d++) {
		free(e->stream_status[d].name);
		free(e->stream_status[d].url);
		memset(&e->stream_status[d], 0, sizeof(e->stream_status[d]));
	}
	e->active_running = 0;
}

static void start_active(NaEngine *e, Outcome *out)
{
	int d;
	int started = 0;

	atomic_store(&e->active_cancel, 0);
	e->active_running = 1;
	e->attempts = 0;
	for (d = 0; d < 2; d++) {
		e->dir_attempts[d] = 0;
		e->dir_next_set[d] = 0;
		e->dir_next[d] = 0;
	}
	for (d = 0; d < 2; d++) {
		Runner *r;

		if (out->n[d] == 0 ||
		    !config_direction_enabled(&e->cfg, kDirName[d]))
			continue;
		r = runner_new(kDirName[d], out->items[d], out->n[d],
			       config_keep_mbps(&e->cfg, kDirName[d]) * 1e6 /
				       8.0);
		out->items[d] = NULL; /* ownership moved */
		out->n[d] = 0;
		e->runners[d] = r;
		runner_start(r);
		e->sessions++;
		started++;
	}
	outcome_clear(out);
	if (started == 0) {
		e->active_running = 0;
		enter_state(e, ST_BACKOFF, "没有可用方向的测速源");
		return;
	}
	for (d = 0; d < 2; d++) {
		if (!config_direction_enabled(&e->cfg, kDirName[d]))
			continue;
		if (config_enabled_sources(&e->cfg, kDirName[d], NULL, 0) ==
		    0)
			continue;
		if (e->runners[d])
			continue;
		e->dir_attempts[d] = 1;
		{
			int64_t delay = backoff_for(e, 1);
			char dur[32];

			e->dir_next[d] = mono_ms() + delay;
			e->dir_next_set[d] = 1;
			format_go_duration(delay, dur, sizeof(dur));
			log_warn("方向 %s 暂无可用源，%s 后开始重试（无次数上限）",
				 kDirName[d], dur);
		}
	}
	enter_state(e, ST_ACTIVE, "开始保持活跃");
}

static void do_yield(NaEngine *e, const char *reason)
{
	char stamp[20];

	e->yields++;
	wall_now_str(stamp);
	free(e->last_yield_time);
	free(e->last_yield_reason);
	e->last_yield_time = xstrdup(stamp);
	e->last_yield_reason = xstrdup(reason);
	e->last_yield_present = 1;
	{
		char msg[512];

		snprintf(msg, sizeof(msg), "已让行：%s", reason);
		enter_state(e, ST_COOLDOWN, msg);
	}
	log_info("让行：%s", reason);
}

static void collect_stream_stats(NaEngine *e)
{
	int d;

	for (d = 0; d < 2; d++) {
		Runner *r = e->runners[d];
		const char *name;
		const char *url;
		double bps;

		if (!r)
			continue;
		runner_progress(r, &name, &url, &bps);
		free(e->stream_status[d].name);
		free(e->stream_status[d].url);
		e->stream_status[d].name = xstrdup(name ? name : "");
		e->stream_status[d].url = xstrdup(url ? url : "");
		e->stream_status[d].achieved_bps = bps;
		e->stream_status[d].present = 1;
	}
}

static void handle_repair(NaEngine *e)
{
	int d;

	pthread_mutex_lock(&e->repair_mu);
	if (e->repair_running && e->repair_done) {
		Outcome out = e->repair_out;
		int dir = e->repair_dir;

		memset(&e->repair_out, 0, sizeof(e->repair_out));
		e->repair_done = 0;
		pthread_mutex_unlock(&e->repair_mu);
		pthread_join(e->repair_th, NULL);
		e->repair_running = 0;
		if (out.n[dir] > 0) {
			Runner *r = runner_new(kDirName[dir], out.items[dir],
					       out.n[dir],
					       config_keep_mbps(&e->cfg,
								kDirName[dir]) *
							       1e6 / 8.0);
			out.items[dir] = NULL;
			out.n[dir] = 0;
			e->runners[dir] = r;
			if (e->active_running)
				runner_start(r);
			e->dir_next_set[dir] = 0;
			e->dir_attempts[dir] = 0;
			e->sessions++;
			log_info("方向 %s 重试成功，恢复出流",
				 kDirName[dir]);
		} else {
			int64_t delay;
			char dur[32];

			e->dir_attempts[dir]++;
			delay = backoff_for(e, e->dir_attempts[dir]);
			e->dir_next[dir] = mono_ms() + delay;
			e->dir_next_set[dir] = 1;
			format_go_duration(delay, dur, sizeof(dur));
			log_warn("方向 %s 重试失败，%s 后再试（第 %d 次）",
				 kDirName[dir], dur, e->dir_attempts[dir]);
		}
		outcome_clear(&out);
	} else {
		pthread_mutex_unlock(&e->repair_mu);
	}
	if (e->repair_running || !e->active_running)
		return;
	for (d = 0; d < 2; d++) {
		if (!e->dir_next_set[d] || e->runners[d])
			continue;
		if (mono_ms() < e->dir_next[d])
			continue;
		start_repair(e, d);
		return;
	}
}

static char *retry_hint(NaEngine *e)
{
	StrBuf b;
	int d;

	sb_init(&b);
	for (d = 0; d < 2; d++) {
		int64_t wait;
		char dur[32];

		if (!e->dir_next_set[d] || e->runners[d])
			continue;
		wait = e->dir_next[d] - mono_ms();
		if (wait < 0)
			wait = 0;
		wait = ((wait + 500) / 1000) * 1000;
		format_go_duration(wait, dur, sizeof(dur));
		sb_addf(&b, "；%s 方向重试中(%s 后)", kDirName[d], dur);
	}
	return b.data ? b.data : xstrdup("");
}

/* ------------------------------------------------------------------ */
/* tick pieces                                                         */
/* ------------------------------------------------------------------ */

static void reload_config(NaEngine *e)
{
	int ok;
	int64_t mtime = config_mtime(e->cfg_path, &ok);
	NaConfig fresh;
	char err[128];

	if (!ok || mtime == e->cfg_mtime)
		return;
	e->cfg_mtime = mtime;

	memset(&fresh, 0, sizeof(fresh));
	if (config_load(e->cfg_path, &fresh, err, sizeof(err)) != 0) {
		log_warn("重载配置失败: %s，保留旧配置", err);
		config_free(&fresh);
		return;
	}
	/* Stop everything that reads the live config before swapping it.
	 * The repair probe owns a private snapshot (Go's value copy), so it
	 * is deliberately left running across a reload. */
	stop_streams(e);
	abort_probe(e);
	config_free(&e->cfg);
	e->cfg = fresh;
	e->flow_offloading = detect_flow_offloading();
	e->state = ST_WATCH;
	e->idle_streak = 0;
	set_message(e, "配置已重载");
	log_info("配置已重载 (enabled=%s idle=%.1fMbps keep↓%.1f keep↑%.1f)",
		 e->cfg.enabled ? "true" : "false", e->cfg.idle_mbps,
		 e->cfg.keep_down_mbps, e->cfg.keep_up_mbps);
}

static void sync_egress(NaEngine *e)
{
	char **devices;
	int n = 0;
	int i;
	StrBuf key;

	devices = netdev_resolve(e->cfg.egress, e->cfg.egress_n, &n);
	for (i = 0; i < e->egress_n; i++)
		free(e->egress[i]);
	free(e->egress);
	e->egress = devices;
	e->egress_n = n;

	sb_init(&key);
	sb_addc(&key, '[');
	for (i = 0; i < n; i++) {
		if (i)
			sb_addc(&key, ' ');
		sb_add(&key, devices[i]);
	}
	sb_addc(&key, ']');
	if (e->accounting_ok &&
	    (!e->egress_sync || strcmp(key.data, e->egress_sync))) {
		if (acc_sync_egress(devices, n) != 0) {
			log_warn("同步出口设备失败: nft add element 失败");
			sb_free(&key);
			return;
		}
	}
	free(e->egress_sync);
	e->egress_sync = key.data ? key.data : xstrdup("");
}

static void read_counters(NaEngine *e)
{
	NaCounters c;
	char err[256];
	uint64_t tx_delta = 0;
	uint64_t rx_delta = 0;

	if (!e->accounting_ok)
		return;
	if (acc_read(&c, err, sizeof(err)) != 0) {
		log_err("读取计数器失败: %s —— 停止流量并进入错误态", err);
		stop_streams(e);
		e->state = ST_ERROR;
		{
			char msg[320];

			snprintf(msg, sizeof(msg), "读取计数器失败: %s", err);
			set_message(e, msg);
		}
		e->accounting_ok = 0;
		e->err_retry = mono_ms() + 10000;
		e->err_retry_set = 1;
		return;
	}
	if (c.self_tx >= e->last_count.self_tx)
		tx_delta = c.self_tx - e->last_count.self_tx;
	if (c.self_rx >= e->last_count.self_rx)
		rx_delta = c.self_rx - e->last_count.self_rx;
	if (tx_delta > 0 || rx_delta > 0)
		tracker_add(&e->stats, tx_delta, rx_delta, time(NULL));
	e->last_count = c;
	window_push(&e->window, mono_ms(), c);
}

static void step_engine(NaEngine *e)
{
	int d;

	if (e->cfg.enabled && e->cfg.window_enabled &&
	    !in_window(e->cfg.window_start, e->cfg.window_end)) {
		switch (e->state) {
		case ST_WATCH:
		case ST_PROBING:
		case ST_ACTIVE:
		case ST_COOLDOWN:
		case ST_BACKOFF: {
			char text[32];
			char msg[128];

			stop_streams(e);
			abort_probe(e);
			config_window_text(&e->cfg, text, sizeof(text));
			snprintf(msg, sizeof(msg), "时间段外（%s），暂停",
				 text);
			enter_state(e, ST_PAUSED, msg);
			return;
		}
		default:
			break;
		}
	} else if (e->state == ST_PAUSED) {
		enter_state(e, ST_WATCH, "进入时间段，恢复监测");
	}

	switch (e->state) {
	case ST_DISABLED:
		if (e->cfg.enabled)
			enter_state(e, ST_WATCH, "已启用，等待空闲");
		else
			set_message(e, "未启用");
		break;

	case ST_PAUSED:
		if (!e->cfg.enabled) {
			enter_state(e, ST_DISABLED, "未启用");
		} else {
			char text[32];
			char msg[128];

			config_window_text(&e->cfg, text, sizeof(text));
			snprintf(msg, sizeof(msg), "时间段外（%s），暂停",
				 text);
			set_message(e, msg);
		}
		break;

	case ST_WATCH: {
		int dirs[2];
		int dir_n = 0;
		int missing = 0;

		if (!e->cfg.enabled) {
			enter_state(e, ST_DISABLED, "未启用");
			return;
		}
		if (e->egress_n == 0) {
			enter_state(e, ST_NOEGRESS,
				    "出口接口不存在，等待接口上线");
			return;
		}
		for (d = 0; d < 2; d++) {
			if (config_direction_enabled(&e->cfg, kDirName[d]))
				dirs[dir_n++] = d;
		}
		if (dir_n == 0) {
			set_message(e, "上行与下行开关均已关闭");
			return;
		}
		for (int i = 0; i < dir_n; i++) {
			d = dirs[i];
			if (config_enabled_sources(&e->cfg, kDirName[d],
						   NULL, 0) == 0)
				missing++;
		}
		if (missing == dir_n) {
			set_message(e, "没有可用的测速源");
			e->idle_streak = 0;
			return;
		}
		if (window_other_combined(&e->window) <
		    e->cfg.idle_mbps * 1e6)
			e->idle_streak++;
		else
			e->idle_streak = 0;
		{
			char msg[256];

			snprintf(msg, sizeof(msg),
				 "监测中（空闲连续 %d/%d，其他流量 %.2f Mbps）",
				 e->idle_streak, e->idle_confirm,
				 window_other_combined(&e->window) / 1e6);
			set_message(e, msg);
		}
		if (e->idle_streak >= e->idle_confirm)
			start_probe(e);
		break;
	}

	case ST_NOEGRESS:
		if (!e->cfg.enabled) {
			enter_state(e, ST_DISABLED, "未启用");
			return;
		}
		if (e->egress_n > 0)
			enter_state(e, ST_WATCH, "出口接口恢复");
		break;

	case ST_PROBING: {
		Outcome out;
		int usable = 0;
		int done = 0;

		if (!e->cfg.enabled) {
			abort_probe(e);
			enter_state(e, ST_DISABLED, "未启用");
			return;
		}
		if (window_other_combined(&e->window) >=
		    e->cfg.idle_mbps * 1e6) {
			abort_probe(e);
			do_yield(e, "探测期间出现其他流量");
			return;
		}
		pthread_mutex_lock(&e->probe_mu);
		if (e->probe_running && e->probe_done) {
			out = e->probe_out;
			memset(&e->probe_out, 0, sizeof(e->probe_out));
			e->probe_done = 0;
			done = 1;
		}
		pthread_mutex_unlock(&e->probe_mu);
		if (!done)
			break;
		pthread_join(e->probe_th, NULL);
		e->probe_running = 0;
		usable = out.n[0] + out.n[1];
		if (usable == 0) {
			outcome_clear(&out);
			enter_state(e, ST_BACKOFF,
				    "全部测速源不可用，等待重试");
			return;
		}
		start_active(e, &out);
		break;
	}

	case ST_ACTIVE: {
		char *h;
		char msg[1024];

		if (!e->cfg.enabled) {
			stop_streams(e);
			enter_state(e, ST_DISABLED, "未启用");
			return;
		}
		if (window_other_instant(&e->window) >=
		    e->cfg.idle_mbps * 1e6) {
			stop_streams(e);
			do_yield(e, "其他设备流量超过空闲下限");
			return;
		}
		for (d = 0; d < 2; d++) {
			Runner *r = e->runners[d];

			if (!r || !atomic_load(&r->dead))
				continue;
			runner_join(r, mono_ms());
			runner_free(r);
			e->runners[d] = NULL;
			free(e->stream_status[d].name);
			free(e->stream_status[d].url);
			memset(&e->stream_status[d], 0,
			       sizeof(e->stream_status[d]));
			e->dir_attempts[d]++;
			{
				int64_t delay =
					backoff_for(e, e->dir_attempts[d]);
				char dur[32];

				e->dir_next[d] = mono_ms() + delay;
				e->dir_next_set[d] = 1;
				format_go_duration(delay, dur,
						   sizeof(dur));
				log_warn("方向 %s 的源已耗尽，%s 后重试（第 %d 次）",
					 kDirName[d], dur,
					 e->dir_attempts[d]);
			}
		}
		if (!e->runners[0] && !e->runners[1]) {
			stop_streams(e);
			enter_state(e, ST_BACKOFF,
				    "两个方向的测速源均不可用，等待重试");
			return;
		}
		handle_repair(e);
		collect_stream_stats(e);
		h = retry_hint(e);
		snprintf(msg, sizeof(msg),
			 "保持中（其他流量 %.2f Mbps / 下限 %.1f）%s",
			 window_other_instant(&e->window) / 1e6,
			 e->cfg.idle_mbps, h);
		set_message(e, msg);
		free(h);
		break;
	}

	case ST_COOLDOWN:
		if (mono_ms() > e->state_until)
			enter_state(e, ST_WATCH, "冷却结束，继续监测");
		break;

	case ST_BACKOFF:
		if (mono_ms() > e->state_until) {
			enter_state(e, ST_WATCH, "退避结束，重新探测");
			e->idle_streak = e->idle_confirm;
		}
		break;

	case ST_ERROR:
		if (!e->accounting_ok) {
			int retry = !e->err_retry_set ||
				    mono_ms() > e->err_retry;

			if (!retry)
				break;
			{
				char err[256];

				if (acc_ensure(err, sizeof(err)) != 0) {
					char msg[320];

					snprintf(msg, sizeof(msg),
						 "初始化 nft 计数表失败: %s",
						 err);
					set_message(e, msg);
					e->err_retry =
						mono_ms() + 10000;
					e->err_retry_set = 1;
					break;
				}
			}
			e->accounting_ok = 1;
			memset(&e->last_count, 0, sizeof(e->last_count));
			window_init(&e->window);
			enter_state(e, ST_WATCH, "计数表恢复");
		}
		break;

	default:
		break;
	}
}

/* ------------------------------------------------------------------ */
/* status write                                                        */
/* ------------------------------------------------------------------ */

static void write_status(NaEngine *e)
{
	NaSnapshot snap;
	double st, sr, ot, orr;
	NaStatsBucket day, week, month, total;
	int i;
	char err[256];

	snapshot_init(&snap);
	snap.version = xstrdup(NA_VERSION);
	snap.state = xstrdup(kStateName[e->state]);
	snap.message = xstrdup(e->message ? e->message : "");
	snap.enabled = e->cfg.enabled;
	snap.egress = xcalloc((size_t)(e->egress_n ? e->egress_n : 1),
			      sizeof(char *));
	for (i = 0; i < e->egress_n; i++)
		snap.egress[i] = xstrdup(e->egress[i]);
	snap.egress_n = e->egress_n;

	window_rates(&e->window, &st, &sr, &ot, &orr);
	snap.self_tx = st;
	snap.self_rx = sr;
	snap.other_tx = ot;
	snap.other_rx = orr;
	snap.other_combined_bps = ot + orr;
	snap.idle_threshold_bps = e->cfg.idle_mbps * 1e6;
	snap.keep_down_bps = e->cfg.keep_down_mbps * 1e6;
	snap.keep_up_bps = e->cfg.keep_up_mbps * 1e6;

	for (i = 0; i < 2; i++) {
		if (e->stream_status[i].present) {
			snap.streams[i].present = 1;
			snap.streams[i].name =
				xstrdup(e->stream_status[i].name);
			snap.streams[i].url =
				xstrdup(e->stream_status[i].url);
			snap.streams[i].achieved_bps =
				e->stream_status[i].achieved_bps;
		}
	}
	snap.sources_ok[0] = config_enabled_sources(&e->cfg, "down", NULL, 0);
	snap.sources_ok[1] = config_enabled_sources(&e->cfg, "up", NULL, 0);

	tracker_snapshot(&e->stats, time(NULL), &day, &week, &month, &total);
	snap.tot_tx_bytes = total.tx;
	snap.tot_rx_bytes = total.rx;
	snap.tot_sessions = e->sessions;
	snap.tot_yields = e->yields;

	snap.window_enabled = e->cfg.window_enabled;
	snap.window_start = e->cfg.window_start;
	snap.window_end = e->cfg.window_end;
	snap.window_in = !e->cfg.window_enabled ||
			 in_window(e->cfg.window_start, e->cfg.window_end);

	snap.stats_present = 1;
	snap.day.key = day.key;
	snap.day.tx_bytes = day.tx;
	snap.day.rx_bytes = day.rx;
	snap.week.key = week.key;
	snap.week.tx_bytes = week.tx;
	snap.week.rx_bytes = week.rx;
	snap.month.key = month.key;
	snap.month.tx_bytes = month.tx;
	snap.month.rx_bytes = month.rx;
	snap.total.key = total.key;
	snap.total.tx_bytes = total.tx;
	snap.total.rx_bytes = total.rx;

	if (e->last_yield_present) {
		snap.last_yield_present = 1;
		snap.last_yield_time = xstrdup(e->last_yield_time);
		snap.last_yield_reason = xstrdup(e->last_yield_reason);
	}
	snap.accounting_ok = e->accounting_ok;
	snap.flow_offloading = e->flow_offloading;

	if (status_write(e->status_path, &snap, err, sizeof(err)) != 0)
		log_warn("写状态文件失败: %s", err);
	snapshot_free(&snap);
}

/* ------------------------------------------------------------------ */
/* engine lifecycle                                                    */
/* ------------------------------------------------------------------ */

NaEngine *engine_new(const char *cfg_path, const char *status_path,
		     const char *stats_path)
{
	NaEngine *e = xcalloc(1, sizeof(*e));
	pthread_mutexattr_t attr;

	e->cfg_path = xstrdup(cfg_path);
	e->status_path = xstrdup(status_path);
	config_default(&e->cfg);
	window_init(&e->window);
	tracker_load(&e->stats, stats_path);
	e->state = ST_DISABLED;
	e->message = xstrdup("");
	e->poll_ms = 2000;
	e->idle_confirm = 3;
	e->cooldown_ms = 5000;
	e->base_backoff_ms = 2000;
	e->max_backoff_ms = 64000;
	atomic_init(&e->active_cancel, 0);
	atomic_init(&e->probe_cancel, 0);
	atomic_init(&e->repair_cancel, 0);
	pthread_mutex_init(&e->probe_mu, NULL);
	pthread_mutex_init(&e->repair_mu, NULL);
	(void)attr;
	return e;
}

static void engine_init(NaEngine *e)
{
	char err[256];
	int ok;

	if (config_load(e->cfg_path, &e->cfg, err, sizeof(err)) != 0)
		log_warn("读取配置失败: %s，使用默认值", err);
	e->cfg_mtime = config_mtime(e->cfg_path, &ok);
	e->cfg_mtime_ok = ok;
	if (e->cfg.backoff_base > 0)
		e->base_backoff_ms =
			(int64_t)(e->cfg.backoff_base * 1000.0);
	if (e->cfg.backoff_max > 0)
		e->max_backoff_ms = (int64_t)(e->cfg.backoff_max * 1000.0);
	e->flow_offloading = detect_flow_offloading();
	if (e->flow_offloading)
		log_warn("firewall flow_offloading 已开启：转发流量将绕过 netfilter，other 统计会偏低");
	if (acc_ensure(err, sizeof(err)) != 0) {
		char msg[320];

		e->state = ST_ERROR;
		snprintf(msg, sizeof(msg), "初始化 nft 计数表失败: %s", err);
		set_message(e, msg);
		log_err("%s", msg);
		return;
	}
	e->accounting_ok = 1;
}

static void engine_tick(NaEngine *e)
{
	reload_config(e);
	sync_egress(e);
	read_counters(e);
	step_engine(e);
	write_status(e);
	tracker_maybe_save(&e->stats, 30 * 60 * 1000);
}

static void engine_shutdown(NaEngine *e)
{
	stop_streams(e);
	abort_probe(e);
	abort_repair(e);
	if (tracker_save(&e->stats) != 0)
		log_warn("保存流量统计失败: %s", strerror(errno));
	(void)acc_destroy();
	log_info("netalive 已停止，计数表已清理");
}

int engine_run(NaEngine *e, atomic_int *stop)
{
	engine_init(e);
	engine_tick(e);

	while (stop && !atomic_load(stop)) {
		int64_t deadline = mono_ms() + e->poll_ms;

		while (mono_ms() < deadline) {
			int64_t remain = deadline - mono_ms();

			if (remain > 100)
				remain = 100;
			if (remain < 1)
				remain = 1;
			usleep((useconds_t)(remain * 1000));
			if (stop && atomic_load(stop))
				break;
		}
		if (stop && atomic_load(stop))
			break;
		engine_tick(e);
	}
	engine_shutdown(e);
	return 0;
}

void engine_free(NaEngine *e)
{
	int d;

	if (!e)
		return;
	if (e->probe_running)
		abort_probe(e);
	if (e->repair_running)
		abort_repair(e);
	for (d = 0; d < 2; d++) {
		if (e->runners[d]) {
			atomic_store(&e->runners[d]->cancel, 1);
			runner_join(e->runners[d], mono_ms() + 3000);
			runner_free(e->runners[d]);
			e->runners[d] = NULL;
		}
		free(e->stream_status[d].name);
		free(e->stream_status[d].url);
	}
	for (d = 0; d < e->egress_n; d++)
		free(e->egress[d]);
	free(e->egress);
	free(e->egress_sync);
	free(e->message);
	free(e->last_yield_time);
	free(e->last_yield_reason);
	config_free(&e->cfg);
	tracker_free(&e->stats);
	pthread_mutex_destroy(&e->probe_mu);
	pthread_mutex_destroy(&e->repair_mu);
	free(e->cfg_path);
	free(e->status_path);
	free(e);
}
