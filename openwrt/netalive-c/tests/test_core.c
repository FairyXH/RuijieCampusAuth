/* Host-side unit tests mirroring the Go package tests. */
#define _GNU_SOURCE
#include "netalive.h"

#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

#define CHECK(cond, ...)                                                  \
	do {                                                              \
		if (!(cond)) {                                            \
			failures++;                                       \
			fprintf(stderr, "FAIL %s:%d: ", __FILE__,          \
				__LINE__);                                \
			fprintf(stderr, __VA_ARGS__);                      \
			fputc('\n', stderr);                              \
		}                                                         \
	} while (0)

static const char kSample[] =
	"\n"
	"config netalive\n"
	"    option enabled '1'\n"
	"    option idle '2.5'\n"
	"    option keep_down '8'\n"
	"    option keep_up '3'\n"
	"    option enable_down '1'\n"
	"    option enable_up '0'\n"
	"    list egress 'wan'\n"
	"    list egress 'wwan'\n"
	"\n"
	"config downsource\n"
	"    option name '阿里云镜像'\n"
	"    option url 'https://mirrors.aliyun.com/ubuntu/ls-lR.gz'\n"
	"    option enabled '1'\n"
	"\n"
	"config downsource\n"
	"    option name '华为云镜像'\n"
	"    option url 'https://mirrors.huaweicloud.com/ubuntu/ls-lR.gz'\n"
	"    option enabled '0'\n"
	"\n"
	"config upsource 'sink'\n"
	"    option name '自建 sink'\n"
	"    option url 'https://vps.example/sink'\n"
	"    option method 'put'\n"
	"    option enabled 'yes'\n";

static void test_parse_global(void)
{
	NaConfig cfg;
	const NaSource *enabled[8];
	int n;

	memset(&cfg, 0, sizeof(cfg));
	config_parse(kSample, &cfg);
	CHECK(cfg.enabled == 1, "enabled");
	CHECK(cfg.idle_mbps == 2.5, "idle = %f", cfg.idle_mbps);
	CHECK(cfg.keep_down_mbps == 8 && cfg.keep_up_mbps == 3,
	      "keep = %f/%f", cfg.keep_down_mbps, cfg.keep_up_mbps);
	CHECK(cfg.enable_down == 1 && cfg.enable_up == 0,
	      "switches = %d/%d", cfg.enable_down, cfg.enable_up);
	CHECK(cfg.egress_n == 2 && !strcmp(cfg.egress[0], "wan") &&
		      !strcmp(cfg.egress[1], "wwan"),
	      "egress = %d", cfg.egress_n);

	n = config_enabled_sources(&cfg, "down", enabled, 8);
	CHECK(n == 1, "enabled down = %d", n);
	CHECK(cfg.down.n == 2, "down sources = %d", cfg.down.n);
	CHECK(!strcmp(cfg.down.items[0].name, "阿里云镜像"), "name = %s",
	      cfg.down.items[0].name);
	CHECK(cfg.down.items[0].section && !*cfg.down.items[0].section,
	      "anonymous section should have empty name");
	CHECK(cfg.up.n == 1, "up sources = %d", cfg.up.n);
	CHECK(!strcmp(cfg.up.items[0].section, "sink") &&
		      !strcmp(cfg.up.items[0].method, "PUT"),
	      "up source section=%s method=%s", cfg.up.items[0].section,
	      cfg.up.items[0].method);
	config_free(&cfg);
}

static void test_parse_inline_list(void)
{
	NaConfig cfg;

	memset(&cfg, 0, sizeof(cfg));
	config_parse("config netalive\n option egress 'wan usb0'\n", &cfg);
	CHECK(cfg.egress_n == 2 && !strcmp(cfg.egress[0], "wan") &&
		      !strcmp(cfg.egress[1], "usb0"),
	      "inline egress = %d", cfg.egress_n);
	config_free(&cfg);
}

static void test_defaults(void)
{
	NaConfig cfg;

	memset(&cfg, 0, sizeof(cfg));
	config_parse("", &cfg);
	CHECK(cfg.enabled == 0, "default enabled should be false");
	CHECK(cfg.idle_mbps == 1 && cfg.keep_down_mbps == 2 &&
		      cfg.keep_up_mbps == 1,
	      "defaults = %f/%f/%f", cfg.idle_mbps, cfg.keep_down_mbps,
	      cfg.keep_up_mbps);
	CHECK(cfg.egress_n == 1 && !strcmp(cfg.egress[0], "wan"),
	      "egress default = %d", cfg.egress_n);
	CHECK(cfg.window_enabled == 0 && cfg.window_start == 0 &&
		      cfg.window_end == 1440,
	      "window defaults");
	CHECK(cfg.probe_min_mbps == 0.5, "probe_min");
	CHECK(cfg.backoff_base == 2 && cfg.backoff_max == 64, "backoff");
	config_free(&cfg);
}

static void test_parse_window(void)
{
	NaConfig cfg;

	memset(&cfg, 0, sizeof(cfg));
	config_parse("config netalive\n"
		     " option window_enabled '1'\n"
		     " option window_start '1320'\n"
		     " option window_end '360'\n",
		     &cfg);
	CHECK(cfg.window_enabled && cfg.window_start == 1320 &&
		      cfg.window_end == 360,
	      "window = %d/%d", cfg.window_start, cfg.window_end);
	config_free(&cfg);

	memset(&cfg, 0, sizeof(cfg));
	config_parse("config netalive\n option window_start '-5'\n"
		     " option window_end '9999'\n",
		     &cfg);
	CHECK(cfg.window_start == 0 && cfg.window_end == 1440,
	      "clamped window = %d-%d", cfg.window_start, cfg.window_end);
	config_free(&cfg);
}

static void test_complement_window(void)
{
	struct {
		int ps, pe, ws, we, ok;
	} cases[] = {
		{ 0, 360, 360, 1440, 1 },
		{ 1320, 360, 360, 1320, 1 },
		{ 0, 0, 0, 1440, 1 },
		{ 1440, 1440, 0, 1440, 1 },
		{ 0, 1440, 0, 0, 0 },
	};
	size_t i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		int start;
		int end;
		int ok = config_complement_window(cases[i].ps, cases[i].pe,
						  &start, &end);

		CHECK(start == cases[i].ws && end == cases[i].we &&
			      ok == cases[i].ok,
		      "ComplementWindow(%d,%d) = %d,%d,%d", cases[i].ps,
		      cases[i].pe, start, end, ok);
	}
}

static void test_format_clock(void)
{
	struct {
		int in;
		const char *want;
	} cases[] = {
		{ 0, "00:00" },	  { 360, "06:00" }, { 1320, "22:00" },
		{ 1439, "23:59" }, { 1440, "24:00" }, { 9999, "24:00" },
	};
	size_t i;
	char out[16];

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		config_format_clock(cases[i].in, out, sizeof(out));
		CHECK(!strcmp(out, cases[i].want),
		      "FormatClock(%d) = %s, want %s", cases[i].in, out,
		      cases[i].want);
	}
}

static void test_window_rates(void)
{
	NaWindow w;
	double st, sr, ot, orr;

	window_init(&w);
	window_push(&w, 0, (NaCounters){ 0, 0, 0, 0 });
	window_push(&w, 2000,
		    (NaCounters){ 250000, 500000, 125000, 0 });
	window_rates(&w, &st, &sr, &ot, &orr);
	CHECK(st == 1000000 && ot == 2000000, "rates = %f/%f", st, ot);
	CHECK(sr == 500000 && orr == 0, "rx rates = %f/%f", sr, orr);
	CHECK(window_other_combined(&w) == 2000000, "combined = %f",
	      window_other_combined(&w));
}

static void test_window_instant(void)
{
	NaWindow w;

	window_init(&w);
	window_push(&w, 0, (NaCounters){ 0, 0, 0, 0 });
	window_push(&w, 2000, (NaCounters){ 0, 0, 0, 125000 });
	window_push(&w, 4000, (NaCounters){ 0, 0, 0, 375000 });
	CHECK(window_other_instant(&w) == 1000000, "instant = %f",
	      window_other_instant(&w));
}

static void test_window_reset(void)
{
	NaWindow w;

	window_init(&w);
	window_push(&w, 0, (NaCounters){ 1000000, 1000000, 1000000,
					 1000000 });
	window_push(&w, 2000, (NaCounters){ 1100000, 1100000, 1100000,
					    1100000 });
	window_push(&w, 4000, (NaCounters){ 0, 0, 0, 0 });
	CHECK(window_other_combined(&w) == 0, "after reset combined = %f",
	      window_other_combined(&w));
}

static void test_window_self_bytes(void)
{
	NaWindow w;

	window_init(&w);
	window_push(&w, 0, (NaCounters){ 100, 0, 100, 0 });
	window_push(&w, 2000, (NaCounters){ 300, 0, 500, 0 });
	CHECK(window_self_bytes(&w) == 600, "self bytes = %llu",
	      (unsigned long long)window_self_bytes(&w));
}

static void test_pacer_average_rate(void)
{
	NaPacer p;
	int64_t start;
	int64_t elapsed;
	const int chunks = 16;

	pacer_init(&p, 1024.0 * 1024.0);
	start = mono_ms();
	for (int i = 0; i < chunks; i++)
		CHECK(pacer_wait(&p, 32 * 1024, NULL) == 0, "wait");
	elapsed = mono_ms() - start;
	/* 16 * 32 KiB at 1 MiB/s = 500 ms. */
	CHECK(elapsed >= 480, "pacer too fast: %lld ms",
	      (long long)elapsed);
	CHECK(elapsed <= 800, "pacer too slow: %lld ms",
	      (long long)elapsed);
}

static atomic_int cancel_flag;

static void *cancel_thread(void *arg)
{
	(void)arg;
	usleep(60000);
	atomic_store(&cancel_flag, 1);
	return NULL;
}

static void test_pacer_honors_cancel(void)
{
	NaPacer p;
	NaCtl ctl;
	pthread_t th;
	int64_t start;
	int rc;

	pacer_init(&p, 64.0 * 1024.0);
	atomic_init(&cancel_flag, 0);
	ctl.cancel = &cancel_flag;
	ctl.deadline_ms = 0;
	ctl.sample_ms = 0;
	CHECK(pacer_wait(&p, 32 * 1024, &ctl) == 0, "first wait");
	(void)pacer_wait(&p, 512, &ctl);
	pthread_create(&th, NULL, cancel_thread, NULL);
	start = mono_ms();
	rc = pacer_wait(&p, 32 * 1024, &ctl);
	pthread_join(th, NULL);
	CHECK(rc != 0, "expected cancellation");
	CHECK(mono_ms() - start < 1000, "cancellation took too long");
}

static void test_pacer_oversized_chunk(void)
{
	NaPacer p;
	int64_t start;
	int rc;

	pacer_init(&p, 64.0 * 1024.0); /* one 32 KiB chunk ~ 0.5 s */
	start = mono_ms();
	rc = pacer_wait(&p, 32 * 1024, NULL);
	CHECK(rc == 0, "oversized wait failed");
	CHECK(mono_ms() - start >= 400, "oversized wait returned too fast");
}

static void test_keep_rate_accuracy(void)
{
	/* 50 Mbps == 6.25 MB/s; 64 chunks of 32 KiB = 2 MiB = ~335 ms. */
	NaPacer p;
	int64_t start;
	int64_t elapsed;

	pacer_init(&p, 50e6 / 8.0);
	start = mono_ms();
	for (int i = 0; i < 64; i++)
		CHECK(pacer_wait(&p, 32 * 1024, NULL) == 0, "wait");
	elapsed = mono_ms() - start;
	CHECK(elapsed >= 300, "50Mbps pacer fast: %lld", (long long)elapsed);
	CHECK(elapsed <= 600, "50Mbps pacer slow: %lld", (long long)elapsed);
}

static void test_status_roundtrip(void)
{
	const char *path = "/tmp/netalive-status-test.json";
	NaSnapshot s;
	NaSnapshot t;
	char err[256];
	StrBuf b;
	JVal *doc;

	snapshot_init(&s);
	s.version = xstrdup(NA_VERSION);
	s.state = xstrdup("active");
	s.message = xstrdup("保持中（测试）");
	s.enabled = 1;
	s.egress = xcalloc(1, sizeof(char *));
	s.egress[0] = xstrdup("wan");
	s.egress_n = 1;
	s.self_tx = 1500000;
	s.self_rx = 500000;
	s.other_tx = 25000.5;
	s.other_rx = 0;
	s.other_combined_bps = 25000.5;
	s.idle_threshold_bps = 1000000;
	s.keep_down_bps = 2000000;
	s.keep_up_bps = 1000000;
	s.streams[0].present = 1;
	s.streams[0].name = xstrdup("镜像");
	s.streams[0].url = xstrdup("http://example/a?x=1&y=2");
	s.streams[0].achieved_bps = 1999999.5;
	s.sources_ok[0] = 2;
	s.sources_ok[1] = 1;
	s.tot_tx_bytes = 123456789;
	s.tot_rx_bytes = 987654321;
	s.tot_sessions = 7;
	s.tot_yields = 3;
	s.window_enabled = 1;
	s.window_start = 360;
	s.window_end = 1320;
	s.window_in = 1;
	s.stats_present = 1;
	s.day.tx_bytes = 111;
	s.day.rx_bytes = 222;
	s.week.key = xstrdup("2026-12-01");
	s.week.tx_bytes = 333;
	s.week.rx_bytes = 444;
	s.month.key = xstrdup("2026-12");
	s.month.tx_bytes = 555;
	s.month.rx_bytes = 666;
	s.total.tx_bytes = 777;
	s.total.rx_bytes = 888;
	s.last_yield_present = 1;
	s.last_yield_time = xstrdup("2026-12-06 10:00:00");
	s.last_yield_reason = xstrdup("其他设备流量超过空闲下限");
	s.accounting_ok = 1;
	s.flow_offloading = 0;

	CHECK(status_write(path, &s, err, sizeof(err)) == 0, "write: %s", err);
	snapshot_init(&t);
	CHECK(status_read(path, &t, err, sizeof(err)) == 0, "read: %s", err);
	CHECK(t.enabled == 1 && t.egress_n == 1 &&
		      !strcmp(t.egress[0], "wan"),
	      "egress roundtrip");
	CHECK(!strcmp(t.state, "active") && !strcmp(t.message, "保持中（测试）"),
	      "state/message roundtrip");
	CHECK(t.self_tx == 1500000 && t.other_tx == 25000.5,
	      "rates roundtrip = %f/%f", t.self_tx, t.other_tx);
	CHECK(t.streams[0].present &&
		      !strcmp(t.streams[0].name, "镜像") &&
		      t.streams[0].achieved_bps == 1999999.5,
	      "streams roundtrip");
	CHECK(t.tot_tx_bytes == 123456789 && t.tot_sessions == 7,
	      "totals roundtrip");
	CHECK(t.window_enabled && t.window_start == 360 &&
		      t.window_end == 1320 && t.window_in == 1,
	      "window roundtrip");
	CHECK(t.stats_present && t.day.tx_bytes == 111 &&
		      !strcmp(t.week.key, "2026-12-01") &&
		      t.total.rx_bytes == 888,
	      "stats roundtrip");
	CHECK(t.last_yield_present &&
		      !strcmp(t.last_yield_reason,
			      "其他设备流量超过空闲下限"),
	      "last_yield roundtrip");

	sb_init(&b);
	status_json(&b, &t, 1);
	doc = json_parse(b.data ? b.data : "");
	CHECK(doc != NULL, "pretty JSON is not parseable");
	json_free(doc);
	sb_free(&b);

	snapshot_free(&t);
	snapshot_free(&s);
	unlink(path);
}

static void test_config_clone_deep(void)
{
	NaConfig cfg;
	NaConfig clone;

	memset(&cfg, 0, sizeof(cfg));
	config_parse(kSample, &cfg);
	memset(&clone, 0, sizeof(clone));
	config_clone_into(&cfg, &clone);
	CHECK(clone.down.n == 2 && clone.egress_n == 2, "clone sizes");
	free(clone.egress[0]);
	clone.egress[0] = xstrdup("changed");
	free(clone.down.items[0].name);
	clone.down.items[0].name = xstrdup("changed");
	config_free(&cfg);
	CHECK(!strcmp(clone.egress[0], "changed") &&
		      !strcmp(clone.down.items[0].name, "changed"),
	      "clone independence");
	config_free(&clone);
}

static void test_hosts_lookup(void)
{
	const char *path = "/tmp/netalive-hosts-test";
	FILE *f;
	char *got;

	f = fopen(path, "w");
	CHECK(f != NULL, "hosts temp file");
	if (!f)
		return;
	fputs("# comment\n"
	      "127.0.0.1 localhost\n"
	      "192.0.2.9 Test.Example alias\n"
	      "2001:db8::1 v6only\n"
	      "2001:db8::2 dual\n"
	      "192.0.2.7 dual\n"
	      "not-an-ip ignored\n",
	      f);
	fclose(f);

	got = hosts_lookup_file(path, "localhost");
	CHECK(got && !strcmp(got, "127.0.0.1"), "localhost = %s",
	      got ? got : "(null)");
	free(got);
	got = hosts_lookup_file(path, "test.example");
	CHECK(got && !strcmp(got, "192.0.2.9"), "case-insensitive = %s",
	      got ? got : "(null)");
	free(got);
	got = hosts_lookup_file(path, "alias");
	CHECK(got && !strcmp(got, "192.0.2.9"), "alias = %s",
	      got ? got : "(null)");
	free(got);
	got = hosts_lookup_file(path, "v6only");
	CHECK(got && !strcmp(got, "2001:db8::1"), "v6only = %s",
	      got ? got : "(null)");
	free(got);
	got = hosts_lookup_file(path, "dual");
	CHECK(got && !strcmp(got, "192.0.2.7"),
	      "IPv4 preferred over earlier IPv6 = %s", got ? got : "(null)");
	free(got);
	got = hosts_lookup_file(path, "missing.invalid");
	CHECK(got == NULL, "missing host should be NULL");
	free(got);
	unlink(path);
}

int main(void)
{
	test_parse_global();
	test_parse_inline_list();
	test_defaults();
	test_parse_window();
	test_config_clone_deep();
	test_hosts_lookup();
	test_complement_window();
	test_format_clock();
	test_window_rates();
	test_window_instant();
	test_window_reset();
	test_window_self_bytes();
	test_status_roundtrip();
	test_pacer_average_rate();
	test_pacer_honors_cancel();
	test_pacer_oversized_chunk();
	test_keep_rate_accuracy();

	if (failures) {
		fprintf(stderr, "%d test(s) failed\n", failures);
		return 1;
	}
	printf("all netalive-c host tests passed\n");
	return 0;
}
