#define _GNU_SOURCE
#include "netalive.h"

#include <unistd.h>

/*
 * Token-bucket limiter without persistent burst: at most one second of
 * budget accumulates, but a single wait larger than the rate is always
 * satisfiable after n/rate seconds. Mirrors streamer/pacer.go.
 */
void pacer_init(NaPacer *p, double bytes_per_second)
{
	if (bytes_per_second <= 0)
		bytes_per_second = 1;
	p->rate = bytes_per_second;
	p->tokens = 0;
	p->last_ms = mono_ms();
}

int pacer_wait(NaPacer *p, int n, NaCtl *ctl)
{
	for (;;) {
		int64_t now;
		double cap;
		double need;
		int64_t wake;
		int64_t remaining;

		if (ctl && ctl->cancel && atomic_load(ctl->cancel))
			return -1;
		now = mono_ms();
		p->tokens += (double)(now - p->last_ms) / 1000.0 * p->rate;
		cap = p->rate;
		if ((double)n > cap)
			cap = (double)n;
		if (p->tokens > cap)
			p->tokens = cap;
		p->last_ms = now;
		if (p->tokens >= (double)n) {
			p->tokens -= (double)n;
			return 0;
		}
		need = ((double)n - p->tokens) / p->rate;
		if (need > 0.1)
			need = 0.1;
		wake = now + (int64_t)(need * 1000.0);
		while ((remaining = wake - mono_ms()) > 0) {
			if (ctl && ctl->cancel && atomic_load(ctl->cancel))
				return -1;
			if (remaining > 50)
				remaining = 50;
			usleep((useconds_t)(remaining * 1000));
		}
	}
}
