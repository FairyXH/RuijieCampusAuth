package engine

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"netalive/internal/accounting"
	"netalive/internal/config"
	"netalive/internal/streamer"
)

// fakeReader serves scripted counter snapshots, one per Read call,
// repeating the last one when the script is exhausted.
type fakeReader struct {
	counters []accounting.Counters
	pos      int
	fail     bool
}

func (f *fakeReader) Read() (accounting.Counters, error) {
	if f.fail {
		return accounting.Counters{}, errors.New("nft gone")
	}
	if len(f.counters) == 0 {
		return accounting.Counters{}, nil
	}
	if f.pos >= len(f.counters) {
		return f.counters[len(f.counters)-1], nil
	}
	c := f.counters[f.pos]
	f.pos++
	return c, nil
}

// fakeInstaller records calls.
type fakeInstaller struct {
	ensureCalls  int
	syncCalls    int
	destroyCalls int
	lastEgress   []string
}

func (f *fakeInstaller) Ensure() error {
	f.ensureCalls++
	return nil
}

func (f *fakeInstaller) SyncEgress(d []string) error {
	f.syncCalls++
	f.lastEgress = d
	return nil
}

func (f *fakeInstaller) Destroy() error {
	f.destroyCalls++
	return nil
}

// fakeStream blocks like a healthy stream until ctx ends, returns the
// scripted errors first, and records every invocation.
type fakeStream struct {
	mu       sync.Mutex
	calls    []string
	nextErrs map[string][]error
}

func (f *fakeStream) call(ctx context.Context, direction string, src config.Source, keep float64, report streamer.Reporter) error {
	f.mu.Lock()
	f.calls = append(f.calls, direction+":"+src.Name)
	errs := f.nextErrs[src.Name]
	var err error
	if len(errs) > 0 {
		err = errs[0]
		f.nextErrs[src.Name] = errs[1:]
	}
	f.mu.Unlock()
	if err != nil {
		return err
	}
	report(streamer.Stats{Direction: direction, Name: src.Name, AchievedBps: 1_000_000})
	<-ctx.Done()
	return nil
}

func (f *fakeStream) callsFor(name string) int {
	f.mu.Lock()
	defer f.mu.Unlock()
	n := 0
	for _, c := range f.calls {
		if len(c) > len(name)+1 && c[len(c)-len(name)-1] == ':' && c[len(c)-len(name):] == name {
			n++
		}
	}
	return n
}

// testEngine wires an engine with fakes, fast timing, and a temp config.
func testEngine(t *testing.T, cfgText string, reader *fakeReader, installer *fakeInstaller, fs *fakeStream) (*Engine, context.Context) {
	t.Helper()
	dir := t.TempDir()
	cfgPath := filepath.Join(dir, "netalive")
	if err := os.WriteFile(cfgPath, []byte(cfgText), 0o600); err != nil {
		t.Fatal(err)
	}

	e := New(cfgPath, filepath.Join(dir, "status.json"), filepath.Join(dir, "stats.json"), discardLogger{})
	e.dep = Deps{
		Reader:    reader,
		Installer: installer,
		Resolve:   func([]string) []string { return []string{"eth0.2"} },
		RunProbe: func(ctx context.Context, cfg config.Config, dirs []string) ProbeOutcome {
			out := ProbeOutcome{Usable: map[string][]config.Source{}}
			out.Usable[directionDown] = []config.Source{
				{Name: "源A", URL: "http://a/", Enabled: true},
				{Name: "源B", URL: "http://b/", Enabled: true},
			}
			return out
		},
		RunStream: fs.call,
	}
	e.Poll = time.Millisecond
	e.IdleConfirm = 3
	// Non-zero so cooldown/backoff states are observable before the
	// next tick transitions out of them.
	e.Cooldown = 50 * time.Millisecond
	e.Init()
	// After Init: it applies the config's backoff values (2s/64s by
	// default), which would make the retry tests far too slow.
	e.BaseBackoff = 50 * time.Millisecond
	e.MaxBackoff = 400 * time.Millisecond
	return e, context.Background()
}

const testConfig = `
config netalive
    option enabled '1'
    option idle '1'
    option keep_down '2'
    option keep_up '1'

config downsource
    option name '源A'
    option url 'http://a/'
    option enabled '1'

config downsource
    option name '源B'
    option url 'http://b/'
    option enabled '1'
`

type discardLogger struct{}

func (discardLogger) Infof(string, ...interface{})  {}
func (discardLogger) Warnf(string, ...interface{})  {}
func (discardLogger) Errorf(string, ...interface{}) {}

// drive ticks the engine n times, leaving the scheduler a breath for
// the runner/probe goroutines between ticks.
func drive(e *Engine, ctx context.Context, n int) {
	for i := 0; i < n; i++ {
		e.Tick(ctx)
		time.Sleep(5 * time.Millisecond)
	}
}

// TestIdleToActive: enabled → 3 quiet ticks → probing tick → active,
// with one runner per usable direction and an egress sync.
func TestIdleToActive(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 1)
	if e.state != StateWatch {
		t.Fatalf("after first tick state=%s, want watch", e.state)
	}
	drive(e, ctx, 3) // idleStreak reaches 3 → probing
	if e.state != StateProbing {
		t.Fatalf("state=%s, want probing", e.state)
	}
	drive(e, ctx, 1) // probe outcome consumed → active
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}
	if fs.callsFor("源A") == 0 {
		t.Error("runner never started")
	}
	if installer.syncCalls == 0 || installer.lastEgress[0] != "eth0.2" {
		t.Errorf("egress sync = %v", installer.lastEgress)
	}
	if e.totals.sessions == 0 {
		t.Error("sessions not counted")
	}
	e.stopStreams()
}

// TestYieldOnBusy: while active, a spike of other traffic cancels the
// runners, counts a yield, and enters cooldown.
func TestYieldOnBusy(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 5)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}

	// Busy: other traffic jumps between polls → instant rate ≥ threshold.
	reader.counters = []accounting.Counters{
		{},
		{OtherTx: 4_000_000}, // 32 Mbit in one tick interval
	}
	drive(e, ctx, 2)
	if e.state != StateCooldown {
		t.Fatalf("state=%s msg=%s, want cooldown", e.state, e.message)
	}
	if e.totals.yields != 1 {
		t.Errorf("yields = %d", e.totals.yields)
	}
	if e.lastYield == nil || e.lastYield.Reason == "" {
		t.Error("last yield not recorded")
	}
	// Yielded streams must not leave stale stream status behind.
	if len(e.streamStatus) != 0 {
		t.Errorf("stream status survived a yield: %v", e.streamStatus)
	}
}

// TestNoOscillationFromSelfTraffic: self traffic alone must never trip
// the busy detector or leave active.
func TestNoOscillationFromSelfTraffic(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 5)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}

	// Self traffic keeps growing at a high rate; other stays zero.
	for i := 1; i <= 20; i++ {
		reader.counters = []accounting.Counters{{SelfTx: uint64(i) * 2_000_000, SelfRx: uint64(i) * 1_000_000}}
		e.Tick(ctx)
		if e.state != StateActive {
			t.Fatalf("tick %d: self traffic changed state to %s (%s)", i, e.state, e.message)
		}
	}
	e.stopStreams()
}

// TestRunnerRotatesAndBacksOff: per-source errors rotate through the
// list; when every source fails once the runner goes dead and the
// engine enters backoff.
func TestRunnerRotatesAndBacksOff(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{
		"源A": {errors.New("conn refused")},
		"源B": {errors.New("reset")},
	}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 5)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}
	// One failing pass through the source list, then the runner dies.
	drive(e, ctx, 3)
	if e.state != StateBackoff {
		t.Fatalf("state=%s msg=%s, want backoff", e.state, e.message)
	}
	if fs.callsFor("源A") < 1 || fs.callsFor("源B") < 1 {
		fs.mu.Lock()
		calls := append([]string(nil), fs.calls...)
		fs.mu.Unlock()
		t.Errorf("rotation incomplete: A=%d B=%d calls=%v", fs.callsFor("源A"), fs.callsFor("源B"), calls)
	}
}

// TestDisabledHolds: enabled=0 never starts streams.
func TestDisabledHolds(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, "config netalive\n option enabled '0'\n", reader, installer, fs)

	drive(e, ctx, 10)
	if e.state != StateDisabled {
		t.Errorf("state = %s, want disabled", e.state)
	}
	if len(fs.calls) != 0 {
		t.Error("streams started while disabled")
	}
}

// TestAccountingFailureFailClosed: a counter read error stops streams
// and enters the error state.
func TestAccountingFailureFailClosed(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 5)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}
	reader.fail = true
	e.Tick(ctx)
	if e.state != StateError {
		t.Fatalf("state=%s msg=%s, want error", e.state, e.message)
	}
	if e.accountingOK {
		t.Error("accountingOK should be false")
	}
}

// TestEgressSync: device changes propagate to the nft set.
func TestEgressSync(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)
	e.dep.Resolve = func([]string) []string { return []string{"usb0"} }

	e.Tick(ctx)
	if len(installer.lastEgress) != 1 || installer.lastEgress[0] != "usb0" {
		t.Errorf("egress sync = %v", installer.lastEgress)
	}
	_ = ctx
}

// TestNoEgress: an empty device list parks the engine instead of
// generating unmeasurable traffic.
func TestNoEgress(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)
	e.dep.Resolve = func([]string) []string { return nil }

	drive(e, ctx, 6)
	if e.state != StateNoEgress {
		t.Fatalf("state=%s, want noegress", e.state)
	}
	if len(fs.calls) != 0 {
		t.Error("streams started without egress")
	}
}

// TestConfigReloadStopsStreams: a config change while active tears the
// streams down and returns to watch.
func TestConfigReloadStopsStreams(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	drive(e, ctx, 5)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}
	time.Sleep(2 * time.Millisecond) // ensure mtime differs
	newCfg := "config netalive\n option enabled '1'\n option idle '9'\n" + testConfig[strings.Index(testConfig, "config downsource"):]
	if err := os.WriteFile(e.cfgPath, []byte(newCfg), 0o600); err != nil {
		t.Fatal(err)
	}
	e.Tick(ctx)
	if e.state != StateWatch {
		t.Fatalf("state=%s, want watch after reload", e.state)
	}
	if len(e.runners) != 0 {
		t.Error("runners survived a config reload")
	}
}

// TestWindowPausesOutsideAndResumes: a time window strictly in the
// future parks the engine in paused with no streams; widening the
// window over "now" resumes the full idle→probe→active path.
func TestWindowPausesOutsideAndResumes(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}

	nowMinute := time.Now().Hour()*60 + time.Now().Minute()
	futureStart := (nowMinute + 10) % 1440
	futureEnd := (futureStart + 10) % 1440
	cfg := "config netalive\n option enabled '1'\n option window_enabled '1'\n" +
		fmt.Sprintf(" option window_start '%d'\n option window_end '%d'\n", futureStart, futureEnd) +
		testConfig[strings.Index(testConfig, "config downsource"):]

	e, ctx := testEngine(t, cfg, reader, installer, fs)
	drive(e, ctx, 6)
	if e.state != StatePaused {
		t.Fatalf("state=%s msg=%s, want paused", e.state, e.message)
	}
	if len(fs.calls) != 0 {
		t.Error("streams started outside the time window")
	}

	// Widen the window to cover "now"; the reload picks it up.
	time.Sleep(2 * time.Millisecond)
	start := nowMinute - 5
	end := nowMinute + 5
	if start < 0 {
		start = 0
	}
	if end > 1440 {
		end = 1440
	}
	newCfg := "config netalive\n option enabled '1'\n option window_enabled '1'\n" +
		fmt.Sprintf(" option window_start '%d'\n option window_end '%d'\n", start, end) +
		testConfig[strings.Index(testConfig, "config downsource"):]
	if err := os.WriteFile(e.cfgPath, []byte(newCfg), 0o600); err != nil {
		t.Fatal(err)
	}
	drive(e, ctx, 6)
	if e.state != StateActive {
		t.Fatalf("state=%s msg=%s, want active inside the window", e.state, e.message)
	}
	e.stopStreams()
}

// TestInWindow covers the wrap semantics.
func TestInWindow(t *testing.T) {
	at := func(h, m int) time.Time {
		return time.Date(2026, 12, 3, h, m, 0, 0, time.Local)
	}
	cases := []struct {
		h, m, start, end int
		want             bool
	}{
		{9, 59, 540, 600, true},   // 09:00-10:00, last minute inside
		{10, 0, 540, 600, false},  // end-exclusive boundary
		{8, 59, 540, 600, false},  // before
		{9, 0, 540, 600, true},    // start-inclusive boundary
		{23, 30, 1320, 360, true}, // wrap 22:00-06:00
		{3, 0, 1320, 360, true},   // wrap early morning
		{12, 0, 1320, 360, false}, // midday outside wrap
		{5, 0, 300, 300, true},    // start == end: around the clock
		{15, 0, 300, 300, true},
	}
	for _, c := range cases {
		if got := inWindow(at(c.h, c.m), c.start, c.end); got != c.want {
			t.Errorf("inWindow(%02d:%02d, %d-%d) = %v, want %v", c.h, c.m, c.start, c.end, got, c.want)
		}
	}
}

// TestStatsAccumulateFromCounters: self counter deltas land in the
// day/week/month/total buckets.
func TestStatsAccumulateFromCounters(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)

	reader.counters = []accounting.Counters{
		{SelfTx: 1000, SelfRx: 2000},
		{SelfTx: 3000, SelfRx: 5000},
	}
	drive(e, ctx, 2)

	// Both polls contribute deltas (the first from the zero baseline,
	// since the counters start at zero with the table).
	day, week, month, total := e.stats.Snapshot(time.Now())
	if day.Tx != 3000 || day.Rx != 5000 {
		t.Errorf("day = %+v", day)
	}
	if week.Tx != 3000 || month.Rx != 5000 || total.Tx != 3000 {
		t.Errorf("week/month/total = %+v %+v %+v", week, month, total)
	}
}

// TestBackoffSchedule pins the retry ladder: 2s doubling to a 64s cap,
// with no upper bound on the number of attempts.
func TestBackoffSchedule(t *testing.T) {
	e := New("/dev/null", "/dev/null", "/dev/null", discardLogger{})
	e.BaseBackoff = 2 * time.Second
	e.MaxBackoff = 64 * time.Second
	want := []time.Duration{
		2 * time.Second, 4 * time.Second, 8 * time.Second,
		16 * time.Second, 32 * time.Second, 64 * time.Second,
		64 * time.Second, 64 * time.Second,
	}
	for i, expected := range want {
		if got := e.backoffFor(i + 1); got != expected {
			t.Errorf("backoffFor(%d) = %v, want %v", i+1, got, expected)
		}
	}
	// Retries never stop: attempt 1000 is still the cap.
	if got := e.backoffFor(1000); got != 64*time.Second {
		t.Errorf("backoffFor(1000) = %v", got)
	}
}

// TestDeadDirectionKeepsOtherRunning: when one direction exhausts its
// sources the other must keep streaming, and the failed one is retried
// on its own schedule.
func TestDeadDirectionKeepsOtherRunning(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{
		"up-src": {errors.New("conn refused"), errors.New("conn refused"),
			errors.New("conn refused"), errors.New("conn refused")},
	}}

	cfg := `
config netalive
    option enabled '1'
    option idle '100'
    option keep_down '2'
    option keep_up '1'

config downsource
    option name 'down-src'
    option url 'http://down/'
    option enabled '1'

config upsource
    option name 'up-src'
    option url 'http://up/'
    option enabled '1'
`
	e, ctx := testEngine(t, cfg, reader, installer, fs)
	// The session starts with both directions usable; every later
	// single-direction repair probe for "up" comes back empty, so the up
	// runner stays retired while down keeps streaming.
	e.dep.RunProbe = func(ctx context.Context, cfg config.Config, dirs []string) ProbeOutcome {
		out := ProbeOutcome{Usable: map[string][]config.Source{}}
		full := len(dirs) > 1
		for _, d := range dirs {
			switch {
			case d == directionDown:
				out.Usable[d] = []config.Source{{Name: "down-src", URL: "http://down/", Enabled: true}}
			case d == directionUp && full:
				out.Usable[d] = []config.Source{{Name: "up-src", URL: "http://up/", Enabled: true}}
			}
		}
		return out
	}

	drive(e, ctx, 6)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}

	// Let the up source fail through the whole list.
	drive(e, ctx, 20)
	if e.state != StateActive {
		t.Fatalf("state=%s msg=%s — a dead direction must not stop the healthy one",
			e.state, e.message)
	}
	if _, ok := e.runners[directionDown]; !ok {
		t.Error("down runner was retired along with up")
	}
	if _, ok := e.runners[directionUp]; ok {
		t.Error("up runner should have been retired")
	}
	if e.dirAttempts[directionUp] == 0 {
		t.Errorf("up direction has no retry attempt recorded (state=%s runners=%d dirAttempts=%v dirNext=%v upcalls=%d)",
			e.state, len(e.runners), e.dirAttempts, e.dirNext, fs.callsFor("up-src"))
	}
	e.stopStreams()
}

// TestBackoffIsUnbounded: repeated failures keep scheduling retries with
// a delay that clamps at MaxBackoff.
func TestBackoffIsUnbounded(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}
	e, ctx := testEngine(t, testConfig, reader, installer, fs)
	e.dep.RunProbe = func(ctx context.Context, cfg config.Config, dirs []string) ProbeOutcome {
		return ProbeOutcome{Usable: map[string][]config.Source{}} // nothing usable
	}

	// Each retry waits BaseBackoff doubling up to MaxBackoff, so the test
	// has to outwait those windows to observe the counter climbing.
	deadline := time.Now().Add(3 * time.Second)
	for time.Now().Before(deadline) {
		e.Tick(ctx)
		if e.attempts >= 4 {
			break
		}
		time.Sleep(30 * time.Millisecond)
	}
	if e.attempts < 4 {
		t.Fatalf("attempts = %d, expected the retry loop to keep advancing", e.attempts)
	}
	if delay := e.backoffFor(e.attempts); delay > e.MaxBackoff {
		t.Fatalf("delay %v exceeds max %v", delay, e.MaxBackoff)
	}
}

// TestDirectionWithoutSourceStillRetries: a direction whose probe found
// nothing usable gets no runner, so it must still be scheduled for
// retry and recover once a source comes back.
func TestDirectionWithoutSourceStillRetries(t *testing.T) {
	reader := &fakeReader{}
	installer := &fakeInstaller{}
	fs := &fakeStream{nextErrs: map[string][]error{}}

	cfg := `
config netalive
    option enabled '1'
    option idle '100'
    option keep_down '2'
    option keep_up '1'

config downsource
    option name 'down-src'
    option url 'http://down/'
    option enabled '1'

config upsource
    option name 'up-src'
    option url 'http://up/'
    option enabled '1'
`
	e, ctx := testEngine(t, cfg, reader, installer, fs)

	var mu sync.Mutex
	upProbes := 0
	e.dep.RunProbe = func(c context.Context, cfg config.Config, dirs []string) ProbeOutcome {
		out := ProbeOutcome{Usable: map[string][]config.Source{}}
		for _, d := range dirs {
			if d == directionDown {
				out.Usable[d] = []config.Source{{Name: "down-src", URL: "http://down/", Enabled: true}}
				continue
			}
			// The first up probe finds nothing; later repairs succeed.
			mu.Lock()
			upProbes++
			n := upProbes
			mu.Unlock()
			if n > 1 {
				out.Usable[d] = []config.Source{{Name: "up-src", URL: "http://up/", Enabled: true}}
			}
		}
		return out
	}

	// Reach active with down only; up must be queued for retry.
	drive(e, ctx, 6)
	if e.state != StateActive {
		t.Fatalf("state=%s, want active", e.state)
	}
	if _, ok := e.runners[directionUp]; ok {
		t.Fatal("up should have no runner yet")
	}
	if _, queued := e.dirNext[directionUp]; !queued {
		t.Fatal("up was not queued for retry")
	}

	// Let the retry fire; the source is available this time.
	drive(e, ctx, 60)
	if _, ok := e.runners[directionUp]; !ok {
		t.Fatalf("up did not recover (dirNext=%v attempts=%v)",
			e.dirNext, e.dirAttempts)
	}
	e.stopStreams()
}
