package main

import (
	"sync"
	"time"
)

// tokenBucket is a plain token-bucket rate limiter.
type tokenBucket struct {
	rate, burst, tokens float64
	last                time.Time
}

func newBucket(perSec, burst float64) *tokenBucket {
	return &tokenBucket{rate: perSec, burst: burst, tokens: burst}
}

func (b *tokenBucket) allow(now time.Time) bool {
	if !b.last.IsZero() {
		b.tokens = min(b.burst, b.tokens+now.Sub(b.last).Seconds()*b.rate)
	}
	b.last = now
	if b.tokens < 1 {
		return false
	}
	b.tokens--
	return true
}

type hold struct {
	btn   int
	since time.Time
}

// holdTable merges what every visitor is holding into the one level the ESP sees, like the real
// hardware: on a ladder the lowest button (lowest voltage) wins, the flash sync and a WLED button are
// down if anyone holds them.
type holdTable struct {
	mu      sync.Mutex
	maxHold time.Duration
	ladder  [len(ladderButtons)]map[uint64]hold
	flash   map[uint64]time.Time
	wled    [maxWledButton + 1]map[uint64]time.Time
	sentCh  [len(ladderButtons)]int
	sentFl  bool
	sentBtn [maxWledButton + 1]bool
}

func newHoldTable(maxHold time.Duration) *holdTable {
	t := &holdTable{maxHold: maxHold, flash: map[uint64]time.Time{}}
	for i := range t.ladder {
		t.ladder[i] = map[uint64]hold{}
	}
	for i := range t.wled {
		t.wled[i] = map[uint64]time.Time{}
	}
	return t
}

// set records a visitor's ladder/flash level and returns the messages for the ESP (only when the merged level changes).
func (t *holdTable) set(client uint64, c command, now time.Time) [][]byte {
	t.mu.Lock()
	defer t.mu.Unlock()
	switch c.kind {
	case cmdLadder:
		if c.btn == 0 {
			delete(t.ladder[c.ch], client)
		} else if h, ok := t.ladder[c.ch][client]; !ok || h.btn != c.btn {
			t.ladder[c.ch][client] = hold{c.btn, now}
		}
	case cmdFlash:
		if !c.on {
			delete(t.flash, client)
		} else if _, ok := t.flash[client]; !ok {
			t.flash[client] = now
		}
	case cmdHold:
		if !c.on {
			delete(t.wled[c.btn], client)
		} else if _, ok := t.wled[c.btn][client]; !ok {
			t.wled[c.btn][client] = now
		}
	}
	return t.diff()
}

// drop releases everything a visitor held (disconnect).
func (t *holdTable) drop(client uint64) [][]byte {
	t.mu.Lock()
	defer t.mu.Unlock()
	for i := range t.ladder {
		delete(t.ladder[i], client)
	}
	delete(t.flash, client)
	for i := range t.wled {
		delete(t.wled[i], client)
	}
	return t.diff()
}

// expire releases holds longer than maxHold, so nobody can keep a button pressed forever.
func (t *holdTable) expire(now time.Time) [][]byte {
	t.mu.Lock()
	defer t.mu.Unlock()
	for i := range t.ladder {
		for id, h := range t.ladder[i] {
			if now.Sub(h.since) > t.maxHold {
				delete(t.ladder[i], id)
			}
		}
	}
	for id, since := range t.flash {
		if now.Sub(since) > t.maxHold {
			delete(t.flash, id)
		}
	}
	for i := range t.wled {
		for id, since := range t.wled[i] {
			if now.Sub(since) > t.maxHold {
				delete(t.wled[i], id)
			}
		}
	}
	return t.diff()
}

// resync returns the full merged state (after the ESP reconnects, it forgot the simulated levels).
func (t *holdTable) resync() [][]byte {
	t.mu.Lock()
	defer t.mu.Unlock()
	var out [][]byte
	for ch, b := range t.sentCh {
		if b != 0 {
			out = append(out, ladderWire(ch, b))
		}
	}
	if t.sentFl {
		out = append(out, flashWire(true))
	}
	for b, down := range t.sentBtn {
		if down {
			out = append(out, holdWire(b, true))
		}
	}
	return out
}

func (t *holdTable) diff() [][]byte {
	var out [][]byte
	for ch, holds := range t.ladder {
		eff := 0
		for _, h := range holds {
			if eff == 0 || h.btn < eff {
				eff = h.btn
			}
		}
		if eff != t.sentCh[ch] {
			t.sentCh[ch] = eff
			out = append(out, ladderWire(ch, eff))
		}
	}
	if fl := len(t.flash) > 0; fl != t.sentFl {
		t.sentFl = fl
		out = append(out, flashWire(fl))
	}
	for b, holds := range t.wled {
		if down := len(holds) > 0; down != t.sentBtn[b] {
			t.sentBtn[b] = down
			out = append(out, holdWire(b, down))
		}
	}
	return out
}
