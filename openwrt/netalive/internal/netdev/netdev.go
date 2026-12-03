package netdev

import (
	"encoding/json"
	"os"
	"os/exec"
	"sort"
	"strings"
)

// Interface is one selectable egress candidate for LuCI and the daemon.
type Interface struct {
	Name    string `json:"name"`   // logical UCI name, or "" for raw devices
	Device  string `json:"device"` // l3 device (e.g. eth0.2, phy0-sta0)
	Up      bool   `json:"up"`
	Proto   string `json:"proto,omitempty"`
	Present bool   `json:"present"`
}

type ubusInterface struct {
	Interface string `json:"interface"`
	Up        bool   `json:"up"`
	L3Device  string `json:"l3_device"`
	Device    string `json:"device"`
	Proto     string `json:"proto"`
}

type ubusDump struct {
	Interface []ubusInterface `json:"interface"`
}

func ubusDumpInterfaces() []ubusInterface {
	out, err := exec.Command("ubus", "call", "network.interface", "dump").Output()
	if err != nil {
		return nil
	}
	var dump ubusDump
	if json.Unmarshal(out, &dump) != nil {
		return nil
	}
	return dump.Interface
}

// sysNetDev lists netdevs currently present in /sys/class/net.
func sysNetDev() map[string]bool {
	entries, err := os.ReadDir("/sys/class/net")
	if err != nil {
		return nil
	}
	set := make(map[string]bool, len(entries))
	for _, e := range entries {
		set[e.Name()] = true
	}
	return set
}

// Resolve turns the configured egress entries (logical names or raw
// netdevs) into the set of devices currently present. Entries that are
// logical UCI interfaces follow their l3_device, so hotplug rebinds and
// metric failovers are picked up on every call.
func Resolve(entries []string) []string {
	devices := map[string]bool{}
	dump := ubusDumpInterfaces()
	logical := map[string]ubusInterface{}
	for _, item := range dump {
		if item.Interface != "" {
			logical[item.Interface] = item
		}
	}

	for _, entry := range entries {
		entry = strings.TrimSpace(entry)
		if entry == "" {
			continue
		}
		if item, ok := logical[entry]; ok {
			device := item.L3Device
			if device == "" {
				device = item.Device
			}
			if device != "" {
				devices[device] = true
			}
			continue
		}
		// Not a logical name: treat as a raw netdev.
		devices[entry] = true
	}

	present := sysNetDev()
	out := make([]string, 0, len(devices))
	for device := range devices {
		if present == nil || present[device] {
			out = append(out, device)
		}
	}
	sort.Strings(out)
	return out
}

// Candidates lists every interface LuCI can offer in the egress
// multi-select: logical interfaces first, then raw netdevs.
func Candidates() []Interface {
	var out []Interface
	seen := map[string]bool{}

	for _, item := range ubusDumpInterfaces() {
		device := item.L3Device
		if device == "" {
			device = item.Device
		}
		if device == "" || seen[device] {
			continue
		}
		seen[device] = true
		out = append(out, Interface{
			Name:    item.Interface,
			Device:  device,
			Up:      item.Up,
			Present: true,
		})
	}

	present := sysNetDev()
	for device := range present {
		if seen[device] {
			continue
		}
		seen[device] = true
		out = append(out, Interface{
			Name:    "",
			Device:  device,
			Up:      present[device],
			Present: true,
		})
	}

	sort.Slice(out, func(i, j int) bool {
		if out[i].Name != out[j].Name {
			return out[i].Name < out[j].Name
		}
		return out[i].Device < out[j].Device
	})
	return out
}

// Label renders one candidate for display.
func (i Interface) Label() string {
	if i.Name != "" && i.Name != i.Device {
		return i.Name + " (" + i.Device + ")"
	}
	return i.Device
}
