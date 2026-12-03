package nodes

import (
	"context"
	"encoding/csv"
	"fmt"
	"io"
	"net/url"
	"os/exec"
	"strings"
	"time"

	"netalive/internal/config"
	"netalive/internal/probe"
	"netalive/internal/streamer"
)

// DefaultCSV is the aggregated speedtest.cn node list (spiritLHLS's
// speedtest.cn-CN-ID, refreshed daily). Raw GitHub is unreachable from
// many campus networks; the jsdelivr mirror works and serves the same
// file, so it is the default.
const DefaultCSV = "https://cdn.jsdelivr.net/gh/spiritLHLS/speedtest.cn-CN-ID@main/CN.csv"

// PublicDNS resolves node hostnames; campus resolvers commonly refuse
// the jsinfo.net zone.
var PublicDNS = []string{"223.5.5.5:53", "119.29.29.29:53"}

// Node is one speedtest.cn backend from the CSV pool.
type Node struct {
	Host        string // host:port
	Operator    string
	Province    string
	City        string
	Ver         string
	Sponsor     string
	DownloadURL string
	UploadURL   string
}

// Label renders a human-readable source name.
func (n Node) Label() string {
	region := n.Province + n.City
	parts := []string{}
	if n.Operator != "" {
		parts = append(parts, n.Operator)
	}
	if region != "" {
		parts = append(parts, region)
	}
	if n.Ver == "1" {
		parts = append(parts, "5G")
	}
	if n.Sponsor != "" {
		parts = append(parts, n.Sponsor)
	}
	return strings.Join(parts, " ")
}

// ParseCSV parses the node list, keeping only active nodes with a URL
// for the requested direction.
func ParseCSV(data []byte, direction string) ([]Node, error) {
	reader := csv.NewReader(strings.NewReader(string(data)))
	reader.FieldsPerRecord = -1 // tolerate column additions
	var out []Node
	for {
		record, err := reader.Read()
		if err == io.EOF {
			break
		}
		if err != nil {
			return nil, fmt.Errorf("csv: %w", err)
		}
		if len(record) < 23 || record[0] == "id" {
			continue
		}
		if record[1] != "1" { // active
			continue
		}
		node := Node{
			Host:        record[5],
			Operator:    record[10],
			Province:    record[7],
			City:        record[8],
			Ver:         record[9],
			Sponsor:     record[15],
			DownloadURL: record[20],
			UploadURL:   record[21],
		}
		target := node.DownloadURL
		if direction == "up" {
			target = node.UploadURL
		}
		if node.Host == "" || target == "" {
			continue
		}
		out = append(out, node)
	}
	return out, nil
}

// RewriteURL replaces the hostname in a node URL with the resolved IP
// so runtime streams never depend on the campus resolver. The port is
// taken from the CSV host field, falling back to the URL's own port.
func RewriteURL(nodeURL, host, ip string) (string, error) {
	parsed, err := url.Parse(nodeURL)
	if err != nil {
		return "", fmt.Errorf("parse %s: %w", nodeURL, err)
	}
	port := ""
	if hostPort := strings.SplitN(host, ":", 2); len(hostPort) == 2 && hostPort[1] != "" {
		port = hostPort[1]
	}
	if port == "" {
		port = parsed.Port()
	}
	parsed.Host = ip
	if port != "" {
		parsed.Host = ip + ":" + port
	}
	return parsed.String(), nil
}

// Imported is one node that passed probing and is ready to be written
// into UCI.
type Imported struct {
	Name        string  `json:"name"`
	URL         string  `json:"url"`
	AchievedBps float64 `json:"achieved_bps"`
	Operator    string  `json:"operator,omitempty"`
	Province    string  `json:"province,omitempty"`
}

// Options tune the import run.
type Options struct {
	CSVURL    string
	Direction string // "up" or "down"
	Probe     int    // candidates to probe
	Keep      int    // survivors to write
	Seconds   int    // per-node sample seconds
	// RateBps is the probe rate cap; 0 falls back to 2x the direction's
	// keep rate from cfg.
	RateBps float64
}

// Import fetches the node pool, resolves candidates via public DNS,
// probes them, and returns the best nodes ranked by achieved rate.
// Candidates whose hostname does not resolve are skipped.
func Import(ctx context.Context, cfg config.Config, opts Options) ([]Imported, error) {
	if opts.CSVURL == "" {
		opts.CSVURL = DefaultCSV
	}
	if opts.Direction == "" {
		opts.Direction = "up"
	}
	if opts.Probe <= 0 {
		opts.Probe = 8
	}
	if opts.Keep <= 0 {
		opts.Keep = 3
	}
	if opts.Seconds <= 0 {
		opts.Seconds = 2
	}

	data, err := streamer.Fetch(ctx, opts.CSVURL, 1<<20)
	if err != nil {
		return nil, fmt.Errorf("拉取节点列表失败: %w", err)
	}
	pool, err := ParseCSV(data, opts.Direction)
	if err != nil {
		return nil, err
	}
	if len(pool) == 0 {
		return nil, fmt.Errorf("节点列表为空")
	}

	rate := opts.RateBps
	if rate <= 0 {
		rate = cfg.KeepMbps(opts.Direction) * 2e6 / 8
	}
	probeOpts := probe.Options{
		BytesPerSec: rate,
		Duration:    time.Duration(opts.Seconds) * time.Second,
		Stall:       6 * time.Second,
	}

	limit := opts.Probe
	if limit > len(pool) {
		limit = len(pool)
	}

	var candidates []config.Source
	nodesByURL := map[string]Node{}
	for _, node := range pool[:limit] {
		if ctx.Err() != nil {
			break
		}
		target := node.UploadURL
		if opts.Direction == "down" {
			target = node.DownloadURL
		}
		ip, err := streamer.ResolvePublic(ctx, hostOnly(node.Host), PublicDNS)
		if err != nil {
			continue
		}
		rewritten, err := RewriteURL(target, node.Host, ip)
		if err != nil {
			continue
		}
		candidates = append(candidates, config.Source{
			Name:    node.Label(),
			URL:     rewritten,
			Enabled: true,
		})
		nodesByURL[rewritten] = node
	}
	if len(candidates) == 0 {
		return nil, fmt.Errorf("没有可解析的节点")
	}

	results := probe.All(ctx, opts.Direction, candidates, probeOpts)
	usable := probe.Usable(results, cfg.KeepMbps(opts.Direction)*1e6)
	if len(usable) > opts.Keep {
		usable = usable[:opts.Keep]
	}

	out := make([]Imported, 0, len(usable))
	for _, src := range usable {
		achieved := 0.0
		for _, r := range results {
			if r.URL == src.URL {
				achieved = r.AchievedBps
			}
		}
		node := nodesByURL[src.URL]
		out = append(out, Imported{
			Name:        src.Name,
			URL:         src.URL,
			AchievedBps: achieved,
			Operator:    node.Operator,
			Province:    node.Province,
		})
	}
	return out, nil
}

func hostOnly(host string) string {
	if hostPort := strings.SplitN(host, ":", 2); len(hostPort) == 2 {
		return hostPort[0]
	}
	return host
}

// WriteUCI appends imported sources as UCI sections of the direction's
// type via one uci batch, skipping URLs already present. Returns the
// number of sections actually added.
func WriteUCI(direction string, imported []Imported, existing []config.Source) (int, error) {
	present := map[string]bool{}
	for _, s := range existing {
		present[s.URL] = true
	}

	var batch strings.Builder
	added := 0
	section := "upsource"
	if direction == "down" {
		section = "downsource"
	}
	for _, item := range imported {
		if present[item.URL] {
			continue
		}
		fmt.Fprintf(&batch, "add netalive %s\n", section)
		fmt.Fprintf(&batch, "set netalive.@%s[-1].name='%s'\n", section, escape(item.Name))
		fmt.Fprintf(&batch, "set netalive.@%s[-1].url='%s'\n", section, escape(item.URL))
		fmt.Fprintf(&batch, "set netalive.@%s[-1].enabled='1'\n", section)
		present[item.URL] = true
		added++
	}
	if added == 0 {
		return 0, nil
	}
	batch.WriteString("commit netalive\n")

	// uci batch via stdin; -q keeps error output terse.
	cmd := exec_Command(batch.String())
	if out, err := cmd.CombinedOutput(); err != nil {
		return 0, fmt.Errorf("uci batch: %w: %s", err, strings.TrimSpace(string(out)))
	}
	return added, nil
}

func escape(value string) string {
	return strings.ReplaceAll(value, "'", `'\''`)
}

// exec_Command is split out for tests.
var exec_Command = func(script string) cmdRunner { return realExec{script: script} }

type cmdRunner interface {
	CombinedOutput() ([]byte, error)
}

type realExec struct {
	script string
}

func (e realExec) CombinedOutput() ([]byte, error) {
	cmd := exec.Command("uci", "batch")
	cmd.Stdin = strings.NewReader(e.script)
	return cmd.CombinedOutput()
}
