package accounting

import (
	"testing"
	"time"
)

func push(w *Window, at time.Time, selfTx, otherTx, selfRx, otherRx uint64) {
	w.Push(at, Counters{
		SelfTx: selfTx, OtherTx: otherTx,
		SelfRx: selfRx, OtherRx: otherRx,
	})
}

func TestRatesWindow(t *testing.T) {
	w := NewWindow(4)
	base := time.Now()
	push(w, base, 0, 0, 0, 0)
	push(w, base.Add(2*time.Second), 250_000, 500_000, 125_000, 0)
	// window covers 2s: selfTx 250000 B/s → 1 Mbps; otherTx 500000 B/s → 2 Mbps.
	selfTx, selfRx, otherTx, otherRx := w.Rates()
	if selfTx != 1_000_000 || otherTx != 2_000_000 {
		t.Errorf("rates = %v/%v", selfTx, otherTx)
	}
	if selfRx != 500_000 || otherRx != 0 {
		t.Errorf("rx rates = %v/%v", selfRx, otherRx)
	}
	if w.OtherCombined() != 2_000_000 {
		t.Errorf("combined = %v", w.OtherCombined())
	}
}

func TestInstantRate(t *testing.T) {
	w := NewWindow(4)
	base := time.Now()
	push(w, base, 0, 0, 0, 0)
	push(w, base.Add(2*time.Second), 0, 0, 0, 125_000) // 0.5 Mbps other rx
	push(w, base.Add(4*time.Second), 0, 0, 0, 375_000) // +250000 B/s = 1 Mbps in last interval
	if got := w.OtherInstant(); got != 1_000_000 {
		t.Errorf("instant = %v", got)
	}
}

func TestCounterResetClearsHistory(t *testing.T) {
	w := NewWindow(4)
	base := time.Now()
	push(w, base, 1_000_000, 1_000_000, 1_000_000, 1_000_000)
	push(w, base.Add(2*time.Second), 1_100_000, 1_100_000, 1_100_000, 1_100_000)
	// Table reload: counters drop to zero.
	push(w, base.Add(4*time.Second), 0, 0, 0, 0)
	if got := w.OtherCombined(); got != 0 {
		t.Errorf("after reset combined = %v, want 0", got)
	}
}

func TestSelfBytes(t *testing.T) {
	w := NewWindow(4)
	base := time.Now()
	push(w, base, 100, 0, 100, 0)
	push(w, base.Add(2*time.Second), 300, 0, 500, 0)
	if got := w.SelfBytes(); got != 600 {
		t.Errorf("self bytes = %v", got)
	}
}
