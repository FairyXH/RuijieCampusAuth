package engine

import (
	"context"
	"fmt"
	"os"
	"strings"
	"time"

	"netalive/internal/accounting"
	"netalive/internal/config"
	"netalive/internal/netdev"
	"netalive/internal/probe"
	"netalive/internal/stats"
	"netalive/internal/statusfile"
	"netalive/internal/streamer"
	"netalive/internal/version"
)

// States of the keep-alive state machine.
const (
	StateDisabled = "disabled"
	StateWatch    = "watch"
	StateProbing  = "probing"
	StateActive   = "active"
	StateCooldown = "cooldown"
	StateBackoff  = "backoff"
	StateNoEgress = "noegress"
	StateError    = "error"
	StatePaused   = "paused"
)

const (
	directionDown = "down"
	directionUp   = "up"
)

// CounterReader reads the accounting counters.
type CounterReader interface {
	Read() (accounting.Counters, error)
}

// AccountInstaller manages the nft table.
type AccountInstaller interface {
	Ensure() error
	SyncEgress(devices []string) error
	Destroy() error
}

// ProbeOutcome carries the usable sources per direction after probing.
type ProbeOutcome struct {
	Usable map[string][]config.Source
}

// Deps bundles the injectable operations (real ones touch nft/ubus/the
// network; tests supply fakes).
type Deps struct {
	Reader    CounterReader
	Installer AccountInstaller
	Resolve   func(entries []string) []string
	RunProbe  func(ctx context.Context, cfg config.Config, dirs []string) ProbeOutcome
	RunStream func(ctx context.Context, direction string, src config.Source, keepBytesPerSec float64, report streamer.Reporter) error
}

// realDeps returns the production dependencies.
func realDeps() Deps {
	return Deps{
		Reader:    readerFunc(accounting.Read),
		Installer: &nftInstaller{},
		Resolve:   netdev.Resolve,
		RunProbe:  realProbe,
		RunStream: realStream,
	}
}

type readerFunc func() (accounting.Counters, error)

func (f readerFunc) Read() (accounting.Counters, error) { return f() }

type nftInstaller struct{}

func (nftInstaller) Ensure() error               { return accounting.Ensure() }
func (nftInstaller) SyncEgress(d []string) error { return accounting.SyncEgress(d) }
func (nftInstaller) Destroy() error              { return accounting.Destroy() }

func realProbe(ctx context.Context, cfg config.Config, dirs []string) ProbeOutcome {
	out := ProbeOutcome{Usable: map[string][]config.Source{}}
	for _, dir := range dirs {
		sources := cfg.EnabledSources(dir)
		if len(sources) == 0 {
			continue
		}
		keepBps := cfg.KeepMbps(dir) * 1e6
		// Probe a little above the cap so ranking has headroom, but
		// bound it: a 40 Mbps keep would otherwise probe at 80 Mbps per
		// source, which the link cannot sustain in parallel.
		probeBps := keepBps * 2
		if probeBps > 10e6 {
			probeBps = 10e6
		}
		opts := probe.Options{
			BytesPerSec: probeBps,
			Duration:    2 * time.Second,
			Stall:       6 * time.Second,
			Concurrency: 4,
		}
		results := probe.All(ctx, dir, sources, opts)
		// Only drop dead sources: keep_* is a ceiling, not a promise.
		out.Usable[dir] = probe.Usable(results, cfg.ProbeMinMbps*1e6)
	}
	return out
}

func realStream(ctx context.Context, direction string, src config.Source, keepBytesPerSec float64, report streamer.Reporter) error {
	opts := streamer.Options{
		Direction:   direction,
		Name:        src.Name,
		URL:         src.URL,
		Method:      src.Method,
		BytesPerSec: keepBytesPerSec,
	}
	if direction == directionUp {
		return streamer.RunUpload(ctx, opts, defaultBlockSource(ctx), report)
	}
	return streamer.RunDownload(ctx, opts, report)
}

// defaultBlockSource builds the shared random upload block.
func defaultBlockSource(ctx context.Context) *streamer.BlockSource {
	// 1 MiB is plenty to keep the on-wire pattern cycling at keep rates
	// in the low tens of Mbps, and halves the resident allocation
	// compared with 4 MiB on a memory-tight router.
	return streamer.NewBlockSource(ctx, 1024*1024, 60*time.Second)
}

// Engine is the keep-alive control loop. All fields are owned by the
// goroutine calling Run (or the test driving Tick).
type Engine struct {
	cfgPath    string
	statusPath string
	statsPath  string
	stats      *stats.Tracker
	dep        Deps
	log        Logger

	// Timing knobs, shrinkable in tests.
	Poll        time.Duration
	IdleConfirm int
	Cooldown    time.Duration
	// BaseBackoff / MaxBackoff drive the unlimited retry loop: the delay
	// doubles per consecutive failure and clamps at MaxBackoff.
	BaseBackoff time.Duration
	MaxBackoff  time.Duration

	cfg        config.Config
	cfgMtime   int64
	window     *accounting.Window
	lastCount  accounting.Counters
	egress     []string
	egressSync string

	state      string
	stateUntil time.Time
	idleStreak int
	message    string

	activeCtx    context.Context
	activeCancel context.CancelFunc
	runners      map[string]*dirRunner
	streamStatus map[string]statusfile.StreamStatus

	// Retry bookkeeping. attempts is the consecutive-failure count of the
	// whole session; dirAttempts/dirNext pace re-probing of a single
	// direction that died while the other one keeps running.
	attempts    int
	dirAttempts map[string]int
	dirNext     map[string]time.Time

	probeCtx context.CancelFunc
	probeCh  chan ProbeOutcome

	// repairCh carries the outcome of a single-direction repair probe
	// launched while the engine is already active.
	repairCh  chan ProbeOutcome
	repairDir string
	repairCtx context.CancelFunc

	totals struct {
		tx, rx, sessions, yields uint64
	}
	lastYield *statusfile.Yield

	accountingOK   bool
	flowOffloading bool
	errRetry       time.Time
}

// Logger is the minimal logging interface.
type Logger interface {
	Infof(format string, args ...interface{})
	Warnf(format string, args ...interface{})
	Errorf(format string, args ...interface{})
}

// StdLogger writes to stdout for procd/logd.
type StdLogger struct{}

func (StdLogger) Infof(format string, args ...interface{}) {
	fmt.Printf("[info] "+format+"\n", args...)
}
func (StdLogger) Warnf(format string, args ...interface{}) {
	fmt.Printf("[warn] "+format+"\n", args...)
}
func (StdLogger) Errorf(format string, args ...interface{}) {
	fmt.Printf("[err] "+format+"\n", args...)
}

// New builds an engine with production dependencies.
func New(cfgPath, statusPath, statsPath string, log Logger) *Engine {
	return &Engine{
		cfgPath:      cfgPath,
		statusPath:   statusPath,
		statsPath:    statsPath,
		stats:        stats.Load(statsPath),
		dep:          realDeps(),
		log:          log,
		Poll:         2 * time.Second,
		IdleConfirm:  3,
		Cooldown:     5 * time.Second,
		BaseBackoff:  2 * time.Second,
		MaxBackoff:   64 * time.Second,
		window:       accounting.NewWindow(4),
		runners:      map[string]*dirRunner{},
		streamStatus: map[string]statusfile.StreamStatus{},
		dirAttempts:  map[string]int{},
		dirNext:      map[string]time.Time{},
		state:        StateDisabled,
	}
}

// backoffFor returns the delay before retry number attempt (1-based):
// 2s, 4s, 8s, 16s, 32s, 64s, 64s... There is no retry limit — the loop
// runs until it succeeds.
func (e *Engine) backoffFor(attempt int) time.Duration {
	base := e.BaseBackoff
	if base <= 0 {
		base = 2 * time.Second
	}
	max := e.MaxBackoff
	if max <= 0 {
		max = 64 * time.Second
	}
	if attempt < 1 {
		attempt = 1
	}
	d := base
	for i := 1; i < attempt; i++ {
		if d >= max {
			return max
		}
		d *= 2
	}
	if d > max {
		d = max
	}
	return d
}

// Init loads config and installs the accounting table. Run calls it
// once before the tick loop; tests may call it directly.
func (e *Engine) Init() {
	cfg, err := config.Load(e.cfgPath)
	if err != nil {
		e.log.Warnf("读取配置失败: %v，使用默认值", err)
	}
	e.cfg = cfg
	e.cfgMtime, _ = config.Mtime(e.cfgPath)
	if e.cfg.BackoffBase > 0 {
		e.BaseBackoff = time.Duration(e.cfg.BackoffBase * float64(time.Second))
	}
	if e.cfg.BackoffMax > 0 {
		e.MaxBackoff = time.Duration(e.cfg.BackoffMax * float64(time.Second))
	}
	e.flowOffloading = detectFlowOffloading()
	if e.flowOffloading {
		e.log.Warnf("firewall flow_offloading 已开启：转发流量将绕过 netfilter，other 统计会偏低")
	}
	if err := e.dep.Installer.Ensure(); err != nil {
		e.state = StateError
		e.message = fmt.Sprintf("初始化 nft 计数表失败: %v", err)
		e.log.Errorf("%s", e.message)
		return
	}
	e.accountingOK = true
}

// Run drives the loop until ctx is done, cleaning up on exit.
func (e *Engine) Run(ctx context.Context) error {
	e.Init()
	defer e.shutdown()

	ticker := time.NewTicker(e.Poll)
	defer ticker.Stop()
	e.Tick(ctx)

	for {
		select {
		case <-ctx.Done():
			return nil
		case <-ticker.C:
			e.Tick(ctx)
		}
	}
}

func (e *Engine) shutdown() {
	e.stopStreams()
	e.abortProbe()
	if err := e.stats.Save(); err != nil {
		e.log.Warnf("保存流量统计失败: %v", err)
	}
	_ = e.dep.Installer.Destroy()
	e.log.Infof("netalive 已停止，计数表已清理")
}

// Tick runs one poll cycle: config reload, egress sync, counter read,
// state machine step, status write, throttled stats persistence.
// Exported for deterministic tests.
func (e *Engine) Tick(ctx context.Context) {
	e.reloadConfig()
	e.syncEgress()
	e.readCounters()
	e.step(ctx)
	e.writeStatus()
	e.stats.MaybeSave(30 * time.Minute)
}

// reloadConfig hot-reloads UCI changes.
func (e *Engine) reloadConfig() {
	mtime, ok := config.Mtime(e.cfgPath)
	if !ok || mtime == e.cfgMtime {
		return
	}
	e.cfgMtime = mtime
	cfg, err := config.Load(e.cfgPath)
	if err != nil {
		e.log.Warnf("重载配置失败: %v，保留旧配置", err)
		return
	}
	e.cfg = cfg
	e.flowOffloading = detectFlowOffloading()
	e.stopStreams()
	e.abortProbe()
	e.state = StateWatch
	e.idleStreak = 0
	e.message = "配置已重载"
	e.log.Infof("配置已重载 (enabled=%v idle=%.1fMbps keep↓%.1f keep↑%.1f)",
		cfg.Enabled, cfg.IdleMbps, cfg.KeepDownMbps, cfg.KeepUpMbps)
}

// syncEgress resolves and updates the egress device set.
func (e *Engine) syncEgress() {
	devices := e.dep.Resolve(e.cfg.Egress)
	key := fmt.Sprintf("%v", devices)
	e.egress = devices
	if e.accountingOK && key != e.egressSync {
		if err := e.dep.Installer.SyncEgress(devices); err != nil {
			e.log.Warnf("同步出口设备失败: %v", err)
			return
		}
	}
	e.egressSync = key
}

// readCounters polls the counters and maintains the window and totals.
func (e *Engine) readCounters() {
	if !e.accountingOK {
		return
	}
	counters, err := e.dep.Reader.Read()
	if err != nil {
		e.log.Errorf("读取计数器失败: %v —— 停止流量并进入错误态", err)
		e.stopStreams()
		e.state = StateError
		e.message = fmt.Sprintf("读取计数器失败: %v", err)
		e.accountingOK = false
		e.errRetry = time.Now().Add(10 * time.Second)
		return
	}
	var txDelta, rxDelta uint64
	if counters.SelfTx >= e.lastCount.SelfTx {
		txDelta = counters.SelfTx - e.lastCount.SelfTx
		e.totals.tx += txDelta
	}
	if counters.SelfRx >= e.lastCount.SelfRx {
		rxDelta = counters.SelfRx - e.lastCount.SelfRx
		e.totals.rx += rxDelta
	}
	if txDelta > 0 || rxDelta > 0 {
		e.stats.Add(txDelta, rxDelta, time.Now())
	}
	e.lastCount = counters
	e.window.Push(time.Now(), counters)
}

// enabledDirs returns the directions switched on in config.
func (e *Engine) enabledDirs() []string {
	var dirs []string
	if e.cfg.EnableDown {
		dirs = append(dirs, directionDown)
	}
	if e.cfg.EnableUp {
		dirs = append(dirs, directionUp)
	}
	return dirs
}

// idleBps is the busy threshold in bits per second.
func (e *Engine) idleBps() float64 {
	return e.cfg.IdleMbps * 1e6
}

// inWindow reports whether the given moment is inside the configured
// active window. A window may wrap midnight; start == end means the
// window covers the whole day.
func inWindow(at time.Time, start, end int) bool {
	if start == end {
		return true
	}
	m := at.Hour()*60 + at.Minute()
	if start < end {
		return m >= start && m < end
	}
	return m >= start || m < end
}

// step advances the state machine.
func (e *Engine) step(ctx context.Context) {
	// The time window gates every traffic-generating state; outside it
	// the engine parks in paused and touches nothing.
	if e.cfg.Enabled && e.cfg.WindowEnabled && !inWindow(time.Now(), e.cfg.WindowStart, e.cfg.WindowEnd) {
		switch e.state {
		case StateWatch, StateProbing, StateActive, StateCooldown, StateBackoff:
			e.stopStreams()
			e.abortProbe()
			e.enter(StatePaused, "时间段外（"+e.cfg.WindowText()+"），暂停")
			return
		}
	} else if e.state == StatePaused {
		e.enter(StateWatch, "进入时间段，恢复监测")
	}

	switch e.state {
	case StateDisabled:
		if e.cfg.Enabled {
			e.enter(StateWatch, "已启用，等待空闲")
		} else {
			e.message = "未启用"
		}

	case StatePaused:
		if !e.cfg.Enabled {
			e.enter(StateDisabled, "未启用")
		} else {
			e.message = "时间段外（" + e.cfg.WindowText() + "），暂停"
		}

	case StateWatch:
		if !e.cfg.Enabled {
			e.enter(StateDisabled, "未启用")
			return
		}
		if len(e.egress) == 0 {
			e.enter(StateNoEgress, "出口接口不存在，等待接口上线")
			return
		}
		dirs := e.enabledDirs()
		if len(dirs) == 0 {
			e.message = "上行与下行开关均已关闭"
			return
		}
		var missing []string
		for _, dir := range dirs {
			if len(e.cfg.EnabledSources(dir)) == 0 {
				missing = append(missing, dir)
			}
		}
		if len(missing) == len(dirs) {
			e.message = "没有可用的测速源"
			e.idleStreak = 0
			return
		}
		if e.window.OtherCombined() < e.idleBps() {
			e.idleStreak++
		} else {
			e.idleStreak = 0
		}
		e.message = fmt.Sprintf("监测中（空闲连续 %d/%d，其他流量 %.2f Mbps）",
			e.idleStreak, e.IdleConfirm, e.window.OtherCombined()/1e6)
		if e.idleStreak >= e.IdleConfirm {
			e.startProbe(ctx)
		}

	case StateNoEgress:
		if !e.cfg.Enabled {
			e.enter(StateDisabled, "未启用")
			return
		}
		if len(e.egress) > 0 {
			e.enter(StateWatch, "出口接口恢复")
		}

	case StateProbing:
		if !e.cfg.Enabled {
			e.abortProbe()
			e.enter(StateDisabled, "未启用")
			return
		}
		if e.window.OtherCombined() >= e.idleBps() {
			e.abortProbe()
			e.yield("探测期间出现其他流量")
			return
		}
		select {
		case outcome := <-e.probeCh:
			e.probeCh = nil
			e.probeCtx = nil
			usable := 0
			for _, list := range outcome.Usable {
				usable += len(list)
			}
			if usable == 0 {
				e.enter(StateBackoff, "全部测速源不可用，等待重试")
				return
			}
			e.startActive(ctx, outcome)
		default:
		}

	case StateActive:
		if !e.cfg.Enabled {
			e.stopStreams()
			e.enter(StateDisabled, "未启用")
			return
		}
		if e.window.OtherInstant() >= e.idleBps() {
			e.stopStreams()
			e.yield("其他设备流量超过空闲下限")
			return
		}
		// A direction whose sources all failed is retired on its own:
		// the other direction keeps streaming and the failed one is
		// re-probed on an exponential schedule.
		for dir, r := range e.runners {
			if !r.dead() {
				continue
			}
			r.join(time.Now())
			delete(e.runners, dir)
			delete(e.streamStatus, dir)
			e.dirAttempts[dir]++
			delay := e.backoffFor(e.dirAttempts[dir])
			e.dirNext[dir] = time.Now().Add(delay)
			e.log.Warnf("方向 %s 的源已耗尽，%s 后重试（第 %d 次）", dir, delay, e.dirAttempts[dir])
		}
		if len(e.runners) == 0 {
			e.stopStreams()
			e.enter(StateBackoff, "两个方向的测速源均不可用，等待重试")
			return
		}
		e.handleRepair(ctx)
		e.collectStreamStats()
		e.message = fmt.Sprintf("保持中（其他流量 %.2f Mbps / 下限 %.1f）%s",
			e.window.OtherInstant()/1e6, e.cfg.IdleMbps, e.retryHint())

	case StateCooldown:
		if time.Now().After(e.stateUntil) {
			e.enter(StateWatch, "冷却结束，继续监测")
		}

	case StateBackoff:
		if time.Now().After(e.stateUntil) {
			e.enter(StateWatch, "退避结束，重新探测")
			// The line was idle when we failed; skip the confirmation
			// dwell and probe on the next tick.
			e.idleStreak = e.IdleConfirm
		}

	case StateError:
		if !e.accountingOK && time.Now().After(e.errRetry) {
			if err := e.dep.Installer.Ensure(); err != nil {
				e.message = fmt.Sprintf("初始化 nft 计数表失败: %v", err)
				e.errRetry = time.Now().Add(10 * time.Second)
				return
			}
			e.accountingOK = true
			e.lastCount = accounting.Counters{}
			e.window = accounting.NewWindow(4)
			e.enter(StateWatch, "计数表恢复")
		}
	}
}

func (e *Engine) enter(state, message string) {
	if e.state != state {
		e.log.Infof("状态 %s → %s：%s", e.state, state, message)
	}
	e.state = state
	e.message = message
	e.stateUntil = time.Now().Add(e.Cooldown)
	if state == StateBackoff {
		e.attempts++
		delay := e.backoffFor(e.attempts)
		e.stateUntil = time.Now().Add(delay)
		e.log.Warnf("重试 %d 次未成功，%s 后再试（上限 %s，无次数限制）",
			e.attempts, delay, e.MaxBackoff)
	}
	if state == StateWatch {
		e.idleStreak = 0
	}
}

// startProbe launches the probe goroutine.
func (e *Engine) startProbe(ctx context.Context) {
	dirs := e.enabledDirs()
	probeCtx, cancel := context.WithCancel(ctx)
	e.probeCtx = cancel
	ch := make(chan ProbeOutcome, 1)
	e.probeCh = ch
	cfg := e.cfg
	runProbe := e.dep.RunProbe
	go func() {
		outcome := runProbe(probeCtx, cfg, dirs)
		select {
		case ch <- outcome:
		default:
		}
	}()
	e.enter(StateProbing, "探测测速源…")
}

func (e *Engine) abortProbe() {
	if e.probeCtx != nil {
		e.probeCtx()
		e.probeCtx = nil
	}
	e.probeCh = nil
}

// startActive launches one runner per direction with usable sources.
func (e *Engine) startActive(ctx context.Context, outcome ProbeOutcome) {
	activeCtx, cancel := context.WithCancel(ctx)
	e.activeCtx, e.activeCancel = activeCtx, cancel
	e.attempts = 0
	e.dirAttempts = map[string]int{}
	e.dirNext = map[string]time.Time{}
	cfg := e.cfg
	for dir, sources := range outcome.Usable {
		if len(sources) == 0 || !cfg.DirectionEnabled(dir) {
			continue
		}
		r := newDirRunner(dir, sources, cfg.KeepMbps(dir)*1e6/8, e.dep.RunStream, e.log)
		e.runners[dir] = r
		go r.run(activeCtx)
		e.totals.sessions++
	}
	if len(e.runners) == 0 {
		cancel()
		e.enter(StateBackoff, "没有可用方向的测速源")
		return
	}
	// A direction that produced no usable source during the main probe
	// has no runner to notice its death, so seed its retry schedule
	// here — otherwise it would sit idle until the next full probe.
	for _, dir := range []string{directionDown, directionUp} {
		if !cfg.DirectionEnabled(dir) || len(e.cfg.EnabledSources(dir)) == 0 {
			continue
		}
		if _, running := e.runners[dir]; running {
			continue
		}
		e.dirAttempts[dir] = 1
		delay := e.backoffFor(1)
		e.dirNext[dir] = time.Now().Add(delay)
		e.log.Warnf("方向 %s 暂无可用源，%s 后开始重试（无次数上限）", dir, delay)
	}
	e.enter(StateActive, "开始保持活跃")
}

// stopStreams cancels and joins the runners. The per-direction stream
// status is cleared so the status document never shows stale rates of
// a session that is no longer running.
func (e *Engine) stopStreams() {
	if e.activeCancel == nil {
		return
	}
	e.activeCancel()
	e.activeCtx, e.activeCancel = nil, nil
	deadline := time.Now().Add(3 * time.Second)
	for _, r := range e.runners {
		r.join(deadline)
	}
	e.runners = map[string]*dirRunner{}
	e.streamStatus = map[string]statusfile.StreamStatus{}
}

func (e *Engine) yield(reason string) {
	e.totals.yields++
	e.lastYield = &statusfile.Yield{
		Time:   time.Now().Format("2006-01-02 15:04:05"),
		Reason: reason,
	}
	e.enter(StateCooldown, "已让行："+reason)
	e.log.Infof("让行：%s", reason)
}

// collectStreamStats snapshots runner progress for the status document.
func (e *Engine) collectStreamStats() {
	for dir, r := range e.runners {
		name, url, bps := r.progress()
		e.streamStatus[dir] = statusfile.StreamStatus{Name: name, URL: url, AchievedBps: bps}
	}
}

// writeStatus serializes the current state.
func (e *Engine) writeStatus() {
	selfTx, selfRx, otherTx, otherRx := e.window.Rates()
	snap := &statusfile.Snapshot{
		Version:          version.Version,
		State:            e.state,
		Message:          e.message,
		Enabled:          e.cfg.Enabled,
		Egress:           e.egress,
		OtherCombinedBps: e.window.OtherCombined(),
		IdleThresholdBps: e.idleBps(),
		KeepDownBps:      e.cfg.KeepDownMbps * 1e6,
		KeepUpBps:        e.cfg.KeepUpMbps * 1e6,
		Rates: statusfile.Rates{
			SelfTx: selfTx, SelfRx: selfRx,
			OtherTx: otherTx, OtherRx: otherRx,
		},
		Streams:        e.snapshotStreams(),
		SourcesOk:      e.sourcesOk(),
		LastYield:      e.lastYield,
		AccountingOK:   e.accountingOK,
		FlowOffloading: e.flowOffloading,
	}
	// tx/rx come from the persistent tracker so they survive a restart —
	// otherwise the "totals" line looks wiped after every upgrade.
	// sessions/yields stay per-process: they describe runs.
	_, _, _, persistent := e.stats.Snapshot(time.Now())
	snap.Totals.TxBytes = persistent.Tx
	snap.Totals.RxBytes = persistent.Rx
	snap.Totals.Sessions = e.totals.sessions
	snap.Totals.Yields = e.totals.yields
	snap.Window.Enabled = e.cfg.WindowEnabled
	snap.Window.Start = e.cfg.WindowStart
	snap.Window.End = e.cfg.WindowEnd
	snap.Window.InWindow = !e.cfg.WindowEnabled ||
		inWindow(time.Now(), e.cfg.WindowStart, e.cfg.WindowEnd)
	snap.Stats = e.statsSummary()
	if err := statusfile.Write(e.statusPath, snap); err != nil {
		e.log.Warnf("写状态文件失败: %v", err)
	}
}

// statsSummary maps the tracker buckets into the status document.
func (e *Engine) statsSummary() *statusfile.StatsSummary {
	day, week, month, total := e.stats.Snapshot(time.Now())
	convert := func(b stats.Bucket) statusfile.Bucket {
		return statusfile.Bucket{Key: b.Key, TxBytes: b.Tx, RxBytes: b.Rx}
	}
	return &statusfile.StatsSummary{
		Day:   convert(day),
		Week:  convert(week),
		Month: convert(month),
		Total: convert(total),
	}
}

func (e *Engine) snapshotStreams() map[string]statusfile.StreamStatus {
	out := map[string]statusfile.StreamStatus{}
	for dir, s := range e.streamStatus {
		out[dir] = s
	}
	return out
}

func (e *Engine) sourcesOk() map[string]int {
	return map[string]int{
		directionDown: len(e.cfg.EnabledSources(directionDown)),
		directionUp:   len(e.cfg.EnabledSources(directionUp)),
	}
}

// detectFlowOffloading checks whether firewall offloading would bypass
// the postrouting accounting hooks.
func detectFlowOffloading() bool {
	data, err := os.ReadFile("/etc/config/firewall")
	if err != nil {
		return false
	}
	inDefaults := false
	for _, raw := range strings.Split(string(data), "\n") {
		line := strings.TrimSpace(raw)
		if line == "" {
			continue
		}
		if strings.HasPrefix(line, "config") {
			inDefaults = strings.Contains(line, "defaults")
			continue
		}
		if inDefaults && strings.HasPrefix(line, "option") {
			if strings.Contains(line, "flow_offloading") &&
				(strings.Contains(line, "'1'") || strings.Contains(line, `"1"`)) {
				return true
			}
		}
	}
	return false
}

// retryHint appends the retry state of any retired direction to the
// active status message.
func (e *Engine) retryHint() string {
	hint := ""
	for dir, next := range e.dirNext {
		if _, running := e.runners[dir]; running {
			continue
		}
		wait := time.Until(next).Round(time.Second)
		if wait < 0 {
			wait = 0
		}
		hint += fmt.Sprintf("；%s 方向重试中(%s 后)", dir, wait)
	}
	return hint
}

// handleRepair consumes a finished repair probe and schedules the next
// one. A direction that died keeps being retried on its own exponential
// schedule while the surviving direction streams normally.
func (e *Engine) handleRepair(ctx context.Context) {
	if e.repairCh != nil {
		select {
		case outcome := <-e.repairCh:
			dir := e.repairDir
			e.repairCh, e.repairCtx, e.repairDir = nil, nil, ""
			if len(outcome.Usable[dir]) > 0 {
				r := newDirRunner(dir, outcome.Usable[dir],
					e.cfg.KeepMbps(dir)*1e6/8, e.dep.RunStream, e.log)
				e.runners[dir] = r
				if e.activeCtx != nil {
					go r.run(e.activeCtx)
				}
				delete(e.dirNext, dir)
				e.dirAttempts[dir] = 0
				e.totals.sessions++
				e.log.Infof("方向 %s 重试成功，恢复出流", dir)
			} else {
				e.dirAttempts[dir]++
				delay := e.backoffFor(e.dirAttempts[dir])
				e.dirNext[dir] = time.Now().Add(delay)
				e.log.Warnf("方向 %s 重试失败，%s 后再试（第 %d 次）", dir, delay, e.dirAttempts[dir])
			}
		default:
		}
	}
	if e.repairCh != nil || e.activeCtx == nil {
		return
	}
	for dir, next := range e.dirNext {
		if _, running := e.runners[dir]; running {
			continue
		}
		if time.Now().Before(next) {
			continue
		}
		e.startRepair(ctx, dir)
		return
	}
}

// startRepair probes a single direction in the background.
func (e *Engine) startRepair(ctx context.Context, dir string) {
	if !e.cfg.DirectionEnabled(dir) {
		return
	}
	probeCtx, cancel := context.WithCancel(ctx)
	ch := make(chan ProbeOutcome, 1)
	e.repairCh, e.repairCtx, e.repairDir = ch, cancel, dir
	runProbe := e.dep.RunProbe
	cfg := e.cfg
	go func() {
		outcome := runProbe(probeCtx, cfg, []string{dir})
		select {
		case ch <- outcome:
		default:
		}
	}()
	e.log.Infof("方向 %s 开始重试探测", dir)
}
