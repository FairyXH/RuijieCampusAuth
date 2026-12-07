#define _GNU_SOURCE
#include "netalive.h"

#include <ctype.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const char kUsage[] =
	"netalive —— 校园网活跃保持守护\n"
	"\n"
	"用法:\n"
	"  netalive daemon                     常驻守护（procd 拉起）\n"
	"  netalive status [--json]            查看运行状态\n"
	"  netalive monitor                    实时观察四路计数速率（Ctrl-C 退出）\n"
	"  netalive probe [选项]               现场探测测速源\n"
	"  netalive nodes [选项]               从 speedtest.cn 节点池导入测速源\n"
	"  netalive window [选项]              设置时间段（--from-auth 取认证器暂停的互补）\n"
	"  netalive interfaces [--json]        列出可选出口接口\n"
	"  netalive version                    版本\n"
	"\n"
	"probe 选项:\n"
	"  --direction down|up                 只测一个方向（默认两个都测）\n"
	"  --url URL                           只测这个 URL（忽略列表）\n"
	"  --mbps MBPS                         探测限速（默认 2×保持值）\n"
	"  --seconds N                         每源采样秒数（默认 3）\n"
	"  --json                              JSON 输出\n"
	"\n"
	"nodes 选项:\n"
	"  --csv URL[,URL...]                  节点池列表（留空=内置 CN+电信+联通+移动 合并）\n"
	"  --direction down|up                 导入方向（默认 up）\n"
	"  --probe N                           探测候选上限（0=全部）\n"
	"  --keep N                            写入条数（默认 5）\n"
	"  --seconds N                         每节点采样秒数（默认 2）\n"
	"  --concurrency N                     并行探测数（默认 6）\n"
	"  --dry                               只探测不写入\n"
	"  --json                              JSON 输出\n";

static const char *const kDirs[2] = { "down", "up" };

/* ------------------------------------------------------------------ */
/* flags                                                               */
/* ------------------------------------------------------------------ */

static const char *flag_name(const char *arg)
{
	if (arg[0] != '-')
		return NULL;
	arg++;
	if (*arg == '-')
		arg++;
	return *arg ? arg : NULL;
}

/* Match key / key=value. Returns 1 and sets *out when matched. */
static int flag_take(int argc, char **argv, int *i, const char *name,
		     const char *key, const char **out)
{
	size_t kl = strlen(key);

	if (!strcmp(name, key)) {
		if (*i + 1 >= argc) {
			fprintf(stderr, "flag needs an argument: -%s\n",
				name);
			exit(2);
		}
		*out = argv[++*i];
		return 1;
	}
	if (!strncmp(name, key, kl) && name[kl] == '=') {
		*out = name + kl + 1;
		return 1;
	}
	return 0;
}

static void unknown_flag(const char *name)
{
	fprintf(stderr, "flag provided but not defined: -%s\n", name);
	fputs(kUsage, stderr);
	exit(2);
}

/* ------------------------------------------------------------------ */
/* shared formatting                                                   */
/* ------------------------------------------------------------------ */

static const char *state_label(const char *state)
{
	if (!state)
		return "";
	if (!strcmp(state, "disabled"))
		return "未启用";
	if (!strcmp(state, "watch"))
		return "监测中";
	if (!strcmp(state, "probing"))
		return "探测源";
	if (!strcmp(state, "active"))
		return "保持中";
	if (!strcmp(state, "cooldown"))
		return "冷却";
	if (!strcmp(state, "backoff"))
		return "退避";
	if (!strcmp(state, "noegress"))
		return "无出口";
	if (!strcmp(state, "error"))
		return "错误";
	if (!strcmp(state, "paused"))
		return "时间段外暂停";
	return state;
}

static const char *direction_label(const char *dir)
{
	return dir && !strcmp(dir, "up") ? "上行" : "下行";
}

static void human_bytes(uint64_t n, char *out, size_t out_size)
{
	if (n >= 1024ULL * 1024 * 1024)
		snprintf(out, out_size, "%.2f GiB",
			 (double)n / (1024.0 * 1024 * 1024));
	else if (n >= 1024 * 1024)
		snprintf(out, out_size, "%.1f MiB",
			 (double)n / (1024.0 * 1024));
	else if (n >= 1024)
		snprintf(out, out_size, "%.1f KiB", (double)n / 1024.0);
	else
		snprintf(out, out_size, "%llu B", (unsigned long long)n);
}

static char *truncate_url(const char *s, int n)
{
	size_t len = strlen(s);

	if ((int)len <= n)
		return xstrdup(s);
	{
		char *out = xmalloc((size_t)n + 4);

		memcpy(out, s, (size_t)n - 1);
		strcpy(out + n - 1, "…");
		return out;
	}
}

static void output_pretty(StrBuf *compact)
{
	StrBuf pretty;

	sb_init(&pretty);
	json_pretty_to(&pretty, compact->data ? compact->data : "");
	printf("%s\n", pretty.data ? pretty.data : "");
	sb_free(&pretty);
}

static void jf_str(StrBuf *b, int *first, const char *key, const char *val)
{
	if (!*first)
		sb_addc(b, ',');
	*first = 0;
	json_escape_to(b, key);
	sb_addc(b, ':');
	json_escape_to(b, val ? val : "");
}

static void jf_bool(StrBuf *b, int *first, const char *key, int val)
{
	if (!*first)
		sb_addc(b, ',');
	*first = 0;
	json_escape_to(b, key);
	sb_addc(b, ':');
	sb_add(b, val ? "true" : "false");
}

static void jf_num(StrBuf *b, int *first, const char *key, double val)
{
	if (!*first)
		sb_addc(b, ',');
	*first = 0;
	json_escape_to(b, key);
	sb_addc(b, ':');
	json_add_double(b, val);
}

static void jf_u64(StrBuf *b, int *first, const char *key, uint64_t val)
{
	if (!*first)
		sb_addc(b, ',');
	*first = 0;
	json_escape_to(b, key);
	sb_addc(b, ':');
	sb_addf(b, "%llu", (unsigned long long)val);
}

/* ------------------------------------------------------------------ */
/* daemon                                                              */
/* ------------------------------------------------------------------ */

static atomic_int g_stop;

static void handle_signal(int sig)
{
	(void)sig;
	atomic_store(&g_stop, 1);
}

static int run_daemon(void)
{
	struct sigaction sa;
	NaEngine *e;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atomic_init(&g_stop, 0);

	e = engine_new(NA_CONFIG_PATH, NA_STATUS_PATH, NA_STATS_PATH);
	engine_run(e, &g_stop);
	engine_free(e);
	return 0;
}

/* ------------------------------------------------------------------ */
/* status                                                              */
/* ------------------------------------------------------------------ */

static void print_status(const NaSnapshot *s)
{
	char joined[1024];
	int i;
	int pos = 0;
	char b1[32];
	char b2[32];

	joined[0] = '\0';
	for (i = 0; i < s->egress_n; i++) {
		int n = snprintf(joined + pos, sizeof(joined) - (size_t)pos,
				 "%s%s", i ? ", " : "", s->egress[i]);

		if (n < 0 || (size_t)n >= sizeof(joined) - (size_t)pos)
			break;
		pos += n;
	}

	printf("netalive %s  更新于 %s\n", s->version ? s->version : "",
	       s->time ? s->time : "");
	printf("状态:     %s\n", state_label(s->state));
	printf("消息:     %s\n", s->message ? s->message : "");
	printf("启用:     %s\n", s->enabled ? "true" : "false");
	printf("出口:     %s\n", joined);
	printf("其他流量: %.2f Mbps（空闲下限 %.1f Mbps）\n",
	       s->other_combined_bps / 1e6, s->idle_threshold_bps / 1e6);
	printf("保持上限: 下行 %.1f Mbps / 上行 %.1f Mbps\n",
	       s->keep_down_bps / 1e6, s->keep_up_bps / 1e6);
	printf("速率:     自身 ↑ %.2f / ↓ %.2f Mbps，其他 ↑ %.2f / ↓ %.2f Mbps\n",
	       s->self_tx / 1e6, s->self_rx / 1e6, s->other_tx / 1e6,
	       s->other_rx / 1e6);
	if (s->streams[0].present)
		printf("当前下行源: %s（%.2f Mbps）\n",
		       s->streams[0].name ? s->streams[0].name : "",
		       s->streams[0].achieved_bps / 1e6);
	if (s->streams[1].present)
		printf("当前上行源: %s（%.2f Mbps）\n",
		       s->streams[1].name ? s->streams[1].name : "",
		       s->streams[1].achieved_bps / 1e6);
	printf("累计:     发送 %.1f MiB / 接收 %.1f MiB，会话 %llu，让行 %llu\n",
	       (double)s->tot_tx_bytes / (1024.0 * 1024),
	       (double)s->tot_rx_bytes / (1024.0 * 1024),
	       (unsigned long long)s->tot_sessions,
	       (unsigned long long)s->tot_yields);
	if (s->stats_present) {
		char a[32];
		char b[32];

		human_bytes(s->day.tx_bytes, a, sizeof(a));
		human_bytes(s->day.rx_bytes, b, sizeof(b));
		printf("统计:     今日 ↑ %s / ↓ %s\n", a, b);
		human_bytes(s->week.tx_bytes, a, sizeof(a));
		human_bytes(s->week.rx_bytes, b, sizeof(b));
		printf("          本周 ↑ %s / ↓ %s（自 %s）\n", a, b,
		       s->week.key ? s->week.key : "");
		human_bytes(s->month.tx_bytes, a, sizeof(a));
		human_bytes(s->month.rx_bytes, b, sizeof(b));
		printf("          本月 ↑ %s / ↓ %s（%s）\n", a, b,
		       s->month.key ? s->month.key : "");
		human_bytes(s->total.tx_bytes, a, sizeof(a));
		human_bytes(s->total.rx_bytes, b, sizeof(b));
		printf("          总计 ↑ %s / ↓ %s\n", a, b);
	}
	if (s->window_enabled) {
		config_format_clock(s->window_start, b1, sizeof(b1));
		config_format_clock(s->window_end, b2, sizeof(b2));
		printf("时间段:   %s-%s（当前%s）\n", b1, b2,
		       s->window_in ? "在内" : "在外");
	}
	if (s->last_yield_present)
		printf("最近让行: %s（%s）\n",
		       s->last_yield_time ? s->last_yield_time : "",
		       s->last_yield_reason ? s->last_yield_reason : "");
	if (!s->accounting_ok)
		printf("警告:     计数表异常，未产生流量\n");
	if (s->flow_offloading)
		printf("警告:     firewall flow_offloading 开启，统计将失真\n");
}

static int run_status(int argc, char **argv)
{
	NaSnapshot snap;
	char err[256];
	int as_json = 0;
	int i;

	for (i = 0; i < argc; i++) {
		const char *nm = flag_name(argv[i]);

		if (!nm)
			continue;
		if (!strcmp(nm, "json"))
			as_json = 1;
		else if (!strcmp(nm, "h") || !strcmp(nm, "help")) {
			fputs(kUsage, stdout);
			return 0;
		} else
			unknown_flag(nm);
	}
	if (status_read(NA_STATUS_PATH, &snap, err, sizeof(err)) != 0) {
		fprintf(stderr, "读取状态失败: %s（守护未运行？）\n", err);
		return 1;
	}
	if (as_json) {
		StrBuf b;

		sb_init(&b);
		status_json(&b, &snap, 1);
		printf("%s\n", b.data ? b.data : "");
		sb_free(&b);
	} else {
		print_status(&snap);
	}
	snapshot_free(&snap);
	return 0;
}

/* ------------------------------------------------------------------ */
/* monitor                                                             */
/* ------------------------------------------------------------------ */

static int run_monitor(void)
{
	NaWindow window;
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = handle_signal;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	atomic_init(&g_stop, 0);

	if (!acc_has_table()) {
		fprintf(stderr, "计数表不存在；先启动 netalive daemon\n");
		return 1;
	}
	window_init(&window);
	printf("时间                自身↑Mbps  自身↓Mbps  其他↑Mbps  其他↓Mbps  合计其他\n");
	fflush(stdout);
	while (!atomic_load(&g_stop)) {
		NaCounters c;
		char err[256];
		double st, sr, ot, orr;
		char stamp[16];
		struct tm tm;

		if (acc_read(&c, err, sizeof(err)) != 0) {
			fprintf(stderr, "读取失败: %s\n", err);
		} else {
			window_push(&window, mono_ms(), c);
			window_rates(&window, &st, &sr, &ot, &orr);
			wall_now_tm(&tm);
			strftime(stamp, sizeof(stamp), "%H:%M:%S", &tm);
			printf("%s  %9.2f  %9.2f  %9.2f  %9.2f  %9.2f\n",
			       stamp, st / 1e6, sr / 1e6, ot / 1e6,
			       orr / 1e6, (ot + orr) / 1e6);
			fflush(stdout);
		}
		for (int waited = 0; waited < 2000; waited += 100) {
			if (atomic_load(&g_stop))
				break;
			usleep(100000);
		}
	}
	return 0;
}

/* ------------------------------------------------------------------ */
/* probe                                                               */
/* ------------------------------------------------------------------ */

static void probe_text(const NaProbeResult *r)
{
	char *url = truncate_url(r->url ? r->url : "", 48);

	printf("%s  ", direction_label(r->direction));
	print_padded(stdout, r->name ? r->name : "", 14);
	printf(" ");
	print_padded(stdout, url, 28);
	if (!r->ok)
		printf("  失败  %s\n", r->error);
	else
		printf("  %6.2f Mbps  %6.1f MiB\n",
		       r->achieved_bps / 1e6,
		       (double)r->bytes / (1024.0 * 1024));
	free(url);
}

static int run_probe(int argc, char **argv)
{
	const char *direction = NULL;
	const char *url = NULL;
	const char *val;
	double mbps = 0;
	int seconds = 3;
	int as_json = 0;
	int i;
	NaConfig cfg;
	char err[256];
	NaProbeResult *all = NULL;
	int all_n = 0;

	for (i = 0; i < argc; i++) {
		const char *nm = flag_name(argv[i]);

		if (!nm)
			continue;
		if (!strcmp(nm, "json")) {
			as_json = 1;
		} else if (flag_take(argc, argv, &i, nm, "direction", &val)) {
			direction = val;
		} else if (flag_take(argc, argv, &i, nm, "url", &val)) {
			url = val;
		} else if (flag_take(argc, argv, &i, nm, "mbps", &val)) {
			mbps = parse_float(val, 0);
		} else if (flag_take(argc, argv, &i, nm, "seconds", &val)) {
			seconds = parse_int(val, 3);
		} else if (!strcmp(nm, "h") || !strcmp(nm, "help")) {
			fputs(kUsage, stdout);
			return 0;
		} else {
			unknown_flag(nm);
		}
	}

	if (direction && strcmp(direction, "down") && strcmp(direction, "up")) {
		fprintf(stderr, "--direction 只支持 down 或 up\n");
		return 2;
	}

	memset(&cfg, 0, sizeof(cfg));
	if (config_load(NA_CONFIG_PATH, &cfg, err, sizeof(err)) != 0) {
		fprintf(stderr, "读取配置失败: %s\n", err);
		config_free(&cfg);
		return 1;
	}

	{
		int dirs[2];
		int dir_n = 0;
		int d;

		if (!strcmp(direction ? direction : "", "down") ||
		    !strcmp(direction ? direction : "", "up")) {
			dirs[0] = !strcmp(direction, "up") ? 1 : 0;
			dir_n = 1;
		} else {
			dirs[0] = 0;
			dirs[1] = 1;
			dir_n = 2;
		}
		for (d = 0; d < dir_n; d++) {
			int dir = dirs[d];
			const NaSource **ptrs = NULL;
			int count = 0;
			int total;
			NaSource custom;
			NaProbeOpts opts;
			NaProbeResult *res;
			int rn = 0;
			double limit;

			memset(&custom, 0, sizeof(custom));
			custom.name = "自定义";
			custom.url = (char *)(url ? url : "");
			custom.enabled = 1;
			if (url) {
				ptrs = xcalloc(1, sizeof(*ptrs));
				ptrs[0] = &custom;
				count = 1;
			} else {
				total = config_enabled_sources(&cfg,
							       kDirs[dir],
							       NULL, 0);
				if (total > 0) {
					ptrs = xcalloc((size_t)total,
						       sizeof(*ptrs));
					count = config_enabled_sources(
						&cfg, kDirs[dir], ptrs,
						total);
				}
			}
			if (count == 0) {
				free(ptrs);
				continue;
			}
			limit = mbps;
			if (limit <= 0)
				limit = config_keep_mbps(&cfg, kDirs[dir]) *
					2;
			if (limit <= 0)
				limit = 4;
			opts.bytes_per_sec = limit * 1e6 / 8.0;
			opts.duration_ms = seconds * 1000;
			opts.stall_ms = 6000;
			opts.concurrency = 0;
			res = probe_all(kDirs[dir], ptrs, count, &opts, NULL,
					&rn);
			if (rn > 0) {
				all = xrealloc(all, (size_t)(all_n + rn) *
							     sizeof(*all));
				memcpy(all + all_n, res,
				       (size_t)rn * sizeof(*all));
				all_n += rn;
			}
			free(res);
			free(ptrs);
		}
	}

	if (as_json) {
		StrBuf b;

		sb_init(&b);
		sb_add(&b, "[");
		for (i = 0; i < all_n; i++) {
			StrBuf one;
			int first = 1;
			NaProbeResult *r = &all[i];

			sb_init(&one);
			sb_add(&one, "{");
			jf_str(&one, &first, "direction", r->direction);
			jf_str(&one, &first, "name", r->name);
			jf_str(&one, &first, "url", r->url);
			if (r->method && *r->method)
				jf_str(&one, &first, "method", r->method);
			jf_bool(&one, &first, "ok", r->ok);
			jf_num(&one, &first, "achieved_bps",
			       r->achieved_bps);
			jf_u64(&one, &first, "bytes", r->bytes);
			if (!r->ok && r->error[0])
				jf_str(&one, &first, "error", r->error);
			sb_add(&one, "}");
			if (i)
				sb_addc(&b, ',');
			sb_add(&b, one.data ? one.data : "");
			sb_free(&one);
		}
		sb_add(&b, "]");
		output_pretty(&b);
		sb_free(&b);
	} else if (all_n == 0) {
		printf("没有可探测的测速源\n");
	} else {
		printf("方向  名称            目标                                   结果\n");
		for (i = 0; i < all_n; i++)
			probe_text(&all[i]);
	}

	for (i = 0; i < all_n; i++) {
		free(all[i].direction);
		free(all[i].name);
		free(all[i].url);
		free(all[i].method);
	}
	free(all);
	config_free(&cfg);
	return 0;
}

/* ------------------------------------------------------------------ */
/* nodes                                                               */
/* ------------------------------------------------------------------ */

static int run_nodes(int argc, char **argv)
{
	const char *csv = NULL;
	const char *direction = "up";
	const char *val;
	int probe_count = 0;
	int keep = 5;
	int seconds = 2;
	int concurrency = 6;
	int dry = 0;
	int as_json = 0;
	int i;
	char **lists = NULL;
	int list_n = 0;
	NaConfig cfg;
	NaImportOpts opts;
	NaImported *imported = NULL;
	int imported_n = 0;
	char err[256];

	for (i = 0; i < argc; i++) {
		const char *nm = flag_name(argv[i]);

		if (!nm)
			continue;
		if (!strcmp(nm, "dry")) {
			dry = 1;
		} else if (!strcmp(nm, "json")) {
			as_json = 1;
		} else if (flag_take(argc, argv, &i, nm, "csv", &val)) {
			csv = val;
		} else if (flag_take(argc, argv, &i, nm, "direction", &val)) {
			direction = val;
		} else if (flag_take(argc, argv, &i, nm, "probe", &val)) {
			probe_count = parse_int(val, 0);
		} else if (flag_take(argc, argv, &i, nm, "keep", &val)) {
			keep = parse_int(val, 5);
		} else if (flag_take(argc, argv, &i, nm, "seconds", &val)) {
			seconds = parse_int(val, 2);
		} else if (flag_take(argc, argv, &i, nm, "concurrency",
				     &val)) {
			concurrency = parse_int(val, 6);
		} else if (!strcmp(nm, "h") || !strcmp(nm, "help")) {
			fputs(kUsage, stdout);
			return 0;
		} else {
			unknown_flag(nm);
		}
	}
	if (strcmp(direction, "down") && strcmp(direction, "up")) {
		fprintf(stderr, "--direction 只支持 down 或 up\n");
		return 2;
	}
	if (csv && *csv) {
		const char *p = csv;

		while (*p) {
			const char *comma = strchr(p, ',');
			size_t len = comma ? (size_t)(comma - p) : strlen(p);
			char *item = strndup(p, len);
			char *trimmed = str_trim_dup(item);

			free(item);
			if (*trimmed) {
				lists = xrealloc(lists,
						 (size_t)(list_n + 1) *
							 sizeof(char *));
				lists[list_n++] = trimmed;
			} else {
				free(trimmed);
			}
			if (!comma)
				break;
			p = comma + 1;
		}
	}

	memset(&cfg, 0, sizeof(cfg));
	if (config_load(NA_CONFIG_PATH, &cfg, err, sizeof(err)) != 0) {
		fprintf(stderr, "读取配置失败: %s\n", err);
		config_free(&cfg);
		for (i = 0; i < list_n; i++)
			free(lists[i]);
		free(lists);
		return 1;
	}
	memset(&opts, 0, sizeof(opts));
	opts.csv_urls = lists;
	opts.csv_n = list_n;
	opts.direction = direction;
	opts.probe_limit = probe_count;
	opts.keep = keep;
	opts.seconds = seconds;
	opts.concurrency = concurrency;

	if (nodes_import(&cfg, &opts, NULL, &imported, &imported_n, err,
			 sizeof(err)) != 0) {
		fprintf(stderr, "导入失败: %s\n", err);
		config_free(&cfg);
		for (i = 0; i < list_n; i++)
			free(lists[i]);
		free(lists);
		return 1;
	}

	if (as_json) {
		StrBuf b;

		sb_init(&b);
		sb_add(&b, "[");
		for (i = 0; i < imported_n; i++) {
			StrBuf one;
			int first = 1;

			sb_init(&one);
			sb_add(&one, "{");
			jf_str(&one, &first, "name", imported[i].name);
			jf_str(&one, &first, "url", imported[i].url);
			jf_num(&one, &first, "achieved_bps",
			       imported[i].achieved_bps);
			if (imported[i].operator_name &&
			    *imported[i].operator_name)
				jf_str(&one, &first, "operator",
				       imported[i].operator_name);
			if (imported[i].province && *imported[i].province)
				jf_str(&one, &first, "province",
				       imported[i].province);
			sb_add(&one, "}");
			if (i)
				sb_addc(&b, ',');
			sb_add(&b, one.data ? one.data : "");
			sb_free(&one);
		}
		sb_add(&b, "]");
		output_pretty(&b);
		sb_free(&b);
	} else {
		printf("方向  名称                        实测速率     地址\n");
		for (i = 0; i < imported_n; i++) {
			printf("%s  ", direction_label(direction));
			print_padded(stdout, imported[i].name, 26);
			printf(" %8.2f Mbps  %s\n",
			       imported[i].achieved_bps / 1e6,
			       imported[i].url);
		}
	}

	if (!dry && imported_n > 0) {
		int added = nodes_write_uci(direction, imported, imported_n,
					    &cfg, err, sizeof(err));

		if (added < 0) {
			fprintf(stderr, "写入 UCI 失败: %s\n", err);
			imported_free(imported, imported_n);
			config_free(&cfg);
			for (i = 0; i < list_n; i++)
				free(lists[i]);
			free(lists);
			return 1;
		}
		if (as_json)
			fprintf(stderr,
				"已写入 %d 条（守护进程数秒内自动生效）\n",
				added);
		else
			printf("已写入 %d 条到 UCI，守护进程数秒内自动生效\n",
			       added);
	}

	imported_free(imported, imported_n);
	config_free(&cfg);
	for (i = 0; i < list_n; i++)
		free(lists[i]);
	free(lists);
	return 0;
}

/* ------------------------------------------------------------------ */
/* window                                                              */
/* ------------------------------------------------------------------ */

/* Read one UCI token from *pp. */
static char *uci_next_token(const char **pp)
{
	const char *p = *pp;
	const char *start;

	while (*p && isspace((unsigned char)*p))
		p++;
	if (!*p) {
		*pp = p;
		return NULL;
	}
	start = p;
	while (*p && !isspace((unsigned char)*p))
		p++;
	*pp = p;
	return strndup(start, (size_t)(p - start));
}

static char *trim_quotes(const char *value)
{
	char *t = str_trim_dup(value);
	size_t len = strlen(t);

	while (len >= 2 && ((t[0] == '\'' && t[len - 1] == '\'') ||
			    (t[0] == '"' && t[len - 1] == '"'))) {
		memmove(t, t + 1, len - 2);
		len -= 2;
		t[len] = '\0';
	}
	while (len > 0 && (t[0] == '\'' || t[0] == '"')) {
		memmove(t, t + 1, len);
		len--;
	}
	while (len > 0 && (t[len - 1] == '\'' || t[len - 1] == '"'))
		t[--len] = '\0';
	return t;
}

static void auth_quiet_window(const char *path, int *enabled, int *start,
			      int *end)
{
	FILE *f = fopen(path, "r");
	char line[1024];
	int in_auth = 0;

	*enabled = 1;
	*start = 0;
	*end = 0;
	if (!f) {
		*enabled = 0;
		return;
	}
	while (fgets(line, sizeof(line), f)) {
		char *trimmed = str_trim_dup(line);
		const char *p = trimmed;
		char *tok0;
		char *tok1;
		char *rest;

		if (!*trimmed || trimmed[0] == '#') {
			free(trimmed);
			continue;
		}
		tok0 = uci_next_token(&p);
		tok1 = uci_next_token(&p);
		while (*p && isspace((unsigned char)*p))
			p++;
		rest = xstrdup(p);
		if (!strcmp(tok0, "config")) {
			in_auth = tok1 && !strcmp(tok1, "auth");
		} else if (!strcmp(tok0, "option") && in_auth && tok1) {
			char *value = trim_quotes(rest);

			if (!strcmp(tok1, "quiet_window")) {
				*enabled = !strcmp(value, "1") ||
					   str_eq_ci(value, "true");
			} else if (!strcmp(tok1, "quiet_start")) {
				int v = parse_int(value, *start);

				*start = v;
			} else if (!strcmp(tok1, "quiet_end")) {
				int v = parse_int(value, *end);

				*end = v;
			}
			free(value);
		}
		free(rest);
		free(tok0);
		free(tok1);
		free(trimmed);
	}
	fclose(f);
}

static int run_window(int argc, char **argv)
{
	int from_auth = 0;
	int start = -1;
	int end = -1;
	int disable = 0;
	const char *auth_cfg = "/etc/config/ruijie-auth";
	const char *val;
	int i;
	StrBuf batch;

	for (i = 0; i < argc; i++) {
		const char *nm = flag_name(argv[i]);

		if (!nm)
			continue;
		if (!strcmp(nm, "from-auth")) {
			from_auth = 1;
		} else if (!strcmp(nm, "disable")) {
			disable = 1;
		} else if (flag_take(argc, argv, &i, nm, "start", &val)) {
			start = parse_int(val, -1);
		} else if (flag_take(argc, argv, &i, nm, "end", &val)) {
			end = parse_int(val, -1);
		} else if (flag_take(argc, argv, &i, nm, "auth-config",
				     &val)) {
			auth_cfg = val;
		} else if (!strcmp(nm, "h") || !strcmp(nm, "help")) {
			fputs(kUsage, stdout);
			return 0;
		} else {
			unknown_flag(nm);
		}
	}

	sb_init(&batch);
	if (disable) {
		sb_add(&batch,
		       "set netalive.main.window_enabled='0'\n");
		printf("已关闭时间段限制（全天保持）\n");
	} else if (from_auth) {
		int pause_on;
		int pause_start;
		int pause_end;

		auth_quiet_window(auth_cfg, &pause_on, &pause_start,
				  &pause_end);
		if (!pause_on) {
			sb_add(&batch,
			       "set netalive.main.window_enabled='0'\n");
			printf("认证器未启用暂停时段，netalive 设为全天保持\n");
		} else {
			int win_start;
			int win_end;
			char a[16];
			char b[16];
			char c[16];
			char d[16];

			if (!config_complement_window(pause_start,
						      pause_end, &win_start,
						      &win_end)) {
				config_format_clock(pause_start, a,
						    sizeof(a));
				config_format_clock(pause_end, b, sizeof(b));
				fprintf(stderr,
					"认证器暂停时段覆盖全天（%s-%s），没有可保持的区间\n",
					a, b);
				sb_free(&batch);
				return 1;
			}
			config_format_clock(pause_start, a, sizeof(a));
			config_format_clock(pause_end, b, sizeof(b));
			config_format_clock(win_start, c, sizeof(c));
			config_format_clock(win_end, d, sizeof(d));
			printf("认证器暂停 %s-%s → netalive 时间段 %s-%s\n",
			       a, b, c, d);
			sb_add(&batch,
			       "set netalive.main.window_enabled='1'\n");
			sb_addf(&batch,
				"set netalive.main.window_start='%d'\n",
				win_start);
			sb_addf(&batch,
				"set netalive.main.window_end='%d'\n",
				win_end);
		}
	} else if (start >= 0 && end >= 0) {
		char a[16];
		char b[16];

		if (start > 1440 || end > 1440) {
			fprintf(stderr, "分钟数需在 0..1440 之间\n");
			sb_free(&batch);
			return 2;
		}
		config_format_clock(start, a, sizeof(a));
		config_format_clock(end, b, sizeof(b));
		printf("netalive 时间段 %s-%s\n", a, b);
		sb_add(&batch, "set netalive.main.window_enabled='1'\n");
		sb_addf(&batch, "set netalive.main.window_start='%d'\n",
			start);
		sb_addf(&batch, "set netalive.main.window_end='%d'\n",
			end);
	} else {
		fprintf(stderr,
			"用法: netalive window --from-auth | --start N --end N | --disable\n");
		sb_free(&batch);
		return 2;
	}
	sb_add(&batch, "commit netalive\n");
	{
		char *argv2[] = { "uci", "batch", NULL };
		StrBuf out;
		int code = -1;

		sb_init(&out);
		if (run_cmd(argv2, batch.data, batch.len, &out, 1, &code) !=
			    0 ||
		    code != 0) {
			char *msg = out.data ? str_trim_dup(out.data) :
					       xstrdup("");
			fprintf(stderr, "写入 UCI 失败: exit status %d: %s\n",
				code, msg);
			free(msg);
			sb_free(&out);
			sb_free(&batch);
			return 1;
		}
		sb_free(&out);
	}
	sb_free(&batch);
	printf("已写入 UCI，守护进程数秒内自动生效\n");
	return 0;
}

/* ------------------------------------------------------------------ */
/* interfaces                                                          */
/* ------------------------------------------------------------------ */

static int run_interfaces(int argc, char **argv)
{
	int as_json = 0;
	int i;
	NaIface *items;
	int n = 0;

	for (i = 0; i < argc; i++) {
		const char *nm = flag_name(argv[i]);

		if (!nm)
			continue;
		if (!strcmp(nm, "json"))
			as_json = 1;
		else if (!strcmp(nm, "h") || !strcmp(nm, "help")) {
			fputs(kUsage, stdout);
			return 0;
		} else
			unknown_flag(nm);
	}

	items = netdev_candidates(&n);
	if (as_json) {
		StrBuf b;

		sb_init(&b);
		sb_add(&b, "[");
		for (i = 0; i < n; i++) {
			StrBuf one;
			int first = 1;

			sb_init(&one);
			sb_add(&one, "{");
			jf_str(&one, &first, "name", items[i].name);
			jf_str(&one, &first, "device", items[i].device);
			jf_bool(&one, &first, "up", items[i].up);
			if (items[i].proto && *items[i].proto)
				jf_str(&one, &first, "proto", items[i].proto);
			jf_bool(&one, &first, "present", items[i].present);
			sb_add(&one, "}");
			if (i)
				sb_addc(&b, ',');
			sb_add(&b, one.data ? one.data : "");
			sb_free(&one);
		}
		sb_add(&b, "]");
		output_pretty(&b);
		sb_free(&b);
	} else if (n == 0) {
		printf("没有发现网络接口\n");
	} else {
		printf("逻辑名          设备             状态\n");
		for (i = 0; i < n; i++) {
			print_padded(stdout, items[i].name, 15);
			printf(" ");
			print_padded(stdout, items[i].device, 16);
			printf(" %s\n", items[i].up ? "up" : "down");
		}
	}
	netdev_free_ifaces(items, n);
	return 0;
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
	if (argc < 2) {
		fputs(kUsage, stderr);
		return 2;
	}
	if (!strcmp(argv[1], "version")) {
		struct tm tm;

		wall_now_tm(&tm);
		printf("netalive %s commit=%s %04d-%02d-%02d\n", NA_VERSION,
		       NA_COMMIT, tm.tm_year + 1900, tm.tm_mon + 1,
		       tm.tm_mday);
		return 0;
	}
	if (!strcmp(argv[1], "daemon"))
		return run_daemon();
	if (!strcmp(argv[1], "status"))
		return run_status(argc - 2, argv + 2);
	if (!strcmp(argv[1], "monitor"))
		return run_monitor();
	if (!strcmp(argv[1], "probe"))
		return run_probe(argc - 2, argv + 2);
	if (!strcmp(argv[1], "nodes"))
		return run_nodes(argc - 2, argv + 2);
	if (!strcmp(argv[1], "window"))
		return run_window(argc - 2, argv + 2);
	if (!strcmp(argv[1], "interfaces"))
		return run_interfaces(argc - 2, argv + 2);
	if (!strcmp(argv[1], "help") || !strcmp(argv[1], "-h") ||
	    !strcmp(argv[1], "--help")) {
		fputs(kUsage, stdout);
		return 0;
	}
	fprintf(stderr, "未知命令: %s\n", argv[1]);
	fputs(kUsage, stderr);
	return 2;
}
