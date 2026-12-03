package main

import (
	"context"
	"encoding/json"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"strings"
	"syscall"
	"time"

	"netalive/internal/accounting"
	"netalive/internal/config"
	"netalive/internal/engine"
	"netalive/internal/netdev"
	"netalive/internal/probe"
	"netalive/internal/statusfile"
	"netalive/internal/version"
)

const usageText = `netalive —— 校园网活跃保持守护

用法:
  netalive daemon                     常驻守护（procd 拉起）
  netalive status [--json]            查看运行状态
  netalive monitor                    实时观察四路计数速率（Ctrl-C 退出）
  netalive probe [选项]               现场探测测速源
  netalive interfaces [--json]        列出可选出口接口
  netalive version                    版本

probe 选项:
  --direction down|up                 只测一个方向（默认两个都测）
  --url URL                           只测这个 URL（忽略列表）
  --mbps MBPS                         探测限速（默认 2×保持值）
  --seconds N                         每源采样秒数（默认 3）
  --json                              JSON 输出
`

func main() {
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
	e := engine.New(config.DefaultPath, statusfile.DefaultPath, engine.StdLogger{})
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
