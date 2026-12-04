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

// meta: names of effects, palettes and presets for the Beheer panel. Only names leave the host,
// never preset contents. Fetched from WLED over plain HTTP GET and cached briefly.
type meta struct {
	Effects  []string     `json:"effects"`
	Palettes []string     `json:"palettes"`
	Presets  []presetName `json:"presets"`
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
	h.meta.mu.Lock()
	defer h.meta.mu.Unlock()
	if h.meta.body == nil || time.Since(h.meta.at) > metaTTL || r.URL.Query().Has("fresh") {
		m, err := fetchMeta(h.cfg.wledHost)
		if err != nil {
			http.Error(w, "WLED niet bereikbaar", http.StatusBadGateway)
			return
		}
		h.meta.body, _ = json.Marshal(m)
		h.meta.at = time.Now()
	}
	w.Header().Set("Content-Type", "application/json")
	w.Header().Set("Cache-Control", "no-store")
	w.Write(h.meta.body)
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
