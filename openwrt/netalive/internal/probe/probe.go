package probe

import (
	"context"
	"fmt"
	"sort"
	"time"

	"netalive/internal/config"
	"netalive/internal/streamer"
)

// Options tunes a probe run.
type Options struct {
	BytesPerSec float64       // rate cap during probing (recommended 2x keep)
	Duration    time.Duration // per-source sample time
	Stall       time.Duration // no-progress abort
}

// Result is the outcome of probing one source.
type Result struct {
	Direction   string  `json:"direction"`
	Name        string  `json:"name"`
	URL         string  `json:"url"`
	OK          bool    `json:"ok"`
	AchievedBps float64 `json:"achieved_bps"`
	Bytes       uint64  `json:"bytes"`
	Error       string  `json:"error,omitempty"`
}

// One probes a single source for the configured duration.
func One(ctx context.Context, direction string, src config.Source, opts Options) Result {
	res := Result{Direction: direction, Name: src.Name, URL: src.URL}

	ctx, cancel := context.WithTimeout(ctx, opts.Duration+5*time.Second)
	defer cancel()

	tracker := streamer.NewProgressTracker(direction)
	streamOpts := streamer.Options{
		Direction:   direction,
		Name:        src.Name,
		URL:         src.URL,
		Method:      src.Method,
		BytesPerSec: opts.BytesPerSec,
		Stall:       opts.Stall,
	}

	var err error
	if direction == "up" {
		// 1 MiB of fresh random data is plenty for a short probe.
		block := streamer.NewBlockSource(ctx, 1024*1024, 0)
		err = streamer.RunUpload(ctx, streamOpts, block, tracker.Report)
	} else {
		err = streamer.RunDownload(ctx, streamOpts, tracker.Report)
	}

	// The probe cancels mid-stream on purpose; that is success as long
	// as bytes actually flowed.
	stats := tracker.Result()
	res.Bytes = stats.Bytes
	res.AchievedBps = stats.AchievedBps
	if err != nil && ctx.Err() != nil && stats.Bytes == 0 {
		res.Error = "timeout: no data"
		return res
	}
	if err != nil {
		res.Error = err.Error()
	}
	if stats.Bytes > 0 {
		res.OK = true
	}
	return res
}

// All probes every enabled source of one direction and returns the
// results sorted best-first, then the failures.
func All(ctx context.Context, direction string, sources []config.Source, opts Options) []Result {
	results := make([]Result, 0, len(sources))
	for _, src := range sources {
		if ctx.Err() != nil {
			break
		}
		results = append(results, One(ctx, direction, src, opts))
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
// achieved rate is below minBps (they cannot sustain the keep rate).
func Usable(results []Result, minBps float64) []config.Source {
	var out []config.Source
	for _, r := range results {
		if !r.OK || r.AchievedBps < minBps {
			continue
		}
		out = append(out, config.Source{
			Name:    r.Name,
			URL:     r.URL,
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
