package main

import (
	"context"
	"encoding/json"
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
		`{"on":false}`:                              `{"on":false}`,
	}
	for in, want := range ok {
		if got := string(parseCommand([]byte(in), false).wire()); got != want {
			t.Errorf("%s -> %q, want %q", in, got, want)
		}
	}
	if parseCommand([]byte(`{"v":true}`), false).kind != cmdInfo {
		t.Error("v:true should be an info request")
	}
	bad := []string{
		`{"DrLove":{"btn":0,"act":"short"}}`, // button 0 is the power switch
		`{"DrLove":{"btn":5,"act":"short"}}`,
		`{"DrLove":{"btn":1,"act":"reboot"}}`,
		`{"DrLoveLadder":{"sim":{"ch":0,"btn":3}}}`, // STERNUM has 2 buttons
		`{"DrLoveLadder":{"sim":{"ch":2,"btn":1}}}`,
		`{"DrLoveLadder":{"sim":{"ch":1,"mv":200}}}`, // raw voltages not allowed
		`{"on":true,"ps":3}`,                         // anything extra
		`{"ps":3}`, `{"rb":true}`, `{"psave":5}`, `{"seg":[{"fx":1}]}`, `{"v":false}`, `{}`, `[]`, `nonsense`,
		`{"on":true,"on":false,"bri":255}`,
		`{"on":true,"v":true}`,
	}
	for _, in := range bad {
		if c := parseCommand([]byte(in), false); c.kind != cmdInvalid {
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

func TestAdminAllowlist(t *testing.T) {
	for in, want := range map[string]string{
		`{"ps":3}`:    `{"ps":3}`,
		`{"bri":128}`: `{"bri":128}`,
		`{"seg":{"fx":9,"pal":2,"sx":10,"ix":200,"col":[[255,0,0],[0,0,0]]}}`: `{"seg":{"col":[[255,0,0],[0,0,0]],"fx":9,"ix":200,"pal":2,"sx":10}}`,
		`{"DrLove":{"btn":1,"act":"short"}}`:                                  `{"DrLove":{"btn":1,"act":"short"}}`,
	} {
		if got := string(parseCommand([]byte(in), true).wire()); got != want {
			t.Errorf("admin %s -> %s, want %s", in, got, want)
		}
	}
	for _, in := range []string{
		`{"ps":0}`, `{"ps":251}`, `{"ps":"3"}`, `{"bri":0}`, `{"bri":300}`, `{"psave":5}`, `{"pdel":5}`, `{"rb":true}`,
		`{"seg":[{"fx":1}]}`, `{"seg":{"id":0,"fx":1}}`, `{"seg":{"fx":256}}`, `{"seg":{"col":[[1,2]]}}`,
		`{"seg":{"col":[[1,2,3],[1,2,3],[1,2,3],[1,2,3]]}}`, `{"seg":{"col":[[1,2,999]]}}`, `{"seg":{}}`,
		`{"seg":{"fx":1,"start":0}}`, `{"ps":3,"bri":9}`, `{"nl":{"on":true}}`, `{"udpn":{"send":true}}`,
	} {
		if c := parseCommand([]byte(in), true); c.kind != cmdInvalid {
			t.Errorf("admin accepted %s as %s", in, c.wire())
		}
	}
	for _, in := range []string{`{"ps":3}`, `{"bri":128}`, `{"seg":{"fx":9}}`} {
		if c := parseCommand([]byte(in), false); c.kind != cmdInvalid {
			t.Errorf("visitor accepted %s", in)
		}
	}
}

func TestAdminSession(t *testing.T) {
	now := time.Now()
	req := func(v string) *http.Request {
		r := httptest.NewRequest("GET", "/", nil)
		r.AddCookie(&http.Cookie{Name: cookieName, Value: v})
		return r
	}
	a := newAuth("geheim123", "beheer123456", "")
	if a.check("beheer123456") != roleAdmin || a.check("geheim123") != roleVisitor || a.check("x") != roleNone {
		t.Fatal("password roles")
	}
	adm, vis := a.sign(roleAdmin, now.Add(time.Hour).Unix()), a.sign(roleVisitor, now.Add(time.Hour).Unix())
	if a.role(req(adm), now) != roleAdmin || a.role(req(vis), now) != roleVisitor {
		t.Fatal("roles from cookies")
	}
	if a.role(req("admin."+vis), now) != roleNone || a.role(req(strings.TrimPrefix(adm, "admin.")), now) != roleNone {
		t.Fatal("role swapped without the key")
	}
	// admin cookies die when the admin login is switched off; plain auth knows no admin password
	b := &auth{password: a.password, secret: a.secret, failures: map[string]*failure{}}
	if b.role(req(adm), now) != roleNone || b.check("") != roleNone {
		t.Fatal("admin without admin password")
	}
	// with a fixed SESSION_SECRET, a new admin password still ends admin sessions but keeps visitors logged in
	c := newAuth("geheim123", "nieuwbeheer99", "vast")
	old := newAuth("geheim123", "beheer123456", "vast")
	if c.role(req(old.sign(roleAdmin, now.Add(time.Hour).Unix())), now) != roleNone ||
		c.role(req(old.sign(roleVisitor, now.Add(time.Hour).Unix())), now) != roleVisitor {
		t.Fatal("admin password rotation with SESSION_SECRET")
	}
	// setting an admin password changes the derived secret (unset: visitor sessions survive the upgrade)
	if newAuth("geheim123", "", "").secret == nil || string(newAuth("geheim123", "", "").secret) == string(a.secret) {
		t.Fatal("admin password should be part of the derived secret")
	}
}

func TestSessionAndNext(t *testing.T) {
	a := newAuth("geheim123", "", "")
	now := time.Now()
	req := func(v string) *http.Request {
		r := httptest.NewRequest("GET", "/", nil)
		r.AddCookie(&http.Cookie{Name: cookieName, Value: v})
		return r
	}
	good := a.sign(roleVisitor, now.Add(time.Hour).Unix())
	if a.role(req(good), now) != roleVisitor {
		t.Fatal("valid session refused")
	}
	if a.role(req(a.sign(roleVisitor, now.Add(-time.Second).Unix())), now) != roleNone {
		t.Fatal("expired session accepted")
	}
	if a.role(req(good+"0"), now) != roleNone || newAuth("anders123", "", "").role(req(good), now) != roleNone {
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
	srv := httptest.NewServer(routes(newAuth("geheim123", "beheer123456", ""), h, web, "S"))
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
	if string(hello) != `{"hostAdmin":false}` || err != nil || !strings.Contains(string(first), `"leds":{"count":5}`) {
		t.Fatalf("first messages: %s %s %v", hello, first, err)
	}
	if resp, _ := browser.Get(srv.URL + "/drlove/meta"); resp.StatusCode != http.StatusForbidden {
		t.Fatalf("visitor meta: %d", resp.StatusCode)
	}

	send := func(s string) { conn.Write(ctx, websocket.MessageText, []byte(s)) }
	send(`{"seg":[{"fx":1}]}`)                        // blocked
	send(`{"ps":3}`)                                  // blocked: visitors may not pick presets
	send(`{"DrLove":{"btn":2,"act":"long"}}`)         // 1
	send(`{"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}`) // 2
	send(`{"DrLove":{"btn":3,"act":"short"}}`)        // 3 (burst used up)
	send(`{"DrLove":{"btn":4,"act":"short"}}`)        // rate limited
	waitFor(t, "commands reach WLED", func() bool { return len(fw.received()) >= 3 })
	_, notice, _ := conn.Read(ctx)
	if !strings.Contains(string(notice), "hostNotice") {
		t.Fatalf("expected rate-limit notice, got %s", notice)
	}
	conn.Close(websocket.StatusNormalClosure, "")
	waitFor(t, "disconnect releases the held ladder button", func() bool { return len(fw.received()) == 4 })
	want := []string{`{"DrLove":{"btn":2,"act":"long"}}`, `{"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}`,
		`{"DrLove":{"btn":3,"act":"short"}}`, `{"DrLoveLadder":{"sim":{"ch":0,"btn":0}}}`}
	for i, w := range want {
		if fw.received()[i] != w {
			t.Fatalf("WLED got %q, want %q", fw.received(), want)
		}
	}

	// the admin password unlocks presets, brightness and effects, plus the names list
	ajar, _ := cookiejar.New(nil)
	admin := &http.Client{Jar: ajar}
	if resp, err := admin.PostForm(srv.URL+"/login", url.Values{"password": {"beheer123456"}}); err != nil || resp.StatusCode != http.StatusOK {
		t.Fatalf("admin login: %v %v", err, resp)
	}
	resp, err = admin.Get(srv.URL + "/drlove/meta")
	if err != nil || resp.StatusCode != http.StatusOK {
		t.Fatalf("admin meta: %v %v", err, resp)
	}
	var m meta
	json.NewDecoder(resp.Body).Decode(&m)
	resp.Body.Close()
	if len(m.Effects) != 2 || len(m.Palettes) != 2 || len(m.Presets) != 3 || m.Presets[0] != (presetName{2, "Hart kort"}) || m.Presets[2].Name != "Preset 7" {
		t.Fatalf("meta: %+v", m)
	}
	aconn, _, err := websocket.Dial(ctx, "ws"+srv.URL[4:]+"/ws", &websocket.DialOptions{HTTPClient: admin,
		HTTPHeader: http.Header{"Origin": {srv.URL}}})
	if err != nil {
		t.Fatal(err)
	}
	defer aconn.Close(websocket.StatusNormalClosure, "")
	if _, hello, _ := aconn.Read(ctx); string(hello) != `{"hostAdmin":true}` {
		t.Fatalf("admin hello: %s", hello)
	}
	aconn.Write(ctx, websocket.MessageText, []byte(`{"psave":9}`))
	aconn.Write(ctx, websocket.MessageText, []byte(`{"ps":3}`))
	waitFor(t, "admin preset reaches WLED", func() bool { return len(fw.received()) == 5 })
	if got := fw.received()[4]; got != `{"ps":3}` {
		t.Fatalf("admin command: %s", got)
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
