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
	cmdPower           // {"on":true|false}
	cmdAdmin           // admins only: {"ps":n}, {"bri":n} or {"seg":{fx,pal,sx,ix,col}}
)

type command struct {
	kind cmdKind
	btn  int    // WLED button or ladder button (0 = released)
	ch   int    // ladder channel
	act  string // short | long | double
	on   bool   // power / flash
	raw  []byte // cmdAdmin: the rebuilt message
}

// Buttons per ladder channel: STERNUM has 2, APEX 3. WLED button 0 is the power switch (sent as "on").
var ladderButtons = [...]int{2, 3}

const minWledButton, maxWledButton = 1, 4

func parseCommand(raw []byte, admin bool) command {
	var m struct {
		V      *bool `json:"v"`
		LV     *bool `json:"lv"`
		On     *bool `json:"on"`
		DrLove *struct {
			Btn *int   `json:"btn"`
			Act string `json:"act"`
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
	if len(raw) > 256 || json.Unmarshal(raw, &top) != nil || len(top) != 1 || json.Unmarshal(raw, &m) != nil {
		return command{}
	}
	if admin {
		if c := parseAdmin(top); c.kind != cmdInvalid {
			return c
		}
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
	return (c.kind == cmdLadder && c.btn == 0) || (c.kind == cmdFlash && !c.on)
}

func (c command) wire() []byte {
	switch c.kind {
	case cmdButton:
		return []byte(fmt.Sprintf(`{"DrLove":{"btn":%d,"act":%q}}`, c.btn, c.act))
	case cmdLadder:
		return ladderWire(c.ch, c.btn)
	case cmdFlash:
		return flashWire(c.on)
	case cmdPower:
		return []byte(fmt.Sprintf(`{"on":%t}`, c.on))
	case cmdAdmin:
		return c.raw
	}
	return nil
}

func ladderWire(ch, btn int) []byte {
	return []byte(fmt.Sprintf(`{"DrLoveLadder":{"sim":{"ch":%d,"btn":%d}}}`, ch, btn))
}

func flashWire(on bool) []byte {
	v := 0
	if on {
		v = 1
	}
	return []byte(fmt.Sprintf(`{"DrLoveLadder":{"sim":{"flash":%d}}}`, v))
}

// Admin control is limited to what the WLED main page's sliders do. Saving presets, deleting them, settings,
// segments layout, playlists, reboot and OTA stay out of reach: only these fields are copied over.
const maxPreset = 250

func parseAdmin(top map[string]json.RawMessage) command {
	for key, val := range top {
		switch key {
		case "ps":
			if n, ok := intIn(val, 1, maxPreset); ok {
				return command{kind: cmdAdmin, raw: []byte(fmt.Sprintf(`{"ps":%d}`, n))}
			}
		case "bri":
			if n, ok := intIn(val, 1, 255); ok {
				return command{kind: cmdAdmin, raw: []byte(fmt.Sprintf(`{"bri":%d}`, n))}
			}
		case "seg":
			if b := parseSeg(val); b != nil {
				return command{kind: cmdAdmin, raw: b}
			}
		}
	}
	return command{}
}

func parseSeg(val json.RawMessage) []byte {
	var seg map[string]json.RawMessage
	if json.Unmarshal(val, &seg) != nil || len(seg) == 0 {
		return nil
	}
	out := map[string]any{}
	for key, v := range seg {
		switch key {
		case "fx", "pal", "sx", "ix":
			n, ok := intIn(v, 0, 255)
			if !ok {
				return nil
			}
			out[key] = n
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
	b, _ := json.Marshal(map[string]any{"seg": out})
	return b
}

func intIn(v json.RawMessage, lo, hi int) (int, bool) {
	var n int
	if json.Unmarshal(v, &n) != nil || n < lo || n > hi {
		return 0, false
	}
	return n, true
}
