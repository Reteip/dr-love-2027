#include "wled.h"
#include "drlove_shared.h"

namespace drlove {
Shared shared;
}

namespace {
uint8_t heartEffect = 255;

// The beat all tempo-following visuals share: the tapped tempo when there is one, otherwise the
// given period on the effect clock. t is the time since a beat; the beat falls on t % period == 0.
struct BeatClock {
  uint32_t period;
  uint32_t t;
};

BeatClock beatClock(uint32_t fallbackPeriod) {
  const drlove::TapTempo& tempo = drlove::shared.tempo;
  if (tempo.active()) {
    // strip.now - strip.timebase is the frame's millis(), the clock the taps were stamped with.
    return {tempo.periodMs(), uint32_t(strip.now - strip.timebase) - tempo.anchorMs()};
  }
  return {fallbackPeriod, uint32_t(strip.now)};
}

uint32_t heartPeriodFromSpeed(uint8_t speed) {
  return drlove::periodFromBpm(drlove::heartBpmFromSpeed(speed));
}

uint8_t heartPulse(unsigned phase, unsigned start, unsigned peak) {
  if (phase < start || phase >= start + 180) return 0;
  const unsigned t = phase - start;
  return t < 40 ? peak * t / 40 : peak * (180 - t) / 140;
}

// ECG trace height in eighths of the matrix, positive is up; R peaks with the heart's growth.
int ecgLevel(unsigned phase) {
  if (phase < 15 || phase >= 960) return -1; // Q
  if (phase < 50)  return 4;                 // R
  if (phase < 85)  return -2;                // S
  if (phase >= 300 && phase < 440) return 1; // T
  return 0;
}

// Scrolling ECG line, moving left continuously. Beats are ECG_BEAT_COLUMNS apart, so a
// spike leaves the matrix well after the next one entered, and it crosses the centre on the beat.
constexpr int ECG_BEAT_COLUMNS = 6;
constexpr int ECG_SUBSAMPLES = 8;

// No colour mixing: each pixel shows one layer. The heart is on top only while it is lit at
// least as bright as the "Heart on top from" slider; dimmed, it falls behind the line.
void drawEcgLine(const BeatClock& beat, const uint8_t* heart, uint8_t heartLight, bool flat) {
  const int width = SEGMENT.vWidth();
  const int height = SEGMENT.vHeight();
  const uint32_t color = SEGCOLOR(1) ? SEGCOLOR(1) : RGBW32(0, 255, 0, 0);
  const bool heartOnTop = !SEGMENT.check2 && heartLight >= SEGMENT.custom1;
  const int base = height / 2;
  const auto rowOf = [&](int level) { return constrain(base - level * height / 8, 0, height - 1); };
  if (flat) {
    for (int x = 0; x < width; x++) SEGMENT.setPixelColorXY(x, base, color);
    return;
  }
  const long now = long(beat.t % beat.period);
  const long p = beat.period;
  int previous = -1;
  for (int x = 0; x < width; x++) {
    // Sample the column's whole time slice so the narrow QRS spike is never skipped.
    int low = INT_MAX, high = INT_MIN, last = 0;
    for (int s = 0; s < ECG_SUBSAMPLES; s++) {
      const long offset = long(x * ECG_SUBSAMPLES + s) * 2 + 1 - long(width * ECG_SUBSAMPLES); // half subsamples from centre
      const long t = now + offset * p / (2L * ECG_SUBSAMPLES * ECG_BEAT_COLUMNS);
      const int row = rowOf(ecgLevel(unsigned(((t % p) + p) % p * 1000 / p)));
      low = std::min(low, row);
      high = std::max(high, row);
      last = row;
    }
    if (previous >= 0) {
      low = std::min(low, previous);
      high = std::max(high, previous);
    }
    for (int y = low; y <= high; y++) {
      if (heartOnTop && (heart[y * 8 / height] & (0x80 >> (x * 8 / width)))) continue;
      SEGMENT.setPixelColorXY(x, y, color);
    }
    previous = last;
  }
}

constexpr uint32_t FLATLINE_FADE_MS = 1500;

void mode_dr_love_heart() {
  // All participating segments use the main segment's tempo and the same frame clock.
  const Segment& main = strip.getMainSegment();
  const uint8_t speed = main.mode == heartEffect ? main.speed : SEGMENT.speed;
  const BeatClock beat = beatClock(heartPeriodFromSpeed(speed));
  const unsigned phase = (beat.t % beat.period) * 1000 / beat.period;
  uint8_t pulse = std::max(heartPulse(phase, 0, 255), heartPulse(phase, 240, 200));
  uint8_t light = 24 + unsigned(pulse) * 231 / 255;

  // Flatline: the heart stops and its resting glow fades out; Matrix's checkbox drives all segments.
  const bool flat = main.mode == heartEffect ? main.check3 : SEGMENT.check3;
  if (flat != bool(SEGENV.aux0)) {
    SEGENV.aux0 = flat;
    SEGENV.step = strip.now;
  }
  if (flat) {
    const uint32_t elapsed = strip.now - SEGENV.step;
    pulse = 0;
    light = elapsed >= FLATLINE_FADE_MS ? 0 : 24 - 24 * elapsed / FLATLINE_FADE_MS;
  }
  const uint32_t color = color_fade(SEGCOLOR(0), light);

  if (!SEGMENT.is2D()) {
    SEGMENT.fill(color);
    return;
  }

  // Eight rows, top to bottom; the two silhouettes share the same centre.
  static const uint8_t small[] = {0x00, 0x24, 0x7e, 0x7e, 0x3c, 0x18, 0x00, 0x00};
  static const uint8_t large[] = {0x66, 0xff, 0xff, 0xff, 0x7e, 0x3c, 0x18, 0x00};
  const uint8_t* heart = pulse >= 96 ? large : small;
  const unsigned width = SEGMENT.vWidth();
  const unsigned height = SEGMENT.vHeight();
  for (unsigned y = 0; y < height; y++) {
    const uint8_t row = heart[y * 8 / height];
    for (unsigned x = 0; x < width; x++) {
      SEGMENT.setPixelColorXY(x, y, (row & (0x80 >> (x * 8 / width))) ? color : BLACK);
    }
  }
  if (SEGMENT.check1 || flat) drawEcgLine(beat, heart, light, flat);
}

static const char heartEffectData[] PROGMEM =
  "Dr Love Heart@Heart rate (40-200 BPM),,Heart on top from,,,ECG line,ECG line always in front,Flatline;Heart,ECG line;;12;sx=51,c1=70,o1=0,o2=0,o3=0,m12=0";

// True when the effect shows a speed slider: fxdata without '@' uses the default sliders,
// an empty first field hides it.
bool effectHasSpeed(uint8_t mode) {
  if (mode == 0 || mode == heartEffect) return false;  // Solid; the heart follows the tempo itself
  const char* data = strip.getModeData(mode);
  const char* at = data ? strchr(data, '@') : nullptr;  // fxdata lives in addressable flash on ESP32
  if (!at) return true;
  const char c = at[1];
  return c != '\0' && c != ',' && c != ';';
}

// Short brightness peak on the beat: 0..255, fast attack, slower decay.
uint8_t beatEnvelope(unsigned phase) {
  if (phase < 30) return 255 * phase / 30;
  if (phase < 280) return 255 * (280 - phase) / 250;
  return 0;
}

constexpr uint8_t MAX_TEMPO_SEGMENTS = 16;
constexpr uint8_t MAX_PULSE_PRESETS = 16;
constexpr uint8_t PULSE_FLOOR = 120;  // brightness between beats while pulsing
}

// Dr Love – Carnaval 2027 basis-usermod
//
// Virtual buttons (simulator / API):
//   {"DrLove":{"btn":0,"act":"short"}}   act = short | long | double
// sent to /json/state or over the WLED websocket. They run the same actions as a physical button.
// Simulator live view: /drlove/live sends 'L', 1, then RGB bytes in physical LED order.
class DrLoveCore : public Usermod {
  private:
    bool enabled = true;
    uint32_t virtualPresses = 0;
    int16_t lastVirtualButton = -1;
    char lastVirtualAction = 's';
    bool lastVirtualHandled = false;
    static const char _name[];
    static const char _enabled[];

    // tempo
    uint8_t refBpm = 120;            // reference for presets without a Dr Love heart
    bool scaleSpeeds = true;
    uint8_t pulsePresets[MAX_PULSE_PRESETS] = {};
    uint8_t pulseCount = 0;
    uint8_t seenPreset = 0;
    uint8_t activePreset = 0;        // last preset loaded, excluding the flash preset
    uint32_t refPeriod = 500;        // the preset's own beat
    uint32_t appliedGeneration = 0;
    bool tempoWasActive = false;
    uint8_t baseSpeed[MAX_TEMPO_SEGMENTS] = {};
    uint8_t shownSpeed[MAX_TEMPO_SEGMENTS] = {};  // what we last wrote; anything else is a user change
    bool scaled[MAX_TEMPO_SEGMENTS] = {};

    bool pulseFor(uint8_t preset) const {
      for (uint8_t i = 0; i < pulseCount; i++) if (pulsePresets[i] == preset) return true;
      return false;
    }

    bool pulseActive() const {
      return enabled && activePreset && currentPreset != drlove::shared.flashPreset && pulseFor(activePreset) &&
             !drlove::shared.gameActive;
    }

    uint32_t presetPeriod() const {
      const Segment& main = strip.getMainSegment();
      if (main.isActive() && main.mode == heartEffect) return heartPeriodFromSpeed(main.speed);
      for (unsigned i = 0; i < strip.getSegmentsNum(); i++) {
        const Segment& seg = strip.getSegment(i);
        if (seg.isActive() && seg.mode == heartEffect) return heartPeriodFromSpeed(seg.speed);
      }
      return refPeriod;
    }

    // Put the preset's own speeds back where we scaled them and the preset did not set new ones.
    void unscaleAll() {
      const unsigned n = std::min<unsigned>(strip.getSegmentsNum(), MAX_TEMPO_SEGMENTS);
      for (unsigned i = 0; i < n; i++) {
        Segment& seg = strip.getSegment(i);
        if (scaled[i] && seg.speed == shownSpeed[i]) seg.speed = baseSpeed[i];
        scaled[i] = false;
      }
    }

    void onPresetLoaded(uint8_t preset) {
      drlove::shared.presetLoads++;
      const bool flash = preset == drlove::shared.flashPreset;
      const bool restore = preset == drlove::shared.restorePreset;
      drlove::shared.restorePreset = 0;
      if (!flash) activePreset = preset;
      if (!flash && !restore && drlove::shared.tempo.active()) drlove::shared.tempo.clear();
      for (bool& s : scaled) s = false;  // the preset set fresh speeds: they are the new base
      refPeriod = drlove::periodFromBpm(refBpm);
      refPeriod = presetPeriod();  // the heart's own rate when the preset has one
      appliedGeneration = drlove::shared.tempo.generation() - 1;  // rescale on the next loop
    }

    // Scale every speed slider by tapped/preset tempo; follow slider moves made meanwhile.
    void updateSpeeds() {
      const drlove::TapTempo& tempo = drlove::shared.tempo;
      const bool active = enabled && scaleSpeeds && tempo.active();
      if (!active) {
        if (tempoWasActive) unscaleAll();
        tempoWasActive = false;
        return;
      }
      tempoWasActive = true;
      bool changed = false;
      const unsigned n = std::min<unsigned>(strip.getSegmentsNum(), MAX_TEMPO_SEGMENTS);
      for (unsigned i = 0; i < n; i++) {
        Segment& seg = strip.getSegment(i);
        if (!seg.isActive() || !effectHasSpeed(seg.mode)) { scaled[i] = false; continue; }
        if (!scaled[i]) baseSpeed[i] = seg.speed;
        else if (seg.speed != shownSpeed[i]) baseSpeed[i] = drlove::unscaleSpeed(seg.speed, tempo.periodMs(), refPeriod);
        else if (appliedGeneration == tempo.generation()) continue;
        const uint8_t target = drlove::scaleSpeed(baseSpeed[i], tempo.periodMs(), refPeriod);
        if (target != seg.speed) changed = true;
        seg.speed = target;
        shownSpeed[i] = target;
        scaled[i] = true;
      }
      appliedGeneration = tempo.generation();
      if (changed) interfaceUpdateCallMode = CALL_MODE_WS_SEND;  // sliders follow in the app
    }

    #ifdef WLED_ENABLE_WEBSOCKETS
    AsyncWebSocket liveView{"/drlove/live"};
    unsigned long lastLiveTime = 0;
    bool apMdnsStarted = false;

    // WLED only starts mDNS after joining a router; the costume runs AP-only, so announce
    // <cmDNS>.local on the access point too. WLED restarts mDNS itself once STA connects.
    void handleApMdns() {
      if (!apActive || Network.isConnected()) { apMdnsStarted = false; return; }
      if (apMdnsStarted || !cmDNS[0]) return;
      MDNS.end();
      if (!MDNS.begin(cmDNS)) return;
      MDNS.addService("http", "tcp", 80);
      MDNS.addService("wled", "tcp", 80);
      MDNS.addServiceTxt("wled", "tcp", "mac", escapedMac.c_str());
      apMdnsStarted = true;
    }

    void sendLiveLeds(unsigned length) {
      AsyncWebSocketBuffer frame(2 + length * 3);
      if (!frame) {
        DEBUG_PRINTLN(F("DrLove: could not allocate live LED frame"));
        return;
      }
      auto* bytes = reinterpret_cast<uint8_t*>(frame.data());
      bytes[0] = 'L';
      bytes[1] = 1;
      memset(bytes + 2, 0, length * 3);
      if (bri) {
        // The rendered frame is indexed logically; the simulator follows the actual wiring.
        const unsigned logicalLength = strip.getLengthTotal();
        for (unsigned i = 0; i < logicalLength; i++) {
          const unsigned physical = strip.getMappedPixelIndex(i);
          if (physical >= length) continue;
          const uint32_t color = strip.getPixelColorNoMap(i);
          uint8_t* rgb = bytes + 2 + physical * 3;
          rgb[0] = qadd8(W(color), R(color));
          rgb[1] = qadd8(W(color), G(color));
          rgb[2] = qadd8(W(color), B(color));
        }
      }
      liveView.binaryAll(std::move(frame));
    }
    #endif

    // Own button logic goes here; return true when handled, false to fall back to WLED's button actions.
    bool onButton(uint8_t b, char action) {
      return false;
    }

    void pressButton(uint8_t b, char action) {
      virtualPresses++;
      lastVirtualButton = b;
      lastVirtualAction = action == 'l' || action == 'd' ? action : 's';
      lastVirtualHandled = true;
      interfaceUpdateCallMode = CALL_MODE_WS_SEND;  // let the simulator show the result
      if (onButton(b, action)) return;
      if (b >= buttons.size() || buttons[b].type == BTN_TYPE_NONE) {
        DEBUG_PRINTF_P(PSTR("DrLove: virtual button %u not configured\n"), b);
        lastVirtualHandled = false;
        return;
      }
      switch (action) {
        case 'l': longPressAction(b);   break;
        case 'd': doublePressAction(b); break;
        default:  shortPressAction(b);  break;
      }
    }

  public:
    void setup() override {
      heartEffect = strip.addEffect(255, &mode_dr_love_heart, heartEffectData);
      if (heartEffect == 255) DEBUG_PRINTLN(F("DrLove: could not register heart effect"));
      #ifdef WLED_ENABLE_WEBSOCKETS
      server.addHandler(&liveView);
      #endif
    }

    void loop() override {
      handleApMdns();
      updateSpeeds();
      #ifdef WLED_ENABLE_WEBSOCKETS
      const unsigned long now = millis();
      if (now - lastLiveTime < 40) return;
      lastLiveTime = now;
      liveView.cleanupClients();
      const unsigned length = strip.getLength();
      if (enabled && length && liveView.count() && liveView.availableForWriteAll()) sendLiveLeds(length);
      #endif
    }

    void onStateChange(uint8_t mode) override {
      // A preset load ends with stateUpdated() while currentPreset holds it. Loading the same
      // preset again first passes through 0, because applying its segments changes the state.
      if (currentPreset && currentPreset != seenPreset) onPresetLoaded(currentPreset);
      seenPreset = currentPreset;
    }

    void handleOverlayDraw() override {
      if (!pulseActive() || !bri) return;
      const BeatClock beat = beatClock(presetPeriod());
      const uint8_t env = beatEnvelope((beat.t % beat.period) * 1000 / beat.period);
      const uint8_t level = PULSE_FLOOR + (255 - PULSE_FLOOR) * env / 255;
      if (level == 255) return;
      const unsigned length = strip.getLengthTotal();
      for (unsigned i = 0; i < length; i++) {
        const uint32_t c = strip.getPixelColorNoMap(i);
        if (c) strip.setPixelColor(i, color_fade(c, level));
      }
    }

    void readFromJsonState(JsonObject& root) override {
      if (!enabled) return;
      JsonObject um = root[FPSTR(_name)];
      if (um.isNull()) return;
      // {"DrLove":{"tap":true}} taps the tempo like AD; {"DrLove":{"tap":"reset"}} clears it.
      if (!um["tap"].isNull()) {
        const char* t = um["tap"].as<const char*>();
        if (t && strcmp_P(t, PSTR("reset")) == 0) drlove::shared.tempo.clear();
        else if (um["tap"].as<bool>() && bri) drlove::shared.tempo.tap(millis());
        interfaceUpdateCallMode = CALL_MODE_WS_SEND;
      }
      if (um["btn"].isNull() || !um["down"].isNull()) return;
      int b = um["btn"] | -1;
      if (b < 0 || b > 255) return;
      const char* act = um["act"] | "short";
      pressButton(b, act[0]);
    }

    void addToJsonInfo(JsonObject& root) override {
      #ifdef WLED_ENABLE_WEBSOCKETS
      root[F("drloveLive")] = enabled;
      #endif
      JsonObject user = root["u"];
      if (user.isNull()) user = root.createNestedObject("u");
      JsonArray arr = user.createNestedArray(FPSTR(_name));
      arr.add(enabled ? F("actief") : F("uit"));
      JsonArray vp = user.createNestedArray(F("DrLove virtuele knoppen"));
      vp.add(virtualPresses);
      JsonArray tempo = user.createNestedArray(F("DrLove tempo"));
      if (drlove::shared.tempo.active()) {
        tempo.add(drlove::shared.tempo.bpm());
        tempo.add(F(" BPM (getikt)"));
      } else {
        tempo.add((60000UL + presetPeriod() / 2) / presetPeriod());
        tempo.add(F(" BPM (preset)"));
      }
    }

    void addToJsonState(JsonObject& root) override {
      JsonObject me = root[FPSTR(_name)];
      if (me.isNull()) me = root.createNestedObject(FPSTR(_name));
      const drlove::TapTempo& tempo = drlove::shared.tempo;
      me[F("tap")] = tempo.active();
      me[F("bpm")] = tempo.active() ? tempo.bpm() : uint16_t((60000UL + presetPeriod() / 2) / presetPeriod());
      me[F("pulse")] = pulseActive();
      if (lastVirtualButton < 0) return;
      JsonObject last = me.createNestedObject(F("last"));
      last[F("btn")] = lastVirtualButton;
      last[F("act")] = lastVirtualAction == 'l' ? F("long") : lastVirtualAction == 'd' ? F("double") : F("short");
      last[F("ok")] = lastVirtualHandled;
      last[F("n")] = virtualPresses;
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root.createNestedObject(FPSTR(_name));
      top[FPSTR(_enabled)] = enabled;
      top[F("refBpm")] = refBpm;
      top[F("scaleSpeeds")] = scaleSpeeds;
      JsonArray pulse = top.createNestedArray(F("pulse"));
      for (uint8_t i = 0; i < pulseCount; i++) pulse.add(pulsePresets[i]);
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)];
      bool configComplete = !top.isNull();
      configComplete &= getJsonValue(top[FPSTR(_enabled)], enabled, true);
      configComplete &= getJsonValue(top[F("refBpm")], refBpm, (uint8_t)120);
      refBpm = constrain(refBpm, drlove::TEMPO_MIN_BPM, drlove::TEMPO_MAX_BPM);
      configComplete &= getJsonValue(top[F("scaleSpeeds")], scaleSpeeds, true);
      JsonArray pulse = top[F("pulse")];
      if (pulse.isNull()) configComplete = false;
      pulseCount = 0;
      for (JsonVariant v : pulse) {
        const int ps = v | 0;
        if (ps > 0 && ps < 251 && pulseCount < MAX_PULSE_PRESETS) pulsePresets[pulseCount++] = ps;
      }
      return configComplete;
    }
};

const char DrLoveCore::_name[]    PROGMEM = "DrLove";
const char DrLoveCore::_enabled[] PROGMEM = "enabled";

static DrLoveCore drlove_core;
REGISTER_USERMOD(drlove_core);
