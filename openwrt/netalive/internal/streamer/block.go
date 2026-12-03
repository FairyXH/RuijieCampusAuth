package streamer

import (
	"context"
	"crypto/rand"
	"io"
	"sync"
	"time"
)

// BlockSource holds a random block and regenerates it on a timer so the
// upload stream keeps sending fresh random content indefinitely.
type BlockSource struct {
	mu      sync.RWMutex
	data    []byte
	stopped chan struct{}
}

// NewBlockSource starts a block of the given size with background
// regeneration. A refresh of zero never regenerates.
func NewBlockSource(ctx context.Context, size int, refresh time.Duration) *BlockSource {
	if size <= 0 {
		size = 4 * 1024 * 1024
	}
	b := &BlockSource{
		data:    randomBlock(size),
		stopped: make(chan struct{}),
	}
	if refresh > 0 {
		go func() {
			defer close(b.stopped)
			ticker := time.NewTicker(refresh)
			defer ticker.Stop()
			for {
				select {
				case <-ctx.Done():
					return
				case <-ticker.C:
					next := randomBlock(size)
					b.mu.Lock()
					b.data = next
					b.mu.Unlock()
				}
			}
		}()
	}
	return b
}

func randomBlock(size int) []byte {
	buf := make([]byte, size)
	// crypto/rand on Linux reads getrandom(2). On MT7621 this fills
	// 4 MiB in well under a second; short reads just retry below.
	for filled := 0; filled < size; {
		n, err := rand.Read(buf[filled:])
		if n > 0 {
			filled += n
		}
		if err != nil {
			// Extremely unlikely; sleep briefly and retry rather than
			// killing the keep-alive over a transient entropy hiccup.
			time.Sleep(10 * time.Millisecond)
		}
	}
	return buf
}

// Reader returns a ctx-aware infinite reader over the current block.
// The block is re-read from the start on every cycle; a refresh swaps
// the copy under the read lock.
func (b *BlockSource) Reader(ctx context.Context) io.Reader {
	return &blockReader{source: b, ctx: ctx}
}

type blockReader struct {
	source *BlockSource
	ctx    context.Context
	offset int
}

func (r *blockReader) Read(p []byte) (int, error) {
	if err := r.ctx.Err(); err != nil {
		return 0, err
	}
	r.source.mu.RLock()
	data := r.source.data
	if r.offset >= len(data) {
		r.offset = 0
	}
	n := copy(p, data[r.offset:])
	r.source.mu.RUnlock()
	r.offset += n
	return n, nil
}
