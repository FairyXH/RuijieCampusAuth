#define _GNU_SOURCE
#include "netalive.h"

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

/* ------------------------------------------------------------------ */
/* random block source                                                 */
/* ------------------------------------------------------------------ */

typedef struct {
	unsigned char *data;
	size_t size;
	int refresh_ms;
	int64_t next_refresh_ms;
	size_t offset;
} BlockSrc;

static void random_fill(unsigned char *buf, size_t n)
{
	int fd = open("/dev/urandom", O_RDONLY | O_CLOEXEC);
	size_t off = 0;

	if (fd >= 0) {
		while (off < n) {
			ssize_t r = read(fd, buf + off, n - off);

			if (r < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if (r == 0)
				break;
			off += (size_t)r;
		}
		close(fd);
	}
	if (off < n) {
		/* Extremely unlikely; keep the stream alive. */
		unsigned int seed = (unsigned int)(mono_ms() ^ (int64_t)getpid());
		for (; off < n; off++)
			buf[off] = (unsigned char)rand_r(&seed);
	}
}

static int block_init(BlockSrc *b, size_t size, int refresh_ms)
{
	if (size == 0)
		size = 1024 * 1024;
	b->data = xmalloc(size);
	b->size = size;
	b->refresh_ms = refresh_ms;
	b->offset = 0;
	random_fill(b->data, size);
	b->next_refresh_ms = refresh_ms > 0 ? mono_ms() + refresh_ms : 0;
	return 0;
}

static void block_free(BlockSrc *b)
{
	free(b->data);
	b->data = NULL;
	b->size = 0;
}

static size_t block_read(BlockSrc *b, char *dst, size_t want)
{
	size_t n;

	if (b->refresh_ms > 0 && mono_ms() >= b->next_refresh_ms) {
		random_fill(b->data, b->size);
		b->next_refresh_ms = mono_ms() + b->refresh_ms;
	}
	if (b->offset >= b->size)
		b->offset = 0;
	n = b->size - b->offset;
	if (n > want)
		n = want;
	memcpy(dst, b->data + b->offset, n);
	b->offset += n;
	return n;
}

/* ------------------------------------------------------------------ */
/* curl context                                                        */
/* ------------------------------------------------------------------ */

enum {
	AR_NONE = 0,
	AR_EXTERNAL,
	AR_DEADLINE,
	AR_SAMPLE,
	AR_STALL
};

typedef struct {
	const NaStreamOpts *opts;
	NaCtl *ctl;
	NaPacer pacer;
	BlockSrc block;
	int upload;
	uint64_t bytes;
	int64_t start_ms;
	int64_t last_report_ms;
	int64_t last_progress_ms;
	int64_t first_byte_ms;
	int reason;
	NaReport report;
	void *report_ctx;
	/* fetch */
	StrBuf *fetch_out;
	uint64_t fetch_max;
	int fetch_done;
} CurlCtx;

static pthread_once_t curl_once = PTHREAD_ONCE_INIT;

static void curl_global_init_once(void)
{
	curl_global_init(CURL_GLOBAL_DEFAULT);
}

static const char *ca_setting(int *use_capath)
{
	static char resolved[256];
	static int cached;
	static int capath;

	if (!cached) {
		const char *files[] = {
			"/etc/ssl/certs/ca-certificates.crt",
			"/etc/ssl/cert.pem",
		};
		size_t i;

		cached = 1;
		for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
			struct stat st;

			if (stat(files[i], &st) == 0 && S_ISREG(st.st_mode)) {
				snprintf(resolved, sizeof(resolved), "%s",
					 files[i]);
				capath = 0;
				*use_capath = 0;
				return resolved;
			}
		}
		struct stat dir_st;

		if (stat("/etc/ssl/certs", &dir_st) == 0) {
			snprintf(resolved, sizeof(resolved), "/etc/ssl/certs");
			capath = 1;
		} else {
			resolved[0] = '\0';
			capath = 0;
		}
	}
	*use_capath = capath;
	return resolved[0] ? resolved : NULL;
}

static int sockopt_cb(void *clientp, curl_socket_t fd, curlsocktype purpose)
{
	int mark = NA_MARK;

	(void)clientp;
	(void)purpose;
	/* Fail closed: unmarked keep-alive traffic would pollute the
	 * busy detector, so a socket that cannot be marked is an error. */
	if (setsockopt(fd, SOL_SOCKET, SO_MARK, &mark, sizeof(mark)) != 0)
		return CURL_SOCKOPT_ERROR;
	return CURL_SOCKOPT_OK;
}

static int check_abort(CurlCtx *c, int64_t now)
{
	if (c->reason == AR_STALL)
		return 1;
	if (c->ctl && c->ctl->cancel && atomic_load(c->ctl->cancel)) {
		if (!c->reason)
			c->reason = AR_EXTERNAL;
		return 1;
	}
	if (c->ctl && c->ctl->deadline_ms &&
	    now >= c->ctl->deadline_ms) {
		if (!c->reason)
			c->reason = AR_DEADLINE;
		return 1;
	}
	if (c->ctl && c->ctl->sample_ms && c->first_byte_ms &&
	    now - c->first_byte_ms >= c->ctl->sample_ms) {
		if (!c->reason)
			c->reason = AR_SAMPLE;
		return 1;
	}
	if (c->opts && c->opts->stall_ms > 0 && c->last_progress_ms &&
	    now - c->last_progress_ms >= c->opts->stall_ms) {
		if (!c->reason)
			c->reason = AR_STALL;
		return 1;
	}
	return 0;
}

static void maybe_report(CurlCtx *c, int force)
{
	int64_t now;
	double elapsed;
	double bps;

	if (!c->report)
		return;
	now = mono_ms();
	if (!force) {
		if (c->last_report_ms != 0 &&
		    now - c->last_report_ms < 1000)
			return;
		if (c->bytes == 0)
			return;
	}
	elapsed = (double)(now - c->start_ms) / 1000.0;
	bps = elapsed > 0 ? (double)c->bytes * 8.0 / elapsed : 0;
	c->report(c->report_ctx, c->bytes, elapsed, bps);
	c->last_report_ms = now;
}

static int progress_cb(void *p, curl_off_t dltotal, curl_off_t dlnow,
		       curl_off_t ultotal, curl_off_t ulnow)
{
	CurlCtx *c = p;
	int64_t now = mono_ms();

	(void)dltotal;
	(void)dlnow;
	(void)ultotal;
	(void)ulnow;
	if (check_abort(c, now))
		return 1;
	maybe_report(c, 0);
	return 0;
}

static size_t write_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	CurlCtx *c = userdata;
	size_t n = size * nmemb;
	int64_t now;

	if (n == 0)
		return 0;
	now = mono_ms();
	if (check_abort(c, now))
		return 0;

	if (c->fetch_out) {
		uint64_t remaining = c->fetch_max - c->bytes;
		size_t take = n;

		if ((uint64_t)take > remaining)
			take = (size_t)remaining;
		if (take > 0) {
			sb_addn(c->fetch_out, ptr, take);
			c->bytes += take;
		}
		if (take < n) {
			c->fetch_done = 1;
			return 0; /* stop after max_bytes */
		}
		return n;
	}

	c->bytes += n;
	c->last_progress_ms = now;
	if (c->first_byte_ms == 0)
		c->first_byte_ms = now;
	if (c->opts->bytes_per_sec > 0 &&
	    pacer_wait(&c->pacer, (int)n, c->ctl) != 0) {
		if (!c->reason)
			c->reason = AR_EXTERNAL;
		return 0;
	}
	maybe_report(c, 0);
	return n;
}

static size_t discard_cb(char *ptr, size_t size, size_t nmemb, void *userdata)
{
	(void)ptr;
	(void)userdata;
	return size * nmemb;
}

static size_t read_cb(char *buf, size_t size, size_t nitems, void *userdata)
{
	CurlCtx *c = userdata;
	size_t want = size * nitems;
	size_t n;
	int64_t now;

	if (check_abort(c, mono_ms()))
		return CURL_READFUNC_ABORT;
	n = block_read(&c->block, buf, want);
	if (n == 0)
		return 0;
	now = mono_ms();
	c->last_progress_ms = now;
	if (c->first_byte_ms == 0)
		c->first_byte_ms = now;
	if (c->opts->bytes_per_sec > 0 &&
	    pacer_wait(&c->pacer, (int)n, c->ctl) != 0) {
		if (!c->reason)
			c->reason = AR_EXTERNAL;
		return CURL_READFUNC_ABORT;
	}
	c->bytes += n;
	maybe_report(c, 0);
	return n;
}

static CURL *make_handle(CurlCtx *c, struct curl_slist **headers_out)
{
	CURL *h;
	struct curl_slist *headers = NULL;
	const NaStreamOpts *o = c->opts;
	int use_capath = 0;
	const char *ca = ca_setting(&use_capath);

	h = curl_easy_init();
	if (!h)
		return NULL;
	curl_easy_setopt(h, CURLOPT_URL, o->url);
	curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT_MS, 10000L);
	curl_easy_setopt(h, CURLOPT_SSL_VERIFYPEER, 1L);
	curl_easy_setopt(h, CURLOPT_SSL_VERIFYHOST, 2L);
	if (ca) {
		if (use_capath)
			curl_easy_setopt(h, CURLOPT_CAPATH, ca);
		else
			curl_easy_setopt(h, CURLOPT_CAINFO, ca);
	}
	curl_easy_setopt(h, CURLOPT_PROXY, "");
	curl_easy_setopt(h, CURLOPT_HTTP_VERSION,
			 CURL_HTTP_VERSION_1_1);
	curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(h, CURLOPT_MAXREDIRS, 10L);
	curl_easy_setopt(h, CURLOPT_SOCKOPTFUNCTION, sockopt_cb);
	curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, progress_cb);
	curl_easy_setopt(h, CURLOPT_XFERINFODATA, c);
	curl_easy_setopt(h, CURLOPT_BUFFERSIZE, 32768L);
	curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L);
	curl_easy_setopt(h, CURLOPT_TCP_KEEPIDLE, 15L);
	curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "gzip");

	headers = curl_slist_append(headers,
				    "User-Agent: netalive-keepalive/1.0");
	headers = curl_slist_append(headers, "Accept:");

	if (c->upload) {
		const char *method = (o->method && *o->method) ?
					     o->method :
					     "POST";

		headers = curl_slist_append(headers,
					    "Content-Type: application/octet-stream");
		headers = curl_slist_append(headers, "Expect:");
		/* Unknown length forces Transfer-Encoding: chunked, which
		 * keeps the request open indefinitely. */
		curl_easy_setopt(h, CURLOPT_UPLOAD, 1L);
		curl_easy_setopt(h, CURLOPT_CUSTOMREQUEST, method);
		curl_easy_setopt(h, CURLOPT_INFILESIZE_LARGE,
				 (curl_off_t)-1);
		curl_easy_setopt(h, CURLOPT_READFUNCTION, read_cb);
		curl_easy_setopt(h, CURLOPT_READDATA, c);
		/* The sink's reply (if any) is drained, never printed. */
		curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, discard_cb);
		curl_easy_setopt(h, CURLOPT_WRITEDATA, NULL);
	} else {
		curl_easy_setopt(h, CURLOPT_HTTPGET, 1L);
		curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, write_cb);
		curl_easy_setopt(h, CURLOPT_WRITEDATA, c);
		curl_easy_setopt(h, CURLOPT_FAILONERROR, 1L);
	}
	curl_easy_setopt(h, CURLOPT_HTTPHEADER, headers);
	*headers_out = headers;
	return h;
}

static CURLcode perform_handle(CurlCtx *c, CURL *h)
{
	CURLM *multi;
	int running = 1;
	CURLcode result = CURLE_OK;
	int manual_abort = 0;

	multi = curl_multi_init();
	if (!multi)
		return CURLE_FAILED_INIT;
	curl_multi_add_handle(multi, h);
	for (;;) {
		curl_multi_perform(multi, &running);
		if (!running)
			break;
		if (check_abort(c, mono_ms())) {
			manual_abort = 1;
			break;
		}
		curl_multi_poll(multi, NULL, 0, 100, NULL);
	}
	for (;;) {
		int queued = 0;
		CURLMsg *msg = curl_multi_info_read(multi, &queued);

		if (!msg)
			break;
		if (msg->msg == CURLMSG_DONE)
			result = msg->data.result;
	}
	if (manual_abort)
		result = CURLE_ABORTED_BY_CALLBACK;
	curl_multi_remove_handle(multi, h);
	curl_multi_cleanup(multi);
	return result;
}

static NaStreamResult finish_stream(CurlCtx *c, CURLcode res, long code)
{
	NaStreamResult out;

	memset(&out, 0, sizeof(out));
	maybe_report(c, 1);
	out.bytes = c->bytes;
	out.elapsed_sec = (double)(mono_ms() - c->start_ms) / 1000.0;

	if (c->reason == AR_STALL) {
		out.status = NA_STREAM_STALLED;
		snprintf(out.error, sizeof(out.error),
			 "netalive: stream stalled");
		return out;
	}
	if (c->reason == AR_EXTERNAL) {
		out.status = NA_STREAM_CANCELLED;
		return out;
	}
	if (c->reason == AR_DEADLINE || c->reason == AR_SAMPLE) {
		out.status = NA_STREAM_OK;
		return out;
	}
	if (c->upload) {
		if (res == CURLE_OK) {
			if (code >= 500) {
				out.status = NA_STREAM_ERROR;
				snprintf(out.error, sizeof(out.error),
					 "http %ld", code);
			} else {
				out.status = NA_STREAM_OK;
			}
			return out;
		}
		out.status = NA_STREAM_ERROR;
		snprintf(out.error, sizeof(out.error), "request: %s",
			 curl_easy_strerror(res));
		return out;
	}

	if (res == CURLE_HTTP_RETURNED_ERROR) {
		out.status = NA_STREAM_ERROR;
		snprintf(out.error, sizeof(out.error), "http %ld", code);
		return out;
	}
	if (res != CURLE_OK) {
		out.status = NA_STREAM_ERROR;
		if (res == CURLE_RECV_ERROR || res == CURLE_PARTIAL_FILE)
			snprintf(out.error, sizeof(out.error), "read: %s",
				 curl_easy_strerror(res));
		else
			snprintf(out.error, sizeof(out.error), "request: %s",
				 curl_easy_strerror(res));
		return out;
	}
	if (code >= 400) {
		out.status = NA_STREAM_ERROR;
		snprintf(out.error, sizeof(out.error), "http %ld", code);
		return out;
	}
	out.status = NA_STREAM_OK;
	return out;
}

void sources_free(NaSource *items, int n);

void sources_free(NaSource *items, int n);

NaStreamResult stream_run(const NaStreamOpts *opts, NaCtl *ctl,
			  NaReport report, void *report_ctx)
{
	CurlCtx c;
	struct curl_slist *headers = NULL;
	CURL *h;
	CURLcode res;
	long code = 0;
	NaStreamResult out;

	memset(&c, 0, sizeof(c));
	c.opts = opts;
	c.ctl = ctl;
	c.upload = !strcmp(opts->direction, "up");
	c.start_ms = mono_ms();
	c.last_progress_ms = c.start_ms;
	c.report = report;
	c.report_ctx = report_ctx;
	pacer_init(&c.pacer, opts->bytes_per_sec);
	if (c.upload) {
		/* 1 MiB matches the Go engine's memory-driven default: the
		 * block is resident for the life of the stream, and the
		 * R4A-class routers have very little headroom. */
		size_t size = opts->block_size ? opts->block_size :
						1024 * 1024;
		int refresh = opts->block_refresh_ms;

		if (refresh < 0)
			refresh = 0; /* probe: fixed block */
		else if (refresh == 0)
			refresh = 60000;
		block_init(&c.block, size, refresh);
	}

	pthread_once(&curl_once, curl_global_init_once);
	h = make_handle(&c, &headers);
	if (!h) {
		memset(&out, 0, sizeof(out));
		out.status = NA_STREAM_ERROR;
		snprintf(out.error, sizeof(out.error), "request: curl init");
		return out;
	}
	res = perform_handle(&c, h);
	curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
	curl_slist_free_all(headers);
	curl_easy_cleanup(h);
	out = finish_stream(&c, res, code);
	block_free(&c.block);
	return out;
}

/* ------------------------------------------------------------------ */
/* fetch (node pool CSV)                                               */
/* ------------------------------------------------------------------ */

int fetch_url(NaCtl *ctl, const char *url, int64_t max_bytes, StrBuf *out,
	      char *err, size_t err_size)
{
	CurlCtx c;
	NaStreamOpts opts;
	struct curl_slist *headers = NULL;
	CURL *h;
	CURLcode res;
	long code = 0;
	int ok = 0;

	memset(&c, 0, sizeof(c));
	memset(&opts, 0, sizeof(opts));
	opts.url = url;
	opts.direction = "down";
	opts.stall_ms = 60000;
	opts.bytes_per_sec = 0;
	c.opts = &opts;
	c.ctl = ctl;
	c.start_ms = mono_ms();
	c.last_progress_ms = c.start_ms;
	c.fetch_out = out;
	c.fetch_max = max_bytes > 0 ? (uint64_t)max_bytes : (1u << 20);
	sb_init(out);

	pthread_once(&curl_once, curl_global_init_once);
	h = make_handle(&c, &headers);
	if (!h) {
		if (err)
			snprintf(err, err_size, "request: curl init");
		sb_free(out);
		return -1;
	}
	res = perform_handle(&c, h);
	curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
	curl_slist_free_all(headers);
	curl_easy_cleanup(h);

	if (c.reason == AR_EXTERNAL || c.reason == AR_DEADLINE ||
	    c.reason == AR_SAMPLE) {
		if (err)
			snprintf(err, err_size, "cancelled");
		sb_free(out);
		return -1;
	}
	if (c.reason == AR_STALL) {
		if (err)
			snprintf(err, err_size, "netalive: stream stalled");
		sb_free(out);
		return -1;
	}
	if (res == CURLE_HTTP_RETURNED_ERROR) {
		if (err)
			snprintf(err, err_size, "http %ld", code);
		sb_free(out);
		return -1;
	}
	if (res == CURLE_WRITE_ERROR && c.fetch_done) {
		ok = 1;
	} else if (res != CURLE_OK) {
		if (err)
			snprintf(err, err_size, "request: %s",
				 curl_easy_strerror(res));
		sb_free(out);
		return -1;
	} else if (code >= 400) {
		if (err)
			snprintf(err, err_size, "http %ld", code);
		sb_free(out);
		return -1;
	} else {
		ok = 1;
	}
	(void)ok;
	return 0;
}

/* ------------------------------------------------------------------ */
/* public DNS resolution over marked sockets                           */
/* ------------------------------------------------------------------ */

static int skip_dns_name(const unsigned char *buf, size_t len, size_t *off)
{
	size_t p = *off;
	int guard = 0;

	while (p < len && guard++ < 128) {
		unsigned char c = buf[p];

		if ((c & 0xC0) == 0xC0) {
			if (p + 1 >= len)
				return -1;
			*off = p + 2;
			return 0;
		}
		if (c == 0) {
			*off = p + 1;
			return 0;
		}
		p += 1 + (size_t)c;
	}
	return -1;
}

static uint16_t read_u16(const unsigned char *p)
{
	return (uint16_t)((p[0] << 8) | p[1]);
}

static int dns_query(const char *server, const char *host, uint16_t qtype,
		     char *out_ip, size_t out_size)
{
	unsigned char query[512];
	unsigned char resp[2048];
	size_t qlen = 12;
	char *copy;
	char *label;
	unsigned int id;
	int fd;
	ssize_t n;
	struct sockaddr_in sa;
	struct timeval tv;
	size_t off;
	int qdcount;
	int ancount;
	int i;
	int result = -1;

	memset(query, 0, sizeof(query));
	{
		unsigned int seed = (unsigned int)(mono_ms() ^ (int64_t)getpid() ^
						    (int64_t)(uintptr_t)host);
		id = (unsigned int)(rand_r(&seed) & 0xFFFF);
	}
	query[0] = (unsigned char)(id >> 8);
	query[1] = (unsigned char)(id & 0xFF);
	query[2] = 0x01; /* RD */
	query[3] = 0x00;
	query[4] = 0x00;
	query[5] = 0x01; /* qdcount = 1 */

	copy = xstrdup(host);
	label = copy;
	for (;;) {
		char *dot = strchr(label, '.');
		size_t llen = dot ? (size_t)(dot - label) : strlen(label);

		if (llen > 63 || qlen + 1 + llen + 1 + 4 > sizeof(query)) {
			free(copy);
			return -1;
		}
		if (llen > 0) {
			query[qlen++] = (unsigned char)llen;
			memcpy(query + qlen, label, llen);
			qlen += llen;
		}
		if (!dot)
			break;
		label = dot + 1;
		if (!*label)
			break;
	}
	free(copy);
	query[qlen++] = 0;
	query[qlen++] = (unsigned char)(qtype >> 8);
	query[qlen++] = (unsigned char)(qtype & 0xFF);
	query[qlen++] = 0x00;
	query[qlen++] = 0x01;

	fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	{
		int mark = NA_MARK;

		if (setsockopt(fd, SOL_SOCKET, SO_MARK, &mark,
			       sizeof(mark)) != 0) {
			close(fd);
			return -1;
		}
	}
	tv.tv_sec = 5;
	tv.tv_usec = 0;
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(53);
	if (inet_pton(AF_INET, server, &sa.sin_addr) != 1) {
		close(fd);
		return -1;
	}
	if (sendto(fd, query, qlen, 0, (struct sockaddr *)&sa,
		   sizeof(sa)) < 0) {
		close(fd);
		return -1;
	}
	n = recv(fd, resp, sizeof(resp), 0);
	close(fd);
	if (n < 12)
		return -1;
	if (read_u16(resp) != (uint16_t)id)
		return -1;
	if (!(resp[2] & 0x80))
		return -1;
	if ((resp[3] & 0x0F) != 0)
		return -1;
	qdcount = read_u16(resp + 4);
	ancount = read_u16(resp + 6);
	off = 12;
	for (i = 0; i < qdcount; i++) {
		if (skip_dns_name(resp, (size_t)n, &off) != 0)
			return -1;
		off += 4;
		if (off > (size_t)n)
			return -1;
	}
	for (i = 0; i < ancount; i++) {
		uint16_t type;
		uint16_t rrclass;
		uint16_t rdlen;
		size_t rdata;

		if (skip_dns_name(resp, (size_t)n, &off) != 0)
			return -1;
		if (off + 10 > (size_t)n)
			return -1;
		type = read_u16(resp + off);
		rrclass = read_u16(resp + off + 2);
		rdlen = read_u16(resp + off + 8);
		off += 10;
		rdata = off;
		if (off + rdlen > (size_t)n)
			return -1;
		if (type == qtype && rrclass == 1) {
			if (qtype == 1 && rdlen == 4) {
				if (inet_ntop(AF_INET, resp + rdata, out_ip,
					      (socklen_t)out_size)) {
					result = 0;
				}
			} else if (qtype == 28 && rdlen == 16) {
				if (inet_ntop(AF_INET6, resp + rdata, out_ip,
					      (socklen_t)out_size))
					result = 0;
			}
			if (result == 0)
				return 0;
		}
		off = rdata + rdlen;
	}
	return result;
}

char *dns_resolve_public(const char *host, char *err, size_t err_size)
{
	static const char *servers[] = { "223.5.5.5", "119.29.29.29" };
	char ip[INET6_ADDRSTRLEN];
	struct in_addr a4;
	struct in6_addr a6;
	size_t i;

	if (inet_pton(AF_INET, host, &a4) == 1 ||
	    inet_pton(AF_INET6, host, &a6) == 1)
		return xstrdup(host);

	/* Go's LookupHost (files,dns) consults /etc/hosts first. */
	{
		char *from_hosts = hosts_lookup_file("/etc/hosts", host);

		if (from_hosts)
			return from_hosts;
	}

	for (i = 0; i < sizeof(servers) / sizeof(servers[0]); i++) {
		if (dns_query(servers[i], host, 1, ip, sizeof(ip)) == 0)
			return xstrdup(ip);
		if (dns_query(servers[i], host, 28, ip, sizeof(ip)) == 0)
			return xstrdup(ip);
	}
	if (err)
		snprintf(err, err_size, "no address for %s", host);
	return NULL;
}

/* ------------------------------------------------------------------ */
/* node URL rewriting                                                  */
/* ------------------------------------------------------------------ */

char *url_rewrite(const char *node_url, const char *host, const char *ip,
		  char *err, size_t err_size)
{
	const char *sep;
	const char *authority;
	const char *auth_end;
	const char *at;
	char *port = NULL;
	char *result;
	StrBuf b;
	const char *rest;
	int ipv6;

	if (!node_url || !(sep = strstr(node_url, "://"))) {
		if (err)
			snprintf(err, err_size, "parse %s: missing scheme",
				 node_url ? node_url : "");
		return NULL;
	}
	authority = sep + 3;
	auth_end = authority + strcspn(authority, "/?#");
	at = NULL;
	for (const char *p = authority; p < auth_end; p++) {
		if (*p == '@')
			at = p;
	}

	/* Port from the CSV host field, falling back to the URL's own. */
	{
		const char *colon = NULL;
		const char *hp = host;

		if (*hp == '[') {
			const char *close = strchr(hp, ']');

			if (close && close[1] == ':')
				colon = close + 1;
		} else {
			colon = strrchr(hp, ':');
			if (colon && strchr(colon, '.') &&
			    !strchr(colon, ':'))
				colon = NULL;
		}
		if (colon && colon[1])
			port = xstrdup(colon + 1);
	}
	if (!port) {
		const char *host_start = at ? at + 1 : authority;
		const char *colon;

		if (*host_start == '[') {
			const char *close = strchr(host_start, ']');

			if (close && close[1] == ':' && close + 2 < auth_end)
				port = strndup(close + 2,
					       (size_t)(auth_end - close - 2));
		} else if ((colon = memchr(host_start, ':',
					   (size_t)(auth_end - host_start)))) {
			if (colon + 1 < auth_end)
				port = strndup(colon + 1,
					       (size_t)(auth_end - colon - 1));
		}
	}

	ipv6 = strchr(ip, ':') != NULL;
	sb_init(&b);
	sb_addn(&b, node_url, (size_t)(authority - node_url));
	if (at)
		sb_addn(&b, authority, (size_t)(at + 1 - authority));
	if (ipv6)
		sb_addf(&b, "[%s]", ip);
	else
		sb_add(&b, ip);
	if (port && *port)
		sb_addf(&b, ":%s", port);
	rest = auth_end;
	sb_add(&b, rest);
	result = b.data;
	free(port);
	return result;
}
