package streamer

import (
	"context"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"sync"
	"time"
)

// Stats is the periodic progress report of one stream.
type Stats struct {
	Direction   string  `json:"direction"`
	Name        string  `json:"name"`
	URL         string  `json:"url"`
	Bytes       uint64  `json:"bytes"`
	ElapsedSec  float64 `json:"elapsed_sec"`
	AchievedBps float64 `json:"achieved_bps"`
}

// Reporter receives progress updates. It must not block.
type Reporter func(Stats)

// ErrNoProgress is returned when a stream moves no bytes for the stall
// timeout, so the engine can rotate to the next source.
var ErrNoProgress = errors.New("netalive: stream stalled")

const (
	dialTimeout  = 10 * time.Second
	stallTimeout = 60 * time.Second
	reportEvery  = time.Second
	watchdogTick = time.Second
)

// Options configures one stream run.
type Options struct {
	Direction   string        // "down" or "up"
	Name        string        // display name of the source
	URL         string        // target URL
	Method      string        // upload verb override, "" = POST
	BytesPerSec float64       // hard rate cap
	Stall       time.Duration // no-progress abort, 0 = default
}

// monitor tracks byte progress so a watchdog goroutine can cancel a
// stream that is wedged inside a blocked read or write.
type monitor struct {
	mu      sync.Mutex
	last    time.Time
	stalled bool
}

func newMonitor() *monitor {
	return &monitor{last: time.Now()}
}

func (m *monitor) touch() {
	m.mu.Lock()
	m.last = time.Now()
	m.stalled = false
	m.mu.Unlock()
}

func (m *monitor) markStalledIfQuiet(stall time.Duration) bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	if time.Since(m.last) >= stall {
		m.stalled = true
		return true
	}
	return false
}

func (m *monitor) isStalled() bool {
	m.mu.Lock()
	defer m.mu.Unlock()
	return m.stalled
}

// startWatchdog cancels the stream when no bytes moved for stall.
func startWatchdog(ctx context.Context, cancel context.CancelFunc, m *monitor, stall time.Duration) {
	go func() {
		ticker := time.NewTicker(watchdogTick)
		defer ticker.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-ticker.C:
				if m.markStalledIfQuiet(stall) {
					cancel()
					return
				}
			}
		}
	}()
}

// markedClient builds an http.Client whose TCP sockets carry the
// netalive mark. Client-level timeouts stay zero: streams run for
// hours and manage their own deadlines via the watchdog.
func markedClient() *http.Client {
	transport := &http.Transport{
		DialContext:         newDialer(dialTimeout).DialContext,
		MaxIdleConns:        2,
		IdleConnTimeout:     30 * time.Second,
		TLSHandshakeTimeout: 15 * time.Second,
		ForceAttemptHTTP2:   false,
	}
	return &http.Client{Transport: transport}
}

// finish maps a loop outcome to the stream result: stalled → rotation,
// external cancel → clean stop, otherwise the transport error.
func finish(err error, m *monitor, external context.Context) error {
	if m.isStalled() {
		return ErrNoProgress
	}
	if external.Err() != nil {
		return nil
	}
	return err
}

// RunDownload streams the URL body to the void at the capped rate until
// ctx is done. A finite file that completes cleanly returns nil so the
// caller can restart it; transport errors are returned for rotation.
func RunDownload(ctx context.Context, opts Options, report Reporter) error {
	streamCtx, cancel := context.WithCancel(ctx)
	defer cancel()
	stall := opts.Stall
	if stall <= 0 {
		stall = stallTimeout
	}

	req, err := http.NewRequestWithContext(streamCtx, http.MethodGet, opts.URL, nil)
	if err != nil {
		return fmt.Errorf("build request: %w", err)
	}
	req.Header.Set("User-Agent", "netalive-keepalive/1.0")

	resp, err := markedClient().Do(req)
	if err != nil {
		return finish(fmt.Errorf("request: %w", err), &monitor{}, ctx)
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 400 {
		return fmt.Errorf("http %d", resp.StatusCode)
	}

	m := newMonitor()
	startWatchdog(streamCtx, cancel, m, stall)

	p := newPacer(opts.BytesPerSec)
	buf := make([]byte, chunkSize)
	var (
		bytes     uint64
		start     = time.Now()
		lastReport time.Time // zero: the first byte reports immediately
	)
	for {
		if streamCtx.Err() != nil {
			reportStats(opts, "down", bytes, time.Since(start).Seconds(), report)
			return finish(nil, m, ctx)
		}
		n, rerr := resp.Body.Read(buf)
		if n > 0 {
			bytes += uint64(n)
			m.touch()
			if perr := p.Wait(streamCtx, n); perr != nil {
				reportStats(opts, "down", bytes, time.Since(start).Seconds(), report)
				return finish(nil, m, ctx)
			}
			if now := time.Now(); now.Sub(lastReport) >= reportEvery {
				reportStats(opts, "down", bytes, now.Sub(start).Seconds(), report)
				lastReport = now
			}
		}
		if rerr != nil {
			if errors.Is(rerr, io.EOF) {
				reportStats(opts, "down", bytes, time.Since(start).Seconds(), report)
				return finish(nil, m, ctx)
			}
			reportStats(opts, "down", bytes, time.Since(start).Seconds(), report)
			return finish(fmt.Errorf("read: %w", rerr), m, ctx)
		}
	}
}

// RunUpload POSTs an endless random stream at the capped rate until ctx
// is done. Pacing happens inside the body reader — the transport pulls
// bytes exactly as fast as the pacer allows. Chunked transfer encoding
// keeps the request open indefinitely; the reply (if any) is drained.
func RunUpload(ctx context.Context, opts Options, block *BlockSource, report Reporter) error {
	streamCtx, cancel := context.WithCancel(ctx)
	defer cancel()
	stall := opts.Stall
	if stall <= 0 {
		stall = stallTimeout
	}

	method := opts.Method
	if method == "" {
		method = http.MethodPost
	}

	m := newMonitor()
	startWatchdog(streamCtx, cancel, m, stall)
	body := &pacedBody{
		ctx:     streamCtx,
		inner:   block.Reader(streamCtx),
		pacer:   newPacer(opts.BytesPerSec),
		monitor: m,
		opts:    opts,
		report:  report,
		start:   time.Now(),
	}

	req, err := http.NewRequestWithContext(streamCtx, method, opts.URL, body)
	if err != nil {
		return fmt.Errorf("build request: %w", err)
	}
	req.Header.Set("Content-Type", "application/octet-stream")
	req.Header.Set("User-Agent", "netalive-keepalive/1.0")

	resp, err := markedClient().Do(req)
	if err != nil {
		reportStats(opts, "up", body.bytes(), time.Since(body.start).Seconds(), report)
		return finish(fmt.Errorf("request: %w", err), m, ctx)
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 500 {
		reportStats(opts, "up", body.bytes(), time.Since(body.start).Seconds(), report)
		return finish(fmt.Errorf("http %d", resp.StatusCode), m, ctx)
	}
	// A reply means the sink closed the request; drain it and report.
	_, _ = io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))
	reportStats(opts, "up", body.bytes(), time.Since(body.start).Seconds(), report)
	return finish(nil, m, ctx)
}

// pacedBody rate-limits the random upload stream and reports progress.
type pacedBody struct {
	ctx     context.Context
	inner   io.Reader
	pacer   *pacer
	monitor *monitor
	opts    Options
	report  Reporter
	start   time.Time

	mu    sync.Mutex
	total uint64
	last  time.Time
}

func (b *pacedBody) Read(p []byte) (int, error) {
	if err := b.ctx.Err(); err != nil {
		return 0, err
	}
	n, err := b.inner.Read(p)
	if n > 0 {
		b.monitor.touch()
		if werr := b.pacer.Wait(b.ctx, n); werr != nil {
			return n, werr
		}
		b.mu.Lock()
		b.total += uint64(n)
		total := b.total
		b.mu.Unlock()
		if now := time.Now(); now.Sub(b.last) >= reportEvery {
			b.last = now
			reportStats(b.opts, "up", total, now.Sub(b.start).Seconds(), b.report)
		}
	}
	return n, err
}

func (b *pacedBody) bytes() uint64 {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.total
}

func reportStats(opts Options, direction string, bytes uint64, elapsed float64, report Reporter) {
	if report == nil {
		return
	}
	bps := 0.0
	if elapsed > 0 {
		bps = float64(bytes) * 8 / elapsed
	}
	report(Stats{
		Direction:   direction,
		Name:        opts.Name,
		URL:         opts.URL,
		Bytes:       bytes,
		ElapsedSec:  elapsed,
		AchievedBps: bps,
	})
}

// ProgressTracker accumulates the last stats of a stream so a probe can
// read totals after the stream ends.
type ProgressTracker struct {
	mu    sync.Mutex
	stats Stats
}

// NewProgressTracker returns a tracker usable as a Reporter.
func NewProgressTracker(direction string) *ProgressTracker {
	return &ProgressTracker{stats: Stats{Direction: direction}}
}

// Report implements Reporter.
func (t *ProgressTracker) Report(s Stats) {
	t.mu.Lock()
	t.stats = s
	t.mu.Unlock()
}

// Result returns the accumulated stats.
func (t *ProgressTracker) Result() Stats {
	t.mu.Lock()
	defer t.mu.Unlock()
	return t.stats
}

// Fetch downloads a small document over a marked socket. Used by the
// node-pool import to pull the speedtest.cn CSV list; the transfer is
// counted as self traffic.
func Fetch(ctx context.Context, url string, maxBytes int64) ([]byte, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, url, nil)
	if err != nil {
		return nil, fmt.Errorf("build request: %w", err)
	}
	req.Header.Set("User-Agent", "netalive-keepalive/1.0")
	resp, err := markedClient().Do(req)
	if err != nil {
		return nil, fmt.Errorf("request: %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode >= 400 {
		return nil, fmt.Errorf("http %d", resp.StatusCode)
	}
	return io.ReadAll(io.LimitReader(resp.Body, maxBytes))
}

// ResolvePublic resolves a hostname through the given public DNS
// servers instead of the system resolver: campus resolvers often refuse
// speedtest node domains. Lookups go over marked sockets.
func ResolvePublic(ctx context.Context, host string, servers []string) (string, error) {
	var lastErr error
	for _, server := range servers {
		resolver := &net.Resolver{
			PreferGo: true,
			Dial: func(ctx context.Context, network, _ string) (net.Conn, error) {
				return newDialer(5 * time.Second).DialContext(ctx, network, server)
			},
		}
		addrs, err := resolver.LookupHost(ctx, host)
		if err != nil {
			lastErr = fmt.Errorf("%s: %w", server, err)
			continue
		}
		for _, addr := range addrs {
			if ip := net.ParseIP(addr); ip != nil && ip.To4() != nil {
				return addr, nil
			}
		}
		if len(addrs) > 0 {
			return addrs[0], nil
		}
	}
	if lastErr == nil {
		lastErr = fmt.Errorf("no address for %s", host)
	}
	return "", lastErr
}
