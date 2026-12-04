// Dr Love arcade games, free of Arduino/WLED so they run in native unit tests.
// Two buttons: A = ARC1 (left arcade), B = ARC2 (right arcade).
#pragma once

#include <stdint.h>

#include "../tempo/drlove_tempo.h"

namespace drlove {
namespace games {

constexpr uint8_t FRONT_W = 8;
constexpr uint8_t FRONT_N = 64;    // 8x8, index x + y * 8, y = 0 at the top
constexpr uint8_t BAR_N = 25;      // shoulder strips, index 0 at the bottom
constexpr uint8_t RING_N = 72;     // head ring
constexpr uint8_t TOP_N = 13;      // top edge of the AED box rim
constexpr uint8_t RIM_N = 49;      // whole box rim, from bottom right up, over the top, down and back

constexpr uint32_t LONG_MS = 700;
constexpr uint32_t INTRO_MS = 1200;
constexpr uint32_t RESULT_SHOW_MS = 5000;   // then the same game starts again by itself

enum class Game : uint8_t { Love, Beer, HeartMatch, Reaction, Sprint, Defib, Wheel, EightBall, Count };
enum class State : uint8_t { Idle, Menu, Intro, Play, Result };

constexpr uint32_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return (uint32_t(r) << 16) | (uint32_t(g) << 8) | b;
}
constexpr uint32_t COLOR_A = rgb(0, 160, 255);   // player A: cyan-blue
constexpr uint32_t COLOR_B = rgb(255, 170, 0);   // player B: amber
constexpr uint32_t C_PINK = rgb(255, 20, 90);
constexpr uint32_t C_RED = rgb(255, 0, 0);
constexpr uint32_t C_GREEN = rgb(0, 255, 0);
constexpr uint32_t C_WHITE = rgb(255, 255, 255);

// One frame. A zero in bar/ring/top means "not drawn"; front is always drawn when frontOn.
struct Frame {
  uint32_t front[FRONT_N];
  uint32_t bar[2][BAR_N];
  uint32_t ring[RING_N];
  uint32_t top[TOP_N];
  uint32_t rim[RIM_N];   // drawn before top
  bool frontOn;
  bool flash;   // whole costume white (defibrillator shock)
};

const char* gameName(Game g);
const char* stateName(State s);
const char* wheelName(uint8_t outcome);
constexpr uint8_t WHEEL_SECTORS = 6;
const char* eightBallAnswer(uint8_t outcome);
constexpr uint8_t EIGHTBALL_N = 20;

class Engine {
 public:
  void begin(uint32_t seed);
  // Debounced raw edges. btn 0 = A, 1 = B.
  void press(uint8_t btn, bool down, uint32_t now);
  void tick(uint32_t now);
  void abort();
  void render(uint32_t now, Frame& f) const;

  bool active() const { return state != State::Idle; }
  State getState() const { return state; }
  Game getGame() const { return game; }
  uint8_t getPhase() const { return phase; }
  int16_t getScore() const { return score; }
  int8_t getWinner() const { return winner; }  // -1 none/solo, 0 = A, 1 = B
  bool isDown(uint8_t btn) const { return btn < 2 && down[btn]; }
  // Short Dutch instruction for the current screen, for the web UI.
  const char* hint() const;
  int16_t getPoints(uint8_t btn) const { return btn < 2 ? points[btn] : 0; }
  uint8_t getOutcome() const { return outcome; }
  uint16_t targetBpm() const {
    return game == Game::HeartMatch && target ? uint16_t((60000UL + target / 2) / target) : 0;
  }

 private:
  void onShort(uint8_t btn, uint32_t now);
  void onLong(uint8_t btn, uint32_t now);
  void onDown(uint8_t btn, uint32_t now);
  void onUp(uint8_t btn, uint32_t now);
  void enter(State s, uint32_t now);
  void startGame(uint32_t now);
  void setPhase(uint8_t p, uint32_t now);
  bool held(uint8_t btn) const { return down[btn] && !stale[btn]; }
  void finish(int16_t value, int8_t win, uint32_t now);
  void playTick(uint32_t now);
  uint32_t random(uint32_t n);
  uint32_t monotonic(uint32_t now);
  uint32_t resultMs() const;

  void renderMenu(uint32_t now, Frame& f) const;
  void renderPlay(uint32_t now, Frame& f) const;
  void renderResult(uint32_t now, Frame& f) const;

  State state = State::Idle;
  Game game = Game::Love;
  uint32_t rng = 1;
  uint32_t since = 0;       // time the state began
  uint32_t clock = 0;       // latest time seen; press/tick/render never go back before it
  bool clockSet = false;
  bool down[2] = {false, false};
  uint32_t downAt[2] = {0, 0};
  bool longFired[2] = {false, false};
  bool stale[2] = {false, false};   // still held from the previous screen

  // game state, shared between the games
  uint8_t phase = 0;
  uint32_t phaseAt = 0;
  uint32_t target = 0;      // random delay, target period, spin length...
  uint16_t count[2] = {0, 0};
  uint32_t mark[2] = {0, 0};
  uint8_t players = 0;      // bitmask of players who joined
  uint8_t tries = 0;
  int16_t points[2] = {0, 0};
  int16_t score = 0;
  int8_t winner = -1;
  uint8_t outcome = 0;
  TapTempo taps[2];
};

// 3x5 digit font, drawn on the 8x8 front.
void drawDigit(Frame& f, uint8_t digit, int8_t x, int8_t y, uint32_t color);
// Two digits (00-99) on the 8x8, optionally with a decimal point between them.
void drawNumber(Frame& f, uint8_t value, uint32_t color, bool point = false);
void drawIcon(Frame& f, const uint8_t rows[8], uint32_t color);
// Uppercase text in a 3x5 font (M, N and W are wider), starting at column x; columns outside are clipped.
void drawText(Frame& f, const char* text, int16_t x, int8_t y, uint32_t color);
uint16_t textWidth(const char* text);
// Fills a shoulder bar to level/255.
void fillBar(Frame& f, uint8_t side, uint8_t level, uint32_t color);

}  // namespace games
}  // namespace drlove
