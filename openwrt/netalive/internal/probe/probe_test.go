package probe

import (
	"context"
	"io"
	"net/http"
	"net/http/httptest"
	"testing"
	"time"

	"netalive/internal/config"
)

// endlessDown streams chunks until the client goes away.
func endlessDown(w http.ResponseWriter, r *http.Request) {
	w.Header().Set("Content-Type", "application/octet-stream")
	buf := make([]byte, 32*1024)
	for {
		if _, err := w.Write(buf); err != nil {
			return
		}
		if f, ok := w.(http.Flusher); ok {
			f.Flush()
		}
	}
}

// sinkUp swallows the upload body.
func sinkUp(w http.ResponseWriter, r *http.Request) {
	_, _ = io.Copy(io.Discard, r.Body)
	w.WriteHeader(http.StatusNoContent)
}

// TestOneStopsAtSampleWindow verifies the probe samples exactly the
// configured window after the first byte and no longer. Requires root:
// the streamer marks its sockets with SO_MARK.
func TestOneStopsAtSampleWindow(t *testing.T) {
	if testing.Short() {
		t.Skip("network test")
	}
	server := httptest.NewServer(http.HandlerFunc(endlessDown))
	defer server.Close()

	sample := 400 * time.Millisecond
	start := time.Now()
	res := One(context.Background(), "down", config.Source{
		Name: "local", URL: server.URL, Enabled: true,
	}, Options{
		BytesPerSec: 512 * 1024, // 512 KiB/s
		Duration:    sample,
		Stall:       5 * time.Second,
	})
	elapsed := time.Since(start)

	if !res.OK {
		t.Fatalf("probe failed: %+v", res)
	}
	// 512 KiB/s over 0.4 s → ~200 KiB.
	if res.Bytes < 64*1024 || res.Bytes > 400*1024 {
		t.Errorf("bytes = %d", res.Bytes)
	}
	if res.AchievedBps < 3e6 || res.AchievedBps > 9e6 {
		t.Errorf("achieved = %.0f bps", res.AchievedBps)
	}
	// The whole probe must not run much past the sample window.
	if elapsed > sample+2*time.Second {
		t.Errorf("probe ran %v, sample window is %v", elapsed, sample)
	}
}

// TestOneUploadRunsWindow checks the upload path with a local sink.
func TestOneUploadRunsWindow(t *testing.T) {
	if testing.Short() {
		t.Skip("network test")
	}
	server := httptest.NewServer(http.HandlerFunc(sinkUp))
	defer server.Close()

	sample := 400 * time.Millisecond
	start := time.Now()
	res := One(context.Background(), "up", config.Source{
		Name: "local", URL: server.URL, Enabled: true,
	}, Options{
		BytesPerSec: 512 * 1024,
		Duration:    sample,
		Stall:       5 * time.Second,
	})
	elapsed := time.Since(start)

	if !res.OK {
		t.Fatalf("probe failed: %+v", res)
	}
	if res.Bytes < 64*1024 {
		t.Errorf("bytes = %d", res.Bytes)
	}
	if elapsed > sample+2*time.Second {
		t.Errorf("probe ran %v, sample window is %v", elapsed, sample)
	}
}

// TestOneDeadSource reports failure quickly.
func TestOneDeadSource(t *testing.T) {
	if testing.Short() {
		t.Skip("network test")
	}
	res := One(context.Background(), "down", config.Source{
		Name: "closed", URL: "http://127.0.0.1:1/", Enabled: true,
	}, Options{
		BytesPerSec: 512 * 1024,
		Duration:    300 * time.Millisecond,
		Stall:       5 * time.Second,
	})
	if res.OK {
		t.Fatalf("dead source reported OK: %+v", res)
	}
	if res.Error == "" {
		t.Error("expected an error message")
	}
}
