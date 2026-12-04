package main

import (
	"context"
	"encoding/json"
	"log"
	"net/http"
	"sync"
	"sync/atomic"
	"time"

	"github.com/coder/websocket"
)

type hubConfig struct {
	wledHost   string
	maxClients int
	rate       float64 // commands per second per visitor
	burst      float64
	globalRate float64 // commands per second to the ESP, all visitors together
	maxHold    time.Duration
	backupDir  string // backups before every write from the Beheer panel
}

type client struct {
	id      uint64
	send    chan outMsg
	bucket  *tokenBucket
	noticed time.Time
}

type outMsg struct {
	typ  websocket.MessageType
	data []byte
}

// hub keeps one connection to WLED's /ws (state, commands) and one to /drlove/live (LED colour frames, no video)
// and fans them out to every visitor. WLED itself only accepts a handful of websocket clients.
type hub struct {
	cfg    hubConfig
	holds  *holdTable
	nextID atomic.Uint64

	mu        sync.Mutex
	clients   map[*client]struct{} // /ws
	live      map[*client]struct{} // /drlove/live
	liveWake  chan struct{}
	state     json.RawMessage
	info      json.RawMessage
	upstream  chan []byte
	connected bool
	global    *tokenBucket
	meta      metaCache
	palx      metaCache
	writes    writeState
}

func newHub(cfg hubConfig) *hub {
	return &hub{
		cfg:      cfg,
		holds:    newHoldTable(cfg.maxHold),
		clients:  map[*client]struct{}{},
		live:     map[*client]struct{}{},
		liveWake: make(chan struct{}, 1),
		upstream: make(chan []byte, 64),
		global:   newBucket(cfg.globalRate, cfg.globalRate*2),
		writes:   writeState{dir: cfg.backupDir},
	}
}

func (h *hub) run(ctx context.Context) {
	go h.runControl(ctx)
	go h.runLive(ctx)
	tick := time.NewTicker(250 * time.Millisecond)
	defer tick.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case now := <-tick.C:
			h.toEsp(h.holds.expire(now)...)
		}
	}
}

func (h *hub) online() bool {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.connected
}

// toEsp queues messages for WLED; dropped while WLED is unreachable.
func (h *hub) toEsp(msgs ...[]byte) {
	for _, m := range msgs {
		select {
		case h.upstream <- m:
		default:
			log.Printf("wachtrij naar WLED vol, bericht verworpen")
		}
	}
}

func (h *hub) runControl(ctx context.Context) {
	url := "ws://" + h.cfg.wledHost + "/ws"
	for ctx.Err() == nil {
		dctx, cancel := context.WithTimeout(ctx, 5*time.Second)
		conn, _, err := websocket.Dial(dctx, url, nil)
		cancel()
		if err != nil {
			log.Printf("WLED %s niet bereikbaar: %v", url, err)
			sleep(ctx, 3*time.Second)
			continue
		}
		conn.SetReadLimit(64 << 10)
		log.Printf("verbonden met WLED %s", url)
		h.setConnected(true)
		h.serveControl(ctx, conn)
		h.setConnected(false)
		log.Printf("verbinding met WLED verbroken")
		sleep(ctx, time.Second)
	}
}

func (h *hub) serveControl(ctx context.Context, conn *websocket.Conn) {
	cctx, cancel := context.WithCancel(ctx)
	defer cancel()
	defer conn.CloseNow()
	for len(h.upstream) > 0 { // stale commands from before the reconnect
		<-h.upstream
	}
	go func() {
		defer cancel()
		write := func(b []byte) bool {
			wctx, c := context.WithTimeout(cctx, 5*time.Second)
			defer c()
			return conn.Write(wctx, websocket.MessageText, b) == nil
		}
		if !write([]byte(`{"v":true}`)) {
			return
		}
		for _, m := range h.holds.resync() {
			if !write(m) {
				return
			}
		}
		ping := time.NewTicker(20 * time.Second)
		defer ping.Stop()
		for {
			select {
			case <-cctx.Done():
				return
			case m := <-h.upstream:
				if !write(m) {
					return
				}
			case <-ping.C:
				pctx, c := context.WithTimeout(cctx, 10*time.Second)
				err := conn.Ping(pctx)
				c()
				if err != nil {
					return
				}
			}
		}
	}()
	for {
		typ, data, err := conn.Read(cctx)
		if err != nil {
			return
		}
		if typ == websocket.MessageText {
			h.onWledText(data)
		}
	}
}

func (h *hub) setConnected(on bool) {
	h.mu.Lock()
	h.connected = on
	if !on {
		h.state, h.info = nil, nil
	}
	h.mu.Unlock()
	if !on {
		h.broadcast(h.clients, outMsg{websocket.MessageText, notice("Dr Love is nu niet bereikbaar – even geduld")})
	}
}

// WLED pushes {"state":…,"info":…} on every change; keep the latest parts for new visitors.
func (h *hub) onWledText(data []byte) {
	var m map[string]json.RawMessage
	if json.Unmarshal(data, &m) != nil {
		return
	}
	h.mu.Lock()
	if s, ok := m["state"]; ok {
		h.state = s
	}
	if i, ok := m["info"]; ok {
		h.info = i
	}
	h.mu.Unlock()
	h.broadcast(h.clients, outMsg{websocket.MessageText, data})
}

func (h *hub) snapshot() []byte {
	h.mu.Lock()
	defer h.mu.Unlock()
	if h.state == nil || h.info == nil {
		return nil
	}
	b, _ := json.Marshal(map[string]json.RawMessage{"state": h.state, "info": h.info})
	return b
}

// The live feed costs the ESP CPU, so it only runs while someone watches.
func (h *hub) runLive(ctx context.Context) {
	url := "ws://" + h.cfg.wledHost + "/drlove/live"
	for ctx.Err() == nil {
		if h.liveCount() == 0 {
			select {
			case <-ctx.Done():
				return
			case <-h.liveWake:
				continue
			}
		}
		dctx, cancel := context.WithTimeout(ctx, 5*time.Second)
		conn, _, err := websocket.Dial(dctx, url, nil)
		cancel()
		if err != nil {
			sleep(ctx, 3*time.Second)
			continue
		}
		conn.SetReadLimit(64 << 10)
		lctx, stop := context.WithCancel(ctx)
		go func() { // hang up 10 s after the last viewer leaves
			idle := time.Time{}
			t := time.NewTicker(time.Second)
			defer t.Stop()
			for {
				select {
				case <-lctx.Done():
					return
				case now := <-t.C:
					if h.liveCount() > 0 {
						idle = time.Time{}
					} else if idle.IsZero() {
						idle = now
					} else if now.Sub(idle) > 10*time.Second {
						stop()
						return
					}
				}
			}
		}()
		for {
			typ, data, err := conn.Read(lctx)
			if err != nil {
				break
			}
			if typ == websocket.MessageBinary {
				h.broadcastLatest(h.live, outMsg{websocket.MessageBinary, data})
			}
		}
		stop()
		conn.CloseNow()
		sleep(ctx, time.Second)
	}
}

func (h *hub) liveCount() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return len(h.live)
}

// broadcast never blocks: a slow visitor just misses messages (the next frame/state replaces them).
func (h *hub) broadcast(set map[*client]struct{}, m outMsg) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for c := range set {
		select {
		case c.send <- m:
		default:
		}
	}
}

// broadcastLatest is for LED frames: a slow visitor drops the oldest queued frame, so the view never lags behind.
func (h *hub) broadcastLatest(set map[*client]struct{}, m outMsg) {
	h.mu.Lock()
	defer h.mu.Unlock()
	for c := range set {
		select {
		case c.send <- m:
			continue
		default:
		}
		select {
		case <-c.send:
		default:
		}
		select {
		case c.send <- m:
		default:
		}
	}
}

func notice(text string) []byte {
	b, _ := json.Marshal(map[string]string{"hostNotice": text})
	return b
}

func (h *hub) addClient(set map[*client]struct{}, queue int) *client {
	h.mu.Lock()
	defer h.mu.Unlock()
	if len(set) >= h.cfg.maxClients {
		return nil
	}
	c := &client{id: h.nextID.Add(1), send: make(chan outMsg, queue), bucket: newBucket(h.cfg.rate, h.cfg.burst)}
	set[c] = struct{}{}
	return c
}

func (h *hub) removeClient(set map[*client]struct{}, c *client) {
	h.mu.Lock()
	delete(set, c)
	h.mu.Unlock()
}

func (h *hub) serveWS(w http.ResponseWriter, r *http.Request) {
	conn, err := websocket.Accept(w, r, nil) // default: Origin must match Host
	if err != nil {
		return
	}
	defer conn.CloseNow()
	conn.SetReadLimit(maxCommandBytes)
	c := h.addClient(h.clients, 32)
	if c == nil {
		conn.Close(websocket.StatusTryAgainLater, "te veel bezoekers")
		return
	}
	defer func() {
		h.removeClient(h.clients, c)
		h.toEsp(h.holds.drop(c.id)...)
	}()
	ctx, cancel := context.WithCancel(r.Context())
	defer cancel()
	go writer(ctx, cancel, conn, c)
	c.send <- outMsg{websocket.MessageText, []byte(`{"hostPanel":true}`)}
	if snap := h.snapshot(); snap != nil {
		c.send <- outMsg{websocket.MessageText, snap}
	} else {
		c.send <- outMsg{websocket.MessageText, notice("Dr Love is nu niet bereikbaar – even geduld")}
	}
	for {
		typ, data, err := conn.Read(ctx)
		if err != nil {
			return
		}
		if typ != websocket.MessageText {
			continue
		}
		h.onClientText(c, data, time.Now())
	}
}

func (h *hub) onClientText(c *client, data []byte, now time.Time) {
	cmd := parseCommand(data)
	if cmd.kind == cmdInvalid {
		return
	}
	if !cmd.isRelease() {
		h.mu.Lock()
		ok := c.bucket.allow(now) && h.global.allow(now)
		h.mu.Unlock()
		if !ok {
			if now.Sub(c.noticed) > 2*time.Second {
				c.noticed = now
				trySend(c, outMsg{websocket.MessageText, notice("Rustig aan: te veel drukken, even wachten")})
			}
			return
		}
	}
	switch cmd.kind {
	case cmdInfo:
		if snap := h.snapshot(); snap != nil {
			trySend(c, outMsg{websocket.MessageText, snap})
		}
	case cmdLadder, cmdFlash, cmdHold:
		h.toEsp(h.holds.set(c.id, cmd, now)...)
	default:
		h.toEsp(cmd.wire())
	}
}

func (h *hub) serveLive(w http.ResponseWriter, r *http.Request) {
	conn, err := websocket.Accept(w, r, nil)
	if err != nil {
		return
	}
	defer conn.CloseNow()
	conn.SetReadLimit(maxCommandBytes)
	c := h.addClient(h.live, 2)
	if c == nil {
		conn.Close(websocket.StatusTryAgainLater, "te veel bezoekers")
		return
	}
	defer h.removeClient(h.live, c)
	select {
	case h.liveWake <- struct{}{}:
	default:
	}
	ctx, cancel := context.WithCancel(r.Context())
	defer cancel()
	go writer(ctx, cancel, conn, c)
	for { // nothing to read, but reading notices the close
		if _, _, err := conn.Read(ctx); err != nil {
			return
		}
	}
}

func trySend(c *client, m outMsg) {
	select {
	case c.send <- m:
	default:
	}
}

func writer(ctx context.Context, cancel context.CancelFunc, conn *websocket.Conn, c *client) {
	defer cancel()
	for {
		select {
		case <-ctx.Done():
			return
		case m := <-c.send:
			wctx, done := context.WithTimeout(ctx, 5*time.Second)
			err := conn.Write(wctx, m.typ, m.data)
			done()
			if err != nil {
				return
			}
		}
	}
}

func sleep(ctx context.Context, d time.Duration) {
	select {
	case <-ctx.Done():
	case <-time.After(d):
	}
}
