package nodes

import (
	"strings"
	"testing"

	"netalive/internal/config"
)

const csvFixture = `id,active,https,cros,preferred,host,country_code,province,city,ver,operator,lon,lat,times,high_speed,sponsor,sponsor_url,current_version,distance,pingUrl,downloadUrl,uploadUrl,websocketUrl
427880,1,0,0,0,5gnanjing.speedtest.jsinfo.net:8080,CN,江苏,南京,1,电信,118.46,32.03,0,0,云测节点-CN-3,http://www.speedtest.cn/,,30,http://5gnanjing.speedtest.jsinfo.net:8080/hello,http://5gnanjing.speedtest.jsinfo.net:8080/download,http://5gnanjing.speedtest.jsinfo.net:8080/upload,ws://5gnanjing.speedtest.jsinfo.net:8080/ws
414947,0,0,0,0,5gzhenjiang.speedtest.jsinfo.net:8080,CN,江苏,南京,1,电信,118.46,32.03,0,0,云测节点-CN-4,http://www.speedtest.cn/,,30,http://5gzhenjiang.speedtest.jsinfo.net:8080/hello,http://5gzhenjiang.speedtest.jsinfo.net:8080/download,http://5gzhenjiang.speedtest.jsinfo.net:8080/upload,ws://5gzhenjiang.speedtest.jsinfo.net:8080/ws
99001,1,0,0,0,fz.mobile.node:8081,CN,福建,福州,0,移动,119.3,26.08,0,0,移动节点,http://www.speedtest.cn/,,30,http://fz.mobile.node:8081/hello,http://fz.mobile.node:8081/download,,ws://fz.mobile.node:8081/ws
99002,1,0,0,0,fj.edu.node:8082,CN,福建,厦门,0,教育网,118.1,24.5,0,0,教育网节点,http://www.speedtest.cn/,,30,http://fj.edu.node:8082/hello,,http://fj.edu.node:8082/upload,ws://fj.edu.node:8082/ws
`

func TestParseCSVFilters(t *testing.T) {
	// Active nodes with a URL for the direction; inactive and wrong
	// direction entries drop out.
	up, err := ParseCSV([]byte(csvFixture), "up")
	if err != nil {
		t.Fatal(err)
	}
	if len(up) != 2 {
		t.Fatalf("up nodes = %d, want 2 (inactive + download-only dropped)", len(up))
	}
	if up[0].Host != "5gnanjing.speedtest.jsinfo.net:8080" {
		t.Errorf("host = %q", up[0].Host)
	}
	if up[1].UploadURL != "http://fj.edu.node:8082/upload" {
		t.Errorf("edu node = %+v", up[1])
	}

	down, err := ParseCSV([]byte(csvFixture), "down")
	if err != nil {
		t.Fatal(err)
	}
	if len(down) != 2 {
		t.Fatalf("down nodes = %d, want 2", len(down))
	}
}

func TestParseCSVLabel(t *testing.T) {
	pool, err := ParseCSV([]byte(csvFixture), "up")
	if err != nil {
		t.Fatal(err)
	}
	if got := pool[0].Label(); got != "电信 江苏南京 5G 云测节点-CN-3" {
		t.Errorf("label = %q", got)
	}
}

func TestRewriteURL(t *testing.T) {
	got, err := RewriteURL("http://5gnanjing.speedtest.jsinfo.net:8080/upload",
		"5gnanjing.speedtest.jsinfo.net:8080", "115.169.22.22")
	if err != nil {
		t.Fatal(err)
	}
	if got != "http://115.169.22.22:8080/upload" {
		t.Errorf("rewritten = %q", got)
	}

	// No port in host: keep the URL's own port.
	got, err = RewriteURL("http://example.com:8080/upload", "example.com", "1.2.3.4")
	if err != nil {
		t.Fatal(err)
	}
	if got != "http://1.2.3.4:8080/upload" {
		t.Errorf("rewritten without host port = %q", got)
	}
}

func TestWriteUCI(t *testing.T) {
	var script string
	exec_Command = func(s string) cmdRunner {
		return fakeRunner{capture: &script, script: s}
	}
	defer func() { exec_Command = func(s string) cmdRunner { return realExec{script: s} } }()

	imported := []Imported{
		{Name: "电信 江苏南京 5G", URL: "http://1.2.3.4:8080/upload", AchievedBps: 4e6},
		{Name: "教育网 福建厦门", URL: "http://5.6.7.8:8082/upload", AchievedBps: 3e6},
	}
	existing := []config.Source{{Name: "已有", URL: "http://1.2.3.4:8080/upload"}}

	added, err := WriteUCI("up", imported, existing)
	if err != nil {
		t.Fatal(err)
	}
	if added != 1 {
		t.Fatalf("added = %d, want 1 (duplicate skipped)", added)
	}
	if !strings.Contains(script, "add netalive upsource") {
		t.Errorf("script missing add: %q", script)
	}
	if !strings.Contains(script, "set netalive.@upsource[-1].url='http://5.6.7.8:8082/upload'") {
		t.Errorf("script missing url set: %q", script)
	}
	if !strings.Contains(script, "commit netalive") {
		t.Errorf("script missing commit: %q", script)
	}
	if strings.Contains(script, "1.2.3.4") {
		t.Errorf("duplicate URL written: %q", script)
	}

	// A name containing a single quote must survive uci quoting.
	exec_Command = func(s string) cmdRunner {
		return fakeRunner{capture: &script, script: s}
	}
	added, err = WriteUCI("up", []Imported{{Name: "节点'测试", URL: "http://9.9.9.9:80/upload"}}, nil)
	if err != nil || added != 1 {
		t.Fatalf("quoted write: added=%d err=%v", added, err)
	}
	if !strings.Contains(script, `name='节点'\''测试'`) {
		t.Errorf("quote escaping wrong: %q", script)
	}
}

type fakeRunner struct {
	capture *string
	script  string
}

func (f fakeRunner) CombinedOutput() ([]byte, error) {
	*f.capture = f.script
	return nil, nil
}
