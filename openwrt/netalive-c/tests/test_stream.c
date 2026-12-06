/* Host-side tests for the URL rewriter (no network, no SO_MARK). */
#define _GNU_SOURCE
#include "netalive.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

static void check_rewrite(const char *url, const char *host, const char *ip,
			  const char *want)
{
	char err[256];
	char *got = url_rewrite(url, host, ip, err, sizeof(err));

	CHECK(got && !strcmp(got, want), "rewrite(%s, %s) = %s, want %s",
	      url, host, got ? got : "(null)", want);
	free(got);
}

static void test_rewrites(void)
{
	check_rewrite("http://5gnanjing.speedtest.jsinfo.net:8080/upload",
		      "5gnanjing.speedtest.jsinfo.net:8080", "115.169.22.22",
		      "http://115.169.22.22:8080/upload");
	check_rewrite("http://example.com:8080/upload", "example.com",
		      "1.2.3.4", "http://1.2.3.4:8080/upload");
	check_rewrite("https://example.com/path?q=1&x=2", "example.com",
		      "2001:db8::1",
		      "https://[2001:db8::1]/path?q=1&x=2");
	check_rewrite("http://node.example:9/a#frag", "node.example:9",
		      "10.0.0.1", "http://10.0.0.1:9/a#frag");
}

int main(void)
{
	test_rewrites();
	if (failures) {
		fprintf(stderr, "%d test(s) failed\n", failures);
		return 1;
	}
	printf("all netalive-c URL tests passed\n");
	return 0;
}
