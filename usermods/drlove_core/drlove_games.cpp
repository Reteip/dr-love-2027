// Dr Love arcade games on ARC1 / ARC2 for WLED.
// ARC1 long opens the game menu; ARC1/ARC2 short browse back/forward, ARC1 long starts, ARC2 long leaves.
// The game logic lives in games/drlove_games_logic.*; this file reads the two buttons, draws
// the frame on top of the running effect and exposes the state as {"DrLove":{"game":{...}}}.
#include "wled.h"
#include "games/drlove_games_logic.h"
#include "drlove_shared.h"

// Logical pixel indexes (before the ledmap/matrix mapping).
#ifndef DRLOVE_FRONT_START
  #define DRLOVE_FRONT_START 0      // 8x8 front matrix
#endif
#ifndef DRLOVE_RIM_START
  #define DRLOVE_RIM_START 64       // Bak_rondom (49 LEDs)
#endif
#ifndef DRLOVE_TOP_START
  #define DRLOVE_TOP_START 76       // top edge of Bak_rondom (13 LEDs)
#endif
#ifndef DRLOVE_BAR_A_START
  #define DRLOVE_BAR_A_START 138    // Schouder_links, player A (ARC1)
#endif
#ifndef DRLOVE_BAR_B_START
  #define DRLOVE_BAR_B_START 113    // Schouder_rechts, player B (ARC2)
#endif
#ifndef DRLOVE_RING_START
  #define DRLOVE_RING_START 163     // Hoofd
#endif

namespace {

namespace g = drlove::games;

constexpr uint32_t DEBOUNCE_MS = 25;
constexpr uint32_t VIRTUAL_TIMEOUT_MS = 15000;   // a lost release can never hold a button forever
constexpr uint32_t FRAME_MS = 20;

}  // namespace

class DrLoveGames : public Usermod {
  private:
    static const char _name[];
    static const char _enabled[];

    bool enabled = true;
    uint8_t buttonIndex[2] = {1, 2};   // WLED button numbers of ARC1 and ARC2
    uint8_t background = 40;           // brightness of the running effect behind a game

    g::Engine engine;
    g::Frame frame;
    bool raw[2] = {false, false};
    bool stable[2] = {false, false};
    uint32_t rawSince[2] = {0, 0};
    bool virtualDown[2] = {false, false};
    uint32_t virtualAt[2] = {0, 0};
    // Web presses arrive on WLED's network task; they are queued here and handed to the engine in
    // loop(), so the engine only ever runs on one task. One producer (async_tcp), one consumer (loop).
    static constexpr uint8_t QUEUE_N = 16;
    volatile uint8_t queued[QUEUE_N] = {};   // bit 0 = side, bit 1 = down
    volatile uint8_t queueHead = 0, queueTail = 0;
    volatile bool stopRequest = false;
    uint32_t seenLoads = 0;
    uint32_t lastFrame = 0;
    uint32_t lastShown = 0;

    void setButton(uint8_t side, bool down, uint32_t now) {
      if (bri == 0) down = false;   // ignore the arcade buttons while WLED is off
      if (down == stable[side]) return;
      stable[side] = down;
      engine.press(side, down, now);
      if (!down || engine.active()) interfaceUpdateCallMode = CALL_MODE_WS_SEND;
    }

    int8_t sideOf(uint8_t b) const {
      if (b == buttonIndex[0]) return 0;
      if (b == buttonIndex[1]) return 1;
      return -1;
    }

    void paintRun(uint16_t start, const uint32_t* colors, uint8_t n, uint16_t length) {
      for (uint8_t i = 0; i < n; i++) {
        const uint16_t px = start + i;
        if (px < length && colors[i]) strip.setPixelColor(px, colors[i]);
      }
    }

  public:
    void setup() override {
      engine.begin(esp_random());
    }

    // Raw arcade button reading with our own debounce; WLED's short/long/double handling is
    // replaced so the games see the press edges immediately.
    bool handleButton(uint8_t b) override {
      if (!enabled) return false;
      const int8_t side = sideOf(b);
      if (side < 0) return false;
      const uint32_t now = millis();
      const bool pressed = isButtonPressed(b);
      if (pressed != raw[side]) {
        raw[side] = pressed;
        rawSince[side] = now;
      } else if (now - rawSince[side] >= DEBOUNCE_MS) {
        setButton(side, pressed || virtualDown[side], now);
      }
      return true;
    }

    void loop() override {
      if (!enabled) return;
      const uint32_t now = millis();
      if (stopRequest) {
        stopRequest = false;
        engine.abort();
      }
      while (queueTail != queueHead) {
        __sync_synchronize();
        const uint8_t ev = queued[queueTail];
        queueTail = uint8_t((queueTail + 1) % QUEUE_N);
        const uint8_t side = ev & 1;
        virtualDown[side] = ev & 2;
        virtualAt[side] = now;
        setButton(side, virtualDown[side] || raw[side], now);
      }
      for (uint8_t s = 0; s < 2; s++) {
        if (virtualDown[s] && now - virtualAt[s] >= VIRTUAL_TIMEOUT_MS) {
          virtualDown[s] = false;
          setButton(s, raw[s], now);
        }
      }
      // Loading any preset (another button, the app, a playlist) ends the game.
      if (engine.active() && drlove::shared.presetLoads != seenLoads) engine.abort();
      if (engine.active() && bri == 0) engine.abort();
      seenLoads = drlove::shared.presetLoads;

      engine.tick(now);

      const bool active = engine.active();
      drlove::shared.gameActive = active;
      // Push menu/game/result changes to the UI and the simulator.
      const uint32_t shown = uint32_t(engine.getState()) << 16 | uint32_t(engine.getGame()) << 8 | engine.getPhase();
      if (shown != lastShown) {
        lastShown = shown;
        interfaceUpdateCallMode = CALL_MODE_WS_SEND;
      }
      // Static effects render rarely; keep the game animating.
      if (active && now - lastFrame >= FRAME_MS) {
        lastFrame = now;
        strip.trigger();
      }
    }

    void handleOverlayDraw() override {
      if (!enabled || !engine.active() || bri == 0) return;
      engine.render(millis(), frame);
      const uint16_t length = strip.getLengthTotal();
      if (frame.flash) {
        for (uint16_t i = 0; i < length; i++) strip.setPixelColor(i, 0xFFFFFF);
        return;
      }
      for (uint16_t i = 0; i < length; i++) {
        const uint32_t c = strip.getPixelColorNoMap(i);
        if (c) strip.setPixelColor(i, color_fade(c, background));
      }
      if (frame.frontOn)
        for (uint8_t i = 0; i < g::FRONT_N && DRLOVE_FRONT_START + i < length; i++)
          strip.setPixelColor(DRLOVE_FRONT_START + i, frame.front[i]);
      paintRun(DRLOVE_RIM_START, frame.rim, g::RIM_N, length);
      paintRun(DRLOVE_TOP_START, frame.top, g::TOP_N, length);
      paintRun(DRLOVE_BAR_A_START, frame.bar[0], g::BAR_N, length);
      paintRun(DRLOVE_BAR_B_START, frame.bar[1], g::BAR_N, length);
      paintRun(DRLOVE_RING_START, frame.ring, g::RING_N, length);
    }

    // {"DrLove":{"btn":1,"down":true}} presses ARC1 (WLED button 1) from the simulator or the web;
    // {"DrLove":{"game":"stop"}} ends a game.
    void readFromJsonState(JsonObject& root) override {
      if (!enabled) return;
      JsonObject um = root[F("DrLove")];
      if (um.isNull()) return;
      if (um[F("game")].is<const char*>() && strcmp_P(um[F("game")].as<const char*>(), PSTR("stop")) == 0)
        stopRequest = true;
      if (um[F("down")].isNull() || um[F("btn")].isNull()) return;
      const int8_t side = sideOf(um[F("btn")] | 255);
      if (side < 0) return;
      const uint8_t next = uint8_t((queueHead + 1) % QUEUE_N);
      if (next == queueTail) return;   // full; the 15 s timeout still releases a lost press
      queued[queueHead] = uint8_t(side | (um[F("down")].as<bool>() ? 2 : 0));
      __sync_synchronize();
      queueHead = next;
    }

    void addToJsonState(JsonObject& root) override {
      if (!enabled) return;
      JsonObject me = root[F("DrLove")];
      if (me.isNull()) me = root.createNestedObject(F("DrLove"));
      JsonObject game = me.createNestedObject(F("game"));
      const g::State st = engine.getState();
      game[F("st")] = g::stateName(st);
      if (st == g::State::Idle) return;
      game[F("id")] = uint8_t(engine.getGame());
      game[F("name")] = g::gameName(engine.getGame());
      game[F("hint")] = engine.hint();
      if (st == g::State::Result) {
        game[F("score")] = engine.getScore();
        game[F("win")] = engine.getWinner();
        if (engine.getGame() == g::Game::Wheel) game[F("wheel")] = g::wheelName(engine.getOutcome());
        if (engine.getGame() == g::Game::EightBall) game[F("answer")] = g::eightBallAnswer(engine.getOutcome());
        JsonArray pts = game.createNestedArray(F("pts"));
        pts.add(engine.getPoints(0));
        pts.add(engine.getPoints(1));
      }
      if (engine.targetBpm()) game[F("bpm")] = engine.targetBpm();
    }

    void addToJsonInfo(JsonObject& root) override {
      JsonObject user = root["u"];
      if (user.isNull()) user = root.createNestedObject("u");
      JsonArray arr = user.createNestedArray(FPSTR(_name));
      if (!enabled) { arr.add(F("uit")); return; }
      arr.add(engine.active() ? g::gameName(engine.getGame()) : "ARC1 of ARC2 = menu");
    }

    void addToConfig(JsonObject& root) override {
      JsonObject top = root.createNestedObject(FPSTR(_name));
      top[FPSTR(_enabled)] = enabled;
      top[F("arc1")] = buttonIndex[0];
      top[F("arc2")] = buttonIndex[1];
      top[F("background")] = background;
    }

    bool readFromConfig(JsonObject& root) override {
      JsonObject top = root[FPSTR(_name)];
      bool configComplete = !top.isNull();
      configComplete &= getJsonValue(top[FPSTR(_enabled)], enabled, true);
      configComplete &= getJsonValue(top[F("arc1")], buttonIndex[0], (uint8_t)1);
      configComplete &= getJsonValue(top[F("arc2")], buttonIndex[1], (uint8_t)2);
      configComplete &= getJsonValue(top[F("background")], background, (uint8_t)40);
      if (!enabled) {
        engine.abort();
        drlove::shared.gameActive = false;
      }
      return configComplete;
    }

    void appendConfigData(Print& uiScript) override {
      uiScript.print(F("addInfo('DrLove Games:arc1',1,'WLED-knopnummer van ARC1 (speler A, linker schouder)');"));
      uiScript.print(F("addInfo('DrLove Games:arc2',1,'WLED-knopnummer van ARC2 (speler B, rechter schouder)');"));
      uiScript.print(F("addInfo('DrLove Games:background',1,'helderheid van het effect achter een spel (0-255)');"));
    }

    uint16_t getId() override { return USERMOD_ID_UNSPECIFIED; }
};

const char DrLoveGames::_name[]    PROGMEM = "DrLove Games";
const char DrLoveGames::_enabled[] PROGMEM = "enabled";

static DrLoveGames drlove_games;
REGISTER_USERMOD(drlove_games);
