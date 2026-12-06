package stats

import (
	"os"
	"path/filepath"
	"testing"
	"time"
)

func at(day string, h, m int) time.Time {
	t, _ := time.ParseInLocation("2006-01-02 15:04", day+" 00:00", time.Local)
	return t.Add(time.Duration(h)*time.Hour + time.Duration(m)*time.Minute)
}

func TestAddAccumulatesBuckets(t *testing.T) {
	tr := Load(filepath.Join(t.TempDir(), "stats.json"))
	now := at("2026-12-03", 10, 0)
	tr.Add(100, 200, now)
	tr.Add(50, 80, now.Add(time.Minute))

	day, week, month, total := tr.Snapshot(now.Add(2 * time.Minute))
	if day.Tx != 150 || day.Rx != 280 {
		t.Errorf("day = %+v", day)
	}
	if week.Tx != 150 || month.Tx != 150 {
		t.Errorf("week/month = %+v %+v", week, month)
	}
	if total.Tx != 150 || total.Rx != 280 {
		t.Errorf("total = %+v", total)
	}
	if day.Key != "2026-12-03" || week.Key != "2026-11-30" || month.Key != "2026-12" {
		t.Errorf("keys = %q %q %q", day.Key, week.Key, month.Key)
	}
}

func TestDayRolloverResetsOthersKeep(t *testing.T) {
	tr := Load(filepath.Join(t.TempDir(), "stats.json"))
	tr.Add(100, 200, at("2026-12-03", 23, 59))

	// Midnight passes.
	day, week, month, total := tr.Snapshot(at("2026-12-04", 0, 1))
	if day.Tx != 0 || day.Rx != 0 || day.Key != "2026-12-04" {
		t.Errorf("day after rollover = %+v", day)
	}
	// Same week and month: keep accumulating.
	if week.Tx != 100 || month.Tx != 100 {
		t.Errorf("week/month after day rollover = %+v %+v", week, month)
	}
	if total.Tx != 100 || total.Rx != 200 {
		t.Errorf("total after rollover = %+v", total)
	}
}

func TestWeekAndMonthRollover(t *testing.T) {
	tr := Load(filepath.Join(t.TempDir(), "stats.json"))
	// 2026-12-06 is a Sunday; its Monday is 2026-11-30.
	tr.Add(100, 0, at("2026-12-06", 12, 0))

	// Next Monday, same month.
	_, week, month, _ := tr.Snapshot(at("2026-12-07", 0, 0))
	if week.Tx != 0 || week.Key != "2026-12-07" {
		t.Errorf("week after rollover = %+v", week)
	}
	if month.Tx != 100 {
		t.Errorf("month must survive a week rollover: %+v", month)
	}

	// Next month.
	_, _, month2, total := tr.Snapshot(at("2027-01-01", 0, 0))
	if month2.Tx != 0 || month2.Key != "2027-01" {
		t.Errorf("month after rollover = %+v", month2)
	}
	if total.Tx != 100 {
		t.Errorf("total must never reset: %+v", total)
	}
}

func TestSaveLoadRoundtrip(t *testing.T) {
	path := filepath.Join(t.TempDir(), "stats.json")
	tr := Load(path)
	tr.Add(4096, 8192, at("2026-12-03", 9, 0))
	if err := tr.Save(); err != nil {
		t.Fatal(err)
	}

	restored := Load(path)
	day, week, month, total := restored.Snapshot(at("2026-12-03", 9, 30))
	if day.Tx != 4096 || week.Rx != 8192 || month.Tx != 4096 || total.Rx != 8192 {
		t.Errorf("roundtrip = %+v %+v %+v %+v", day, week, month, total)
	}

	// Stale keys roll on load+snapshot: values of the old period are
	// discarded from the period buckets but survive in total.
	day2, _, _, total2 := restored.Snapshot(at("2026-12-05", 10, 0))
	if day2.Tx != 0 || day2.Key != "2026-12-05" {
		t.Errorf("stale day did not roll: %+v", day2)
	}
	if total2.Tx != 4096 {
		t.Errorf("total lost on stale roll: %+v", total2)
	}
}

func TestMaybeSaveThrottle(t *testing.T) {
	path := filepath.Join(t.TempDir(), "stats.json")
	tr := Load(path)

	// Nothing dirty: no file.
	tr.MaybeSave(0)
	if _, err := os.Stat(path); !os.IsNotExist(err) {
		t.Fatalf("file exists before any traffic: %v", err)
	}

	// Dirty + zero interval: writes.
	tr.Add(1, 1, at("2026-12-03", 9, 0))
	tr.MaybeSave(0)
	if _, err := os.Stat(path); err != nil {
		t.Fatalf("no file after dirty save: %v", err)
	}

	// Dirty again but within the interval: not rewritten.
	info, _ := os.Stat(path)
	tr.Add(1, 1, at("2026-12-03", 9, 1))
	tr.MaybeSave(time.Hour)
	info2, _ := os.Stat(path)
	if !info2.ModTime().Equal(info.ModTime()) {
		t.Error("MaybeSave ignored the throttle interval")
	}
}
