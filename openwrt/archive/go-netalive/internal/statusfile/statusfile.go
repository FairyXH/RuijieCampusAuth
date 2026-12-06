package statusfile

import (
	"encoding/json"
	"os"
	"path/filepath"
	"time"
)

// DefaultPath is written by the daemon and read by the CLI/LuCI.
const DefaultPath = "/var/run/netalive/status.json"

// Rates are the four live rates in bits per second.
type Rates struct {
	SelfTx  float64 `json:"self_tx"`
	SelfRx  float64 `json:"self_rx"`
	OtherTx float64 `json:"other_tx"`
	OtherRx float64 `json:"other_rx"`
}

// StreamStatus is one direction's active stream.
type StreamStatus struct {
	Name        string  `json:"name"`
	URL         string  `json:"url"`
	AchievedBps float64 `json:"achieved_bps"`
}

// Yield records the most recent give-way event.
type Yield struct {
	Time   string `json:"time"`
	Reason string `json:"reason"`
}

// Bucket is one traffic-statistics period.
type Bucket struct {
	Key     string `json:"key,omitempty"`
	TxBytes uint64 `json:"tx_bytes"`
	RxBytes uint64 `json:"rx_bytes"`
}

// StatsSummary is the day/week/month/total self-traffic accounting.
type StatsSummary struct {
	Day   Bucket `json:"day"`
	Week  Bucket `json:"week"`
	Month Bucket `json:"month"`
	Total Bucket `json:"total"`
}

// Snapshot is the daemon status document.
type Snapshot struct {
	Time    string `json:"time"`
	Version string `json:"version"`
	State   string `json:"state"`
	Message string `json:"message"`

	Enabled          bool                    `json:"enabled"`
	Egress           []string                `json:"egress"`
	Rates            Rates                   `json:"rates"`
	OtherCombinedBps float64                 `json:"other_combined_bps"`
	IdleThresholdBps float64                 `json:"idle_threshold_bps"`
	KeepDownBps      float64                 `json:"keep_down_bps"`
	KeepUpBps        float64                 `json:"keep_up_bps"`
	Streams          map[string]StreamStatus `json:"streams,omitempty"`
	SourcesOk        map[string]int          `json:"sources_ok"`

	Totals struct {
		TxBytes  uint64 `json:"tx_bytes"`
		RxBytes  uint64 `json:"rx_bytes"`
		Sessions uint64 `json:"sessions"`
		Yields   uint64 `json:"yields"`
	} `json:"totals"`

	// Window reports the active time window in minutes (0..1440).
	// InWindow is computed by the daemon (which owns the correct
	// timezone) so CLI/LuCI never re-derive it from their own clock.
	Window struct {
		Enabled  bool `json:"enabled"`
		Start    int  `json:"start"`
		End      int  `json:"end"`
		InWindow bool `json:"in_window"`
	} `json:"window"`

	Stats *StatsSummary `json:"stats,omitempty"`

	LastYield *Yield `json:"last_yield,omitempty"`

	AccountingOK   bool `json:"accounting_ok"`
	FlowOffloading bool `json:"flow_offloading"`
}

// Now stamps the snapshot with the current time.
func (s *Snapshot) Now() {
	s.Time = time.Now().Format("2006-01-02 15:04:05")
}

// Read loads a status document.
func Read(path string) (*Snapshot, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var snapshot Snapshot
	if err := json.Unmarshal(data, &snapshot); err != nil {
		return nil, err
	}
	return &snapshot, nil
}

// Write atomically updates the status document via tmp+rename.
func Write(path string, snapshot *Snapshot) error {
	snapshot.Now()
	data, err := json.Marshal(snapshot)
	if err != nil {
		return err
	}
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o755); err != nil {
		return err
	}
	tmp, err := os.CreateTemp(dir, ".status-*.json")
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
	return os.Rename(name, path)
}
