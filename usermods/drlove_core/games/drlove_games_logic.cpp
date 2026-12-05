#include "drlove_games_logic.h"

namespace drlove {
namespace games {

namespace {

// 3x5 digits, 5 rows of 3 bits each (bit 2 = left column).
const uint8_t FONT[10][5] = {
  {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 3, 1, 7}, {5, 5, 7, 1, 1},
  {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 2, 2, 2}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};

// 8x8 icons, bit 7 = left column.
const uint8_t ICON_HEART[8] = {0x66, 0xFF, 0xFF, 0xFF, 0x7E, 0x3C, 0x18, 0x00};
const uint8_t ICON_HEART_LINE[8] = {0x66, 0x99, 0x81, 0x81, 0x42, 0x24, 0x18, 0x00};
const uint8_t ICON_MUG[8] = {0x78, 0x7C, 0x7A, 0x7A, 0x7A, 0x7C, 0x78, 0x00};
const uint8_t ICON_ECG[8] = {0x00, 0x08, 0x08, 0x14, 0xD5, 0x22, 0x00, 0x00};
const uint8_t ICON_BOLT[8] = {0x0C, 0x18, 0x30, 0x7E, 0x0C, 0x18, 0x30, 0x00};
const uint8_t ICON_FAST[8] = {0x90, 0x48, 0x24, 0x12, 0x24, 0x48, 0x90, 0x00};
const uint8_t ICON_CROSS[8] = {0x00, 0x18, 0x18, 0x7E, 0x7E, 0x18, 0x18, 0x00};
const uint8_t ICON_WHEEL[8] = {0x3C, 0x42, 0xA5, 0x99, 0x99, 0xA5, 0x42, 0x3C};
const uint8_t ICON_X[8] = {0x81, 0x42, 0x24, 0x18, 0x18, 0x24, 0x42, 0x81};
const uint8_t ICON_SMILE[8] = {0x3C, 0x42, 0xA5, 0x81, 0xA5, 0x99, 0x42, 0x3C};
const uint8_t ICON_NOTE[8] = {0x1F, 0x11, 0x11, 0x11, 0x33, 0x77, 0x66, 0x00};
const uint8_t ICON_8BALL[8] = {0x3C, 0x5E, 0x95, 0x9D, 0x95, 0x9D, 0x42, 0x3C};

// Letters: width, then 5 rows with bit (width - 1) = left column.
struct Glyph {
  uint8_t w;
  uint8_t rows[5];
};
const Glyph LETTERS[26] = {
  {3, {2, 5, 7, 5, 5}}, {3, {6, 5, 6, 5, 6}}, {3, {3, 4, 4, 4, 3}}, {3, {6, 5, 5, 5, 6}},
  {3, {7, 4, 6, 4, 7}}, {3, {7, 4, 6, 4, 4}}, {3, {3, 4, 5, 5, 3}}, {3, {5, 5, 7, 5, 5}},
  {3, {7, 2, 2, 2, 7}}, {3, {1, 1, 1, 5, 2}}, {3, {5, 5, 6, 5, 5}}, {3, {4, 4, 4, 4, 7}},
  {5, {17, 27, 21, 17, 17}}, {4, {9, 13, 11, 9, 9}}, {3, {2, 5, 5, 5, 2}}, {3, {6, 5, 6, 4, 4}},
  {3, {2, 5, 5, 6, 3}}, {3, {6, 5, 6, 5, 5}}, {3, {3, 4, 2, 1, 6}}, {3, {7, 2, 2, 2, 2}},
  {3, {5, 5, 5, 5, 7}}, {3, {5, 5, 5, 5, 2}}, {5, {17, 17, 21, 27, 17}}, {3, {5, 5, 2, 5, 5}},
  {3, {5, 5, 2, 2, 2}}, {3, {7, 1, 2, 4, 7}},
};
const Glyph G_SPACE = {2, {0, 0, 0, 0, 0}};
const Glyph G_EXCL = {1, {1, 1, 1, 0, 1}};
const Glyph G_QUEST = {3, {6, 1, 2, 0, 2}};

constexpr uint32_t C_BEER = rgb(255, 140, 0);
constexpr uint32_t C_FOAM = rgb(255, 240, 200);

struct GameInfo {
  const char* name;
  const uint8_t* icon;
  uint32_t color;
};
const GameInfo GAMES[uint8_t(Game::Count)] = {
  {"Liefdesmeter", ICON_HEART, C_PINK},
  {"Biertje tappen", ICON_MUG, C_BEER},
  {"Hartslag-match", ICON_ECG, C_RED},
  {"Reactieduel", ICON_BOLT, rgb(255, 255, 0)},
  {"Tik-sprint", ICON_FAST, rgb(0, 200, 255)},
  {"Defibrillator", ICON_CROSS, C_GREEN},
  {"Rad van liefde", ICON_WHEEL, rgb(180, 0, 255)},
  {"Magic 8-ball", ICON_8BALL, rgb(60, 60, 255)},
};

// Classic 8-ball spread: 0 = yes, 1 = maybe, 2 = no.
struct Answer {
  const char* text;
  uint8_t kind;
};
const Answer ANSWERS[EIGHTBALL_N] = {
  {"KLEED U MAAR UIT", 0}, {"JA LEKKER DING", 0}, {"ZEKER EN VANNACHT NOG", 0},
  {"DOKTER ZEGT JA SCHATJE", 0}, {"JA MAAR ZET HEM OP", 0}, {"TONG EROP!", 0},
  {"OP RECEPT JA", 0}, {"DIE HARTSLAG LIEGT NIET", 0},
  {"NA HET ZESDE BIERTJE", 1}, {"LAAT ME EERST VOELEN", 1}, {"ALLEEN ALS IK MAG KIJKEN", 1},
  {"VRAAG HET MORGEN MET JE KATER", 1}, {"EERST ZOENEN DAN ZIEN WE", 1},
  {"DOE JE BROEK MAAR DICHT", 2}, {"ZELFS NIET MET TIEN BIER", 2}, {"ALLEEN IN JE DROMEN", 2},
  {"PROBEER DE ZUSTER", 2}, {"NEE DAT GAAT JEUKEN", 2}, {"DE DOKTER MOET KOTSEN", 2},
  {"NOOIT!", 2},
};
const uint32_t ANSWER_COLOR[3] = {rgb(0, 255, 60), rgb(255, 200, 0), rgb(255, 0, 0)};

struct WheelInfo {
  const char* name;
  const uint8_t* icon;
  uint32_t color;
};
const WheelInfo WHEEL[WHEEL_SECTORS] = {
  {"Kus", ICON_X, C_RED},
  {"Knuffel", ICON_HEART_LINE, rgb(255, 100, 0)},
  {"Shotje", ICON_MUG, rgb(255, 220, 0)},
  {"Dansje", ICON_NOTE, C_GREEN},
  {"Selfie", ICON_SMILE, rgb(0, 80, 255)},
  {"Hartje", ICON_HEART, C_PINK},
};

const uint32_t PLAYER[2] = {COLOR_A, COLOR_B};

constexpr uint32_t LOVE_HOLD_MS = 400;
constexpr uint32_t LOVE_MEASURE_MS = 3000;
constexpr uint32_t BEER_MIN_MS = 2200;          // time to a full glass, same for both players
constexpr uint32_t BEER_RANGE_MS = 1300;        // extra random part
constexpr uint32_t BEER_WAIT_MS = 2500;         // how long the other player may still start
constexpr uint32_t SHORT_FLASH_MS = 900;
constexpr uint32_t REACTION_MIN_MS = 2000;
constexpr uint32_t REACTION_MAX_MS = 3000;   // extra random part
constexpr uint32_t SPRINT_COUNTDOWN_MS = 3000;
constexpr uint32_t SPRINT_MS = 5000;
constexpr uint16_t SPRINT_FULL = 40;          // taps for a full bar
constexpr uint32_t DEFIB_PERIOD_MS = 2400;
constexpr uint8_t DEFIB_ZONE_LO = 170;
constexpr uint8_t DEFIB_ZONE_HI = 225;
constexpr uint8_t DEFIB_TRIES = 3;
constexpr uint32_t SHOCK_MS = 400;
constexpr uint32_t SPIN_MS = 4000;
constexpr uint32_t SHAKE_MS = 1800;
constexpr uint32_t SCROLL_MS = 90;            // per column of scrolling text
constexpr uint32_t RESULT_DEAD_MS = 800;      // ignore frantic presses right after a game

uint32_t scale(uint32_t c, uint8_t level) {
  const uint32_t r = ((c >> 16) & 0xFF) * level / 255;
  const uint32_t g = ((c >> 8) & 0xFF) * level / 255;
  const uint32_t b = (c & 0xFF) * level / 255;
  return (r << 16) | (g << 8) | b;
}

uint32_t hash(uint32_t x) {
  x ^= x >> 16;
  x *= 0x7feb352dUL;
  x ^= x >> 15;
  x *= 0x846ca68bUL;
  x ^= x >> 16;
  return x;
}

// 0..255..0 over period.
uint8_t triangle(uint32_t t, uint32_t period) {
  const uint32_t p = t % period;
  const uint32_t half = period / 2;
  return uint8_t(p < half ? p * 255 / half : (period - p) * 255 / half);
}

// Height (0 = bottom, 255 = top) and player side (0 = A, left shoulder) of each box rim LED,
// taken from the Defribilator_Proto scene.
const uint8_t RIM_HEIGHT[RIM_N] = {
  9, 29, 50, 71, 92, 113, 134, 155, 175, 196, 217, 238, 252, 255, 255, 255, 255,
  255, 255, 255, 255, 255, 255, 255, 251, 236, 215, 194, 173, 152, 132, 111, 90, 69,
  48, 27, 8, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
};
constexpr uint8_t RIM_SIDE_A_FIRST = 18;   // rim LEDs 18..42 are on player A's side
constexpr uint8_t RIM_SIDE_A_LAST = 42;

uint8_t rimSide(uint8_t i) { return i >= RIM_SIDE_A_FIRST && i <= RIM_SIDE_A_LAST ? 0 : 1; }

// Fills one player's half of the box rim like a glass; the top row only counts when (nearly) full.
void fillRim(Frame& f, uint8_t side, uint8_t level, uint32_t color, uint32_t top) {
  if (!level) return;
  for (uint8_t i = 0; i < RIM_N; i++) {
    if (rimSide(i) != side || uint16_t(level) + 6 < RIM_HEIGHT[i]) continue;
    f.rim[i] = uint16_t(RIM_HEIGHT[i]) + 30 > level ? top : color;
  }
}

// Percentage of a full glass; above 100 the beer overflows. The last 1 % counts as exactly full.
int16_t beerPercent(uint32_t elapsed, uint32_t full) {
  if (elapsed > full) return -1;
  if (elapsed * 100 >= full * 99) return 100;
  return int16_t(elapsed * 100 / full);
}

// Beer glass filled to level/255 in a 4-column half of the front (side 0 = left).
void drawGlass(Frame& f, uint8_t side, uint8_t level, bool joined) {
  const uint8_t x0 = side ? 4 : 0;
  const uint8_t rows = uint8_t((uint16_t(level) * 8 + 127) / 255);
  for (uint8_t y = 0; y < 8; y++) {
    for (uint8_t x = x0; x < x0 + 4; x++) {
      uint32_t c = 0;
      if (8 - y <= rows) c = 8 - y == rows ? C_FOAM : C_BEER;
      else if (x == x0 || x == x0 + 3 || y == 7) c = joined ? rgb(40, 40, 40) : rgb(12, 12, 12);
      f.front[x + y * FRONT_W] = c;
    }
  }
}

void fillRing(Frame& f, uint8_t level, uint32_t color) {
  const uint16_t n = uint16_t(level) * RING_N / 255;
  for (uint8_t i = 0; i < n; i++) f.ring[i] = color;
}

// Breathing bottom of a shoulder bar in the player's colour: "press your button".
void invite(Frame& f, uint32_t now, uint8_t side) {
  const uint32_t c = scale(PLAYER[side], uint8_t(40 + triangle(now, 1200) * 215 / 255));
  for (uint8_t i = 0; i < 6; i++) f.bar[side][i] = c;
}

void breatheIcon(Frame& f, uint32_t now, const uint8_t rows[8], uint32_t color) {
  drawIcon(f, rows, scale(color, uint8_t(80 + triangle(now, 1200) * 175 / 255)));
}

const Glyph* glyph(char c) {
  if (c >= 'A' && c <= 'Z') return &LETTERS[c - 'A'];
  if (c == '!') return &G_EXCL;
  if (c == '?') return &G_QUEST;
  return &G_SPACE;
}

uint16_t wheelPos(uint32_t start, uint32_t travel, uint32_t t) {
  if (t >= SPIN_MS) t = SPIN_MS;
  const float x = 1.0f - float(t) / float(SPIN_MS);
  return uint16_t((start + uint32_t(float(travel) * (1.0f - x * x * x))) % RING_N);
}

}  // namespace

const char* gameName(Game g) {
  return uint8_t(g) < uint8_t(Game::Count) ? GAMES[uint8_t(g)].name : "?";
}

const char* stateName(State s) {
  switch (s) {
    case State::Idle: return "idle";
    case State::Menu: return "menu";
    case State::Intro: return "intro";
    case State::Play: return "play";
    case State::Result: return "result";
  }
  return "?";
}

const char* wheelName(uint8_t outcome) {
  return outcome < WHEEL_SECTORS ? WHEEL[outcome].name : "?";
}

const char* eightBallAnswer(uint8_t outcome) {
  return outcome < EIGHTBALL_N ? ANSWERS[outcome].text : "?";
}

uint16_t textWidth(const char* text) {
  uint16_t w = 0;
  for (const char* c = text; *c; c++) w += glyph(*c)->w + 1;
  return w ? w - 1 : 0;
}

void drawText(Frame& f, const char* text, int16_t x, int8_t y, uint32_t color) {
  for (const char* c = text; *c && x < FRONT_W; c++) {
    const Glyph* g = glyph(*c);
    for (uint8_t col = 0; col < g->w; col++) {
      const int16_t px = x + col;
      if (px < 0 || px >= FRONT_W) continue;
      for (uint8_t row = 0; row < 5; row++) {
        const int8_t py = y + row;
        if (py >= 0 && py < FRONT_W && (g->rows[row] >> (g->w - 1 - col)) & 1) f.front[px + py * FRONT_W] = color;
      }
    }
    x += g->w + 1;
  }
}

void drawDigit(Frame& f, uint8_t digit, int8_t x, int8_t y, uint32_t color) {
  if (digit > 9) return;
  for (int8_t row = 0; row < 5; row++) {
    for (int8_t col = 0; col < 3; col++) {
      if (!(FONT[digit][row] & (4 >> col))) continue;
      const int8_t px = x + col, py = y + row;
      if (px >= 0 && px < FRONT_W && py >= 0 && py < FRONT_W) f.front[px + py * FRONT_W] = color;
    }
  }
}

void drawNumber(Frame& f, uint8_t value, uint32_t color, bool point) {
  if (value > 99) value = 99;
  // Digits at columns 0 and 4; with a decimal point at column 3 the second digit moves to 5.
  const int8_t right = point ? 5 : 4;
  drawDigit(f, value / 10, 0, 1, color);
  drawDigit(f, value % 10, right, 1, color);
  if (point) f.front[3 + 5 * FRONT_W] = color;
}

void drawIcon(Frame& f, const uint8_t rows[8], uint32_t color) {
  for (uint8_t y = 0; y < 8; y++)
    for (uint8_t x = 0; x < 8; x++)
      if (rows[y] & (0x80 >> x)) f.front[x + y * FRONT_W] = color;
}

void fillBar(Frame& f, uint8_t side, uint8_t level, uint32_t color) {
  if (side > 1) return;
  const uint16_t n = (uint16_t(level) * BAR_N + 127) / 255;
  for (uint8_t i = 0; i < n && i < BAR_N; i++) f.bar[side][i] = color;
}

void Engine::begin(uint32_t seed) {
  rng = seed ? seed : 0x2027u;
  state = State::Idle;
}

uint32_t Engine::random(uint32_t n) {
  rng ^= rng << 13;
  rng ^= rng >> 17;
  rng ^= rng << 5;
  return n ? rng % n : 0;
}

uint32_t Engine::resultMs() const {
  if (game != Game::EightBall) return RESULT_SHOW_MS;
  const uint32_t scroll = 2 * (textWidth(eightBallAnswer(outcome)) + FRONT_W) * SCROLL_MS;
  return scroll > RESULT_SHOW_MS ? scroll : RESULT_SHOW_MS;
}

const char* Engine::hint() const {
  switch (state) {
    case State::Idle: return "";
    case State::Menu: return "kort = bladeren, ARC1 lang = kiezen";
    case State::Intro: return "daar gaan we";
    case State::Result: return "zo weer opnieuw; ARC1 = meteen, ARC2 = menu";
    case State::Play: break;
  }
  switch (game) {
    case Game::Love: return phase ? "blijf vasthouden" : "houd je knop vast, samen mag ook";
    case Game::Beer: return "houd vast om te tappen, laat los als het glas vol is";
    case Game::HeartMatch:
      return phase == 0 ? "druk om te beginnen" : phase == 1 ? "kijk naar het ritme" : "tik mee op het ritme";
    case Game::Reaction: return phase == 0 ? "druk om te beginnen" : phase == 1 ? "wacht op groen" : "NU!";
    case Game::Sprint: return phase == 0 ? "druk om te beginnen" : phase == 1 ? "klaar..." : "druk zo vaak je kunt!";
    case Game::Defib: return "houd vast om te laden, laat los in het groen";
    case Game::Wheel: return phase ? "het rad draait" : "druk om te draaien";
    case Game::EightBall: return phase ? "de bal denkt na" : "stel je vraag en druk";
    default: return "";
  }
}

// WLED delivers web presses on its network task, so loop() can tick with a time read just before a
// press. Going back in time would make "now - mark" wrap around (an instant overflow or long press).
uint32_t Engine::monotonic(uint32_t now) {
  if (clockSet && int32_t(now - clock) < 0) return clock;
  clock = now;
  clockSet = true;
  return now;
}

void Engine::abort() {
  state = State::Idle;
}

void Engine::enter(State s, uint32_t now) {
  state = s;
  since = now;
  // A button still held from the previous screen must be released before it counts again.
  for (uint8_t b = 0; b < 2; b++) {
    if (down[b]) {
      stale[b] = true;
      longFired[b] = true;
    }
  }
  if (s == State::Play) startGame(now);
}

void Engine::setPhase(uint8_t p, uint32_t now) {
  phase = p;
  phaseAt = now;
}

void Engine::startGame(uint32_t now) {
  setPhase(0, now);
  target = 0;
  count[0] = count[1] = 0;
  mark[0] = mark[1] = 0;
  points[0] = points[1] = 0;
  players = 0;
  tries = 0;
  score = 0;
  winner = -1;
  outcome = 0;
  taps[0].clear();
  taps[1].clear();
  switch (game) {
    case Game::HeartMatch: target = 60000UL / (70 + random(71)); break;
    case Game::Beer: target = BEER_MIN_MS + random(BEER_RANGE_MS); break;
    default: break;
  }
}

void Engine::finish(int16_t value, int8_t win, uint32_t now) {
  score = value;
  winner = win;
  enter(State::Result, now);
}

void Engine::press(uint8_t btn, bool isDown, uint32_t now) {
  if (btn > 1 || isDown == down[btn]) return;
  now = monotonic(now);
  down[btn] = isDown;
  if (isDown) {
    downAt[btn] = now;
    longFired[btn] = false;
    stale[btn] = false;
    onDown(btn, now);
    return;
  }
  if (stale[btn]) {
    stale[btn] = false;
    return;
  }
  onUp(btn, now);
  if (!longFired[btn]) onShort(btn, now);
}

void Engine::tick(uint32_t now) {
  now = monotonic(now);
  for (uint8_t b = 0; b < 2; b++) {
    if (down[b] && !longFired[b] && now - downAt[b] >= LONG_MS) {
      longFired[b] = true;
      onLong(b, now);
    }
  }
  switch (state) {
    // No timeouts: a game repeats until ARC2 long, another preset or WLED off.
    case State::Intro:
      if (now - since >= INTRO_MS) enter(State::Play, now);
      break;
    case State::Play:
      playTick(now);
      break;
    case State::Result:
      if (now - since >= resultMs()) enter(State::Intro, now);
      break;
    default: break;
  }
}

void Engine::onShort(uint8_t btn, uint32_t now) {
  if (state == State::Menu) {
    const uint8_t n = uint8_t(Game::Count);
    game = Game((uint8_t(game) + (btn ? 1 : n - 1)) % n);
  } else if (state == State::Result && now - since >= RESULT_DEAD_MS) {
    enter(btn ? State::Menu : State::Intro, now);
  }
}

void Engine::onLong(uint8_t btn, uint32_t now) {
  switch (state) {
    case State::Menu:
      enter(btn == 0 ? State::Intro : State::Idle, now);
      break;
    case State::Result:
      if (btn == 1) enter(State::Idle, now);
      break;
    default: break;
  }
}

void Engine::onDown(uint8_t btn, uint32_t now) {
  if (state == State::Idle) {
    // Any arcade press opens the menu; enter() keeps this press from also browsing or picking.
    enter(State::Menu, now);
    return;
  }
  if (state != State::Play) return;
  const uint8_t bit = uint8_t(1u << btn);
  switch (game) {
    case Game::Beer:
      if (!count[btn]) {     // 0 = not started, 1 = pouring, 2 = done
        count[btn] = 1;
        mark[btn] = now;
        players |= bit;
      }
      break;
    case Game::HeartMatch:
      if (phase == 0) {
        setPhase(1, now);    // watch the beat first
      } else if (phase == 2) {
        taps[btn].tap(now);
        count[btn]++;
        mark[btn] = now;
        players |= bit;
      }
      break;
    case Game::Reaction:
      if (phase == 0) {
        target = REACTION_MIN_MS + random(REACTION_MAX_MS);
        setPhase(1, now);
      } else if (phase == 1) {
        finish(-1, int8_t(1 - btn), now);   // false start
      } else {
        finish(int16_t((now - phaseAt) / 10 > 99 ? 99 : (now - phaseAt) / 10), int8_t(btn), now);
      }
      break;
    case Game::Sprint:
      if (phase == 0) {
        setPhase(1, now);    // countdown
      } else if (phase == 2) {
        count[btn]++;
        players |= bit;
      }
      break;
    case Game::Defib:
      if (phase == 0 && !count[0]) {
        count[0] = 1;          // charging
        mark[0] = now;
        outcome = btn;
      }
      break;
    case Game::Wheel:
      if (phase == 0) {
        mark[0] = (now / 60) % RING_N;
        target = RING_N * 3 + random(RING_N);
        setPhase(1, now);
      }
      break;
    case Game::EightBall:
      if (phase == 0) {
        outcome = uint8_t(random(EIGHTBALL_N));
        setPhase(1, now);
      }
      break;
    default: break;
  }
}

void Engine::onUp(uint8_t btn, uint32_t now) {
  if (state != State::Play) return;
  if (game == Game::Beer && count[btn] == 1) {
    points[btn] = beerPercent(now - mark[btn], target);
    count[btn] = 2;
    setPhase(1, now);
  }
  if (game == Game::Defib && phase == 0 && count[0] && btn == outcome) {
    const uint8_t level = triangle(now - mark[0], DEFIB_PERIOD_MS);
    count[0] = 0;
    if (level >= DEFIB_ZONE_LO && level <= DEFIB_ZONE_HI) {
      setPhase(2, now);
    } else if (++tries >= DEFIB_TRIES) {
      finish(0, -1, now);
    } else {
      setPhase(1, now);
    }
  }
}

void Engine::playTick(uint32_t now) {
  const uint32_t t = now - phaseAt;
  const uint8_t heldMask = uint8_t((held(0) ? 1 : 0) | (held(1) ? 2 : 0));
  switch (game) {
    case Game::Love:
      if (phase == 0) {
        bool ready = heldMask != 0;
        for (uint8_t b = 0; b < 2; b++)
          if (held(b) && now - downAt[b] < LOVE_HOLD_MS) ready = false;
        if (ready) {
          players = heldMask;
          setPhase(1, now);
        }
      } else {
        players |= heldMask;
        if (!heldMask) {
          setPhase(0, now);
        } else if (t >= LOVE_MEASURE_MS) {
          int16_t s = int16_t(30 + random(70));
          if (players == 3) s = int16_t(s + random(10));
          if (random(12) == 0) s = 100;
          finish(s > 100 ? 100 : s, -1, now);
        }
      }
      break;

    case Game::Beer: {
      for (uint8_t b = 0; b < 2; b++) {
        if (count[b] == 1 && now - mark[b] > target) {   // overflow
          points[b] = -1;
          count[b] = 2;
          setPhase(1, now);
        }
      }
      if (!players || count[0] == 1 || count[1] == 1) break;
      if (players != 3 && now - phaseAt < BEER_WAIT_MS) break;
      int8_t win = -1;
      if (players == 3 && points[0] != points[1]) win = points[0] > points[1] ? 0 : 1;
      finish(points[0] > points[1] ? points[0] : points[1], win, now);
      break;
    }

    case Game::HeartMatch:
      if (phase == 1) {
        if (t >= 4 * target) setPhase(2, now);
      } else if (phase == 2 && t >= 8 * target + 1500) {
        if (!players) {
          setPhase(0, now);   // nobody tapped along: wait for a new start
          break;
        }
        const uint16_t want = uint16_t((60000UL + target / 2) / target);
        for (uint8_t b = 0; b < 2; b++) {
          if (!taps[b].active()) continue;
          const int16_t diff = int16_t(taps[b].bpm()) - int16_t(want);
          const int16_t s = int16_t(100 - 4 * (diff < 0 ? -diff : diff));
          points[b] = s < 0 ? 0 : s;
        }
        int8_t win = -1;
        if (players == 3 && points[0] != points[1]) win = points[0] > points[1] ? 0 : 1;
        finish(points[0] > points[1] ? points[0] : points[1], win, now);
      }
      break;

    case Game::Reaction:
      if (phase == 1 && t >= target) setPhase(2, now);
      else if (phase == 2 && t >= 3000) setPhase(0, now);   // nobody pressed: wait for a new start
      break;

    case Game::Sprint:
      if (phase == 1 && t >= SPRINT_COUNTDOWN_MS) {
        setPhase(2, now);
      } else if (phase == 2 && t >= SPRINT_MS) {
        if (!players) {
          setPhase(0, now);
          break;
        }
        points[0] = int16_t(count[0]);
        points[1] = int16_t(count[1]);
        int8_t win = -1;
        if (players == 3 && count[0] != count[1]) win = count[0] > count[1] ? 0 : 1;
        finish(int16_t(count[0] > count[1] ? count[0] : count[1]), win, now);
      }
      break;

    case Game::Defib:
      if (phase == 1 && t >= SHORT_FLASH_MS) {
        setPhase(0, now);
      } else if (phase == 2 && t >= SHOCK_MS) {
        finish(1, -1, now);   // back to life
      }
      break;

    case Game::Wheel:
      if (phase == 1 && t >= SPIN_MS) {
        outcome = uint8_t(wheelPos(mark[0], target, t) / (RING_N / WHEEL_SECTORS));
        finish(outcome, -1, now);
      }
      break;

    case Game::EightBall:
      if (phase == 1 && t >= SHAKE_MS) finish(outcome, -1, now);
      break;

    default: break;
  }
}

void Engine::render(uint32_t now, Frame& f) const {
  if (clockSet && int32_t(now - clock) < 0) now = clock;
  for (uint8_t i = 0; i < FRONT_N; i++) f.front[i] = 0;
  for (uint8_t s = 0; s < 2; s++)
    for (uint8_t i = 0; i < BAR_N; i++) f.bar[s][i] = 0;
  for (uint8_t i = 0; i < RING_N; i++) f.ring[i] = 0;
  for (uint8_t i = 0; i < TOP_N; i++) f.top[i] = 0;
  for (uint8_t i = 0; i < RIM_N; i++) f.rim[i] = 0;
  f.flash = false;
  f.frontOn = state != State::Idle;
  switch (state) {
    case State::Idle: break;
    case State::Menu: renderMenu(now, f); break;
    case State::Intro: {
      const GameInfo& g = GAMES[uint8_t(game)];
      drawIcon(f, g.icon, ((now - since) / 100) % 2 ? C_WHITE : g.color);
      break;
    }
    case State::Play: renderPlay(now, f); break;
    case State::Result: renderResult(now, f); break;
  }
}

void Engine::renderMenu(uint32_t now, Frame& f) const {
  const GameInfo& g = GAMES[uint8_t(game)];
  drawIcon(f, g.icon, scale(g.color, uint8_t(160 + triangle(now, 1600) * 95 / 255)));
  constexpr uint8_t n = uint8_t(Game::Count);
  for (uint8_t i = 0; i < n; i++)
    f.top[(i * (TOP_N - 1) * 2 + n - 1) / (2 * (n - 1))] = i == uint8_t(game) ? g.color : rgb(25, 25, 25);
}

void Engine::renderPlay(uint32_t now, Frame& f) const {
  const uint32_t t = now - phaseAt;
  switch (game) {
    case Game::Love:
      if (phase == 0) {
        drawIcon(f, ICON_HEART_LINE, scale(C_PINK, uint8_t(80 + triangle(now, 1000) * 175 / 255)));
        for (uint8_t b = 0; b < 2; b++) {
          if (held(b)) fillBar(f, b, 60, PLAYER[b]);
          else invite(f, now, b);
        }
      } else {
        const uint8_t progress = uint8_t(t >= LOVE_MEASURE_MS ? 255 : t * 255 / LOVE_MEASURE_MS);
        drawIcon(f, ICON_HEART_LINE, C_PINK);
        const uint8_t rows = uint8_t(progress * 8 / 255);
        for (uint8_t y = 8 - rows; y < 8; y++)
          for (uint8_t x = 0; x < 8; x++)
            if (ICON_HEART[y] & (0x80 >> x)) f.front[x + y * FRONT_W] = C_PINK;
        for (uint8_t b = 0; b < 2; b++) {
          if (!(players & (1 << b))) continue;
          const uint8_t wobble = uint8_t(hash(now / 90 + b * 7919) % 256);
          fillBar(f, b, uint8_t((wobble * (64 + progress / 2)) / 255 + progress / 3), C_PINK);
        }
      }
      break;

    case Game::Beer:
      for (uint8_t b = 0; b < 2; b++) {
        const bool joined = players & (1 << b);
        uint8_t level = 0;
        if (count[b] == 1) {
          const uint32_t e = now - mark[b];
          level = uint8_t(e >= target ? 255 : e * 255 / target);
        } else if (count[b] == 2 && points[b] >= 0) {
          level = uint8_t(points[b] * 255 / 100);
        }
        if (count[b] == 2 && points[b] < 0) {
          const bool on = (t / 150) % 2 == 0;
          drawGlass(f, b, 255, true);
          for (uint8_t i = 0; i < BAR_N; i++) f.bar[b][i] = on ? C_FOAM : C_RED;
          fillRim(f, b, 255, on ? C_RED : C_FOAM, on ? C_RED : C_FOAM);
          continue;
        }
        drawGlass(f, b, level, joined || count[b] == 0);
        f.bar[b][BAR_N - 1] = rgb(40, 40, 40);   // rim of the glass
        fillBar(f, b, level, C_BEER);
        fillRim(f, b, level, C_BEER, C_FOAM);
        const uint16_t n = (uint16_t(level) * BAR_N + 127) / 255;
        if (n) f.bar[b][n - 1] = C_FOAM;
        if (count[b] == 0) invite(f, now, b);
      }
      break;

    case Game::HeartMatch:
      if (phase == 0) {
        breatheIcon(f, now, ICON_HEART, C_RED);
        invite(f, now, 0);
        invite(f, now, 1);
      } else if (phase == 1) {
        const bool beat = t % target < target * 3 / 10;
        drawIcon(f, ICON_HEART, beat ? C_RED : rgb(30, 0, 0));
        const uint8_t beats = uint8_t(t / target);
        for (uint8_t i = 0; i <= beats && i < 4; i++) f.top[1 + i * 3] = C_RED;
      } else {
        drawIcon(f, ICON_HEART_LINE, rgb(60, 0, 0));
        for (uint8_t b = 0; b < 2; b++) {
          if (mark[b] && now - mark[b] < 150) {
            for (uint8_t y = 0; y < 8; y++)
              for (uint8_t x = b * 4; x < b * 4 + 4; x++)
                if (ICON_HEART[y] & (0x80 >> x)) f.front[x + y * FRONT_W] = PLAYER[b];
          }
          fillBar(f, b, uint8_t(count[b] > 8 ? 255 : count[b] * 255 / 8), PLAYER[b]);
        }
        const uint32_t total = 8 * target + 1500;
        fillRing(f, uint8_t(t >= total ? 0 : 255 - t * 255 / total), rgb(40, 0, 0));
      }
      break;

    case Game::Reaction:
      if (phase == 0) {
        breatheIcon(f, now, ICON_BOLT, GAMES[uint8_t(Game::Reaction)].color);
        invite(f, now, 0);
        invite(f, now, 1);
      } else if (phase == 1) {
        const uint32_t c = scale(C_RED, uint8_t(100 + triangle(now, 600) * 155 / 255));
        f.front[27] = f.front[28] = f.front[35] = f.front[36] = c;
      } else {
        for (uint8_t i = 0; i < FRONT_N; i++) f.front[i] = C_GREEN;
        fillRing(f, 255, C_GREEN);
      }
      break;

    case Game::Sprint:
      if (phase == 0) {
        breatheIcon(f, now, ICON_FAST, GAMES[uint8_t(Game::Sprint)].color);
        invite(f, now, 0);
        invite(f, now, 1);
      } else if (phase == 1) {
        const uint8_t left = uint8_t(3 - t / 1000);
        drawDigit(f, left, 2, 1, C_WHITE);
      } else {
        const uint16_t best = count[0] > count[1] ? count[0] : count[1];
        const uint32_t c = count[0] == count[1] ? C_WHITE : PLAYER[count[0] > count[1] ? 0 : 1];
        drawNumber(f, uint8_t(best > 99 ? 99 : best), c);
        for (uint8_t b = 0; b < 2; b++)
          fillBar(f, b, uint8_t(count[b] >= SPRINT_FULL ? 255 : count[b] * 255 / SPRINT_FULL), PLAYER[b]);
        fillRing(f, uint8_t(t >= SPRINT_MS ? 0 : 255 - t * 255 / SPRINT_MS), rgb(60, 60, 60));
      }
      break;

    case Game::Defib:
      if (phase == 0) {
        for (uint8_t x = 0; x < 8; x++) f.front[x + 4 * FRONT_W] = C_RED;
        const uint8_t lo = uint8_t(DEFIB_ZONE_LO * BAR_N / 256), hi = uint8_t(DEFIB_ZONE_HI * BAR_N / 256);
        const uint8_t level = count[0] ? triangle(now - mark[0], DEFIB_PERIOD_MS) : 0;
        for (uint8_t b = 0; b < 2; b++) {
          fillBar(f, b, level, rgb(255, 255, 120));
          for (uint8_t i = lo; i <= hi; i++) f.bar[b][i] = f.bar[b][i] ? C_GREEN : rgb(0, 50, 0);
        }
        if (!count[0]) {
          invite(f, now, 0);
          invite(f, now, 1);
        }
        for (uint8_t i = 0; i < DEFIB_TRIES - tries; i++) f.top[5 + i] = C_RED;
      } else if (phase == 1) {
        drawIcon(f, ICON_X, C_RED);
      } else {
        f.flash = true;
      }
      break;

    case Game::Wheel: {
      for (uint8_t i = 0; i < RING_N; i++)
        f.ring[i] = scale(WHEEL[i / (RING_N / WHEEL_SECTORS)].color, 50);
      const uint16_t pos = phase == 0 ? uint16_t((now / 60) % RING_N) : wheelPos(mark[0], target, t);
      for (uint8_t k = 0; k < 4; k++)
        f.ring[(pos + RING_N - k) % RING_N] = scale(C_WHITE, uint8_t(255 - k * 60));
      drawIcon(f, ICON_WHEEL, phase == 0 ? scale(GAMES[uint8_t(Game::Wheel)].color, uint8_t(80 + triangle(now, 1000) * 175 / 255))
                                          : WHEEL[pos / (RING_N / WHEEL_SECTORS)].color);
      if (phase == 0) {
        invite(f, now, 0);
        invite(f, now, 1);
      }
      break;
    }

    case Game::EightBall:
      if (phase == 0) {
        breatheIcon(f, now, ICON_8BALL, GAMES[uint8_t(Game::EightBall)].color);
        invite(f, now, 0);
        invite(f, now, 1);
      } else {
        // The ball is shaken: swirling sparkles, ring spinning faster and faster.
        for (uint8_t i = 0; i < FRONT_N; i++) {
          const uint32_t h = hash(now / 70 + i * 131);
          if (h % 4 == 0) f.front[i] = scale(h & 0x100 ? rgb(60, 60, 255) : rgb(180, 0, 255), uint8_t(h >> 24));
        }
        const uint32_t spin = t * t / 2000;
        for (uint8_t k = 0; k < 6; k++)
          f.ring[(spin / 8 + k * (RING_N / 6)) % RING_N] = rgb(60, 60, 255);
      }
      break;

    default: break;
  }
}

void Engine::renderResult(uint32_t now, Frame& f) const {
  const bool blink = ((now - since) / 300) % 2 == 0;
  const uint32_t winColor = winner >= 0 ? PLAYER[winner] : C_PINK;
  switch (game) {
    case Game::Love:
      if (score >= 100) {
        drawIcon(f, ICON_HEART, blink ? C_PINK : C_RED);
      } else {
        drawNumber(f, uint8_t(score), C_PINK);
      }
      for (uint8_t b = 0; b < 2; b++)
        if (players & (1 << b)) fillBar(f, b, uint8_t(score * 255 / 100), C_PINK);
      fillRing(f, uint8_t(score * 255 / 100), C_PINK);
      break;

    case Game::Beer:
      if (score < 0) drawIcon(f, ICON_X, C_RED);
      else if (score >= 100) drawIcon(f, ICON_MUG, blink ? C_BEER : C_FOAM);
      else drawNumber(f, uint8_t(score), winner >= 0 ? winColor : C_BEER);
      for (uint8_t b = 0; b < 2; b++) {
        if (!(players & (1 << b))) continue;
        if (points[b] < 0) {
          if (blink) for (uint8_t i = 0; i < BAR_N; i++) f.bar[b][i] = C_RED;
          if (blink) fillRim(f, b, 255, C_RED, C_RED);
          continue;
        }
        const uint32_t c = winner < 0 || winner == b ? C_BEER : scale(C_BEER, 60);
        fillRim(f, b, uint8_t(points[b] * 255 / 100), c, winner == b && blink ? PLAYER[b] : C_FOAM);
        if (winner != b || blink) fillBar(f, b, uint8_t(points[b] * 255 / 100), c);
        else fillBar(f, b, uint8_t(points[b] * 255 / 100), PLAYER[b]);
      }
      break;

    case Game::HeartMatch:
    case Game::Sprint:
      if (game == Game::HeartMatch && score >= 100) drawIcon(f, ICON_HEART, blink ? winColor : C_RED);
      else drawNumber(f, uint8_t(score), winColor);
      for (uint8_t b = 0; b < 2; b++) {
        const int16_t p = points[b];
        const uint8_t level = game == Game::Sprint ? uint8_t(p >= SPRINT_FULL ? 255 : p * 255 / SPRINT_FULL)
                                                   : uint8_t(p * 255 / 100);
        if (winner < 0 || winner == b || blink) fillBar(f, b, level, PLAYER[b]);
        else fillBar(f, b, level, scale(PLAYER[b], 60));
      }
      break;

    case Game::Reaction:
      if (score < 0) drawIcon(f, ICON_X, C_RED);
      else drawNumber(f, uint8_t(score), winColor);
      if (winner >= 0) fillBar(f, uint8_t(winner), blink ? 255 : 160, winColor);
      break;

    case Game::Defib:
      if (score > 0) {
        const bool beat = (now - since) % 800 < 250;
        drawIcon(f, ICON_HEART, beat ? C_RED : rgb(80, 0, 0));
        fillRing(f, 255, beat ? C_GREEN : rgb(0, 40, 0));
      } else {
        for (uint8_t x = 0; x < 8; x++) f.front[x + 4 * FRONT_W] = C_RED;
      }
      break;

    case Game::Wheel: {
      const WheelInfo& w = WHEEL[outcome % WHEEL_SECTORS];
      drawIcon(f, w.icon, w.color);
      const uint8_t per = RING_N / WHEEL_SECTORS;
      if (blink)
        for (uint8_t i = 0; i < per; i++) f.ring[outcome * per + i] = w.color;
      break;
    }

    case Game::EightBall: {
      const Answer& a = ANSWERS[outcome % EIGHTBALL_N];
      const uint16_t span = textWidth(a.text) + FRONT_W;
      const uint16_t col = uint16_t(((now - since) / SCROLL_MS) % span);
      drawText(f, a.text, int16_t(FRONT_W - col), 1, ANSWER_COLOR[a.kind]);
      fillRing(f, 255, scale(ANSWER_COLOR[a.kind], 50));
      break;
    }

    default: break;
  }
}

}  // namespace games
}  // namespace drlove
