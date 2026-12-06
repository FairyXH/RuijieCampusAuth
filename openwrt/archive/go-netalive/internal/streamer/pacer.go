package streamer

import (
	"context"
	"net"
	"syscall"
	"time"

	"golang.org/x/sys/unix"

	"netalive/internal/accounting"
)

// controlFunc marks every socket this package creates with the netalive
// mark so the nft accounting rules can split self from other traffic.
// It requires CAP_NET_ADMIN; a failure here must be treated as fatal by
// callers (fail closed: unmarked keep-alive traffic would pollute the
// busy detector and cause oscillation).
func controlFunc(network, address string, c syscall.RawConn) error {
	var sockErr error
	err := c.Control(func(fd uintptr) {
		sockErr = unix.SetsockoptInt(int(fd), unix.SOL_SOCKET, unix.SO_MARK, accounting.MarkValue)
	})
	if err != nil {
		return err
	}
	return sockErr
}

// newDialer returns a marking dialer.
func newDialer(timeout time.Duration) *net.Dialer {
	return &net.Dialer{
		Timeout:   timeout,
		KeepAlive: 15 * time.Second,
		Control:   controlFunc,
	}
}

// chunkSize is the IO granularity of every stream loop.
const chunkSize = 32 * 1024

// pacer is a token-bucket rate limiter without persistent burst: at most
// one second worth of budget can accumulate. Wait blocks until n bytes
// are permitted, honoring ctx cancellation.
type pacer struct {
	rate   float64 // bytes per second
	tokens float64
	last   time.Time
}

func newPacer(bytesPerSecond float64) *pacer {
	if bytesPerSecond <= 0 {
		bytesPerSecond = 1 // zero means "as fast as possible"; 1 B/s ≈ off
	}
	return &pacer{rate: bytesPerSecond, last: time.Now()}
}

// Wait blocks until n bytes may be transferred, or ctx is done.
func (p *pacer) Wait(ctx context.Context, n int) error {
	for {
		now := time.Now()
		p.tokens += now.Sub(p.last).Seconds() * p.rate
		// The burst cap is one second of budget, but never below the
		// requested amount: a single Wait(n) larger than the rate must
		// still be satisfiable after n/rate seconds of waiting.
		cap := p.rate
		if float64(n) > cap {
			cap = float64(n)
		}
		if p.tokens > cap {
			p.tokens = cap
		}
		p.last = now
		if p.tokens >= float64(n) {
			p.tokens -= float64(n)
			return nil
		}
		need := (float64(n) - p.tokens) / p.rate
		if need > 0.1 {
			need = 0.1
		}
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-time.After(time.Duration(need * float64(time.Second))):
		}
	}
}
