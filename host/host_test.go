package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/cookiejar"
	"net/http/httptest"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/coder/websocket"
)

func TestParseCommandAllowlist(t *testing.T) {
	ok := map[string]string{
		`{"DrLove":{"btn":1,"act":"short"}}`:        `{"DrLove":{"btn":1,"act":"short"}}`,
		`{"DrLove":{"btn":4,"act":"double"}}`:       `{"DrLove":{"btn":4,"act":"double"}}`,
		`{"DrLoveLadder":{"sim":{"ch":1,"btn":3}}}`: `{"DrLoveLadder":{"sim":{"ch":1,"btn":3}}}`,
		`{"DrLoveLadder":{"sim":{"ch":0,"btn":0}}}`: `{"DrLoveLadder":{"sim":{"ch":0,"btn":0}}}`,
		`{"DrLoveLadder":{"sim":{"flash":1}}}`:      `{"DrLoveLadder":{"sim":{"flash":1}}}`,
		`{"DrLove":{"btn":2,"down":true}}`:          `{"DrLove":{"btn":2,"down":true}}`,
		`{"on":false}`:                              `{"on":false}`,
		`{"ps":3}`:                                  `{"ps":3,"v":true}`,
		`{"bri":128}`:                               `{"bri":128,"v":true}`,
		`{"seg":{"fx":9,"pal":2,"sx":10,"ix":200,"col":[[255,0,0],[0,0,0]]}}`: `{"seg":{"col":[[255,0,0],[0,0,0]],"fx":9,"ix":200,"pal":2,"sx":10},"v":true}`,
		`{"seg":{"id":0,"fx":1}}`: `{"seg":{"fx":1,"id":0},"v":true}`,
		`{"transition":7}`:        `{"transition":7,"v":true}`,
		`{"seg":{"c1":1,"c2":2,"c3":3,"o1":true,"o2":false,"o3":true,"rev":true,"mi":false}}`: `{"seg":{"c1":1,"c2":2,"c3":3,"mi":false,"o1":true,"o2":false,"o3":true,"rev":true},"v":true}`,
		`{"seg":[{"id":0,"sel":true},{"id":4,"on":false,"bri":0,"frz":true}]}`:                `{"seg":[{"id":0,"sel":true},{"bri":0,"frz":true,"id":4,"on":false}],"v":true}`,
	}
	for in, want := range ok {
		if got := string(parseCommand([]byte(in)).wire()); got != want {
			t.Errorf("%s -> %q, want %q", in, got, want)
		}
	}
	if parseCommand([]byte(`{"v":true}`)).kind != cmdInfo {
		t.Error("v:true should be an info request")
	}
	bad := []string{
		`{"DrLove":{"btn":0,"act":"short"}}`, // button 0 is the power switch
		`{"DrLove":{"btn":5,"act":"short"}}`,
		`{"DrLove":{"btn":1,"act":"reboot"}}`,
		`{"DrLove":{"btn":1,"act":"short","down":true}}`,
		`{"DrLove":{"btn":0,"down":true}}`, `{"DrLove":{"btn":1,"down":1}}`,
		`{"DrLoveLadder":{"sim":{"ch":0,"btn":3}}}`, // STERNUM has 2 buttons
		`{"DrLoveLadder":{"sim":{"ch":2,"btn":1}}}`,
		`{"DrLoveLadder":{"sim":{"ch":1,"mv":200}}}`, // raw voltages not allowed
		`{"on":true,"ps":3}`,                         // anything extra
		`{"rb":true}`, `{"psave":5}`, `{"pdel":5}`, `{"v":false}`, `{}`, `[]`, `nonsense`,
		`{"ps":0}`, `{"ps":251}`, `{"ps":"3"}`, `{"bri":0}`, `{"bri":300}`, `{"nl":{"on":true}}`, `{"udpn":{"send":true}}`,
		`{"seg":[{"fx":1}]}`, `{"seg":[]}`, `{"seg":[{"id":0}]}`, `{"seg":[{"id":32,"fx":1}]}`, `{"seg":{"fx":256}}`,
		`{"seg":{"n":"x"}}`, `{"seg":{"set":4}}`, `{"seg":{"grp":2}}`, `{"seg":[{"id":1,"fx":1,"grp":2}]}`, `{"seg":{"on":"true"}}`,
		`{"seg":{"stop":10}}`, `{"transition":256}`, `{"seg":[{"id":0,"fx":1},{"id":1,"len":3}]}`, `{"seg":{"col":[[1,2]]}}`, `{"seg":{}}`,
		`{"seg":{"col":[[1,2,3],[1,2,3],[1,2,3],[1,2,3]]}}`, `{"seg":{"col":[[1,2,999]]}}`, `{"seg":{"fx":1,"start":0}}`,
		`{"on":true,"on":false,"bri":255}`,
		`{"on":true,"v":true}`,
	}
	for _, in := range bad {
		if c := parseCommand([]byte(in)); c.kind != cmdInvalid {
			t.Errorf("%s should be rejected, got %+v", in, c)
		}
	}
}

func TestHoldsLowestButtonWinsAndRelease(t *testing.T) {
	now := time.Unix(0, 0)
	h := newHoldTable(8 * time.Second)
	lad := func(ch, btn int) command { return command{kind: cmdLadder, ch: ch, btn: btn} }
	expect := func(got [][]byte, want ...string) {
		t.Helper()
		if len(got) != len(want) {
			t.Fatalf("got %q, want %q", got, want)
		}
		for i := range want {
			if string(got[i]) != want[i] {
				t.Fatalf("got %q, want %q", got, want)
			}
		}
	}
	expect(h.set(1, lad(1, 3), now), `{"DrLoveLadder":{"sim":{"ch":1,"btn":3}}}`)
	expect(h.set(2, lad(1, 2), now), `{"DrLoveLadder":{"sim":{"ch":1,"btn":2}}}`)
	expect(h.set(1, lad(1, 3), now)) // unchanged: nothing to send
	expect(h.set(2, lad(1, 0), now), `{"DrLoveLadder":{"sim":{"ch":1,"btn":3}}}`)
	expect(h.set(3, command{kind: cmdFlash, on: true}, now), `{"DrLoveLadder":{"sim":{"flash":1}}}`)
	expect(h.resync(), `{"DrLoveLadder":{"sim":{"ch":1,"btn":3}}}`, `{"DrLoveLadder":{"sim":{"flash":1}}}`)
	expect(h.drop(1), `{"DrLoveLadder":{"sim":{"ch":1,"btn":0}}}`)
	expect(h.expire(now.Add(5 * time.Second)))
	expect(h.expire(now.Add(9*time.Second)), `{"DrLoveLadder":{"sim":{"flash":0}}}`)

	arc := func(b int, down bool) command { return command{kind: cmdHold, btn: b, on: down} }
	expect(h.set(1, arc(1, true), now), `{"DrLove":{"btn":1,"down":true}}`)
	expect(h.set(2, arc(1, true), now)) // already down
	expect(h.set(1, arc(1, false), now))
	expect(h.resync(), `{"DrLove":{"btn":1,"down":true}}`)
	expect(h.drop(2), `{"DrLove":{"btn":1,"down":false}}`)
	if !arc(1, false).isRelease() {
		t.Error("an arcade release must never be rate limited")
	}
}

func TestTokenBucket(t *testing.T) {
	now := time.Unix(0, 0)
	b := newBucket(2, 3)
	for i := 0; i < 3; i++ {
		if !b.allow(now) {
			t.Fatalf("burst %d refused", i)
		}
	}
	if b.allow(now) {
		t.Fatal("over burst allowed")
	}
	if !b.allow(now.Add(500 * time.Millisecond)) {
		t.Fatal("refill not allowed")
	}
}

func TestSessionAndNext(t *testing.T) {
	a := newAuth("geheim123", "")
	now := time.Now()
	req := func(v string) *http.Request {
		r := httptest.NewRequest("GET", "/", nil)
		r.AddCookie(&http.Cookie{Name: cookieName, Value: v})
		return r
	}
	good := a.sign(now.Add(time.Hour).Unix())
	if !a.valid(req(good), now) {
		t.Fatal("valid session refused")
	}
	if a.valid(req(a.sign(now.Add(-time.Second).Unix())), now) {
		t.Fatal("expired session accepted")
	}
	if a.valid(req(good+"0"), now) || newAuth("anders123", "").valid(req(good), now) {
		t.Fatal("forged session accepted")
	}
	for in, want := range map[string]string{"/viewer/?a=1": "/viewer/?a=1", "//evil.com": "/", "https://evil.com": "/", `/\evil`: "/", "": "/"} {
		if got := safeNext(in); got != want {
			t.Errorf("safeNext(%q) = %q", in, got)
		}
	}
}

// fakeWled records what reaches the ESP and answers {"v":true} like WLED.
type fakeWled struct {
	mu   sync.Mutex
	got  []string
	conn *websocket.Conn
}

func (f *fakeWled) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	switch r.URL.Path {
	case "/json/eff":
		w.Write([]byte(`["Solid","Blink"]`))
		return
	case "/json/pal":
		w.Write([]byte(`["Default","Rainbow"]`))
		return
	case "/presets.json":
		w.Write([]byte(`{"0":{},"2":{"n":"Hart kort"},"3":{"n":"Hart lang"},"7":{}}`))
		return
	}
	c, err := websocket.Accept(w, r, nil)
	if err != nil {
		return
	}
	f.mu.Lock()
	f.conn = c
	f.mu.Unlock()
	for {
		_, data, err := c.Read(r.Context())
		if err != nil {
			return
		}
		if string(data) == `{"v":true}` {
			c.Write(r.Context(), websocket.MessageText, []byte(`{"state":{"on":true},"info":{"name":"DrLove","leds":{"count":5}}}`))
			continue
		}
		f.mu.Lock()
		f.got = append(f.got, string(data))
		f.mu.Unlock()
	}
}

func (f *fakeWled) received() []string {
	f.mu.Lock()
	defer f.mu.Unlock()
	return append([]string(nil), f.got...)
}

func waitFor(t *testing.T, what string, cond func() bool) {
	t.Helper()
	for end := time.Now().Add(3 * time.Second); time.Now().Before(end); time.Sleep(20 * time.Millisecond) {
		if cond() {
			return
		}
	}
	t.Fatal("timeout: " + what)
}

func TestEndToEnd(t *testing.T) {
	fw := &fakeWled{}
	wled := httptest.NewServer(fw)
	defer wled.Close()

	web := t.TempDir()
	os.MkdirAll(filepath.Join(web, "viewer"), 0o755)
	os.WriteFile(filepath.Join(web, "viewer", "index.html"), []byte("viewer"), 0o644)

	h := newHub(hubConfig{wledHost: strings.TrimPrefix(wled.URL, "http://"), maxClients: 10,
		rate: 2, burst: 3, globalRate: 100, maxHold: 8 * time.Second})
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go h.run(ctx)
	srv := httptest.NewServer(routes(newAuth("geheim123", ""), h, web, "S"))
	defer srv.Close()
	waitFor(t, "hub connects to WLED", h.online)

	// not logged in: page redirects to login, websocket refused
	noRedirect := &http.Client{CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse }}
	resp, _ := noRedirect.Get(srv.URL + "/viewer/")
	if resp.StatusCode != http.StatusSeeOther || !strings.HasPrefix(resp.Header.Get("Location"), "/login") {
		t.Fatalf("anonymous page: %d %s", resp.StatusCode, resp.Header.Get("Location"))
	}
	if _, _, err := websocket.Dial(ctx, "ws"+srv.URL[4:]+"/ws", nil); err == nil {
		t.Fatal("anonymous websocket accepted")
	}

	jar, _ := cookiejar.New(nil)
	browser := &http.Client{Jar: jar}
	if resp, _ := browser.PostForm(srv.URL+"/login", url.Values{"password": {"fout"}}); resp.StatusCode != http.StatusUnauthorized {
		t.Fatalf("wrong password: %d", resp.StatusCode)
	}
	resp, err := browser.PostForm(srv.URL+"/login", url.Values{"password": {"geheim123"}, "next": {"/viewer/"}})
	if err != nil || resp.StatusCode != http.StatusOK || resp.Request.URL.Path != "/viewer/" {
		t.Fatalf("login: %v %v", err, resp)
	}

	conn, _, err := websocket.Dial(ctx, "ws"+srv.URL[4:]+"/ws", &websocket.DialOptions{HTTPClient: browser,
		HTTPHeader: http.Header{"Origin": {srv.URL}}})
	if err != nil {
		t.Fatal(err)
	}
	_, hello, _ := conn.Read(ctx)
	_, first, err := conn.Read(ctx)
	if string(hello) != `{"hostPanel":true}` || err != nil || !strings.Contains(string(first), `"leds":{"count":5}`) {
		t.Fatalf("first messages: %s %s %v", hello, first, err)
	}
	resp, err = browser.Get(srv.URL + "/drlove/meta")
	if err != nil || resp.StatusCode != http.StatusOK {
		t.Fatalf("meta: %v %v", err, resp)
	}
	var m meta
	json.NewDecoder(resp.Body).Decode(&m)
	resp.Body.Close()
	if len(m.Effects) != 2 || len(m.Palettes) != 2 || len(m.Presets) != 3 || m.Presets[0] != (presetName{2, "Hart kort"}) || m.Presets[2].Name != "Preset 7" {
		t.Fatalf("meta: %+v", m)
	}

	send := func(s string) { conn.Write(ctx, websocket.MessageText, []byte(s)) }
	send(`{"seg":[{"fx":1}]}`)                        // blocked
	send(`{"psave":9}`)                               // blocked
	send(`{"ps":3}`)                                  // 1: everyone may pick presets
	send(`{"DrLove":{"btn":2,"act":"long"}}`)         // 2
	send(`{"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}`) // 3 (burst used up)
	send(`{"DrLove":{"btn":3,"act":"short"}}`)        // rate limited
	waitFor(t, "commands reach WLED", func() bool { return len(fw.received()) >= 3 })
	_, notice, _ := conn.Read(ctx)
	if !strings.Contains(string(notice), "hostNotice") {
		t.Fatalf("expected rate-limit notice, got %s", notice)
	}
	conn.Close(websocket.StatusNormalClosure, "")
	waitFor(t, "disconnect releases the held ladder button", func() bool { return len(fw.received()) == 4 })
	want := []string{`{"ps":3,"v":true}`, `{"DrLove":{"btn":2,"act":"long"}}`, `{"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}`,
		`{"DrLoveLadder":{"sim":{"ch":0,"btn":0}}}`}
	for i, w := range want {
		if fw.received()[i] != w {
			t.Fatalf("WLED got %q, want %q", fw.received(), want)
		}
	}
}

func TestBroadcastLatestDropsOldestFrame(t *testing.T) {
	h := newHub(hubConfig{maxClients: 10})
	c := h.addClient(h.live, 2)
	for i := byte(1); i <= 5; i++ {
		h.broadcastLatest(h.live, outMsg{websocket.MessageBinary, []byte{i}})
	}
	if len(c.send) != 2 {
		t.Fatalf("queue = %d, want 2", len(c.send))
	}
	if a, b := (<-c.send).data[0], (<-c.send).data[0]; a != 4 || b != 5 {
		t.Fatalf("got frames %d,%d, want 4,5", a, b)
	}
}

// httpWled is a WLED that only speaks HTTP: presets.json, /json/cfg (GET and partial POST) and psave/pdel.
type httpWled struct {
	mu      sync.Mutex
	presets map[string]map[string]any
	ladder  map[string]any
	core    map[string]any
	posts   []string
}

func (f *httpWled) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	f.mu.Lock()
	defer f.mu.Unlock()
	body, _ := io.ReadAll(r.Body)
	if r.Method == http.MethodPost {
		f.posts = append(f.posts, r.URL.Path+" "+string(body))
	}
	switch {
	case r.URL.Path == "/json/eff":
		w.Write([]byte(`["Solid","Blink"]`))
	case r.URL.Path == "/json/pal":
		w.Write([]byte(`["Default"]`))
	case r.URL.Path == "/json/fxdata":
		w.Write([]byte(`["","!,Duty cycle;!,!;!;01"]`))
	case r.URL.Path == "/presets.json":
		json.NewEncoder(w).Encode(f.presets)
	case r.URL.Path == "/json/cfg" && r.Method == http.MethodGet:
		json.NewEncoder(w).Encode(map[string]any{
			"id": map[string]any{"name": "DrLove"}, "um": map[string]any{ladderUsermod: f.ladder, "DrLove": f.core},
			"nw":    map[string]any{"espnow": true, "linked_remote": []any{"aabbccddeeff"}, "ins": []any{map[string]any{"ssid": "thuis", "pskl": 8}}},
			"hw":    map[string]any{"led": map[string]any{"fps": 25, "rgbwm": 255, "total": 235, "ins": []any{}}},
			"light": map[string]any{"gc": map[string]any{"bri": 1, "col": 2.2, "val": 2.2}, "tr": map[string]any{"dur": 7, "rpc": 5}},
		})
	case r.URL.Path == "/json/cfg":
		var p struct {
			Um map[string]map[string]any `json:"um"`
		}
		json.Unmarshal(body, &p)
		f.ladder = p.Um[ladderUsermod]
		f.core = p.Um[coreUsermod]
		w.Write([]byte(`{"success":true}`))
	case r.URL.Path == "/json/state":
		var p struct {
			Psave, Pdel int
			N           string
		}
		json.Unmarshal(body, &p)
		if p.Psave > 0 {
			f.presets[fmt.Sprint(p.Psave)] = map[string]any{"n": p.N}
		}
		delete(f.presets, fmt.Sprint(p.Pdel))
		w.Write([]byte(`{"success":true}`))
	default:
		http.NotFound(w, r)
	}
}

func TestPresetAndMapWrites(t *testing.T) {
	fw := &httpWled{
		presets: map[string]map[string]any{"0": {}, "2": {"n": "Hart kort"}},
		ladder: map[string]any{
			"sternum": map[string]any{"k1": []any{2, 3, 4}, "k2": []any{13, 14, 15}},
			"apex":    map[string]any{"k1": []any{16, 17, 18}, "k2": []any{19, 20, 21}, "k3": []any{22, 23, 24}},
			"flash":   map[string]any{"preset": 30, "pin": -1},
			"longMs":  700,
		},
		core: map[string]any{"enabled": true},
	}
	wled := httptest.NewServer(fw)
	defer wled.Close()
	web := t.TempDir()
	os.MkdirAll(filepath.Join(web, "viewer"), 0o755)
	os.WriteFile(filepath.Join(web, "viewer", "index.html"), []byte("viewer"), 0o644)
	backups := filepath.Join(t.TempDir(), "backups")
	h := newHub(hubConfig{wledHost: strings.TrimPrefix(wled.URL, "http://"), maxClients: 10, backupDir: backups})
	srv := httptest.NewServer(routes(newAuth("geheim123", ""), h, web, "S"))
	defer srv.Close()
	jar, _ := cookiejar.New(nil)
	browser := &http.Client{Jar: jar}
	browser.PostForm(srv.URL+"/login", url.Values{"password": {"geheim123"}})

	post := func(path, body, origin string) (int, meta) {
		t.Helper()
		req, _ := http.NewRequest("POST", srv.URL+path, bytes.NewBufferString(body))
		req.Header.Set("Content-Type", "application/json")
		if origin != "" {
			req.Header.Set("Origin", origin)
		}
		resp, err := browser.Do(req)
		if err != nil {
			t.Fatal(err)
		}
		defer resp.Body.Close()
		var m meta
		json.NewDecoder(resp.Body).Decode(&m)
		return resp.StatusCode, m
	}

	if code, _ := post("/drlove/preset", `{"action":"save","id":5,"name":"x"}`, ""); code != http.StatusForbidden {
		t.Fatalf("no Origin: %d", code)
	}
	if code, _ := post("/drlove/preset", `{"action":"save","id":5,"name":"x"}`, "https://evil.example"); code != http.StatusForbidden {
		t.Fatalf("foreign Origin: %d", code)
	}
	for _, bad := range []string{`{"action":"save","id":251,"name":"x"}`, `{"action":"save","id":5,"name":"  "}`,
		`{"action":"save","id":5,"name":"` + strings.Repeat("a", 33) + `"}`, `{"action":"wipe","id":5}`} {
		if code, _ := post("/drlove/preset", bad, srv.URL); code != http.StatusBadRequest {
			t.Fatalf("%s: %d", bad, code)
		}
	}
	code, m := post("/drlove/preset", `{"action":"save","id":5,"name":"Regen & spar\nkles"}`, srv.URL)
	if code != http.StatusOK || len(m.Presets) != 2 || m.Presets[1] != (presetName{5, "Regen & sparkles"}) || len(m.FxData) != 2 {
		t.Fatalf("save: %d %+v", code, m)
	}
	if code, m = post("/drlove/preset", `{"action":"delete","id":2}`, srv.URL); code != http.StatusOK || len(m.Presets) != 1 {
		t.Fatalf("delete: %d %+v", code, m)
	}

	code, m = post("/drlove/map", `{"pad":"apex","btn":3,"act":1,"ps":5}`, srv.URL)
	if code != http.StatusOK || m.Map == nil || m.Map.Apex[2] != [3]int{22, 5, 24} || m.Map.Sternum[0] != [3]int{2, 3, 4} {
		t.Fatalf("map: %d %+v", code, m.Map)
	}
	if code, m = post("/drlove/map", `{"pad":"flash","ps":0}`, srv.URL); code != http.StatusOK || m.Map.Flash != 0 {
		t.Fatalf("flash: %d %+v", code, m.Map)
	}
	for _, bad := range []string{`{"pad":"sternum","btn":3,"act":0,"ps":1}`, `{"pad":"apex","btn":1,"act":3,"ps":1}`,
		`{"pad":"apex","btn":1,"act":0,"ps":251}`, `{"pad":"apex","btn":1,"act":0}`, `{"pad":"hw","btn":1,"act":0,"ps":1}`} {
		if code, _ := post("/drlove/map", bad, srv.URL); code != http.StatusBadRequest {
			t.Fatalf("%s: %d", bad, code)
		}
	}
	wantPosts := []string{
		`/json/state {"ib":true,"n":"Regen & sparkles","psave":5,"sb":true}`,
		`/json/state {"pdel":2}`,
		// the whole "um" plus the settings WLED would otherwise reset; only the one preset number differs
		`/json/cfg {"hw":{"led":{"fps":25,"rgbwm":255}},"light":{"gc":{"bri":1,"col":2.2,"val":2.2},"tr":{"dur":7}},"nw":{"espnow":true,"linked_remote":["aabbccddeeff"]},"um":{"DrLove":{"enabled":true},"DrLove Ladder":{"apex":{"k1":[16,17,18],"k2":[19,20,21],"k3":[22,5,24]},"flash":{"pin":-1,"preset":30},"longMs":700,"sternum":{"k1":[2,3,4],"k2":[13,14,15]}}}}`,
		`/json/cfg {"hw":{"led":{"fps":25,"rgbwm":255}},"light":{"gc":{"bri":1,"col":2.2,"val":2.2},"tr":{"dur":7}},"nw":{"espnow":true,"linked_remote":["aabbccddeeff"]},"um":{"DrLove":{"enabled":true},"DrLove Ladder":{"apex":{"k1":[16,17,18],"k2":[19,20,21],"k3":[22,5,24]},"flash":{"pin":-1,"preset":0},"longMs":700,"sternum":{"k1":[2,3,4],"k2":[13,14,15]}}}}`,
	}
	if strings.Join(fw.posts, "\n") != strings.Join(wantPosts, "\n") {
		t.Fatalf("WLED got %q", fw.posts)
	}

	resp, _ := browser.Get(srv.URL + "/drlove/backups")
	var files []string
	json.NewDecoder(resp.Body).Decode(&files)
	resp.Body.Close()
	if len(files) != 4 || !strings.HasPrefix(files[0], "presets-") || !strings.HasPrefix(files[3], "cfg-") {
		t.Fatalf("backups: %q", files)
	}
	resp, _ = browser.Get(srv.URL + "/drlove/backups/" + files[1]) // the first presets backup: before the save
	b, _ := io.ReadAll(resp.Body)
	resp.Body.Close()
	if !strings.Contains(string(b), "Hart kort") || strings.Contains(string(b), "sparkles") {
		t.Fatalf("presets backup: %s", b)
	}
	if resp, _ = browser.Get(srv.URL + "/drlove/backups/..%2f..%2fetc%2fpasswd"); resp.StatusCode != http.StatusNotFound {
		t.Fatalf("traversal: %d", resp.StatusCode)
	}

	if code, m = post("/drlove/pulse", `{"ps":12,"on":true}`, srv.URL); code != http.StatusOK || fmt.Sprint(m.Map.Pulse) != "[12]" || m.Map.Tap != (tapKey{"apex", 3}) {
		t.Fatalf("pulse on: %d %+v", code, m.Map)
	}
	post("/drlove/pulse", `{"ps":5,"on":true}`, srv.URL)
	if code, m = post("/drlove/pulse", `{"ps":12,"on":false}`, srv.URL); code != http.StatusOK || fmt.Sprint(m.Map.Pulse) != "[5]" {
		t.Fatalf("pulse off: %d %+v", code, m.Map)
	}
	if fw.ladder["apex"] == nil || fw.core["enabled"] != true {
		t.Fatalf("pulse must keep the other usermod settings: %+v %+v", fw.ladder, fw.core)
	}
	for _, bad := range []string{`{"ps":0,"on":true}`, `{"ps":5}`, `{"ps":251,"on":false}`} {
		if code, _ := post("/drlove/pulse", bad, srv.URL); code != http.StatusBadRequest {
			t.Fatalf("%s: %d", bad, code)
		}
	}
}
