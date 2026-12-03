package accounting

import (
	"strings"
	"testing"
)

func TestRulesetShape(t *testing.T) {
	rs := ruleset()
	mustContain := []string{
		"table inet netalive",
		"set inet netalive egress { type ifname; }",
		"counter inet netalive self_tx",
		"counter inet netalive other_tx",
		"counter inet netalive self_rx",
		"counter inet netalive other_rx",
		"add chain inet netalive mkct { type filter hook output priority filter; policy accept; }",
		"add chain inet netalive acct_tx { type filter hook postrouting priority filter; policy accept; }",
		"add chain inet netalive acct_rx { type filter hook prerouting priority filter; policy accept; }",
		"meta mark 0x4e41 ct mark set 0x4e41",
		`oifname @egress meta mark 0x4e41 counter name "self_tx" return`,
		`oifname @egress counter name "other_tx"`,
		`iifname @egress ct mark 0x4e41 counter name "self_rx" return`,
		`iifname @egress counter name "other_rx"`,
	}
	for _, want := range mustContain {
		if !strings.Contains(rs, want) {
			t.Errorf("ruleset missing %q", want)
		}
	}
}

// Fixture mirrors `nft -j list table inet netalive` shape: counters
// appear as objects nested under "nftables".
const fixtureA = `{"nftables":[
 {"table":{"family":"inet","name":"netalive","flags":[]}},
 {"counter":{"family":"inet","table":"netalive","name":"self_tx","packets":10,"bytes":1500}},
 {"counter":{"family":"inet","table":"netalive","name":"other_tx","packets":20,"bytes":2500}},
 {"counter":{"family":"inet","table":"netalive","name":"self_rx","packets":30,"bytes":3500}},
 {"counter":{"family":"inet","table":"netalive","name":"other_rx","packets":40,"bytes":4500}},
 {"set":{"family":"inet","table":"netalive","name":"egress","type":"ifname"}}
]}`

func TestParseCounterJSONNested(t *testing.T) {
	counters, err := parseCounterJSON([]byte(fixtureA))
	if err != nil {
		t.Fatal(err)
	}
	byName := map[string]uint64{}
	for _, c := range counters {
		byName[c.name] = c.bytes
	}
	for _, name := range counterNames {
		if _, ok := byName[name]; !ok {
			t.Errorf("missing counter %q", name)
		}
	}
	if byName["self_tx"] != 1500 || byName["other_rx"] != 4500 {
		t.Errorf("values = %v", byName)
	}
}

// Some nft versions emit "pkts" instead of "packets" and nest rule
// expressions; the walker must tolerate both shapes.
const fixtureB = `{"nftables":[
 {"rule":{"family":"inet","table":"netalive","chain":"acct_tx","expr":[
   {"counter":{"pkts":7,"bytes":1024}},
   {"match":{"left":{"meta":"mark"},"right":20065}}]}},
 {"counter":{"family":"inet","table":"netalive","name":"self_tx","pkts":7,"bytes":2048}}
]}`

func TestParseCounterJSONPktsVariant(t *testing.T) {
	counters, err := parseCounterJSON([]byte(fixtureB))
	if err != nil {
		t.Fatal(err)
	}
	var found bool
	for _, c := range counters {
		if c.name == "self_tx" && c.bytes == 2048 {
			found = true
		}
	}
	if !found {
		t.Errorf("self_tx not parsed: %+v", counters)
	}
	// The anonymous rule counter has no name and must be skipped.
	for _, c := range counters {
		if c.name == "" {
			t.Error("anonymous counter leaked into results")
		}
	}
}

func TestParseCounterJSONInvalid(t *testing.T) {
	if _, err := parseCounterJSON([]byte("not json")); err == nil {
		t.Error("expected error for invalid JSON")
	}
}
