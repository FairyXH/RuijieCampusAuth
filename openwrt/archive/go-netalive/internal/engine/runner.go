package engine

import (
	"context"
	"sync"
	"time"

	"netalive/internal/config"
	"netalive/internal/streamer"
)

// dirRunner keeps one direction streaming, rotating through its ranked
// source list. A nil return from the injected stream function means the
// source completed cleanly (e.g. a finite download finished) and is
// retried immediately; an error rotates to the next source. When every
// source has failed once in a full pass the runner marks itself dead —
// the engine then backs off and re-probes, which re-ranks and retries.
type dirRunner struct {
	direction string
	sources   []config.Source
	keepBps   float64 // bytes per second cap
	runOne    func(ctx context.Context, direction string, src config.Source, keepBytesPerSec float64, report streamer.Reporter) error
	log       Logger

	mu       sync.Mutex
	idx      int
	current  config.Source
	achieved float64
	deadFlag bool
	done     chan struct{}
}

func newDirRunner(direction string, sources []config.Source, keepBytesPerSec float64,
	runOne func(context.Context, string, config.Source, float64, streamer.Reporter) error, log Logger) *dirRunner {
	return &dirRunner{
		direction: direction,
		sources:   sources,
		keepBps:   keepBytesPerSec,
		runOne:    runOne,
		log:       log,
		current:   sources[0],
		done:      make(chan struct{}),
	}
}

// run drives the rotation loop until ctx is done.
func (r *dirRunner) run(ctx context.Context) {
	defer close(r.done)
	for {
		for i, src := range r.sources {
			for {
				if ctx.Err() != nil {
					return
				}
				r.mu.Lock()
				r.idx = i
				r.current = src
				r.mu.Unlock()
				err := r.runOne(ctx, r.direction, src, r.keepBps, r.reporter)
				if ctx.Err() != nil {
					return
				}
				if err == nil {
					// Clean completion: restart the same source.
					continue
				}
				r.log.Warnf("源失败并轮换（%s %s）: %v", r.direction, src.Name, err)
				break
			}
		}
		r.mu.Lock()
		r.deadFlag = true
		r.mu.Unlock()
		r.log.Errorf("方向 %s 的全部测速源已耗尽", r.direction)
		return
	}
}

// reporter feeds progress into the runner state.
func (r *dirRunner) reporter(s streamer.Stats) {
	r.mu.Lock()
	r.achieved = s.AchievedBps
	r.mu.Unlock()
}

// progress snapshots the current source and achieved rate.
func (r *dirRunner) progress() (string, string, float64) {
	r.mu.Lock()
	defer r.mu.Unlock()
	return r.current.Name, r.current.URL, r.achieved
}

// dead reports whether every source has failed.
func (r *dirRunner) dead() bool {
	r.mu.Lock()
	defer r.mu.Unlock()
	return r.deadFlag
}

// join waits for the runner to exit until the deadline.
func (r *dirRunner) join(deadline time.Time) {
	select {
	case <-r.done:
	case <-time.After(time.Until(deadline)):
	}
}
