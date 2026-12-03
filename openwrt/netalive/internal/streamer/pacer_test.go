package streamer

import (
	"context"
	"testing"
	"time"
)

func TestPacerAverageRate(t *testing.T) {
	ctx := context.Background()
	// 1 MB/s cap; move 16 chunks of 32 KiB and check elapsed.
	p := newPacer(1 * 1024 * 1024)
	start := time.Now()
	const chunks = 16
	for i := 0; i < chunks; i++ {
		if err := p.Wait(ctx, chunkSize); err != nil {
			t.Fatal(err)
		}
	}
	elapsed := time.Since(start)
	expect := time.Duration(chunks) * chunkSize * time.Second / (1 * 1024 * 1024)
	// 0.5s expected; allow generous slop for CI jitter but require at
	// least the theoretical minimum.
	if elapsed < expect-20*time.Millisecond {
		t.Errorf("pacer too fast: elapsed %v < expected %v", elapsed, expect)
	}
	if elapsed > expect+300*time.Millisecond {
		t.Errorf("pacer too slow: elapsed %v, expected ~%v", elapsed, expect)
	}
}

func TestPacerHonorsCancel(t *testing.T) {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	p := newPacer(64 * 1024) // 64 KiB/s
	// First chunk: ~0.5 s of waiting.
	if err := p.Wait(ctx, chunkSize); err != nil {
		t.Fatalf("first wait failed: %v", err)
	}
	// Drain the accrued budget, then a further wait must block.
	_ = p.Wait(ctx, 512)
	go func() {
		time.Sleep(60 * time.Millisecond)
		cancel()
	}()
	start := time.Now()
	if err := p.Wait(ctx, chunkSize); err == nil {
		t.Fatal("expected cancellation error")
	}
	if time.Since(start) > time.Second {
		t.Error("cancellation took too long")
	}
}

func TestPacerAllowsOversizedChunk(t *testing.T) {
	// A rate slower than one chunk must still terminate: the pacer
	// waits n/rate seconds instead of looping forever.
	ctx, cancel := context.WithTimeout(context.Background(), 4*time.Second)
	defer cancel()
	p := newPacer(16 * 1024) // 16 KiB/s: one 32 KiB chunk takes ~2 s
	done := make(chan error, 1)
	go func() {
		done <- p.Wait(ctx, chunkSize)
	}()
	select {
	case err := <-done:
		if err != nil {
			t.Fatalf("oversized wait failed: %v", err)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("oversized wait never completed")
	}
}

func TestBlockReaderLoopsAndCancels(t *testing.T) {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	b := NewBlockSource(ctx, 4096, 0)
	r := b.Reader(ctx)

	buf := make([]byte, 1500)
	total := 0
	for total < 15000 {
		need := 15000 - total
		if need > len(buf) {
			need = len(buf)
		}
		n, err := r.Read(buf[:need])
		if err != nil {
			t.Fatalf("read: %v", err)
		}
		if n <= 0 || n > need {
			t.Fatalf("unexpected read size %d (want ≤ %d)", n, need)
		}
		total += n
	}
	if total != 15000 {
		t.Errorf("total = %d", total)
	}

	cancel()
	if _, err := r.Read(buf); err == nil {
		t.Error("expected ctx error after cancel")
	}
}

func TestBlockSourceRegenerates(t *testing.T) {
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	b := NewBlockSource(ctx, 4096, 30*time.Millisecond)
	r := b.Reader(ctx)
	first := make([]byte, 4096)
	if _, err := r.Read(first); err != nil {
		t.Fatal(err)
	}
	// Wait past the refresh window, then read again: offset already at
	// end, so the next read restarts at the new block's beginning.
	time.Sleep(80 * time.Millisecond)
	second := make([]byte, 4096)
	if _, err := r.Read(second); err != nil {
		t.Fatal(err)
	}
	if string(first) == string(second) {
		t.Error("block was not regenerated")
	}
}
