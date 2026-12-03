package stats

import (
	"encoding/json"
	"os"
	"path/filepath"
	"sync"
	"time"
)

// DefaultPath persists the traffic statistics across restarts.
// Written at most every 30 minutes plus on daemon shutdown, so flash
// wear stays negligible.
const DefaultPath = "/etc/netalive/stats.json"

// Bucket is one calendar-period accumulator. Key is the bucket's first
// day ("2006-01-02"), the week's Monday, or "2006-01" for months; the
// total bucket carries no key.
type Bucket struct {
	Key string `json:"key,omitempty"`
	Tx  uint64 `json:"tx"`
	Rx  uint64 `json:"rx"`
}

type state struct {
	Day   Bucket `json:"day"`
	Week  Bucket `json:"week"`
	Month Bucket `json:"month"`
	Total Bucket `json:"total"`
	Saved string `json:"saved_at,omitempty"`
}

// Tracker accumulates the daemon's self traffic into day/week/month/
// total buckets. Buckets live in memory and roll at calendar
// boundaries; the state is persisted rarely (throttled MaybeSave plus
// a shutdown Save) so flash wear stays negligible.
type Tracker struct {
	mu       sync.Mutex
	path     string
	state    state
	dirty    bool
	lastSave time.Time
}

// Load restores a tracker from disk. A missing or unreadable file
// starts fresh; the persistent total is simply re-accumulated from
// wherever it left off.
func Load(path string) *Tracker {
	t := &Tracker{path: path}
	data, err := os.ReadFile(path)
	if err != nil {
		return t
	}
	_ = json.Unmarshal(data, &t.state)
	t.state.Total.Key = ""
	return t
}

func dayKey(at time.Time) string { return at.Format("2006-01-02") }

func weekKey(at time.Time) string {
	// Monday of the week; Go's Sunday is 0.
	daysFromMonday := (int(at.Weekday()) + 6) % 7
	return at.AddDate(0, 0, -daysFromMonday).Format("2006-01-02")
}

func monthKey(at time.Time) string { return at.Format("2006-01") }

// rollLocked resets buckets whose calendar period has passed. Rolling
// discards the old period's numbers — they were already persisted with
// their old key and belong to that period, not the current one.
func (t *Tracker) rollLocked(at time.Time) {
	if k := dayKey(at); t.state.Day.Key != k {
		t.state.Day = Bucket{Key: k}
	}
	if k := weekKey(at); t.state.Week.Key != k {
		t.state.Week = Bucket{Key: k}
	}
	if k := monthKey(at); t.state.Month.Key != k {
		t.state.Month = Bucket{Key: k}
	}
}

// Add accumulates one poll delta into the buckets.
func (t *Tracker) Add(tx, rx uint64, at time.Time) {
	t.mu.Lock()
	defer t.mu.Unlock()
	t.rollLocked(at)
	t.state.Day.Tx += tx
	t.state.Day.Rx += rx
	t.state.Week.Tx += tx
	t.state.Week.Rx += rx
	t.state.Month.Tx += tx
	t.state.Month.Rx += rx
	t.state.Total.Tx += tx
	t.state.Total.Rx += rx
	if tx > 0 || rx > 0 {
		t.dirty = true
	}
}

// Save atomically writes the current state.
func (t *Tracker) Save() error {
	t.mu.Lock()
	snapshot := t.state
	snapshot.Saved = time.Now().Format("2006-01-02 15:04:05")
	path := t.path
	t.mu.Unlock()

	data, err := json.Marshal(snapshot)
	if err != nil {
		return err
	}
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	tmp, err := os.CreateTemp(dir, ".stats-*.json")
	if err != nil {
		return err
	}
	name := tmp.Name()
	if _, err := tmp.Write(data); err != nil {
		tmp.Close()
		os.Remove(name)
		return err
	}
	if err := tmp.Close(); err != nil {
		os.Remove(name)
		return err
	}
	if err := os.Chmod(name, 0o644); err != nil {
		os.Remove(name)
		return err
	}
	if err := os.Rename(name, path); err != nil {
		os.Remove(name)
		return err
	}
	t.mu.Lock()
	t.dirty = false
	t.lastSave = time.Now()
	t.mu.Unlock()
	return nil
}

// MaybeSave persists at most once per minInterval when dirty.
func (t *Tracker) MaybeSave(minInterval time.Duration) {
	t.mu.Lock()
	if !t.dirty || time.Since(t.lastSave) < minInterval {
		t.mu.Unlock()
		return
	}
	t.mu.Unlock()
	_ = t.Save()
}

// Snapshot returns the current buckets, rolling them to the given
// moment first so "today" never shows yesterday's data after midnight.
func (t *Tracker) Snapshot(at time.Time) (day, week, month, total Bucket) {
	t.mu.Lock()
	defer t.mu.Unlock()
	t.rollLocked(at)
	return t.state.Day, t.state.Week, t.state.Month, t.state.Total
}
