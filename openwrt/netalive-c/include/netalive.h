/*
 * netalive-c: behavioural port of openwrt/netalive (Go) to C.
 *
 * Every externally visible behaviour mirrors the Go implementation:
 * UCI schema, nft accounting table, state machine timings, status JSON,
 * CLI commands and log/status text.
 */
#ifndef NETALIVE_H
#define NETALIVE_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdatomic.h>
#include <pthread.h>
#include <time.h>

#ifndef NA_VERSION
#define NA_VERSION "0.5.0-c3"
#endif
#ifndef NA_COMMIT
#define NA_COMMIT "c3"
#endif

/* 0x4e41 == "NA": every keep-alive packet carries this socket mark. */
#define NA_MARK 0x4e41

#define NA_CONFIG_PATH "/etc/config/netalive"
#define NA_STATUS_PATH "/var/run/netalive/status.json"
#define NA_STATS_PATH "/etc/netalive/stats.json"

/* ------------------------------------------------------------------ */
/* util                                                                */
/* ------------------------------------------------------------------ */

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} StrBuf;

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xasprintf(const char *fmt, ...);

void sb_init(StrBuf *b);
void sb_free(StrBuf *b);
void sb_add(StrBuf *b, const char *s);
void sb_addn(StrBuf *b, const char *s, size_t n);
void sb_addc(StrBuf *b, char c);
void sb_addf(StrBuf *b, const char *fmt, ...);

char *str_trim_dup(const char *s);
int str_eq_ci(const char *a, const char *b);
int parse_bool(const char *v);
double parse_float(const char *v, double fallback);
int parse_int(const char *v, int fallback);

/*
 * Run argv to completion. When input is non-NULL it is fed to stdin.
 * out receives captured output; combined selects stderr merging.
 * Returns 0 when the process was started, -1 otherwise. *exit_code is
 * the child's exit status (or -1 when it did not run).
 */
int run_cmd(char *const argv[], const char *input, size_t input_len,
	    StrBuf *out, int combined, int *exit_code);

int64_t mono_ms(void);
/* localtime_r with a /etc/TZ fallback for images without zoneinfo. */
int wall_localtime(time_t seconds, struct tm *out);
void wall_now_str(char out[20]);
void wall_now_tm(struct tm *out);

/* time.Duration.String() formatting ("2s", "1m4s"). */
void format_go_duration(int64_t ms, char *out, size_t out_size);

/* Go fmt's rune-aware %-*s padding, used by the CLI tables. */
void print_padded(FILE *f, const char *s, int width);

void log_info(const char *fmt, ...);
void log_warn(const char *fmt, ...);
void log_err(const char *fmt, ...);

/* ------------------------------------------------------------------ */
/* minimal JSON reader/writer                                          */
/* ------------------------------------------------------------------ */

typedef enum {
	J_NULL,
	J_BOOL,
	J_NUM,
	J_STR,
	J_ARR,
	J_OBJ
} JType;

typedef struct JVal JVal;

struct JVal {
	JType type;
	int bval;
	double num;
	char *str;
	JVal **items;	/* array elements / object values */
	char **keys;	/* object keys */
	int n;
	int cap;
};

JVal *json_parse(const char *text);
void json_free(JVal *v);
JVal *json_get(const JVal *obj, const char *key);
JVal *json_at(const JVal *arr, int index);
int json_has(const JVal *obj, const char *key);
const char *json_str(const JVal *obj, const char *key, const char *fallback);
double json_num(const JVal *obj, const char *key, double fallback);
int json_bool(const JVal *obj, const char *key, int fallback);
int json_int(const JVal *obj, const char *key, int fallback);
uint64_t json_u64(const JVal *obj, const char *key, uint64_t fallback);

void json_escape_to(StrBuf *b, const char *s);
void json_add_double(StrBuf *b, double v);
/* Re-indent compact JSON exactly like encoding/json MarshalIndent. */
void json_pretty_to(StrBuf *out, const char *compact);

/* ------------------------------------------------------------------ */
/* config                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
	char *section;
	char *name;
	char *url;
	char *method;
	int enabled;
} NaSource;

typedef struct {
	NaSource *items;
	int n;
	int cap;
} SourceVec;

typedef struct {
	int enabled;
	double idle_mbps;
	double keep_down_mbps;
	double keep_up_mbps;
	int enable_down;
	int enable_up;
	int window_enabled;
	int window_start;
	int window_end;
	double backoff_base;
	double backoff_max;
	double probe_min_mbps;
	char **egress;
	int egress_n;
	SourceVec down;
	SourceVec up;
} NaConfig;

void config_default(NaConfig *cfg);
void config_free(NaConfig *cfg);
/* Deep copy, matching the Go probe goroutine's config value snapshot. */
void config_clone_into(const NaConfig *src, NaConfig *dst);
int config_parse(const char *data, NaConfig *cfg);
int config_load(const char *path, NaConfig *cfg, char *err, size_t err_size);
int64_t config_mtime(const char *path, int *ok);
int config_enabled_sources(const NaConfig *cfg, const char *direction,
			   const NaSource **out, int cap);
int config_direction_enabled(const NaConfig *cfg, const char *direction);
double config_keep_mbps(const NaConfig *cfg, const char *direction);
int config_clamp_minutes(int v);
void config_format_clock(int minutes, char *out, size_t out_size);
void config_window_text(const NaConfig *cfg, char *out, size_t out_size);
int config_complement_window(int pause_start, int pause_end,
			     int *start, int *end);

/* ------------------------------------------------------------------ */
/* accounting (nft) + window                                           */
/* ------------------------------------------------------------------ */

typedef struct {
	uint64_t self_tx;
	uint64_t other_tx;
	uint64_t self_rx;
	uint64_t other_rx;
} NaCounters;

int acc_ensure(char *err, size_t err_size);
int acc_destroy(void);
int acc_has_table(void);
int acc_sync_egress(char *const *devices, int n);
int acc_read(NaCounters *out, char *err, size_t err_size);

typedef struct {
	int64_t at_ms;
	NaCounters counters;
} NaSample;

typedef struct {
	NaSample samples[4];
	int n;
	NaCounters last;
} NaWindow;

void window_init(NaWindow *w);
void window_push(NaWindow *w, int64_t at_ms, NaCounters counters);
void window_rates(const NaWindow *w, double *self_tx, double *self_rx,
		  double *other_tx, double *other_rx);
double window_other_combined(const NaWindow *w);
double window_other_instant(const NaWindow *w);
uint64_t window_self_bytes(const NaWindow *w);

/* ------------------------------------------------------------------ */
/* netdev                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;
	char *device;
	char *proto;
	int up;
	int present;
} NaIface;

char **netdev_resolve(char *const *entries, int n, int *out_n);
NaIface *netdev_candidates(int *out_n);
void netdev_free_names(char **names, int n);
void netdev_free_ifaces(NaIface *items, int n);

/* ------------------------------------------------------------------ */
/* status file                                                         */
/* ------------------------------------------------------------------ */

typedef struct {
	char *key;
	uint64_t tx_bytes;
	uint64_t rx_bytes;
} NaBucket;

typedef struct {
	char *name;
	char *url;
	double achieved_bps;
	int present;
} NaStreamStatus;

typedef struct {
	char *time;
	char *version;
	char *state;
	char *message;
	int enabled;
	char **egress;
	int egress_n;
	double self_tx;
	double self_rx;
	double other_tx;
	double other_rx;
	double other_combined_bps;
	double idle_threshold_bps;
	double keep_down_bps;
	double keep_up_bps;
	NaStreamStatus streams[2];	/* 0 = down, 1 = up */
	int sources_ok[2];
	uint64_t tot_tx_bytes;
	uint64_t tot_rx_bytes;
	uint64_t tot_sessions;
	uint64_t tot_yields;
	int window_enabled;
	int window_start;
	int window_end;
	int window_in;
	int stats_present;
	NaBucket day;
	NaBucket week;
	NaBucket month;
	NaBucket total;
	int last_yield_present;
	char *last_yield_time;
	char *last_yield_reason;
	int accounting_ok;
	int flow_offloading;
} NaSnapshot;

void snapshot_init(NaSnapshot *s);
void snapshot_free(NaSnapshot *s);
int status_write(const char *path, NaSnapshot *s, char *err, size_t err_size);
int status_read(const char *path, NaSnapshot *s, char *err, size_t err_size);
void status_json(StrBuf *b, const NaSnapshot *s, int pretty);

/* ------------------------------------------------------------------ */
/* persistent self-traffic statistics                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	char *key;
	uint64_t tx;
	uint64_t rx;
} NaStatsBucket;

typedef struct {
	pthread_mutex_t mu;
	char *path;
	NaStatsBucket day;
	NaStatsBucket week;
	NaStatsBucket month;
	NaStatsBucket total;
	char *saved_at;
	int dirty;
	int64_t last_save_mono;
} NaTracker;

void tracker_load(NaTracker *t, const char *path);
void tracker_free(NaTracker *t);
void tracker_add(NaTracker *t, uint64_t tx, uint64_t rx, time_t now);
int tracker_save(NaTracker *t);
void tracker_maybe_save(NaTracker *t, int64_t min_interval_ms);
void tracker_snapshot(NaTracker *t, time_t now, NaStatsBucket *day,
		      NaStatsBucket *week, NaStatsBucket *month,
		      NaStatsBucket *total);

/* ------------------------------------------------------------------ */
/* streamer (libcurl)                                                  */
/* ------------------------------------------------------------------ */

typedef struct {
	atomic_int *cancel;
	int64_t deadline_ms;	/* absolute monotonic deadline, 0 = none */
	int64_t sample_ms;	/* abort this long after the first byte */
} NaCtl;

typedef struct {
	const char *direction;	/* "down" or "up" */
	const char *name;
	const char *url;
	const char *method;	/* upload verb override, NULL/"" = POST */
	double bytes_per_sec;
	int stall_ms;
	/* internal knobs (probe uses a smaller, non-refreshing block) */
	size_t block_size;
	int block_refresh_ms;
} NaStreamOpts;

enum {
	NA_STREAM_OK = 0,
	NA_STREAM_CANCELLED = 1,
	NA_STREAM_STALLED = 2,
	NA_STREAM_ERROR = 3
};

typedef struct {
	int status;
	uint64_t bytes;
	double elapsed_sec;
	char error[256];
} NaStreamResult;

typedef void (*NaReport)(void *ctx, uint64_t bytes, double elapsed,
			 double achieved_bps);

NaStreamResult stream_run(const NaStreamOpts *opts, NaCtl *ctl,
			  NaReport report, void *report_ctx);
int fetch_url(NaCtl *ctl, const char *url, int64_t max_bytes, StrBuf *out,
	      char *err, size_t err_size);
char *dns_resolve_public(const char *host, char *err, size_t err_size);
/* /etc/hosts-style lookup (files-first precedence as in Go's LookupHost).
 * Returns a malloc'd canonical IP, or NULL when the host is absent. */
char *hosts_lookup_file(const char *path, const char *host);
char *url_rewrite(const char *node_url, const char *host, const char *ip,
		  char *err, size_t err_size);

/* pacer (token bucket, no persistent burst) */
typedef struct {
	double rate;
	double tokens;
	int64_t last_ms;
} NaPacer;

void pacer_init(NaPacer *p, double bytes_per_second);
int pacer_wait(NaPacer *p, int n, NaCtl *ctl);

/* ------------------------------------------------------------------ */
/* probe                                                               */
/* ------------------------------------------------------------------ */

typedef struct {
	char *direction;
	char *name;
	char *url;
	char *method;
	int ok;
	double achieved_bps;
	uint64_t bytes;
	char error[256];
} NaProbeResult;

typedef struct {
	double bytes_per_sec;
	int duration_ms;
	int stall_ms;
	int concurrency;
} NaProbeOpts;

NaProbeResult probe_one(const char *direction, const NaSource *src,
			const NaProbeOpts *opts, NaCtl *ctl);
NaProbeResult *probe_all(const char *direction,
			 const NaSource *const *sources, int n,
			 const NaProbeOpts *opts, NaCtl *ctl, int *out_n);
int probe_usable(NaProbeResult *results, int n, double min_bps,
		 NaSource **out);
void probe_results_free(NaProbeResult *results, int n);
void sources_free(NaSource *items, int n);

/* ------------------------------------------------------------------ */
/* speedtest.cn node pool                                              */
/* ------------------------------------------------------------------ */

typedef struct {
	char *name;
	char *url;
	double achieved_bps;
	char *operator_name;
	char *province;
} NaImported;

typedef struct {
	char **csv_urls;
	int csv_n;
	const char *direction;
	int probe_limit;
	int keep;
	int seconds;
	int concurrency;
	double rate_bps;
} NaImportOpts;

int nodes_import(const NaConfig *cfg, const NaImportOpts *opts, NaCtl *ctl,
		 NaImported **out, int *out_n, char *err, size_t err_size);
int nodes_write_uci(const char *direction, const NaImported *items, int n,
		    const NaConfig *cfg, char *err, size_t err_size);
void imported_free(NaImported *items, int n);

/* ------------------------------------------------------------------ */
/* engine                                                              */
/* ------------------------------------------------------------------ */

typedef struct NaEngine NaEngine;

NaEngine *engine_new(const char *cfg_path, const char *status_path,
		     const char *stats_path);
int engine_run(NaEngine *e, atomic_int *stop);
void engine_free(NaEngine *e);

#endif /* NETALIVE_H */
