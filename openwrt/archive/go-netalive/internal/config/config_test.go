package config

import "testing"

const sample = `
config netalive
    option enabled '1'
    option idle '2.5'
    option keep_down '8'
    option keep_up '3'
    option enable_down '1'
    option enable_up '0'
    list egress 'wan'
    list egress 'wwan'

config downsource
    option name '阿里云镜像'
    option url 'https://mirrors.aliyun.com/ubuntu/ls-lR.gz'
    option enabled '1'

config downsource
    option name '华为云镜像'
    option url 'https://mirrors.huaweicloud.com/ubuntu/ls-lR.gz'
    option enabled '0'

config upsource 'sink'
    option name '自建 sink'
    option url 'https://vps.example/sink'
    option method 'put'
    option enabled 'yes'
`

func TestParseGlobal(t *testing.T) {
	cfg, err := Parse(sample)
	if err != nil {
		t.Fatal(err)
	}
	if !cfg.Enabled {
		t.Error("enabled")
	}
	if cfg.IdleMbps != 2.5 {
		t.Errorf("idle = %v", cfg.IdleMbps)
	}
	if cfg.KeepDownMbps != 8 || cfg.KeepUpMbps != 3 {
		t.Errorf("keep = %v/%v", cfg.KeepDownMbps, cfg.KeepUpMbps)
	}
	if !cfg.EnableDown || cfg.EnableUp {
		t.Errorf("switches = %v/%v", cfg.EnableDown, cfg.EnableUp)
	}
	if len(cfg.Egress) != 2 || cfg.Egress[0] != "wan" || cfg.Egress[1] != "wwan" {
		t.Errorf("egress = %v", cfg.Egress)
	}
}

func TestParseSources(t *testing.T) {
	cfg, err := Parse(sample)
	if err != nil {
		t.Fatal(err)
	}
	if len(cfg.DownSources) != 2 {
		t.Fatalf("down sources = %d", len(cfg.DownSources))
	}
	if cfg.DownSources[0].Name != "阿里云镜像" {
		t.Errorf("name = %q", cfg.DownSources[0].Name)
	}
	if cfg.DownSources[0].Section != "" {
		t.Errorf("anonymous section should have empty name, got %q", cfg.DownSources[0].Section)
	}
	enabled := cfg.EnabledSources("down")
	if len(enabled) != 1 || enabled[0].URL != "https://mirrors.aliyun.com/ubuntu/ls-lR.gz" {
		t.Errorf("enabled down = %+v", enabled)
	}
	if len(cfg.UpSources) != 1 {
		t.Fatalf("up sources = %d", len(cfg.UpSources))
	}
	if cfg.UpSources[0].Section != "sink" || cfg.UpSources[0].Method != "PUT" {
		t.Errorf("up source = %+v", cfg.UpSources[0])
	}
}

func TestParseInlineList(t *testing.T) {
	cfg, err := Parse("config netalive\n option egress 'wan usb0'\n")
	if err != nil {
		t.Fatal(err)
	}
	if len(cfg.Egress) != 2 {
		t.Errorf("egress = %v", cfg.Egress)
	}
}

func TestDefaults(t *testing.T) {
	cfg, err := Parse("")
	if err != nil {
		t.Fatal(err)
	}
	if cfg.Enabled {
		t.Error("default enabled should be false")
	}
	if cfg.IdleMbps != 1 || cfg.KeepDownMbps != 2 || cfg.KeepUpMbps != 1 {
		t.Errorf("defaults = %v/%v/%v", cfg.IdleMbps, cfg.KeepDownMbps, cfg.KeepUpMbps)
	}
	if len(cfg.Egress) != 1 || cfg.Egress[0] != "wan" {
		t.Errorf("egress default = %v", cfg.Egress)
	}
	if cfg.WindowEnabled || cfg.WindowStart != 0 || cfg.WindowEnd != 1440 {
		t.Errorf("window defaults = %+v", cfg)
	}
}

func TestParseWindow(t *testing.T) {
	cfg, err := Parse(`
config netalive
    option window_enabled '1'
    option window_start '1320'
    option window_end '360'
`)
	if err != nil {
		t.Fatal(err)
	}
	if !cfg.WindowEnabled || cfg.WindowStart != 1320 || cfg.WindowEnd != 360 {
		t.Errorf("window = %+v", cfg)
	}

	// Out-of-range values clamp instead of poisoning the engine.
	cfg, err = Parse("config netalive\n option window_start '-5'\n option window_end '9999'\n")
	if err != nil {
		t.Fatal(err)
	}
	if cfg.WindowStart != 0 || cfg.WindowEnd != 1440 {
		t.Errorf("clamped window = %d-%d", cfg.WindowStart, cfg.WindowEnd)
	}
}

func TestCloneIsDeep(t *testing.T) {
	cfg, _ := Parse(sample)
	clone := cfg.Clone()
	clone.Egress[0] = "changed"
	clone.DownSources[0].Name = "changed"
	if cfg.Egress[0] != "wan" || cfg.DownSources[0].Name != "阿里云镜像" {
		t.Error("Clone shares backing arrays")
	}
}

func TestComplementWindow(t *testing.T) {
	cases := []struct {
		ps, pe, wantStart, wantEnd int
		wantOK                     bool
	}{
		{0, 360, 360, 1440, true},    // 00:00-06:00 pause → 06:00-24:00
		{1320, 360, 360, 1320, true}, // 22:00-06:00 pause → 06:00-22:00
		{0, 0, 0, 1440, true},        // no pause → all day
		{1440, 1440, 0, 1440, true},  // degenerate → all day
		{0, 1440, 0, 0, false},       // paused all day → nothing left
	}
	for _, c := range cases {
		start, end, ok := ComplementWindow(c.ps, c.pe)
		if start != c.wantStart || end != c.wantEnd || ok != c.wantOK {
			t.Errorf("ComplementWindow(%d,%d) = %d,%d,%v, want %d,%d,%v",
				c.ps, c.pe, start, end, ok, c.wantStart, c.wantEnd, c.wantOK)
		}
	}
}

func TestFormatClock(t *testing.T) {
	cases := map[int]string{0: "00:00", 360: "06:00", 1320: "22:00", 1439: "23:59", 1440: "24:00", 9999: "24:00"}
	for in, want := range cases {
		if got := FormatClock(in); got != want {
			t.Errorf("FormatClock(%d) = %q, want %q", in, got, want)
		}
	}
}
