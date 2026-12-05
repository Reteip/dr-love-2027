#include <unity.h>

#include "drlove_games_logic.h"

using namespace drlove::games;

namespace {

Engine e;
Frame frame;
uint32_t now = 0;

void step(uint32_t ms) {
  const uint32_t end = now + ms;
  while (now < end) {
    now += 10;
    e.tick(now);
  }
}

void hold(uint8_t btn, uint32_t ms) {
  e.press(btn, true, now);
  step(ms);
  e.press(btn, false, now);
}

void tap(uint8_t btn) { hold(btn, 60); }

void openGame(Game g) {
  hold(0, LONG_MS + 50);   // menu
  while (e.getGame() != g) tap(1);
  hold(0, LONG_MS + 50);   // select
  step(INTRO_MS + 20);
}

}  // namespace

void setUp() {
  e = Engine();
  e.begin(42);
  now = 1000;
}
void tearDown() {}

void test_menu_open_browse_and_exit() {
  tap(0);
  TEST_ASSERT_EQUAL(State::Menu, e.getState());   // any press opens the menu right away
  TEST_ASSERT_EQUAL(Game::Love, e.getGame());     // ...without also browsing
  tap(1);
  TEST_ASSERT_EQUAL(Game::Beer, e.getGame());
  tap(0);
  tap(0);
  TEST_ASSERT_EQUAL(Game::EightBall, e.getGame());   // wraps around
  hold(1, LONG_MS + 50);
  TEST_ASSERT_FALSE(e.active());
  hold(1, LONG_MS + 50);   // ARC2 opens it too, and holding does not close it again
  TEST_ASSERT_EQUAL(State::Menu, e.getState());
  hold(1, LONG_MS + 50);   // close
  hold(0, LONG_MS + 50);   // holding ARC1 to open must not pick a game
  TEST_ASSERT_EQUAL(State::Menu, e.getState());
}

void test_games_do_not_time_out() {
  hold(0, LONG_MS + 50);
  step(120000);
  TEST_ASSERT_EQUAL(State::Menu, e.getState());
  hold(1, LONG_MS + 50);   // close the menu
  openGame(Game::Beer);
  step(120000);
  TEST_ASSERT_EQUAL(State::Play, e.getState());
}

// Time until the glass is full, found by pouring once and overflowing.
uint32_t beerFullMs() {
  Engine probe = e;
  uint32_t t = now;
  probe.press(0, true, t);
  while (probe.getState() == State::Play && probe.getPoints(0) == 0) probe.tick(t += 1);
  return t - now - 1;
}

void test_beer_stop_when_full_scores_100() {
  openGame(Game::Beer);
  const uint32_t full = beerFullMs();
  TEST_ASSERT_TRUE(full >= 2200 && full < 3500);
  e.press(0, true, now);
  now += full;
  e.tick(now);
  e.press(0, false, now);
  step(3000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(100, e.getScore());
  TEST_ASSERT_EQUAL(-1, e.getWinner());
}

void test_beer_overflow_and_closest_wins() {
  openGame(Game::Beer);
  const uint32_t full = beerFullMs();
  e.press(0, true, now);
  e.press(1, true, now);
  now += full / 2;
  e.tick(now);
  e.press(1, false, now);   // B stops at half
  step(full);               // A keeps pouring and overflows
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(-1, e.getPoints(0));
  TEST_ASSERT_EQUAL(50, e.getPoints(1));
  TEST_ASSERT_EQUAL(1, e.getWinner());
  TEST_ASSERT_EQUAL(50, e.getScore());
}

void test_beer_second_player_may_follow() {
  openGame(Game::Beer);
  const uint32_t full = beerFullMs();
  hold(0, full * 8 / 10);
  step(1000);
  TEST_ASSERT_EQUAL(State::Play, e.getState());   // B may still start
  hold(1, full * 9 / 10);
  step(20);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(1, e.getWinner());
}

// WLED handles web presses on another task, so a tick can carry a time from just before the press.
void test_tick_older_than_press_is_ignored() {
  openGame(Game::Beer);
  e.press(0, true, now);
  e.press(1, true, now);
  e.tick(now - 5);
  TEST_ASSERT_EQUAL(State::Play, e.getState());
  TEST_ASSERT_EQUAL(0, e.getPoints(0));
  TEST_ASSERT_EQUAL(0, e.getPoints(1));
  step(500);
  e.press(0, false, now);
  e.press(1, false, now);
  step(3000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_TRUE(e.getPoints(0) > 0 && e.getPoints(1) > 0);

  hold(1, LONG_MS + 50);   // back to idle
  hold(0, LONG_MS + 50);   // menu
  e.press(1, true, now);
  e.tick(now - 5);         // must not fire a long press (which would close the menu)
  TEST_ASSERT_EQUAL(State::Menu, e.getState());
}

void test_select_long_press_does_not_leak_into_game() {
  hold(0, LONG_MS + 50);
  e.press(0, true, now);
  step(LONG_MS + INTRO_MS + 500);        // still holding the select press into the game
  TEST_ASSERT_EQUAL(State::Play, e.getState());
  e.press(0, false, now);
  step(5000);
  TEST_ASSERT_EQUAL(State::Play, e.getState());   // love meter never started measuring
}

void test_love_meter_two_players() {
  openGame(Game::Love);
  e.press(0, true, now);
  e.press(1, true, now);
  step(500 + 3100);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_TRUE(e.getScore() >= 30 && e.getScore() <= 100);
  e.press(0, false, now);
  e.press(1, false, now);
  TEST_ASSERT_EQUAL(State::Result, e.getState());   // releasing does not skip the result
}

void test_love_meter_release_restarts() {
  openGame(Game::Love);
  hold(0, 1500);
  step(4000);
  TEST_ASSERT_EQUAL(State::Play, e.getState());
}

void test_reaction_false_start_loses() {
  openGame(Game::Reaction);
  tap(0);   // start
  tap(0);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(-1, e.getScore());
  TEST_ASSERT_EQUAL(1, e.getWinner());
}

void test_reaction_first_press_wins() {
  openGame(Game::Reaction);
  tap(0);
  while (e.getPhase() == 1) step(10);   // waiting for green
  step(230);
  tap(1);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(1, e.getWinner());
  TEST_ASSERT_TRUE(e.getScore() <= 99);
}

void test_sprint_counts_and_picks_winner() {
  openGame(Game::Sprint);
  step(10000);
  TEST_ASSERT_EQUAL(0, e.getPhase());   // waits for a start press
  tap(1);
  tap(0);   // during the countdown: ignored
  step(3000);
  for (int i = 0; i < 12; i++) tap(0);
  for (int i = 0; i < 7; i++) tap(1);
  step(5000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(12, e.getPoints(0));
  TEST_ASSERT_EQUAL(7, e.getPoints(1));
  TEST_ASSERT_EQUAL(0, e.getWinner());
}

void test_result_buttons_replay_and_menu() {
  openGame(Game::Reaction);
  tap(0);
  tap(0);
  step(1000);
  tap(0);
  TEST_ASSERT_EQUAL(State::Intro, e.getState());
  step(INTRO_MS + 20);
  tap(1);
  tap(1);    // false start
  step(1000);
  tap(1);
  TEST_ASSERT_EQUAL(State::Menu, e.getState());
}

void test_defib_success_stays_in_the_game() {
  openGame(Game::Defib);
  // the charge rises to 255 at half the 2400 ms period; release at ~200/255
  hold(0, 940);
  e.render(now, frame);
  TEST_ASSERT_TRUE(frame.flash);
  step(500);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(1, e.getScore());
  step(RESULT_SHOW_MS + INTRO_MS + 100);
  TEST_ASSERT_EQUAL(State::Play, e.getState());   // next patient
}

void test_result_repeats_the_game() {
  openGame(Game::Beer);
  hold(0, 500);
  step(3000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  step(RESULT_SHOW_MS);
  TEST_ASSERT_EQUAL(State::Intro, e.getState());
  TEST_ASSERT_EQUAL(Game::Beer, e.getGame());
  step(INTRO_MS + 20);
  TEST_ASSERT_EQUAL(State::Play, e.getState());
  TEST_ASSERT_EQUAL(0, e.getPoints(0));
}

void test_reaction_without_players_waits_again() {
  openGame(Game::Reaction);
  tap(1);
  step(5000 + 3100);
  TEST_ASSERT_EQUAL(State::Play, e.getState());
  TEST_ASSERT_EQUAL(0, e.getPhase());
}

void test_eight_ball_answers_and_repeats() {
  openGame(Game::EightBall);
  TEST_ASSERT_EQUAL(0, e.getPhase());
  tap(1);
  TEST_ASSERT_EQUAL(1, e.getPhase());
  step(2000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_TRUE(e.getOutcome() < EIGHTBALL_N);
  TEST_ASSERT_TRUE(eightBallAnswer(e.getOutcome())[0] != '?');
  bool lit = false;
  for (int i = 0; i < 40 && !lit; i++) {   // the answer scrolls in from the right
    step(100);
    e.render(now, frame);
    for (uint8_t p = 0; p < FRONT_N; p++) lit |= frame.front[p] != 0;
  }
  TEST_ASSERT_TRUE(lit);
  step(30000);
  TEST_ASSERT_TRUE(e.getState() == State::Play || e.getState() == State::Intro);
}

void test_draw_text_clips_and_measures() {
  TEST_ASSERT_EQUAL(3, textWidth("A"));
  TEST_ASSERT_EQUAL(23, textWidth("JA NEE"));   // N is 4 wide, a space 2
  Frame f = {};
  drawText(f, "JA", -2, 1, C_WHITE);   // only the J's right column and the A are visible
  TEST_ASSERT_EQUAL_HEX32(C_WHITE, f.front[0 + 1 * 8]);
  TEST_ASSERT_EQUAL_HEX32(C_WHITE, f.front[3 + 1 * 8]);   // top of the A
  TEST_ASSERT_EQUAL_HEX32(0, f.front[2 + 1 * 8]);
}

void test_defib_three_misses_end_game() {
  openGame(Game::Defib);
  for (int i = 0; i < 3; i++) {
    hold(0, 200);
    step(1000);
  }
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(0, e.getScore());
}

void test_heart_match_scores_on_tempo() {
  openGame(Game::HeartMatch);
  const uint32_t period = 60000UL / e.targetBpm();
  TEST_ASSERT_TRUE(e.targetBpm() >= 70 && e.targetBpm() <= 140);
  e.press(1, true, now);   // start
  e.press(1, false, now);
  step(4 * period + 20);
  for (int i = 0; i < 8; i++) {
    e.press(0, true, now);
    step(50);
    e.press(0, false, now);
    step(period - 50);
  }
  step(3000);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_EQUAL(-1, e.getWinner());   // solo
  TEST_ASSERT_TRUE(e.getScore() >= 90);
}

void test_wheel_lands_on_a_sector() {
  openGame(Game::Wheel);
  tap(1);
  step(4100);
  TEST_ASSERT_EQUAL(State::Result, e.getState());
  TEST_ASSERT_TRUE(e.getOutcome() < WHEEL_SECTORS);
  e.render(now, frame);
  bool lit = false;
  for (uint8_t i = 0; i < FRONT_N; i++) lit |= frame.front[i] != 0;
  TEST_ASSERT_TRUE(lit);
}

void test_draw_number_with_point() {
  Frame f = {};
  drawNumber(f, 13, C_WHITE, true);
  TEST_ASSERT_EQUAL_HEX32(C_WHITE, f.front[3 + 5 * 8]);   // decimal point
  TEST_ASSERT_EQUAL_HEX32(C_WHITE, f.front[1 + 1 * 8]);   // top of the "1"
  TEST_ASSERT_EQUAL_HEX32(0, f.front[0 + 1 * 8]);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_menu_open_browse_and_exit);
  RUN_TEST(test_games_do_not_time_out);
  RUN_TEST(test_beer_stop_when_full_scores_100);
  RUN_TEST(test_beer_overflow_and_closest_wins);
  RUN_TEST(test_beer_second_player_may_follow);
  RUN_TEST(test_tick_older_than_press_is_ignored);
  RUN_TEST(test_select_long_press_does_not_leak_into_game);
  RUN_TEST(test_love_meter_two_players);
  RUN_TEST(test_love_meter_release_restarts);
  RUN_TEST(test_reaction_false_start_loses);
  RUN_TEST(test_reaction_first_press_wins);
  RUN_TEST(test_sprint_counts_and_picks_winner);
  RUN_TEST(test_result_buttons_replay_and_menu);
  RUN_TEST(test_defib_success_stays_in_the_game);
  RUN_TEST(test_result_repeats_the_game);
  RUN_TEST(test_reaction_without_players_waits_again);
  RUN_TEST(test_eight_ball_answers_and_repeats);
  RUN_TEST(test_draw_text_clips_and_measures);
  RUN_TEST(test_defib_three_misses_end_game);
  RUN_TEST(test_heart_match_scores_on_tempo);
  RUN_TEST(test_wheel_lands_on_a_sector);
  RUN_TEST(test_draw_number_with_point);
  return UNITY_END();
}
