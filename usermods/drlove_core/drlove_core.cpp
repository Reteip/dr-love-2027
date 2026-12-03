#include "wled.h"

namespace {
uint8_t heartEffect = 255;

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
void drawEcgLine(unsigned period, const uint8_t* heart, uint8_t heartLight, bool flat) {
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
  const long now = strip.now;
  const long p = period;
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
  const unsigned speed = main.mode == heartEffect ? main.speed : SEGMENT.speed;
  const unsigned bpm = 40 + (speed * 160 + 127) / 255;
  const unsigned period = 60000 / bpm;
  const unsigned phase = (strip.now % period) * 1000 / period;
  uint8_t pulse = std::max(heartPulse(phase, 0, 255), heartPulse(phase, 240, 200));
  uint8_t light = 24 + unsigned(pulse) * 231 / 255;

  // Flatline: the heart stops and its resting glow fades out; Front's checkbox drives all segments.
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
  if (SEGMENT.check1 || flat) drawEcgLine(period, heart, light, flat);
}

static const char heartEffectData[] PROGMEM =
  "Dr Love Heart@Heart rate (40-200 BPM),,Heart on top from,,,ECG line,ECG line always in front,Flatline;Heart,ECG line;;12;sx=51,c1=70,o1=0,o2=0,o3=0,m12=0";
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
      #ifdef WLED_ENABLE_WEBSOCKETS
      const unsigned long now = millis();
      if (now - lastLiveTime < 40) return;
      lastLiveTime = now;
      liveView.cleanupClients();
      const unsigned length = strip.getLength();
      if (enabled && length && liveView.count() && liveView.availableForWriteAll()) sendLiveLeds(length);
      #endif
    }

    void readFromJsonState(JsonObject& root) override {
      if (!enabled) return;
      JsonObject um = root[FPSTR(_name)];
      if (um.isNull() || um["btn"].isNull()) return;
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
    }

    void addToJsonState(JsonObject& root) override {
      if (lastVirtualButton < 0) return;
      JsonObject last = root.createNestedObject(FPSTR(_name)).createNestedObject(F("last"));
      last[F("btn")] = lastVirtualButton;
      last[F("act")] = lastVirtualAction == 'l' ? F("long") : lastVirtualAction == 'd' ? F("double") : F("short");
      last[F("ok")] = lastVirtualHandled;
      last[F("n")] = virtualPresses;
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root.createNestedObject(FPSTR(_name));
      top[FPSTR(_enabled)] = enabled;
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)];
      bool configComplete = !top.isNull();
      configComplete &= getJsonValue(top[FPSTR(_enabled)], enabled, true);
      return configComplete;
    }
};

const char DrLoveCore::_name[]    PROGMEM = "DrLove";
const char DrLoveCore::_enabled[] PROGMEM = "enabled";

static DrLoveCore drlove_core;
REGISTER_USERMOD(drlove_core);
