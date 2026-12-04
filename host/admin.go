package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"
	"unicode"
)

// Writes from the Beheer panel: save or delete a preset and change which preset a ladder button runs.
// Every write first stores a backup of the WLED file it changes (presets.json or cfg.json) in BACKUP_DIR,
// runs one at a time and only builds fixed WLED messages from validated fields.

const (
	backupKeep    = 50
	minWriteGap   = 500 * time.Millisecond
	maxNameLen    = 32
	ladderUsermod = "DrLove Ladder"
	coreUsermod   = "DrLove"
	maxPulse      = 16 // MAX_PULSE_PRESETS in drlove_core.cpp
)

type writeState struct {
	mu   sync.Mutex
	last time.Time
	dir  string
}

// padButtons: buttons per ladder pad in the usermod config (k1..kN, each [short, long, double]).
var padButtons = map[string]int{"sternum": 2, "apex": 3}

type buttonMap struct {
	Sternum [][3]int `json:"sternum"`
	Apex    [][3]int `json:"apex"`
	Flash   int      `json:"flash"`
	Tap     tapKey   `json:"tap"`   // the tap-tempo button (AD); btn 0 = none
	Pulse   []int    `json:"pulse"` // presets with the beat pulse on a tapped tempo
}

type tapKey struct {
	Pad string `json:"pad"`
	Btn int    `json:"btn"`
}

var writeClient = &http.Client{Timeout: 8 * time.Second}

func (h *hub) adminPost(handle func(w http.ResponseWriter, body []byte) error) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodPost {
			http.Error(w, "alleen POST", http.StatusMethodNotAllowed)
			return
		}
		if !strings.HasPrefix(r.Header.Get("Content-Type"), "application/json") || !sameOrigin(r) {
			http.Error(w, "geweigerd", http.StatusForbidden)
			return
		}
		body, err := io.ReadAll(io.LimitReader(r.Body, 1024))
		if err != nil {
			http.Error(w, "fout verzoek", http.StatusBadRequest)
			return
		}
		h.writes.mu.Lock()
		defer h.writes.mu.Unlock()
		if wait := minWriteGap - time.Since(h.writes.last); wait > 0 {
			time.Sleep(wait)
		}
		defer func() { h.writes.last = time.Now() }()
		if err := handle(w, body); err != nil {
			var bad badRequest
			if errors.As(err, &bad) {
				http.Error(w, err.Error(), http.StatusBadRequest)
				return
			}
			log.Printf("beheer: %v", err)
			http.Error(w, err.Error(), http.StatusBadGateway)
		}
	})
}

type badRequest string

func (b badRequest) Error() string { return string(b) }

// Browsers always send Origin on a POST; it must be this site (cookies alone are not enough against CSRF).
func sameOrigin(r *http.Request) bool {
	u, err := url.Parse(r.Header.Get("Origin"))
	return err == nil && u.Host != "" && strings.EqualFold(u.Host, r.Host)
}

func cleanName(s string) (string, bool) {
	s = strings.TrimSpace(strings.Map(func(r rune) rune {
		if unicode.IsControl(r) {
			return -1
		}
		return r
	}, s))
	return s, s != "" && len([]rune(s)) <= maxNameLen
}

func (h *hub) handlePreset(w http.ResponseWriter, body []byte) error {
	var req struct {
		Action string `json:"action"`
		ID     int    `json:"id"`
		Name   string `json:"name"`
	}
	if json.Unmarshal(body, &req) != nil || req.ID < 1 || req.ID > maxPreset {
		return badRequest("ongeldig presetnummer")
	}
	var msg map[string]any
	switch req.Action {
	case "save":
		name, ok := cleanName(req.Name)
		if !ok {
			return badRequest(fmt.Sprintf("naam verplicht, maximaal %d tekens", maxNameLen))
		}
		msg = map[string]any{"psave": req.ID, "n": name, "ib": true, "sb": true}
		req.Name = name
	case "delete":
		msg = map[string]any{"pdel": req.ID}
	default:
		return badRequest("onbekende actie")
	}
	if err := h.backup("/presets.json", "presets"); err != nil {
		return err
	}
	if err := h.postWled("/json/state", msg); err != nil {
		return err
	}
	// WLED writes presets.json from its main loop; wait until the change is visible before answering.
	deadline := time.Now().Add(3 * time.Second)
	for {
		var presets map[string]struct {
			N string `json:"n"`
		}
		err := getJSON(h.cfg.wledHost, "/presets.json", &presets)
		p, found := presets[fmt.Sprint(req.ID)]
		if err == nil && (req.Action == "delete" && !found || req.Action == "save" && found && p.N == req.Name) {
			break
		}
		if time.Now().After(deadline) {
			return errors.New("WLED heeft de wijziging (nog) niet opgeslagen")
		}
		time.Sleep(200 * time.Millisecond)
	}
	h.invalidateMeta()
	return writeMeta(w, h)
}

func (h *hub) handleMap(w http.ResponseWriter, body []byte) error {
	var req struct {
		Pad string `json:"pad"`
		Btn int    `json:"btn"`
		Act int    `json:"act"`
		Ps  *int   `json:"ps"`
	}
	if json.Unmarshal(body, &req) != nil || req.Ps == nil || *req.Ps < 0 || *req.Ps > maxPreset {
		return badRequest("ongeldige preset")
	}
	var cfg map[string]json.RawMessage
	if err := getJSON(h.cfg.wledHost, "/json/cfg", &cfg); err != nil {
		return err
	}
	if req.Pad != "flash" && (padButtons[req.Pad] == 0 || req.Btn < 1 || req.Btn > padButtons[req.Pad] || req.Act < 0 || req.Act > 2) {
		return badRequest("ongeldige knop")
	}
	patch, err := mapPatch(cfg, req.Pad, req.Btn, req.Act, *req.Ps)
	if err != nil {
		return err
	}
	if err := h.backup("/json/cfg", "cfg"); err != nil {
		return err
	}
	if err := h.postWled("/json/cfg", patch); err != nil {
		return err
	}
	h.invalidateMeta()
	return writeMeta(w, h)
}

// cfgKeep lists the settings WLED resets to a default (instead of keeping them) when they are missing from a
// POST to /json/cfg. mapPatch copies their current values so a mapping change leaves them as they are.
var cfgKeep = [][]string{
	{"nw", "espnow"}, {"nw", "linked_remote"},
	{"hw", "led", "fps"}, {"hw", "led", "rgbwm"},
	{"light", "gc"}, {"light", "tr", "dur"},
}

// cfgPatch builds a /json/cfg POST that changes the usermod settings. Usermods fall back to their defaults for every
// field that is missing, so the complete "um" object goes back with only edit's change in it.
func cfgPatch(cfg map[string]json.RawMessage, edit func(um map[string]any) error) (map[string]any, error) {
	full := map[string]any{}
	for k, v := range cfg {
		d := json.NewDecoder(bytes.NewReader(v))
		d.UseNumber() // keep every number exactly as WLED wrote it
		var x any
		if d.Decode(&x) != nil {
			return nil, errors.New("onleesbare cfg")
		}
		full[k] = x
	}
	um, _ := full["um"].(map[string]any)
	if um == nil {
		return nil, errors.New("cfg zonder usermods")
	}
	if err := edit(um); err != nil {
		return nil, err
	}
	patch := map[string]any{"um": um}
	for _, path := range cfgKeep {
		if v, ok := lookup(full, path); ok {
			set(patch, path, v)
		}
	}
	return patch, nil
}

// mapPatch changes one preset number in the ladder mapping.
func mapPatch(cfg map[string]json.RawMessage, pad string, btn, act, ps int) (map[string]any, error) {
	return cfgPatch(cfg, func(um map[string]any) error {
		ladder, _ := um[ladderUsermod].(map[string]any)
		if ladder == nil {
			return errors.New("ladder-usermod niet gevonden in WLED")
		}
		if pad == "flash" {
			f, _ := ladder["flash"].(map[string]any)
			if f == nil {
				return errors.New("flitsinstellingen niet gevonden in WLED")
			}
			f["preset"] = ps
			return nil
		}
		p, _ := ladder[pad].(map[string]any)
		acts, _ := p[fmt.Sprintf("k%d", btn)].([]any)
		if len(acts) != 3 {
			return errors.New("knop niet gevonden in WLED")
		}
		acts[act] = ps
		return nil
	})
}

// pulsePatch turns the beat pulse on or off for one preset.
func pulsePatch(cfg map[string]json.RawMessage, ps int, on bool) (map[string]any, error) {
	return cfgPatch(cfg, func(um map[string]any) error {
		core, _ := um[coreUsermod].(map[string]any)
		if core == nil {
			return errors.New("DrLove-usermod niet gevonden in WLED")
		}
		old, _ := core["pulse"].([]any)
		list := []any{}
		for _, v := range old {
			if n, err := strconv.Atoi(fmt.Sprint(v)); err == nil && n != ps {
				list = append(list, v)
			}
		}
		if on {
			if len(list) >= maxPulse {
				return badRequest("maximaal 16 presets met beat-puls")
			}
			list = append(list, ps)
		}
		core["pulse"] = list
		return nil
	})
}

func (h *hub) handlePulse(w http.ResponseWriter, body []byte) error {
	var req struct {
		Ps int   `json:"ps"`
		On *bool `json:"on"`
	}
	if json.Unmarshal(body, &req) != nil || req.On == nil || req.Ps < 1 || req.Ps > maxPreset {
		return badRequest("ongeldige preset")
	}
	var cfg map[string]json.RawMessage
	if err := getJSON(h.cfg.wledHost, "/json/cfg", &cfg); err != nil {
		return err
	}
	patch, err := pulsePatch(cfg, req.Ps, *req.On)
	if err != nil {
		return err
	}
	if err := h.backup("/json/cfg", "cfg"); err != nil {
		return err
	}
	if err := h.postWled("/json/cfg", patch); err != nil {
		return err
	}
	h.invalidateMeta()
	return writeMeta(w, h)
}

func lookup(m map[string]any, path []string) (any, bool) {
	var cur any = m
	for _, k := range path {
		o, ok := cur.(map[string]any)
		if !ok {
			return nil, false
		}
		if cur, ok = o[k]; !ok {
			return nil, false
		}
	}
	return cur, true
}

func set(m map[string]any, path []string, v any) {
	for _, k := range path[:len(path)-1] {
		next, ok := m[k].(map[string]any)
		if !ok {
			next = map[string]any{}
			m[k] = next
		}
		m = next
	}
	m[path[len(path)-1]] = v
}

// readButtonMap takes the ladder mapping from WLED's cfg; missing entries read as 0 (nothing).
func readButtonMap(cfg map[string]json.RawMessage) (buttonMap, error) {
	var um map[string]struct {
		Sternum map[string]json.RawMessage `json:"sternum"`
		Apex    map[string]json.RawMessage `json:"apex"`
		Flash   struct {
			Preset int `json:"preset"`
		} `json:"flash"`
		Tap   *tapKey `json:"tap"`
		Pulse []int   `json:"pulse"`
	}
	if json.Unmarshal(cfg["um"], &um) != nil {
		return buttonMap{}, errors.New("cfg zonder usermods")
	}
	l, ok := um[ladderUsermod]
	if !ok {
		return buttonMap{}, errors.New("ladder-usermod niet gevonden in WLED")
	}
	row := func(pad map[string]json.RawMessage, n int) [][3]int {
		out := make([][3]int, n)
		for i := range out {
			var a []int
			json.Unmarshal(pad[fmt.Sprintf("k%d", i+1)], &a)
			for j := 0; j < 3 && j < len(a); j++ {
				if a[j] >= 0 && a[j] <= maxPreset {
					out[i][j] = a[j]
				}
			}
		}
		return out
	}
	bm := buttonMap{Sternum: row(l.Sternum, padButtons["sternum"]), Apex: row(l.Apex, padButtons["apex"]), Flash: l.Flash.Preset,
		Tap: tapKey{"apex", 3}, Pulse: []int{}}
	if l.Tap != nil {
		bm.Tap = *l.Tap
	}
	for _, ps := range um[coreUsermod].Pulse {
		if ps >= 1 && ps <= maxPreset {
			bm.Pulse = append(bm.Pulse, ps)
		}
	}
	return bm, nil
}

func (h *hub) postWled(path string, msg any) error {
	// WLED's JSON parser does not decode \u escapes, so "&", "<" and ">" must go out as they are.
	var b bytes.Buffer
	enc := json.NewEncoder(&b)
	enc.SetEscapeHTML(false)
	enc.Encode(msg)
	resp, err := writeClient.Post("http://"+h.cfg.wledHost+path, "application/json", bytes.NewReader(bytes.TrimSpace(b.Bytes())))
	if err != nil {
		return fmt.Errorf("WLED niet bereikbaar: %w", err)
	}
	defer resp.Body.Close()
	io.Copy(io.Discard, io.LimitReader(resp.Body, 4096))
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("WLED %s: HTTP %d", path, resp.StatusCode)
	}
	return nil
}

// backup stores the current WLED file as <kind>-YYYYmmdd-HHMMSS.json and keeps the newest backupKeep per kind.
// Without a working backup directory nothing is written to WLED.
func (h *hub) backup(path, kind string) error {
	if h.writes.dir == "" {
		return errors.New("geen BACKUP_DIR ingesteld")
	}
	resp, err := writeClient.Get("http://" + h.cfg.wledHost + path)
	if err != nil {
		return fmt.Errorf("WLED niet bereikbaar: %w", err)
	}
	defer resp.Body.Close()
	data, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil || resp.StatusCode != http.StatusOK || !json.Valid(data) {
		return fmt.Errorf("backup van %s mislukt", path)
	}
	if err := os.MkdirAll(h.writes.dir, 0o700); err != nil {
		return fmt.Errorf("backupmap: %w", err)
	}
	name := filepath.Join(h.writes.dir, fmt.Sprintf("%s-%s.json", kind, time.Now().Format("20060102-150405.000")))
	if err := os.WriteFile(name, data, 0o600); err != nil {
		return fmt.Errorf("backup schrijven: %w", err)
	}
	old, _ := filepath.Glob(filepath.Join(h.writes.dir, kind+"-*.json"))
	sort.Strings(old)
	for len(old) > backupKeep {
		os.Remove(old[0])
		old = old[1:]
	}
	return nil
}

// serveBackups lists the backups (GET /drlove/backups) or downloads one (GET /drlove/backups/<name>).
func (h *hub) serveBackups(w http.ResponseWriter, r *http.Request) {
	if r.Method != http.MethodGet {
		http.Error(w, "alleen GET", http.StatusMethodNotAllowed)
		return
	}
	name := strings.TrimPrefix(r.URL.Path, "/drlove/backups")
	name = strings.TrimPrefix(name, "/")
	if name == "" {
		files := []string{}
		for _, kind := range []string{"presets", "cfg"} {
			m, _ := filepath.Glob(filepath.Join(h.writes.dir, kind+"-*.json"))
			for _, f := range m {
				files = append(files, filepath.Base(f))
			}
		}
		sort.Sort(sort.Reverse(sort.StringSlice(files)))
		w.Header().Set("Content-Type", "application/json")
		w.Header().Set("Cache-Control", "no-store")
		json.NewEncoder(w).Encode(files)
		return
	}
	if !backupName.MatchString(name) || h.writes.dir == "" {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Content-Disposition", `attachment; filename="`+name+`"`)
	w.Header().Set("Cache-Control", "no-store")
	http.ServeFile(w, r, filepath.Join(h.writes.dir, name))
}

var backupName = regexp.MustCompile(`^(presets|cfg)-\d{8}-\d{6}\.\d{3}\.json$`)
