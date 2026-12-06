package main

import (
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"runtime/debug"
	"strconv"
	"strings"
	"syscall"
	"time"
	_ "time/tzdata"

	"netalive/internal/accounting"
	"netalive/internal/config"
	"netalive/internal/engine"
	"netalive/internal/netdev"
	"netalive/internal/nodes"
	"netalive/internal/probe"
	"netalive/internal/stats"
	"netalive/internal/statusfile"
	"netalive/internal/version"
)

const usageText = `netalive —— 校园网活跃保持守护

用法:
  netalive daemon                     常驻守护（procd 拉起）
  netalive status [--json]            查看运行状态
  netalive monitor                    实时观察四路计数速率（Ctrl-C 退出）
  netalive probe [选项]               现场探测测速源
  netalive nodes [选项]               从 speedtest.cn 节点池导入测速源
  netalive window [选项]              设置时间段（--from-auth 取认证器暂停的互补）
  netalive interfaces [--json]        列出可选出口接口
  netalive version                    版本

probe 选项:
  --direction down|up                 只测一个方向（默认两个都测）
  --url URL                           只测这个 URL（忽略列表）
  --mbps MBPS                         探测限速（默认 2×保持值）
  --seconds N                         每源采样秒数（默认 3）
  --json                              JSON 输出

nodes 选项:
  --csv URL[,URL...]                  节点池列表（留空=内置 CN+电信+联通+移动 合并）
  --direction down|up                 导入方向（默认 up）
  --probe N                           探测候选上限（0=全部）
  --keep N                            写入条数（默认 5）
  --seconds N                         每节点采样秒数（默认 2）
  --concurrency N                     并行探测数（默认 6）
  --dry                               只探测不写入
  --json                              JSON 输出
`

func main() {
	// Keep the resident heap bounded: this daemon shares a 256 MB router
	// with ua3f, zerotier, natfrp and friends. An explicit soft limit
	// makes the GC work harder as it approaches, instead of letting the
	// heap drift to 40-50 MB between collections.
	if os.Getenv("GOMEMLIMIT") == "" {
		debug.SetMemoryLimit(48 << 20)
	}

	if len(os.Args) < 2 {
		fmt.Fprint(os.Stderr, usageText)
		os.Exit(2)
	}
	switch os.Args[1] {
	case "version":
		fmt.Printf("netalive %s commit=%s %s\n", version.Version, version.Commit, time.Now().Format("2006-01-02"))
	case "daemon":
		runDaemon()
	case "status":
		runStatus(os.Args[2:])
	case "monitor":
		runMonitor()
	case "probe":
		runProbe(os.Args[2:])
	case "nodes":
		runNodes(os.Args[2:])
	case "window":
		runWindow(os.Args[2:])
	case "interfaces":
		runInterfaces(os.Args[2:])
	case "help", "-h", "--help":
		fmt.Print(usageText)
	default:
		fmt.Fprintf(os.Stderr, "未知命令: %s\n", os.Args[1])
		fmt.Fprint(os.Stderr, usageText)
		os.Exit(2)
	}
}

func runDaemon() {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	e := engine.New(config.DefaultPath, statusfile.DefaultPath, stats.DefaultPath, engine.StdLogger{})
	if err := e.Run(ctx); err != nil {
		fmt.Fprintf(os.Stderr, "[err] 守护退出: %v\n", err)
		os.Exit(1)
	}
}

func runStatus(args []string) {
	fs := flag.NewFlagSet("status", flag.ExitOnError)
	asJSON := fs.Bool("json", false, "JSON 输出")
	_ = fs.Parse(args)

	snap, err := statusfile.Read(statusfile.DefaultPath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "读取状态失败: %v（守护未运行？）\n", err)
		os.Exit(1)
	}
	if *asJSON {
		out, _ := json.MarshalIndent(snap, "", "  ")
		fmt.Println(string(out))
		return
	}
	printStatus(snap)
}

func printStatus(s *statusfile.Snapshot) {
	fmt.Printf("netalive %s  更新于 %s\n", s.Version, s.Time)
	fmt.Printf("状态:     %s\n", stateLabel(s.State))
	fmt.Printf("消息:     %s\n", s.Message)
	fmt.Printf("启用:     %v\n", s.Enabled)
	fmt.Printf("出口:     %s\n", strings.Join(s.Egress, ", "))
	fmt.Printf("其他流量: %.2f Mbps（空闲下限 %.1f Mbps）\n", s.OtherCombinedBps/1e6, s.IdleThresholdBps/1e6)
	fmt.Printf("保持上限: 下行 %.1f Mbps / 上行 %.1f Mbps\n", s.KeepDownBps/1e6, s.KeepUpBps/1e6)
	fmt.Printf("速率:     自身 ↑ %.2f / ↓ %.2f Mbps，其他 ↑ %.2f / ↓ %.2f Mbps\n",
		s.Rates.SelfTx/1e6, s.Rates.SelfRx/1e6, s.Rates.OtherTx/1e6, s.Rates.OtherRx/1e6)
	for _, dir := range []string{"down", "up"} {
		if st, ok := s.Streams[dir]; ok {
			fmt.Printf("当前%s源: %s（%.2f Mbps）\n", directionLabel(dir), st.Name, st.AchievedBps/1e6)
		}
	}
	fmt.Printf("累计:     发送 %.1f MiB / 接收 %.1f MiB，会话 %d，让行 %d\n",
		float64(s.Totals.TxBytes)/(1024*1024), float64(s.Totals.RxBytes)/(1024*1024),
		s.Totals.Sessions, s.Totals.Yields)
	if s.Stats != nil {
		fmt.Printf("统计:     今日 ↑ %s / ↓ %s\n", humanBytes(s.Stats.Day.TxBytes), humanBytes(s.Stats.Day.RxBytes))
		fmt.Printf("          本周 ↑ %s / ↓ %s（自 %s）\n", humanBytes(s.Stats.Week.TxBytes), humanBytes(s.Stats.Week.RxBytes), s.Stats.Week.Key)
		fmt.Printf("          本月 ↑ %s / ↓ %s（%s）\n", humanBytes(s.Stats.Month.TxBytes), humanBytes(s.Stats.Month.RxBytes), s.Stats.Month.Key)
		fmt.Printf("          总计 ↑ %s / ↓ %s\n", humanBytes(s.Stats.Total.TxBytes), humanBytes(s.Stats.Total.RxBytes))
	}
	if s.Window.Enabled {
		fmt.Printf("时间段:   %s-%s（当前%s）\n",
			config.FormatClock(s.Window.Start), config.FormatClock(s.Window.End),
			map[bool]string{true: "在内", false: "在外"}[s.Window.InWindow])
	}
	if s.LastYield != nil {
		fmt.Printf("最近让行: %s（%s）\n", s.LastYield.Time, s.LastYield.Reason)
	}
	if !s.AccountingOK {
		fmt.Println("警告:     计数表异常，未产生流量")
	}
	if s.FlowOffloading {
		fmt.Println("警告:     firewall flow_offloading 开启，统计将失真")
	}
}

func stateLabel(state string) string {
	labels := map[string]string{
		"disabled": "未启用",
		"watch":    "监测中",
		"probing":  "探测源",
		"active":   "保持中",
		"cooldown": "冷却",
		"backoff":  "退避",
		"noegress": "无出口",
		"error":    "错误",
		"paused":   "时间段外暂停",
	}
	if label, ok := labels[state]; ok {
		return label
	}
	return state
}

func directionLabel(dir string) string {
	if dir == "up" {
		return "上行"
	}
	return "下行"
}

func runMonitor() {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if !accounting.HasTable() {
		fmt.Fprintln(os.Stderr, "计数表不存在；先启动 netalive daemon")
		os.Exit(1)
	}
	window := accounting.NewWindow(4)
	fmt.Println("时间                自身↑Mbps  自身↓Mbps  其他↑Mbps  其他↓Mbps  合计其他")
	ticker := time.NewTicker(2 * time.Second)
	defer ticker.Stop()
	loop := func() {
		counters, err := accounting.Read()
		if err != nil {
			fmt.Fprintf(os.Stderr, "读取失败: %v\n", err)
			return
		}
		window.Push(time.Now(), counters)
		selfTx, selfRx, otherTx, otherRx := window.Rates()
		fmt.Printf("%s  %9.2f  %9.2f  %9.2f  %9.2f  %9.2f\n",
			time.Now().Format("15:04:05"),
			selfTx/1e6, selfRx/1e6, otherTx/1e6, otherRx/1e6, (otherTx+otherRx)/1e6)
	}
	loop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			loop()
		}
	}
}

func runProbe(args []string) {
	fs := flag.NewFlagSet("probe", flag.ExitOnError)
	direction := fs.String("direction", "", "down|up")
	url := fs.String("url", "", "只测这个 URL")
	mbps := fs.Float64("mbps", 0, "探测限速（Mbps）")
	seconds := fs.Int("seconds", 3, "每源采样秒数")
	asJSON := fs.Bool("json", false, "JSON 输出")
	_ = fs.Parse(args)

	cfg, err := config.Load(config.DefaultPath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "读取配置失败: %v\n", err)
		os.Exit(1)
	}

	dirs := []string{"down", "up"}
	if *direction == "down" || *direction == "up" {
		dirs = []string{*direction}
	}

	opts := probe.Options{
		Duration: time.Duration(*seconds) * time.Second,
		Stall:    6 * time.Second,
	}

	var results []probe.Result
	for _, dir := range dirs {
		var sources []config.Source
		if *url != "" {
			sources = []config.Source{{Name: "自定义", URL: *url, Enabled: true}}
		} else {
			sources = cfg.EnabledSources(dir)
		}
		if len(sources) == 0 {
			continue
		}
		limit := *mbps
		if limit <= 0 {
			limit = cfg.KeepMbps(dir) * 2
		}
		if limit <= 0 {
			limit = 4
		}
		opts.BytesPerSec = limit * 1e6 / 8
		results = append(results, probe.All(context.Background(), dir, sources, opts)...)
	}

	if *asJSON {
		out, _ := json.MarshalIndent(results, "", "  ")
		fmt.Println(string(out))
		return
	}
	if len(results) == 0 {
		fmt.Println("没有可探测的测速源")
		return
	}
	fmt.Println("方向  名称            目标                                   结果")
	for _, r := range results {
		fmt.Printf("%s  %s\n", directionLabel(r.Direction), r.Format())
	}
}

func runInterfaces(args []string) {
	fs := flag.NewFlagSet("interfaces", flag.ExitOnError)
	asJSON := fs.Bool("json", false, "JSON 输出")
	_ = fs.Parse(args)

	items := netdev.Candidates()
	if *asJSON {
		out, _ := json.MarshalIndent(items, "", "  ")
		fmt.Println(string(out))
		return
	}
	if len(items) == 0 {
		fmt.Println("没有发现网络接口")
		return
	}
	fmt.Println("逻辑名          设备             状态")
	for _, item := range items {
		state := "down"
		if item.Up {
			state = "up"
		}
		fmt.Printf("%-15s %-16s %s\n", item.Name, item.Device, state)
	}
}

func runNodes(args []string) {
	fs := flag.NewFlagSet("nodes", flag.ExitOnError)
	csvURLs := fs.String("csv", "", "节点池 CSV（逗号分隔，留空=内置多表合并）")
	direction := fs.String("direction", "up", "导入方向 down|up")
	probeCount := fs.Int("probe", 0, "探测候选上限（0=全部）")
	keep := fs.Int("keep", 5, "写入的源数量")
	seconds := fs.Int("seconds", 2, "每节点采样秒数")
	concurrency := fs.Int("concurrency", 6, "并行探测数")
	dry := fs.Bool("dry", false, "只探测不写入")
	asJSON := fs.Bool("json", false, "JSON 输出")
	_ = fs.Parse(args)

	if *direction != "down" && *direction != "up" {
		fmt.Fprintf(os.Stderr, "--direction 只支持 down 或 up\n")
		os.Exit(2)
	}

	var lists []string
	for _, item := range strings.Split(*csvURLs, ",") {
		if item = strings.TrimSpace(item); item != "" {
			lists = append(lists, item)
		}
	}

	cfg, err := config.Load(config.DefaultPath)
	if err != nil {
		fmt.Fprintf(os.Stderr, "读取配置失败: %v\n", err)
		os.Exit(1)
	}

	imported, err := nodes.Import(context.Background(), cfg, nodes.Options{
		CSVURLs:     lists,
		Direction:   *direction,
		Probe:       *probeCount,
		Keep:        *keep,
		Seconds:     *seconds,
		Concurrency: *concurrency,
	})
	if err != nil {
		fmt.Fprintf(os.Stderr, "导入失败: %v\n", err)
		os.Exit(1)
	}

	if *asJSON {
		out, _ := json.MarshalIndent(imported, "", "  ")
		fmt.Println(string(out))
	} else {
		fmt.Println("方向  名称                        实测速率     地址")
		for _, item := range imported {
			fmt.Printf("%s  %-26s %8.2f Mbps  %s\n",
				directionLabel(*direction), item.Name, item.AchievedBps/1e6, item.URL)
		}
	}

	if *dry || len(imported) == 0 {
		return
	}

	existing := cfg.DownSources
	if *direction == "up" {
		existing = cfg.UpSources
	}
	added, err := nodes.WriteUCI(*direction, imported, existing)
	if err != nil {
		fmt.Fprintf(os.Stderr, "写入 UCI 失败: %v\n", err)
		os.Exit(1)
	}
	if *asJSON {
		fmt.Fprintf(os.Stderr, "已写入 %d 条（守护进程数秒内自动生效）\n", added)
	} else {
		fmt.Printf("已写入 %d 条到 UCI，守护进程数秒内自动生效\n", added)
	}
}

func humanBytes(n uint64) string {
	switch {
	case n >= 1024*1024*1024:
		return fmt.Sprintf("%.2f GiB", float64(n)/(1024*1024*1024))
	case n >= 1024*1024:
		return fmt.Sprintf("%.1f MiB", float64(n)/(1024*1024))
	case n >= 1024:
		return fmt.Sprintf("%.1f KiB", float64(n)/1024)
	default:
		return fmt.Sprintf("%d B", n)
	}
}

// authQuietWindow reads the campus authenticator's auth-off window so
// netalive can run in its complement. A missing file or section means
// the authenticator has no pause.
func authQuietWindow(path string) (enabled bool, start, end int) {
	data, err := os.ReadFile(path)
	if err != nil {
		return false, 0, 0
	}
	inAuth := false
	enabled, start, end = true, 0, 0
	for _, raw := range strings.Split(string(data), "\n") {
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
			inAuth = fields[1] == "auth"
			continue
		case "option":
			if !inAuth {
				continue
			}
		default:
			continue
		}
		value := ""
		if len(fields) > 2 {
			value = strings.Trim(strings.Join(fields[2:], " "), `'"`)
		}
		switch fields[1] {
		case "quiet_window":
			enabled = value == "1" || strings.EqualFold(value, "true")
		case "quiet_start":
			if n, err := strconv.Atoi(value); err == nil {
				start = n
			}
		case "quiet_end":
			if n, err := strconv.Atoi(value); err == nil {
				end = n
			}
		}
	}
	return enabled, start, end
}

// runWindow manages the keep-alive time window. --from-auth derives the
// complement of the authenticator's pause window, which is the intended
// default: keep the line warm exactly while the campus server is not
// being paused.
func runWindow(args []string) {
	fs := flag.NewFlagSet("window", flag.ExitOnError)
	fromAuth := fs.Bool("from-auth", false, "取锐捷认证器暂停时间的互补区间")
	start := fs.Int("start", -1, "开始分钟数")
	end := fs.Int("end", -1, "结束分钟数")
	disable := fs.Bool("disable", false, "关闭时间段限制（全天）")
	authCfg := fs.String("auth-config", "/etc/config/ruijie-auth", "认证器配置路径")
	_ = fs.Parse(args)

	var batch strings.Builder
	switch {
	case *disable:
		batch.WriteString("set netalive.main.window_enabled='0'\n")
		fmt.Println("已关闭时间段限制（全天保持）")
	case *fromAuth:
		pauseOn, pauseStart, pauseEnd := authQuietWindow(*authCfg)
		if !pauseOn {
			batch.WriteString("set netalive.main.window_enabled='0'\n")
			fmt.Printf("认证器未启用暂停时段，netalive 设为全天保持\n")
			break
		}
		winStart, winEnd, ok := config.ComplementWindow(pauseStart, pauseEnd)
		if !ok {
			fmt.Fprintf(os.Stderr, "认证器暂停时段覆盖全天（%s-%s），没有可保持的区间\n",
				config.FormatClock(pauseStart), config.FormatClock(pauseEnd))
			os.Exit(1)
		}
		fmt.Printf("认证器暂停 %s-%s → netalive 时间段 %s-%s\n",
			config.FormatClock(pauseStart), config.FormatClock(pauseEnd),
			config.FormatClock(winStart), config.FormatClock(winEnd))
		fmt.Fprintf(&batch, "set netalive.main.window_enabled='1'\n")
		fmt.Fprintf(&batch, "set netalive.main.window_start='%d'\n", winStart)
		fmt.Fprintf(&batch, "set netalive.main.window_end='%d'\n", winEnd)
	case *start >= 0 && *end >= 0:
		if *start > 1440 || *end > 1440 {
			fmt.Fprintln(os.Stderr, "分钟数需在 0..1440 之间")
			os.Exit(2)
		}
		fmt.Printf("netalive 时间段 %s-%s\n",
			config.FormatClock(*start), config.FormatClock(*end))
		fmt.Fprintf(&batch, "set netalive.main.window_enabled='1'\n")
		fmt.Fprintf(&batch, "set netalive.main.window_start='%d'\n", *start)
		fmt.Fprintf(&batch, "set netalive.main.window_end='%d'\n", *end)
	default:
		fmt.Fprint(os.Stderr, "用法: netalive window --from-auth | --start N --end N | --disable\n")
		os.Exit(2)
	}
	batch.WriteString("commit netalive\n")

	cmd := exec.Command("uci", "batch")
	cmd.Stdin = strings.NewReader(batch.String())
	if out, err := cmd.CombinedOutput(); err != nil {
		fmt.Fprintf(os.Stderr, "写入 UCI 失败: %v: %s\n", err, strings.TrimSpace(string(out)))
		os.Exit(1)
	}
	fmt.Println("已写入 UCI，守护进程数秒内自动生效")
}
