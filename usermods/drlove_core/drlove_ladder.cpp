// Dr Love resistor-ladder pads (STERNUM / APEX) and COB flash sync for WLED.
// Button names: S< and S> on STERNUM, A< / A> / AD on APEX (AD = thumb, tap tempo); SD is the
// strobe thumb button that drives the flash sync. Config keys stay k1..k3 for compatibility.
// The hardware-independent logic lives in ladder/drlove_ladder_logic.*; this file only does
// ADC sampling, pin allocation, presets, configuration and the info/state JSON.
#include "wled.h"
#include "ladder/drlove_ladder_logic.h"
#include "drlove_shared.h"

#ifndef DRLOVE_LADDER_S_PIN
  #define DRLOVE_LADDER_S_PIN 1
#endif
#ifndef DRLOVE_LADDER_A_PIN
  #define DRLOVE_LADDER_A_PIN 2
#endif
#ifndef DRLOVE_FLASH_SYNC_PIN
  #define DRLOVE_FLASH_SYNC_PIN 39
#endif

namespace {

using drlove::LadderAction;
using drlove::LadderEvent;
using drlove::LADDER_MAX_BUTTONS;

constexpr uint8_t CH_STERNUM = 0;
constexpr uint8_t CH_APEX = 1;
constexpr uint8_t CHANNELS = 2;
constexpr uint32_t SIM_TIMEOUT_MS = 15000;  // a lost simulator release can never hold a button forever
constexpr size_t SNAPSHOT_SIZE = 8192;

const char* const PAD_NAMES[CHANNELS] = {"STERNUM", "APEX"};
const char* const PAD_KEYS[CHANNELS] = {"sternum", "apex"};
const char* const BUTTON_KEYS[LADDER_MAX_BUTTONS] = {"k1", "k2", "k3", "k4"};
// K1 sits closest to the body, the last APEX button under the thumb.
const char* const BUTTON_NAMES[CHANNELS][LADDER_MAX_BUTTONS] = {{"S<", "S>", "S?", "S?"}, {"A<", "A>", "AD", "A?"}};

const char* buttonName(uint8_t pad, uint8_t button) {
  return (pad < CHANNELS && button >= 1 && button <= LADDER_MAX_BUTTONS) ? BUTTON_NAMES[pad][button - 1] : "?";
}

struct LadderChannel {
  uint8_t buttons = 0;
  int8_t pin = -1;
  bool pinOk = false;
  const char* pinError = nullptr;
  uint16_t thresholds[LADDER_MAX_BUTTONS] = {};
  uint8_t presets[LADDER_MAX_BUTTONS][3] = {};  // short, long, double
  drlove::LadderButtons logic;
  uint16_t lastMv = drlove::LADDER_REST_MV;
  uint8_t reading = 0;
  int16_t simMv = -1;
  uint32_t simSince = 0;
  uint16_t levels[LADDER_MAX_BUTTONS + 1] = {};  // calibration: averaged mV per button, last = rest
  bool levelSeen[LADDER_MAX_BUTTONS + 1] = {};
};

LadderChannel makeChannel(uint8_t buttons, int8_t pin, const uint16_t* thresholds, const uint8_t (*presets)[3]) {
  LadderChannel c;
  c.buttons = buttons;
  c.pin = pin;
  for (uint8_t b = 0; b < buttons; b++) {
    c.thresholds[b] = thresholds[b];
    for (uint8_t a = 0; a < 3; a++) c.presets[b][a] = presets[b][a];
  }
  return c;
}

const uint16_t STERNUM_TH[] = {800, 2400};
const uint8_t STERNUM_PS[][3] = {{2, 3, 4}, {13, 14, 15}};
const uint16_t APEX_TH[] = {500, 1500, 2600};
const uint8_t APEX_PS[][3] = {{16, 17, 18}, {19, 20, 21}, {22, 23, 24}};

bool ascending(const uint16_t* th, uint8_t n) {
  for (uint8_t i = 1; i < n; i++) if (th[i] <= th[i - 1]) return false;
  return n > 0 && th[n - 1] < drlove::LADDER_REST_MV;
}

bool isAdc1Pin(int8_t pin) {
#if defined(CONFIG_IDF_TARGET_ESP32S3)
  return pin >= 1 && pin <= 10;
#else
  return digitalPinToAnalogChannel(pin) >= 0 && digitalPinToAnalogChannel(pin) < 10;
#endif
}

}  // namespace

class DrLoveLadder : public Usermod {
  private:
    static const char _name[];
    static const char _json[];

    bool enabled = true;
    bool ignoreWhenOff = true;
    uint16_t sampleMs = 10;
    uint8_t samples = 5;
    drlove::LadderTiming timing;
    uint8_t tapPad = CH_APEX;  // AD: tap tempo
    uint8_t tapButton = 3;     // 0 = no tap button

    LadderChannel ch[CHANNELS] = {
      makeChannel(2, DRLOVE_LADDER_S_PIN, STERNUM_TH, STERNUM_PS),
      makeChannel(3, DRLOVE_LADDER_A_PIN, APEX_TH, APEX_PS),
    };
    uint32_t lastSample = 0;

    // flash sync
    bool flashEnabled = true;
    int8_t flashPin = DRLOVE_FLASH_SYNC_PIN;
    bool flashPinOk = false;
    const char* flashPinError = nullptr;
    uint8_t flashPreset = 30;
    uint16_t flashReleaseMs = 300;
    bool flashLevel = false;
    bool flashSim = false;
    uint32_t flashSimSince = 0;
    bool flashActive = false;        // our flash preset is (or should be) shown
    bool snapshotPending = false;    // rising edge seen, waiting for the JSON lock
    bool restorePending = false;     // falling edge seen, waiting for the release time
    uint32_t flashFellAt = 0;
    uint8_t savedPreset = 0;
    PSRAMDynamicJsonDocument* snapshot = nullptr;
    uint32_t flashCount = 0;

    // last ladder action, also published in the state JSON
    struct {
      uint8_t pad = 255;
      uint8_t button = 0;
      LadderAction action = LadderAction::None;
      uint8_t preset = 0;
      bool ignored = false;
      uint32_t count = 0;
    } last;

    bool initDone = false;

    void releasePins() {
      for (auto& c : ch) {
        if (c.pinOk) PinManager::deallocatePin(c.pin, PinOwner::UM_Unspecified);
        c.pinOk = false;
      }
      if (flashPinOk) PinManager::deallocatePin(flashPin, PinOwner::UM_Unspecified);
      flashPinOk = false;
    }

    void allocatePins() {
      for (auto& c : ch) {
        c.pinError = nullptr;
        if (!enabled || c.pin < 0) { c.pinError = PSTR("geen pin"); continue; }
        if (!isAdc1Pin(c.pin)) { c.pinError = PSTR("geen ADC1-pin"); continue; }
        if (!PinManager::allocatePin(c.pin, false, PinOwner::UM_Unspecified)) { c.pinError = PSTR("pin bezet"); continue; }
        c.pinOk = true;
        pinMode(c.pin, INPUT);  // external 10k pull-up and 100 nF on the board
        analogSetPinAttenuation(c.pin, ADC_11db);
      }
      flashPinError = nullptr;
      if (!enabled || !flashEnabled) flashPinError = PSTR("uit");
      else if (flashPin < 0) flashPinError = PSTR("geen pin");
      else if (!PinManager::allocatePin(flashPin, false, PinOwner::UM_Unspecified)) flashPinError = PSTR("pin bezet");
      else {
        flashPinOk = true;
        pinMode(flashPin, INPUT_PULLDOWN);  // active high; an unplugged strobe reads low
      }
    }

    void applyTiming() {
      for (uint8_t i = 0; i < CHANNELS; i++) {
        ch[i].logic.setTiming(timing);
        ch[i].logic.setTapButton(i == tapPad ? tapButton : 0);
        ch[i].logic.reset();
      }
      drlove::shared.flashPreset = flashEnabled ? flashPreset : 0;
    }

    uint16_t readMillivolts(const LadderChannel& c) {
      uint16_t buf[drlove::LADDER_MAX_SAMPLES];
      for (uint8_t i = 0; i < samples; i++) buf[i] = analogReadMilliVolts(c.pin);
      return drlove::medianOf(buf, samples);
    }

    void learnLevel(LadderChannel& c, uint8_t stable, uint16_t mv) {
      if (c.logic.faulted()) return;
      uint8_t slot = stable == 0 ? c.buttons : stable - 1;
      if (!c.levelSeen[slot]) { c.levels[slot] = mv; c.levelSeen[slot] = true; }
      else c.levels[slot] = (uint16_t)(((uint32_t)c.levels[slot] * 7 + mv + 4) / 8);
    }

    bool suggestion(const LadderChannel& c, uint16_t* out) const {
      for (uint8_t i = 0; i <= c.buttons; i++) if (!c.levelSeen[i]) return false;
      for (uint8_t i = 1; i <= c.buttons; i++) if (c.levels[i] <= c.levels[i - 1]) return false;
      drlove::suggestThresholds(c.levels, c.buttons, out);
      return true;
    }

    void sampleLadders(uint32_t now) {
      for (uint8_t i = 0; i < CHANNELS; i++) {
        LadderChannel& c = ch[i];
        if (c.simMv >= 0 && now - c.simSince > SIM_TIMEOUT_MS) c.simMv = -1;
        if (c.simMv >= 0) c.lastMv = c.simMv;
        else if (c.pinOk) c.lastMv = readMillivolts(c);
        else c.lastMv = drlove::LADDER_REST_MV;
        c.reading = drlove::classifyMillivolts(c.lastMv, c.thresholds, c.buttons);
        bool wasFaulted = c.logic.faulted();
        c.logic.update(c.reading, now);
        if (c.logic.faulted() != wasFaulted) interfaceUpdateCallMode = CALL_MODE_WS_SEND;
        if (c.logic.stableButton() == c.reading) learnLevel(c, c.reading, c.lastMv);
        LadderEvent ev;
        while (c.logic.pop(ev)) onLadderEvent(i, ev);
      }
    }

    void onLadderEvent(uint8_t pad, const LadderEvent& ev) {
      const LadderChannel& c = ch[pad];
      if (ev.button < 1 || ev.button > c.buttons || ev.action == LadderAction::None) return;
      const bool tap = pad == tapPad && ev.button == tapButton;
      last.pad = pad;
      last.button = ev.button;
      last.action = ev.action;
      last.preset = tap ? 0 : c.presets[ev.button - 1][(uint8_t)ev.action - 1];
      last.ignored = ignoreWhenOff && bri == 0;
      last.count++;
      DEBUG_PRINTF_P(PSTR("DrLove ladder %s %s -> preset %u%s\n"), buttonName(pad, ev.button),
                     drlove::ladderActionName(ev.action), last.preset, last.ignored ? " (genegeerd)" : "");
      if (tap) {
        // A tap only changes the tempo; holding the tap button returns to the preset's own tempo.
        if (!last.ignored) {
          if (ev.action == LadderAction::Press) drlove::shared.tempo.tap(millis());
          else if (ev.action == LadderAction::Long) drlove::shared.tempo.clear();
        }
        interfaceUpdateCallMode = CALL_MODE_WS_SEND;
        return;
      }
      if (!last.ignored && last.preset > 0) {
        dropFlashSnapshot();  // the user picked a new look; do not restore the old one after the flash
        applyPreset(last.preset, CALL_MODE_BUTTON_PRESET);
      }
      interfaceUpdateCallMode = CALL_MODE_WS_SEND;  // push the new "last" to WebSocket/MQTT clients
    }

    void dropFlashSnapshot() {
      if (snapshot) snapshot->clear();
      savedPreset = 0;
      snapshotPending = false;
      restorePending = false;
      flashActive = false;
    }

    // Never waits for a busy JSON buffer: try again on the next loop.
    bool tryLockJson() {
      if (jsonBufferLock) return false;
      return requestJSONBufferLock(JSON_LOCK_UNKNOWN);
    }

    void handleFlash(uint32_t now) {
      if (flashSim && now - flashSimSince > SIM_TIMEOUT_MS) flashSim = false;
      const bool level = enabled && flashEnabled && ((flashPinOk && digitalRead(flashPin) == HIGH) || flashSim);
      if (level != flashLevel) {
        flashLevel = level;
        if (level) {
          flashCount++;
          if (restorePending) restorePending = false;  // next burst before the release time: keep flashing
          else if (!flashActive && bri > 0 && flashPreset > 0) snapshotPending = true;
        } else if (flashActive || snapshotPending) {
          snapshotPending = false;
          if (flashActive) { restorePending = true; flashFellAt = now; }
        }
        interfaceUpdateCallMode = CALL_MODE_WS_SEND;
      }

      if (snapshotPending && tryLockJson()) {
        if (!snapshot) snapshot = new PSRAMDynamicJsonDocument(SNAPSHOT_SIZE);
        snapshot->clear();
        serializeState(snapshot->to<JsonObject>(), true, true, true, false);
        releaseJSONBufferLock();
        savedPreset = currentPreset;
        snapshotPending = false;
        flashActive = true;
        applyPreset(flashPreset, CALL_MODE_BUTTON_PRESET);
      }

      if (restorePending && now - flashFellAt >= flashReleaseMs) {
        if (bri == 0) { dropFlashSnapshot(); return; }  // switched off during the flash: stay off
        if (savedPreset > 0) {
          drlove::shared.restorePreset = savedPreset;
          applyPreset(savedPreset, CALL_MODE_BUTTON_PRESET);
          dropFlashSnapshot();
        } else if (snapshot && !snapshot->isNull() && tryLockJson()) {
          deserializeState(snapshot->as<JsonObject>(), CALL_MODE_BUTTON_PRESET);
          releaseJSONBufferLock();
          dropFlashSnapshot();
        } else if (!snapshot || snapshot->isNull()) {
          dropFlashSnapshot();
        }
      }
    }

    static void addCalibration(JsonObject info, const LadderChannel& c, const char* pad, const uint16_t* proposal, bool ok) {
      char key[40], val[80];
      snprintf_P(key, sizeof(key), PSTR("%s gemeten"), pad);
      int n = 0;
      for (uint8_t i = 0; i <= c.buttons && n < (int)sizeof(val) - 8; i++) {
        if (c.levelSeen[i]) n += snprintf_P(val + n, sizeof(val) - n, PSTR("%s%u"), i ? " / " : "", c.levels[i]);
        else n += snprintf_P(val + n, sizeof(val) - n, PSTR("%s-"), i ? " / " : "");
      }
      JsonArray a = info.createNestedArray(key);
      a.add(val);
      a.add(c.buttons == 3 ? F(" mV (A<, A>, AD, rust)") : F(" mV (S<, S>, rust)"));
      snprintf_P(key, sizeof(key), PSTR("%s voorstel"), pad);
      a = info.createNestedArray(key);
      if (!ok) { a.add(F("druk elke knop")); return; }
      n = 0;
      for (uint8_t i = 0; i < c.buttons; i++) n += snprintf_P(val + n, sizeof(val) - n, PSTR("%s%u"), i ? " / " : "", proposal[i]);
      a.add(val);
      a.add(F(" mV"));
    }

  public:
    void setup() override {
      applyTiming();
      allocatePins();
      initDone = true;
    }

    void loop() override {
      if (!initDone) return;
      const uint32_t now = millis();
      if (enabled && now - lastSample >= sampleMs) {
        lastSample = now;
        sampleLadders(now);
      }
      handleFlash(now);
    }

    void addToJsonInfo(JsonObject& root) override {
      JsonObject user = root["u"];
      if (user.isNull()) user = root.createNestedObject("u");
      if (!enabled) { user.createNestedArray(F("Dr Love ladder")).add(F("uit")); return; }
      char key[40], val[64];
      for (uint8_t i = 0; i < CHANNELS; i++) {
        const LadderChannel& c = ch[i];
        JsonArray a = user.createNestedArray(PAD_NAMES[i]);
        if (c.logic.faulted()) {
          snprintf_P(val, sizeof(val), PSTR("STORING: %u mV, kortsluiting of knop vast"), c.lastMv);
          a.add(val);
          continue;
        }
        const uint8_t stable = c.logic.stableButton();
        if (stable) snprintf_P(val, sizeof(val), PSTR("%u mV, %s"), c.lastMv, buttonName(i, stable));
        else snprintf_P(val, sizeof(val), PSTR("%u mV, rust"), c.lastMv);
        a.add(val);
        if (c.simMv >= 0) a.add(F(" (sim)"));
        else if (!c.pinOk) { snprintf_P(key, sizeof(key), PSTR(" (GPIO%d: %s)"), c.pin, c.pinError); a.add(key); }
        else if (!c.logic.armed()) a.add(F(" (wacht op rust)"));
        uint16_t proposal[LADDER_MAX_BUTTONS];
        addCalibration(user, c, PAD_NAMES[i], proposal, suggestion(c, proposal));
      }
      JsonArray f = user.createNestedArray(F("Flitssync (SD)"));
      if (!flashEnabled) f.add(F("uit"));
      else {
        snprintf_P(val, sizeof(val), PSTR("%s, %s, %lu flitsen"), flashLevel ? "hoog" : "laag",
                   flashActive ? (restorePending ? "terugzetten..." : "preset actief") : "rust", (unsigned long)flashCount);
        f.add(val);
        if (flashSim) f.add(F(" (sim)"));
        else if (!flashPinOk) { snprintf_P(key, sizeof(key), PSTR(" (GPIO%d: %s)"), flashPin, flashPinError); f.add(key); }
      }
      if (last.count) {
        JsonArray l = user.createNestedArray(F("Laatste ladderactie"));
        if (last.pad == tapPad && last.button == tapButton) {
          snprintf_P(val, sizeof(val), PSTR("%s %s -> tempo%s"), buttonName(last.pad, last.button),
                     last.action == LadderAction::Long ? "reset" : "tik", last.ignored ? " (genegeerd, WLED uit)" : "");
        } else {
          snprintf_P(val, sizeof(val), PSTR("%s %s -> preset %u%s"), buttonName(last.pad, last.button),
                     drlove::ladderActionName(last.action), last.preset, last.ignored ? " (genegeerd, WLED uit)" : "");
        }
        l.add(val);
      }
    }

    void addToJsonState(JsonObject& root) override {
      JsonObject s = root.createNestedObject(FPSTR(_json));
      JsonObject l = s.createNestedObject(F("last"));
      if (last.count) {
        l[F("pad")] = PAD_NAMES[last.pad];
        l[F("btn")] = last.button;
        l[F("name")] = buttonName(last.pad, last.button);
        l[F("act")] = drlove::ladderActionName(last.action);
        l[F("ps")] = last.preset;
        l[F("tap")] = last.pad == tapPad && last.button == tapButton;
        l[F("ignored")] = last.ignored;
      }
      l[F("n")] = last.count;
      s[F("flash")] = flashLevel;
      JsonArray fault = s.createNestedArray(F("fault"));
      JsonArray mv = s.createNestedArray(F("mv"));
      JsonArray btn = s.createNestedArray(F("btn"));
      for (auto& c : ch) {
        fault.add(c.logic.faulted());
        mv.add(c.lastMv);
        btn.add(c.logic.stableButton());
      }
    }

    // {"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}  hold S< on STERNUM (btn 0 or "mv":-1 releases)
    // {"DrLoveLadder":{"sim":{"ch":1,"mv":1050}}} inject a raw voltage
    // {"DrLoveLadder":{"sim":{"flash":1}}}       simulate FLASH_SYNC high (0 = low)
    // {"DrLoveLadder":{"cal":"reset"}}           forget the measured calibration levels
    // {"DrLoveLadder":{"cal":"apply"}}           store the suggested thresholds in the config
    void readFromJsonState(JsonObject& root) override {
      if (!initDone) return;
      JsonObject s = root[FPSTR(_json)];
      if (s.isNull()) return;
      const uint32_t now = millis();
      JsonObject sim = s[F("sim")];
      if (!sim.isNull()) {
        if (!sim[F("flash")].isNull()) {
          flashSim = sim[F("flash")].as<int>() != 0;
          flashSimSince = now;
        }
        if (!sim[F("ch")].isNull()) {
          uint8_t i = sim[F("ch")] | 255;
          if (i < CHANNELS) {
            LadderChannel& c = ch[i];
            if (!sim[F("mv")].isNull()) {
              int mv = sim[F("mv")] | -1;
              c.simMv = mv < 0 ? -1 : (int16_t)constrain(mv, 0, 3300);
            } else {
              uint8_t b = sim[F("btn")] | 0;
              c.simMv = (b == 0 || b > c.buttons) ? -1 : drlove::bandCentreMillivolts(b, c.thresholds, c.buttons);
            }
            c.simSince = now;
          }
        }
      }
      const char* cal = s[F("cal")];
      if (cal && strcmp_P(cal, PSTR("reset")) == 0) {
        for (auto& c : ch) for (uint8_t i = 0; i <= LADDER_MAX_BUTTONS; i++) c.levelSeen[i] = false;
      } else if (cal && strcmp_P(cal, PSTR("apply")) == 0) {
        for (auto& c : ch) {
          uint16_t proposal[LADDER_MAX_BUTTONS];
          if (suggestion(c, proposal) && ascending(proposal, c.buttons)) memcpy(c.thresholds, proposal, sizeof(proposal[0]) * c.buttons);
        }
        configNeedsWrite = true;
      }
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root.createNestedObject(FPSTR(_name));
      top[F("enabled")] = enabled;
      top[F("ignoreWhenOff")] = ignoreWhenOff;
      top[F("sampleMs")] = sampleMs;
      top[F("samples")] = samples;
      top[F("debounceMs")] = timing.debounceMs;
      top[F("longMs")] = timing.longMs;
      top[F("doubleMs")] = timing.doubleMs;
      top[F("faultMs")] = timing.faultMs;
      JsonObject t = top.createNestedObject(F("tap"));
      t[F("pad")] = PAD_KEYS[tapPad];
      t[F("btn")] = tapButton;
      for (uint8_t i = 0; i < CHANNELS; i++) {
        const LadderChannel& c = ch[i];
        JsonObject p = top.createNestedObject(PAD_KEYS[i]);
        p[F("pin")] = c.pin;
        JsonArray th = p.createNestedArray(F("thresholds"));
        for (uint8_t b = 0; b < c.buttons; b++) th.add(c.thresholds[b]);
        for (uint8_t b = 0; b < c.buttons; b++) {
          JsonArray ps = p.createNestedArray(BUTTON_KEYS[b]);
          for (uint8_t a = 0; a < 3; a++) ps.add(c.presets[b][a]);
        }
      }
      JsonObject f = top.createNestedObject(F("flash"));
      f[F("enabled")] = flashEnabled;
      f[F("pin")] = flashPin;
      f[F("preset")] = flashPreset;
      f[F("releaseMs")] = flashReleaseMs;
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)];
      if (top.isNull()) return false;

      const int8_t oldPins[3] = {ch[0].pin, ch[1].pin, flashPin};
      const bool oldEnabled = enabled, oldFlash = flashEnabled;

      bool complete = true;
      complete &= getJsonValue(top[F("enabled")], enabled, true);
      complete &= getJsonValue(top[F("ignoreWhenOff")], ignoreWhenOff, true);
      complete &= getJsonValue(top[F("sampleMs")], sampleMs, (uint16_t)10);
      complete &= getJsonValue(top[F("samples")], samples, (uint8_t)5);
      complete &= getJsonValue(top[F("debounceMs")], timing.debounceMs, (uint16_t)30);
      complete &= getJsonValue(top[F("longMs")], timing.longMs, (uint16_t)600);
      complete &= getJsonValue(top[F("doubleMs")], timing.doubleMs, (uint16_t)350);
      complete &= getJsonValue(top[F("faultMs")], timing.faultMs, (uint16_t)5000);
      JsonObject t = top[F("tap")];
      if (t.isNull()) complete = false;
      else {
        const char* tp = t[F("pad")] | PAD_KEYS[CH_APEX];
        tapPad = strcmp(tp, PAD_KEYS[CH_STERNUM]) == 0 ? CH_STERNUM : CH_APEX;
        complete &= getJsonValue(t[F("btn")], tapButton, (uint8_t)3);
        if (tapButton > ch[tapPad].buttons) tapButton = 0;
      }
      sampleMs = constrain(sampleMs, 2, 100);
      samples = constrain(samples, 1, drlove::LADDER_MAX_SAMPLES);

      for (uint8_t i = 0; i < CHANNELS; i++) {
        LadderChannel& c = ch[i];
        JsonObject p = top[PAD_KEYS[i]];
        if (p.isNull()) { complete = false; continue; }
        complete &= getJsonValue(p[F("pin")], c.pin);
        JsonArray th = p[F("thresholds")];
        if (th.size() == c.buttons) {
          uint16_t tmp[LADDER_MAX_BUTTONS];
          for (uint8_t b = 0; b < c.buttons; b++) tmp[b] = th[b] | 0;
          if (ascending(tmp, c.buttons)) memcpy(c.thresholds, tmp, sizeof(tmp[0]) * c.buttons);
        } else complete = false;
        for (uint8_t b = 0; b < c.buttons; b++) {
          JsonArray ps = p[BUTTON_KEYS[b]];
          if (ps.size() != 3) { complete = false; continue; }
          for (uint8_t a = 0; a < 3; a++) c.presets[b][a] = ps[a] | c.presets[b][a];
        }
      }
      JsonObject f = top[F("flash")];
      if (f.isNull()) complete = false;
      else {
        complete &= getJsonValue(f[F("enabled")], flashEnabled, true);
        complete &= getJsonValue(f[F("pin")], flashPin);
        complete &= getJsonValue(f[F("preset")], flashPreset, (uint8_t)30);
        complete &= getJsonValue(f[F("releaseMs")], flashReleaseMs, (uint16_t)300);
      }

      drlove::shared.flashPreset = flashEnabled ? flashPreset : 0;
      if (initDone) {
        applyTiming();
        if (oldPins[0] != ch[0].pin || oldPins[1] != ch[1].pin || oldPins[2] != flashPin ||
            oldEnabled != enabled || oldFlash != flashEnabled) {
          releasePins();
          allocatePins();
        }
        if (!enabled || !flashEnabled) { flashSim = false; dropFlashSnapshot(); }
      }
      return complete;
    }

    void appendConfigData(Print& uiScript) override {
      uiScript.print(F("addInfo('DrLove Ladder:sternum:pin',1,'ADC1, GPIO1-10');"));
      uiScript.print(F("addInfo('DrLove Ladder:apex:pin',1,'ADC1, GPIO1-10');"));
      uiScript.print(F("addInfo('DrLove Ladder:sternum:thresholds[]',1,'mV, oplopend: S&lt;, S&gt;');"));
      uiScript.print(F("addInfo('DrLove Ladder:apex:thresholds[]',1,'mV, oplopend: A&lt;, A&gt;, AD');"));
      uiScript.print(F("addInfo('DrLove Ladder:sternum:k1[]',1,'S&lt; (bij het lichaam): preset kort / lang / dubbel, 0 = niets');"));
      uiScript.print(F("addInfo('DrLove Ladder:sternum:k2[]',1,'S&gt; (van het lichaam af)');"));
      uiScript.print(F("addInfo('DrLove Ladder:apex:k1[]',1,'A&lt; (bij het lichaam)');"));
      uiScript.print(F("addInfo('DrLove Ladder:apex:k2[]',1,'A&gt; (van het lichaam af)');"));
      uiScript.print(F("addInfo('DrLove Ladder:apex:k3[]',1,'AD (duim); ongebruikt als dit de tap-knop is');"));
      uiScript.print(F("addInfo('DrLove Ladder:tap:pad',1,'sternum of apex');"));
      uiScript.print(F("addInfo('DrLove Ladder:tap:btn',1,'tap-tempo: 3 = AD, 0 = uit; lang = tempo reset');"));
      uiScript.print(F("addInfo('DrLove Ladder:flash:pin',1,'SD-strobo, actief hoog, -1 = geen');"));
      uiScript.print(F("addInfo('DrLove Ladder:flash:releaseMs',1,'ms na de laatste flits');"));
      uiScript.print(F("addInfo('DrLove Ladder:ignoreWhenOff',1,'negeer ladder als WLED uit staat');"));
    }

    uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char DrLoveLadder::_name[] PROGMEM = "DrLove Ladder";
const char DrLoveLadder::_json[] PROGMEM = "DrLoveLadder";

static DrLoveLadder drlove_ladder;
REGISTER_USERMOD(drlove_ladder);
