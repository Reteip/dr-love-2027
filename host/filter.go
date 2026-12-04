package main

import (
	"encoding/json"
	"fmt"
)

// Only what the simulator's AED controls send is allowed through to WLED. Every message is
// rebuilt from validated fields, so nothing else (config, presets saving, OTA) can reach the ESP.
type cmdKind int

const (
	cmdInvalid cmdKind = iota
	cmdInfo            // {"v":true}: answered from the cache
	cmdButton          // {"DrLove":{"btn":1..4,"act":"short|long|double"}}
	cmdLadder          // {"DrLoveLadder":{"sim":{"ch":0|1,"btn":0..n}}}
	cmdFlash           // {"DrLoveLadder":{"sim":{"flash":0|1}}}
	cmdHold            // {"DrLove":{"btn":1..4,"down":true|false}}: raw arcade button for the games
	cmdPower           // {"on":true|false}
	cmdControl         // Beheer panel: {"ps":n}, {"bri":n}, {"transition":n} or {"seg":{...}|[{id,...}]}
)

type command struct {
	kind cmdKind
	btn  int    // WLED button or ladder button (0 = released)
	ch   int    // ladder channel
	act  string // short | long | double
	on   bool   // power / flash / held
	raw  []byte // cmdControl: the rebuilt message
}

// Buttons per ladder channel: STERNUM has 2, APEX 3. WLED button 0 is the power switch (sent as "on").
var ladderButtons = [...]int{2, 3}

const minWledButton, maxWledButton = 1, 4

// A seg array for all segments with every field stays well below this.
const maxCommandBytes = 4096

func parseCommand(raw []byte) command {
	var m struct {
		V      *bool `json:"v"`
		LV     *bool `json:"lv"`
		On     *bool `json:"on"`
		DrLove *struct {
			Btn  *int   `json:"btn"`
			Act  string `json:"act"`
			Down *bool  `json:"down"`
		} `json:"DrLove"`
		Ladder *struct {
			Sim *struct {
				Ch    *int `json:"ch"`
				Btn   *int `json:"btn"`
				Flash *int `json:"flash"`
			} `json:"sim"`
		} `json:"DrLoveLadder"`
	}
	var top map[string]json.RawMessage
	if len(raw) > maxCommandBytes || json.Unmarshal(raw, &top) != nil || len(top) != 1 || json.Unmarshal(raw, &m) != nil {
		return command{}
	}
	if c := parseControl(top); c.kind != cmdInvalid {
		return c
	}
	switch {
	case m.V != nil && *m.V, m.LV != nil && *m.LV:
		return command{kind: cmdInfo}
	case m.On != nil:
		return command{kind: cmdPower, on: *m.On}
	case m.DrLove != nil:
		b := m.DrLove.Btn
		if b == nil || *b < minWledButton || *b > maxWledButton {
			return command{}
		}
		if m.DrLove.Down != nil {
			if m.DrLove.Act != "" {
				return command{}
			}
			return command{kind: cmdHold, btn: *b, on: *m.DrLove.Down}
		}
		switch m.DrLove.Act {
		case "short", "long", "double":
			return command{kind: cmdButton, btn: *b, act: m.DrLove.Act}
		}
	case m.Ladder != nil && m.Ladder.Sim != nil:
		s := m.Ladder.Sim
		if s.Flash != nil && s.Ch == nil && s.Btn == nil {
			return command{kind: cmdFlash, on: *s.Flash != 0}
		}
		if s.Flash == nil && s.Ch != nil && s.Btn != nil && *s.Ch >= 0 && *s.Ch < len(ladderButtons) &&
			*s.Btn >= 0 && *s.Btn <= ladderButtons[*s.Ch] {
			return command{kind: cmdLadder, ch: *s.Ch, btn: *s.Btn}
		}
	}
	return command{}
}

// A release can only lower activity on the ESP, so it is never rate limited (a lost release would stick).
func (c command) isRelease() bool {
	return (c.kind == cmdLadder && c.btn == 0) || ((c.kind == cmdFlash || c.kind == cmdHold) && !c.on)
}

func (c command) wire() []byte {
	switch c.kind {
	case cmdButton:
		return []byte(fmt.Sprintf(`{"DrLove":{"btn":%d,"act":%q}}`, c.btn, c.act))
	case cmdLadder:
		return ladderWire(c.ch, c.btn)
	case cmdFlash:
		return flashWire(c.on)
	case cmdHold:
		return holdWire(c.btn, c.on)
	case cmdPower:
		return []byte(fmt.Sprintf(`{"on":%t}`, c.on))
	case cmdControl:
		// "v":true makes WLED answer with the full state, also for changes it does not broadcast (like selecting segments).
		return append(append([]byte{}, c.raw[:len(c.raw)-1]...), `,"v":true}`...)
	}
	return nil
}

func ladderWire(ch, btn int) []byte {
	return []byte(fmt.Sprintf(`{"DrLoveLadder":{"sim":{"ch":%d,"btn":%d}}}`, ch, btn))
}

func holdWire(btn int, down bool) []byte {
	return []byte(fmt.Sprintf(`{"DrLove":{"btn":%d,"down":%t}}`, btn, down))
}

func flashWire(on bool) []byte {
	v := 0
	if on {
		v = 1
	}
	return []byte(fmt.Sprintf(`{"DrLoveLadder":{"sim":{"flash":%d}}}`, v))
}

// The Beheer panel is limited to what the WLED main page's controls do: pick a preset, brightness, transition and
// per-segment look (on, brightness, effect, palette, sliders, options, colours, selection, group). Saving and deleting presets
// and the button mapping go through the separate POST endpoints in admin.go. Segment layout (start, stop, grouping,
// spacing, names), settings, playlists, reboot and OTA stay out of reach: only these fields are copied over.
const maxPreset = 250
const maxSegments = 32

func parseControl(top map[string]json.RawMessage) command {
	for key, val := range top {
		switch key {
		case "ps":
			if n, ok := intIn(val, 1, maxPreset); ok {
				return command{kind: cmdControl, raw: []byte(fmt.Sprintf(`{"ps":%d}`, n))}
			}
		case "bri":
			if n, ok := intIn(val, 1, 255); ok {
				return command{kind: cmdControl, raw: []byte(fmt.Sprintf(`{"bri":%d}`, n))}
			}
		case "transition":
			if n, ok := intIn(val, 0, 255); ok {
				return command{kind: cmdControl, raw: []byte(fmt.Sprintf(`{"transition":%d}`, n))}
			}
		case "seg":
			if b := parseSegs(val); b != nil {
				return command{kind: cmdControl, raw: b}
			}
		}
	}
	return command{}
}

// seg as an object applies to all selected segments in WLED; as an array every entry needs its segment id.
func parseSegs(val json.RawMessage) []byte {
	var list []json.RawMessage
	if json.Unmarshal(val, &list) == nil {
		if len(list) == 0 || len(list) > maxSegments {
			return nil
		}
		out := make([]map[string]any, 0, len(list))
		for _, v := range list {
			s := parseSeg(v)
			if s == nil || s["id"] == nil {
				return nil
			}
			out = append(out, s)
		}
		b, _ := json.Marshal(map[string]any{"seg": out})
		return b
	}
	s := parseSeg(val)
	if s == nil {
		return nil
	}
	b, _ := json.Marshal(map[string]any{"seg": s})
	return b
}

func parseSeg(val json.RawMessage) map[string]any {
	var seg map[string]json.RawMessage
	if json.Unmarshal(val, &seg) != nil || len(seg) == 0 {
		return nil
	}
	out := map[string]any{}
	for key, v := range seg {
		switch key {
		case "id":
			n, ok := intIn(v, 0, maxSegments-1)
			if !ok {
				return nil
			}
			out[key] = n
		case "set": // the group badge in the WLED app (0..3)
			n, ok := intIn(v, 0, 3)
			if !ok {
				return nil
			}
			out[key] = n
		case "bri", "fx", "pal", "sx", "ix", "c1", "c2", "c3":
			n, ok := intIn(v, 0, 255)
			if !ok {
				return nil
			}
			out[key] = n
		case "on", "sel", "rev", "mi", "o1", "o2", "o3", "frz":
			var b bool
			if json.Unmarshal(v, &b) != nil {
				return nil
			}
			out[key] = b
		case "col":
			var cols [][]int
			if json.Unmarshal(v, &cols) != nil || len(cols) == 0 || len(cols) > 3 {
				return nil
			}
			for _, c := range cols {
				if len(c) != 3 {
					return nil
				}
				for _, ch := range c {
					if ch < 0 || ch > 255 {
						return nil
					}
				}
			}
			out[key] = cols
		default:
			return nil
		}
	}
	if len(out) == 1 && out["id"] != nil {
		return nil
	}
	return out
}

func intIn(v json.RawMessage, lo, hi int) (int, bool) {
	var n int
	if json.Unmarshal(v, &n) != nil || n < lo || n > hi {
		return 0, false
	}
	return n, true
}
