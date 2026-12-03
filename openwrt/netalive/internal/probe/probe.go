package probe

import (
	"context"
	"fmt"
	"sort"
	"sync"
	"time"

	"netalive/internal/config"
	"netalive/internal/streamer"
)

// Options tunes a probe run.
type Options struct {
	BytesPerSec float64       // rate cap during probing (recommended 2x keep)
	Duration    time.Duration // per-source sample window after the first byte
	Stall       time.Duration // no-progress abort
	Concurrency int           // parallel probes; <= 1 runs sequentially
}

// Result is the outcome of probing one source.
type Result struct {
	Direction   string  `json:"direction"`
	Name        string  `json:"name"`
	URL         string  `json:"url"`
	Method      string  `json:"method,omitempty"`
	OK          bool    `json:"ok"`
	AchievedBps float64 `json:"achieved_bps"`
	Bytes       uint64  `json:"bytes"`
	Error       string  `json:"error,omitempty"`
}

// sampleReport arms the sample window: the clock starts at the first
// reported byte, not at dial time, so slow connects do not eat the
// measurement.
type sampleReport struct {
	tracker *streamer.ProgressTracker
	once    sync.Once
	cancel  context.CancelFunc
	sample  time.Duration
}

func (s *sampleReport) report(st streamer.Stats) {
	s.tracker.Report(st)
	s.once.Do(func() {
		time.AfterFunc(s.sample, s.cancel)
	})
}

// One probes a single source: it streams for exactly the sample window
// once data flows, then cancels mid-stream on purpose.
func One(ctx context.Context, direction string, src config.Source, opts Options) Result {
	res := Result{Direction: direction, Name: src.Name, URL: src.URL, Method: src.Method}

	// Outer bound: dial + sample + slack.
	outerCtx, outerCancel := context.WithTimeout(ctx, opts.Duration+15*time.Second)
	defer outerCancel()

	sampleCtx, cancelSample := context.WithCancel(outerCtx)
	defer cancelSample()

	tracker := streamer.NewProgressTracker(direction)
	sampler := &sampleReport{
		tracker: tracker,
		cancel:  cancelSample,
		sample:  opts.Duration,
	}

	streamOpts := streamer.Options{
		Direction:   direction,
		Name:        src.Name,
		URL:         src.URL,
		Method:      src.Method,
		BytesPerSec: opts.BytesPerSec,
		Stall:       opts.Stall,
	}

	done := make(chan error, 1)
	go func() {
		var err error
		if direction == "up" {
			// 1 MiB of fresh random data is plenty for a short probe.
			block := streamer.NewBlockSource(sampleCtx, 1024*1024, 0)
			err = streamer.RunUpload(sampleCtx, streamOpts, block, sampler.report)
		} else {
			err = streamer.RunDownload(sampleCtx, streamOpts, sampler.report)
		}
		done <- err
	}()

	var err error
	select {
	case err = <-done:
	case <-outerCtx.Done():
		err = outerCtx.Err()
	}

	// The probe cancels mid-stream on purpose; that is success as long
	// as bytes actually flowed. The rate is measured against the sample
	// window, not the raw elapsed time.
	stats := tracker.Result()
	res.Bytes = stats.Bytes
	res.AchievedBps = 0
	if stats.Bytes > 0 {
		res.AchievedBps = float64(stats.Bytes) * 8 / opts.Duration.Seconds()
		res.OK = true
	}
	if !res.OK && err != nil {
		res.Error = err.Error()
	}
	if !res.OK && res.Error == "" {
		res.Error = "timeout: no data"
	}
	return res
}

// All probes the given sources and returns the results sorted
// best-first, then the failures. With Concurrency > 1 the probes run in
// a bounded worker pool, which keeps large candidate pools (the
// speedtest.cn CSVs hold hundreds of endpoints) practical: a sequential
// sweep at 2s per source would take minutes.
func All(ctx context.Context, direction string, sources []config.Source, opts Options) []Result {
	results := make([]Result, len(sources))

	if opts.Concurrency <= 1 {
		for i, src := range sources {
			if ctx.Err() != nil {
				break
			}
			results[i] = One(ctx, direction, src, opts)
		}
	} else {
		var wg sync.WaitGroup
		sem := make(chan struct{}, opts.Concurrency)
		for i, src := range sources {
			wg.Add(1)
			go func(i int, src config.Source) {
				defer wg.Done()
				sem <- struct{}{}
				defer func() { <-sem }()
				if ctx.Err() != nil {
					results[i] = Result{Direction: direction, Name: src.Name, URL: src.URL, Error: "cancelled"}
					return
				}
				results[i] = One(ctx, direction, src, opts)
			}(i, src)
		}
		wg.Wait()
	}

	sort.SliceStable(results, func(i, j int) bool {
		if results[i].OK != results[j].OK {
			return results[i].OK
		}
		return results[i].AchievedBps > results[j].AchievedBps
	})
	return results
}

// Usable returns the OK sources in ranked order, dropping any whose
// achieved rate is below minBps. minBps is a dead-source filter, not a
// quality bar: the keep rate is an upper bound, so a slower source that
// still moves traffic is worth keeping.
func Usable(results []Result, minBps float64) []config.Source {
	var out []config.Source
	for _, r := range results {
		if !r.OK || r.AchievedBps < minBps {
			continue
		}
		out = append(out, config.Source{
			Name:    r.Name,
			URL:     r.URL,
			Method:  r.Method,
			Enabled: true,
		})
	}
	return out
}

// Format renders one result for the CLI.
func (r Result) Format() string {
	if !r.OK {
		return fmt.Sprintf("%-14s %-28s  失败  %s", r.Name, truncate(r.URL, 48), r.Error)
	}
	return fmt.Sprintf("%-14s %-28s  %6.2f Mbps  %6.1f MiB", r.Name, truncate(r.URL, 48),
		r.AchievedBps/1e6, float64(r.Bytes)/(1024*1024))
}

func truncate(s string, n int) string {
	if len(s) <= n {
		return s
	}
	return s[:n-1] + "…"
}
