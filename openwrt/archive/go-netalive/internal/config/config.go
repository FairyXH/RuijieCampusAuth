package config

import (
	"fmt"
	"os"
	"sort"
	"strconv"
	"strings"
)

// DefaultPath is the OpenWrt UCI configuration file.
const DefaultPath = "/etc/config/netalive"

// Source is one UCI `config downsource` / `config upsource` section.
// Upload sources need an endpoint that swallows a long chunked POST;
// download sources are plain GET targets whose body is discarded.
type Source struct {
	Section string
	Name    string
	URL     string
	// Method overrides the HTTP verb for upload sources (default POST).
	// Not exposed in LuCI; escape hatch for odd servers only.
	Method  string
	Enabled bool
}

// Config is the daemon configuration read from UCI.
type Config struct {
	Enabled bool

	// IdleMbps is the busy threshold: when combined non-self egress
	// traffic (tx+rx) stays below it, the network counts as idle.
	IdleMbps float64

	// KeepDownMbps / KeepUpMbps are the hard rate caps applied while
	// keep-alive traffic runs.
	KeepDownMbps float64
	KeepUpMbps   float64

	EnableDown bool
	EnableUp   bool

	// WindowEnabled gates keep-alive to a time window.
	WindowEnabled bool
	WindowStart   int
	WindowEnd     int

	// BackoffBase / BackoffMax pace the unlimited retry loop (seconds).
	BackoffBase float64
	BackoffMax  float64

	// ProbeMinMbps is the dead-source floor applied after probing.
	// It is deliberately low: keep_* is an upper bound, so a source
	// that moves traffic below it is still useful.
	ProbeMinMbps float64

	// Egress entries are logical UCI interface names (wan, wwan, ...) or
	// raw netdev names. The daemon resolves them to devices every cycle.
	Egress []string

	DownSources []Source
	UpSources   []Source
}

// Default returns the shipped defaults.
func Default() Config {
	return Config{
		Enabled:       false,
		IdleMbps:      1,
		KeepDownMbps:  2,
		KeepUpMbps:    1,
		EnableDown:    true,
		EnableUp:      true,
		WindowEnabled: false,
		WindowStart:   0,
		WindowEnd:     1440,
		ProbeMinMbps:  0.5,
		BackoffBase:   2,
		BackoffMax:    64,
		Egress:        []string{"wan"},
	}
}

// Load reads and parses the UCI file. A missing file yields defaults.
func Load(path string) (Config, error) {
	data, err := os.ReadFile(path)
	if os.IsNotExist(err) {
		return Default(), nil
	}
	if err != nil {
		return Default(), err
	}
	return Parse(string(data))
}

// Parse parses the subset of UCI used by this package, in the same
// line-oriented style as ruijie-auth's config parser.
func Parse(data string) (Config, error) {
	cfg := Default()
	cfg.Egress = nil
	global := false
	var current *Source

	for _, raw := range strings.Split(data, "\n") {
		line := strings.TrimSpace(raw)
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		fields := strings.Fields(line)
		if len(fields) < 2 {
			continue
		}
		switch fields[0] {
		case "config":
			typ := fields[1]
			name := ""
			if len(fields) > 2 {
				name = unquote(strings.Join(fields[2:], " "))
			}
			global = false
			current = nil
			switch typ {
			case "netalive":
				global = true
			case "downsource", "upsource":
				target := &cfg.DownSources
				if typ == "upsource" {
					target = &cfg.UpSources
				}
				*target = append(*target, Source{Section: name, Enabled: true})
				current = &(*target)[len(*target)-1]
			}
		case "option", "list":
			key := fields[1]
			value := ""
			if len(fields) > 2 {
				value = unquote(strings.Join(fields[2:], " "))
			}
			if current != nil {
				applySourceOption(current, key, value)
			} else if global {
				applyGlobalOption(&cfg, key, value)
			}
		}
	}

	if len(cfg.Egress) == 0 {
		cfg.Egress = []string{"wan"}
	}
	return cfg, nil
}

// EnabledSources returns the enabled sources of one direction, sorted by
// UCI order (which is the user's priority order).
func (c Config) EnabledSources(direction string) []Source {
	sources := c.DownSources
	if direction == "up" {
		sources = c.UpSources
	}
	out := make([]Source, 0, len(sources))
	for _, s := range sources {
		if s.Enabled {
			out = append(out, s)
		}
	}
	return out
}

// Clone returns a deep copy, used when the daemon hot-reloads config.
func (c Config) Clone() Config {
	out := c
	out.Egress = append([]string(nil), c.Egress...)
	out.DownSources = append([]Source(nil), c.DownSources...)
	out.UpSources = append([]Source(nil), c.UpSources...)
	return out
}

// DirectionEnabled reports whether a direction is switched on in config.
func (c Config) DirectionEnabled(direction string) bool {
	if direction == "up" {
		return c.EnableUp
	}
	return c.EnableDown
}

// KeepMbps returns the keep-alive rate cap of a direction in Mbps.
func (c Config) KeepMbps(direction string) float64 {
	if direction == "up" {
		return c.KeepUpMbps
	}
	return c.KeepDownMbps
}

func applyGlobalOption(cfg *Config, key, value string) {
	switch key {
	case "enabled":
		cfg.Enabled = boolValue(value)
	case "idle":
		cfg.IdleMbps = floatValue(value, cfg.IdleMbps)
	case "keep_down":
		cfg.KeepDownMbps = floatValue(value, cfg.KeepDownMbps)
	case "keep_up":
		cfg.KeepUpMbps = floatValue(value, cfg.KeepUpMbps)
	case "enable_down":
		cfg.EnableDown = boolValue(value)
	case "enable_up":
		cfg.EnableUp = boolValue(value)
	case "window_enabled":
		cfg.WindowEnabled = boolValue(value)
	case "window_start":
		cfg.WindowStart = clampMinutes(intValue(value, cfg.WindowStart))
	case "window_end":
		cfg.WindowEnd = clampMinutes(intValue(value, cfg.WindowEnd))
	case "backoff_base":
		cfg.BackoffBase = floatValue(value, cfg.BackoffBase)
	case "backoff_max":
		cfg.BackoffMax = floatValue(value, cfg.BackoffMax)
	case "probe_min":
		cfg.ProbeMinMbps = floatValue(value, cfg.ProbeMinMbps)
	case "egress":
		// `option egress 'wan wwan'` and `list egress 'wwan'` both work.
		for _, item := range strings.Fields(value) {
			if item != "" {
				cfg.Egress = append(cfg.Egress, item)
			}
		}
	}
}

func applySourceOption(s *Source, key, value string) {
	switch key {
	case "name":
		s.Name = value
	case "url":
		s.URL = value
	case "method":
		s.Method = strings.ToUpper(strings.TrimSpace(value))
	case "enabled":
		s.Enabled = boolValue(value)
	}
}

// Mtime returns the config file modification time for hot-reload checks.
func Mtime(path string) (int64, bool) {
	info, err := os.Stat(path)
	if err != nil {
		return 0, false
	}
	return info.ModTime().UnixNano(), true
}

// SortSourcesByName orders sources lexically, for stable status output.
func SortSourcesByName(sources []Source) {
	sort.Slice(sources, func(i, j int) bool {
		return sources[i].Name < sources[j].Name
	})
}

func unquote(value string) string {
	value = strings.TrimSpace(value)
	if len(value) >= 2 {
		if (value[0] == '\'' && value[len(value)-1] == '\'') ||
			(value[0] == '"' && value[len(value)-1] == '"') {
			value = value[1 : len(value)-1]
		}
	}
	value = strings.ReplaceAll(value, `'\''`, `'`)
	return value
}

func boolValue(value string) bool {
	switch strings.ToLower(strings.TrimSpace(value)) {
	case "1", "true", "yes", "on":
		return true
	default:
		return false
	}
}

func floatValue(value string, fallback float64) float64 {
	parsed, err := strconv.ParseFloat(strings.TrimSpace(value), 64)
	if err != nil {
		return fallback
	}
	return parsed
}

func intValue(value string, fallback int) int {
	parsed, err := strconv.Atoi(strings.TrimSpace(value))
	if err != nil {
		return fallback
	}
	return parsed
}

// clampMinutes keeps a time-of-day minute in 0..1440.
func clampMinutes(v int) int {
	if v < 0 {
		return 0
	}
	if v > 1440 {
		return 1440
	}
	return v
}

// FormatClock renders minutes since midnight as HH:MM for status
// output. The upper bound renders as 24:00 so a window ending at
// midnight reads naturally.
func FormatClock(minutes int) string {
	if minutes >= 1440 {
		return "24:00"
	}
	if minutes < 0 {
		minutes = 0
	}
	return fmt.Sprintf("%02d:%02d", minutes/60, minutes%60)
}

// WindowText renders "HH:MM-HH:MM" for logs and status messages.
func (c Config) WindowText() string {
	return FormatClock(c.WindowStart) + "-" + FormatClock(c.WindowEnd)
}

// ComplementWindow returns the time range complementary to a pause
// window given in minutes since midnight. It keeps netalive running
// exactly when the campus authenticator is not paused.
//
// A pause of 00:00-06:00 yields 06:00-24:00; a pause of 22:00-06:00
// yields 06:00-22:00. ok is false when the pause covers the whole day,
// in which case netalive should simply stay disabled.
func ComplementWindow(pauseStart, pauseEnd int) (start, end int, ok bool) {
	pauseStart = clampMinutes(pauseStart)
	pauseEnd = clampMinutes(pauseEnd)
	switch {
	case pauseStart == pauseEnd:
		// The authenticator never pauses: nothing to complement.
		return 0, 1440, true
	case pauseStart == 0 && pauseEnd >= 1440:
		// Paused around the clock: no room left for keep-alive.
		return 0, 0, false
	case pauseStart == 0:
		return pauseEnd, 1440, true
	case pauseEnd == 0:
		return 0, pauseStart, true
	default:
		// Pause wraps midnight (e.g. 22:00-06:00); the kept-open range
		// sits between pauseEnd and pauseStart.
		return pauseEnd, pauseStart, true
	}
}
