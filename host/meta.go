package main

import (
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"sort"
	"strconv"
	"sync"
	"time"
)

// meta: names of effects, palettes and presets, the effects' control labels (fxdata) and the ladder button mapping
// for the Beheer panel. Never preset contents or other settings. Fetched from WLED over plain HTTP GET, cached briefly.
type meta struct {
	Effects  []string     `json:"effects"`
	Palettes []string     `json:"palettes"`
	FxData   []string     `json:"fxdata"`
	Presets  []presetName `json:"presets"`
	Map      *buttonMap   `json:"map"`
}

type presetName struct {
	ID   int    `json:"id"`
	Name string `json:"n"`
}

const metaTTL = 30 * time.Second

type metaCache struct {
	mu   sync.Mutex
	at   time.Time
	body []byte
}

func (h *hub) serveMeta(w http.ResponseWriter, r *http.Request) {
	if r.URL.Query().Has("fresh") {
		h.invalidateMeta()
	}
	if err := writeMeta(w, h); err != nil {
		http.Error(w, "WLED niet bereikbaar", http.StatusBadGateway)
	}
}

func (h *hub) invalidateMeta() {
	h.meta.mu.Lock()
	h.meta.body = nil
	h.meta.mu.Unlock()
}

func writeMeta(w http.ResponseWriter, h *hub) error {
	h.meta.mu.Lock()
	defer h.meta.mu.Unlock()
	if h.meta.body == nil || time.Since(h.meta.at) > metaTTL {
		m, err := fetchMeta(h.cfg.wledHost)
		if err != nil {
			return err
		}
		h.meta.body, _ = json.Marshal(m)
		h.meta.at = time.Now()
	}
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.Write(h.meta.body)
	return nil
}

var metaClient = &http.Client{Timeout: 5 * time.Second}

func getJSON(host, path string, v any) error {
	resp, err := metaClient.Get("http://" + host + path)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("%s: HTTP %d", path, resp.StatusCode)
	}
	return json.NewDecoder(io.LimitReader(resp.Body, 256<<10)).Decode(v)
}

func fetchMeta(host string) (meta, error) {
	var m meta
	if err := getJSON(host, "/json/eff", &m.Effects); err != nil {
		return m, err
	}
	if err := getJSON(host, "/json/pal", &m.Palettes); err != nil {
		return m, err
	}
	if err := getJSON(host, "/json/fxdata", &m.FxData); err != nil {
		m.FxData = []string{}
	}
	var cfg map[string]json.RawMessage
	if getJSON(host, "/json/cfg", &cfg) == nil {
		if bm, err := readButtonMap(cfg); err == nil {
			m.Map = &bm
		}
	}
	var presets map[string]struct {
		N string `json:"n"`
	}
	if err := getJSON(host, "/presets.json", &presets); err != nil {
		return m, err
	}
	m.Presets = []presetName{}
	for k, p := range presets {
		id, err := strconv.Atoi(k)
		if err != nil || id < 1 || id > maxPreset {
			continue
		}
		name := p.N
		if name == "" {
			name = "Preset " + k
		}
		m.Presets = append(m.Presets, presetName{id, name})
	}
	sort.Slice(m.Presets, func(i, j int) bool { return m.Presets[i].ID < m.Presets[j].ID })
	return m, nil
}

// palx: the colour stops of every palette (WLED /json/palx, 8 per page), for the colour previews in the Beheer panel.
// They hardly ever change, so they are cached much longer than the names.
const palxTTL = 10 * time.Minute

func (h *hub) servePalx(w http.ResponseWriter, r *http.Request) {
	h.palx.mu.Lock()
	defer h.palx.mu.Unlock()
	if h.palx.body == nil || time.Since(h.palx.at) > palxTTL {
		all := map[string]json.RawMessage{}
		for page, last := 0, 0; page <= last && page < 64; page++ {
			var p struct {
				M int                        `json:"m"`
				P map[string]json.RawMessage `json:"p"`
			}
			if err := getJSON(h.cfg.wledHost, fmt.Sprintf("/json/palx?page=%d", page), &p); err != nil {
				http.Error(w, "WLED niet bereikbaar", http.StatusBadGateway)
				return
			}
			last = p.M
			for k, v := range p.P {
				all[k] = v
			}
		}
		h.palx.body, _ = json.Marshal(all)
		h.palx.at = time.Now()
	}
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "private, max-age=600")
	w.Write(h.palx.body)
}
