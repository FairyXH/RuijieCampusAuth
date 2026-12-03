package accounting

import "time"

// sample is one counters snapshot with its timestamp.
type sample struct {
	at       time.Time
	counters Counters
}

// Window keeps a short ring of counter snapshots and derives rates from
// them. All rates are bits per second. A counter reset (table reloaded)
// clears the history so rates restart cleanly instead of going negative.
type Window struct {
	samples     []sample
	capacity    int
	lastRounded Counters
}

// NewWindow returns a window holding up to capacity samples.
func NewWindow(capacity int) *Window {
	if capacity < 2 {
		capacity = 2
	}
	return &Window{capacity: capacity}
}

// Push records a snapshot.
func (w *Window) Push(at time.Time, c Counters) {
	reset := c.SelfTx < w.lastRounded.SelfTx || c.OtherTx < w.lastRounded.OtherTx ||
		c.SelfRx < w.lastRounded.SelfRx || c.OtherRx < w.lastRounded.OtherRx
	if reset {
		w.samples = nil
	}
	w.lastRounded = c
	w.samples = append(w.samples, sample{at: at, counters: c})
	if len(w.samples) > w.capacity {
		w.samples = w.samples[len(w.samples)-w.capacity:]
	}
}

// span returns the oldest and newest sample plus the elapsed seconds.
func (w *Window) span() (sample, sample, float64, bool) {
	if len(w.samples) < 2 {
		return sample{}, sample{}, 0, false
	}
	first := w.samples[0]
	last := w.samples[len(w.samples)-1]
	elapsed := last.at.Sub(first.at).Seconds()
	if elapsed <= 0 {
		return first, last, 0, false
	}
	return first, last, elapsed, true
}

// Rates returns bits-per-second rates (selfTx, selfRx, otherTx, otherRx)
// computed across the whole window.
func (w *Window) Rates() (float64, float64, float64, float64) {
	first, last, elapsed, ok := w.span()
	if !ok {
		return 0, 0, 0, 0
	}
	scale := 8 / elapsed
	selfTx := float64(last.counters.SelfTx-first.counters.SelfTx) * scale
	selfRx := float64(last.counters.SelfRx-first.counters.SelfRx) * scale
	otherTx := float64(last.counters.OtherTx-first.counters.OtherTx) * scale
	otherRx := float64(last.counters.OtherRx-first.counters.OtherRx) * scale
	return selfTx, selfRx, otherTx, otherRx
}

// OtherCombined returns the combined (tx+rx) other-device rate across the
// whole window, in bits per second. This is the busy-detection value.
func (w *Window) OtherCombined() float64 {
	_, _, otherTx, otherRx := w.Rates()
	return otherTx + otherRx
}

// OtherInstant returns the combined other-device rate of the most recent
// sample interval only. Used while active for immediate yield decisions.
func (w *Window) OtherInstant() float64 {
	if len(w.samples) < 2 {
		return 0
	}
	last := w.samples[len(w.samples)-1]
	prev := w.samples[len(w.samples)-2]
	elapsed := last.at.Sub(prev.at).Seconds()
	if elapsed <= 0 {
		return 0
	}
	scale := 8 / elapsed
	otherTx := float64(last.counters.OtherTx-prev.counters.OtherTx) * scale
	otherRx := float64(last.counters.OtherRx-prev.counters.OtherRx) * scale
	return otherTx + otherRx
}

// Bytes totals the self traffic seen since window start (tx+rx).
func (w *Window) SelfBytes() uint64 {
	first, last, _, ok := w.span()
	if !ok {
		return 0
	}
	tx := last.counters.SelfTx - first.counters.SelfTx
	rx := last.counters.SelfRx - first.counters.SelfRx
	return tx + rx
}
