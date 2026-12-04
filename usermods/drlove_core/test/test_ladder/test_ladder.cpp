#include <unity.h>

#include <vector>

#include "drlove_ladder_logic.h"

using namespace drlove;

static const uint16_t STERNUM[] = {800, 2400};
static const uint16_t APEX[] = {500, 1500, 2600};

struct Recorded {
  uint32_t t;
  uint8_t button;
  LadderAction action;
};

// Drives one ladder line like the usermod: every 10 ms, 5 samples -> median -> button -> state machine.
struct Line {
  const uint16_t* thresholds;
  uint8_t buttons;
  LadderButtons ladder;
  uint32_t now = 0;
  int noiseMv = 0;
  int offsetMv = 0;
  uint32_t seed = 12345;
  std::vector<Recorded> events;

  Line(const uint16_t* th, uint8_t n) : thresholds(th), buttons(n) {}

  int noise() {
    if (!noiseMv) return 0;
    seed = seed * 1103515245u + 12345u;
    return int((seed >> 16) % uint32_t(2 * noiseMv + 1)) - noiseMv;
  }

  // Hold a voltage for ms milliseconds (multiple of 10).
  void hold(int mv, uint32_t ms, int spikeMv = -1) {
    for (uint32_t end = now + ms; now < end; now += 10) {
      uint16_t samples[5];
      for (int i = 0; i < 5; i++) {
        int v = mv + offsetMv + noise();
        if (spikeMv >= 0 && i == 2) v = spikeMv;  // one wild sample per tick
        samples[i] = uint16_t(v < 0 ? 0 : v);
      }
      ladder.update(classifyMillivolts(medianOf(samples, 5), thresholds, buttons), now);
      LadderEvent e;
      while (ladder.pop(e)) events.push_back({now, e.button, e.action});
    }
  }
  void rest(uint32_t ms) { hold(LADDER_REST_MV, ms); }
  void press(uint8_t button, uint32_t ms) { hold(bandCentreMillivolts(button, thresholds, buttons), ms); }
};

static Line armedLine(const uint16_t* th, uint8_t n) {
  Line line(th, n);
  line.rest(100);
  return line;
}

static void assertSingle(const Line& line, uint8_t button, LadderAction action) {
  TEST_ASSERT_EQUAL_UINT32(1, line.events.size());
  TEST_ASSERT_EQUAL_UINT8(button, line.events[0].button);
  TEST_ASSERT_EQUAL_STRING(ladderActionName(action), ladderActionName(line.events[0].action));
}

void test_sternum_threshold_edges() {
  TEST_ASSERT_EQUAL_UINT8(1, classifyMillivolts(0, STERNUM, 2));
  TEST_ASSERT_EQUAL_UINT8(1, classifyMillivolts(799, STERNUM, 2));
  TEST_ASSERT_EQUAL_UINT8(2, classifyMillivolts(800, STERNUM, 2));
  TEST_ASSERT_EQUAL_UINT8(2, classifyMillivolts(2399, STERNUM, 2));
  TEST_ASSERT_EQUAL_UINT8(0, classifyMillivolts(2400, STERNUM, 2));
  TEST_ASSERT_EQUAL_UINT8(0, classifyMillivolts(3300, STERNUM, 2));
}

void test_apex_threshold_edges() {
  TEST_ASSERT_EQUAL_UINT8(1, classifyMillivolts(499, APEX, 3));
  TEST_ASSERT_EQUAL_UINT8(2, classifyMillivolts(500, APEX, 3));
  TEST_ASSERT_EQUAL_UINT8(2, classifyMillivolts(1499, APEX, 3));
  TEST_ASSERT_EQUAL_UINT8(3, classifyMillivolts(1500, APEX, 3));
  TEST_ASSERT_EQUAL_UINT8(3, classifyMillivolts(2599, APEX, 3));
  TEST_ASSERT_EQUAL_UINT8(0, classifyMillivolts(2600, APEX, 3));
}

void test_nominal_levels_with_150mv_shift_keep_their_button() {
  const uint16_t sternum[] = {0, 1650, 3300};
  const uint16_t apex[] = {0, 1050, 1980, 3300};
  for (int shift : {-150, 150}) {
    for (uint8_t b = 0; b < 3; b++) {
      const int mv = sternum[b] + shift;
      TEST_ASSERT_EQUAL_UINT8((b + 1) % 3, classifyMillivolts(uint16_t(mv < 0 ? 0 : mv), STERNUM, 2));
    }
    for (uint8_t b = 0; b < 4; b++) {
      const int mv = apex[b] + shift;
      TEST_ASSERT_EQUAL_UINT8((b + 1) % 4, classifyMillivolts(uint16_t(mv < 0 ? 0 : mv), APEX, 3));
    }
  }
}

void test_median_rejects_spikes() {
  const uint16_t three[] = {3300, 0, 3290};
  const uint16_t five[] = {1650, 3300, 1640, 0, 1660};
  TEST_ASSERT_EQUAL_UINT16(3290, medianOf(three, 3));
  TEST_ASSERT_EQUAL_UINT16(1650, medianOf(five, 5));
  TEST_ASSERT_EQUAL_UINT16(3300, five[1]);
}

void test_suggested_thresholds_are_midpoints() {
  const uint16_t sternum[] = {0, 1650, 3300};
  const uint16_t apex[] = {0, 1050, 1980, 3300};
  uint16_t out[3];
  suggestThresholds(sternum, 2, out);
  TEST_ASSERT_EQUAL_UINT16(825, out[0]);
  TEST_ASSERT_EQUAL_UINT16(2475, out[1]);
  suggestThresholds(apex, 3, out);
  TEST_ASSERT_EQUAL_UINT16(525, out[0]);
  TEST_ASSERT_EQUAL_UINT16(1515, out[1]);
  TEST_ASSERT_EQUAL_UINT16(2640, out[2]);
}

void test_glitch_shorter_than_debounce_is_ignored() {
  Line line = armedLine(STERNUM, 2);
  line.press(1, 20);
  line.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  TEST_ASSERT_EQUAL_UINT8(0, line.ladder.stableButton());
}

void test_press_of_debounce_length_counts() {
  Line line = armedLine(STERNUM, 2);
  line.press(2, 40);
  line.rest(1000);
  assertSingle(line, 2, LadderAction::Short);
}

void test_short_press_fires_once_after_double_window() {
  Line line = armedLine(APEX, 3);
  line.press(2, 100);
  const uint32_t released = line.now;
  line.rest(340);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  line.rest(1000);
  assertSingle(line, 2, LadderAction::Short);
  TEST_ASSERT_TRUE(line.events[0].t - released > 350);
}

void test_long_press_fires_once_while_held() {
  Line line = armedLine(APEX, 3);
  line.press(3, 590);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  line.press(3, 2400);
  assertSingle(line, 3, LadderAction::Long);
  TEST_ASSERT_UINT32_WITHIN(10, 100 + 600, line.events[0].t);  // timed from the press edge
  line.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(1, line.events.size());
}

void test_double_press_fires_once_without_short() {
  Line line = armedLine(STERNUM, 2);
  line.press(1, 100);
  line.rest(200);
  line.press(1, 100);
  line.rest(1000);
  assertSingle(line, 1, LadderAction::Double);
}

void test_presses_further_apart_than_double_window_are_two_shorts() {
  Line line = armedLine(STERNUM, 2);
  line.press(1, 100);
  line.rest(400);
  line.press(1, 100);
  line.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(2, line.events.size());
  TEST_ASSERT_EQUAL_STRING("short", ladderActionName(line.events[0].action));
  TEST_ASSERT_EQUAL_STRING("short", ladderActionName(line.events[1].action));
}

void test_other_button_inside_double_window_flushes_short() {
  Line line = armedLine(APEX, 3);
  line.press(1, 100);
  line.rest(100);
  line.press(3, 100);
  line.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(2, line.events.size());
  TEST_ASSERT_EQUAL_UINT8(1, line.events[0].button);
  TEST_ASSERT_EQUAL_UINT8(3, line.events[1].button);
}

void test_rest_with_150mv_noise_and_spikes_gives_no_presses() {
  Line line(STERNUM, 2);
  line.noiseMv = 150;
  line.rest(100);
  line.hold(LADDER_REST_MV, 3000, 0);  // ground bounce plus one sample at 0 mV each tick
  line.offsetMv = -150;
  line.rest(3000);
  Line apex(APEX, 3);
  apex.noiseMv = 150;
  apex.hold(LADDER_REST_MV, 6000, 0);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  TEST_ASSERT_EQUAL_UINT32(0, apex.events.size());
}

void test_presses_under_150mv_noise_are_recognised_once() {
  Line sternum(STERNUM, 2);
  sternum.noiseMv = 150;
  sternum.rest(100);
  sternum.hold(1650, 150);
  sternum.rest(1000);
  assertSingle(sternum, 2, LadderAction::Short);

  Line apex(APEX, 3);
  apex.noiseMv = 150;
  apex.rest(100);
  apex.hold(1980, 150, 3300);
  apex.rest(200);
  apex.hold(1980, 150, 3300);
  apex.rest(1000);
  assertSingle(apex, 3, LadderAction::Double);
}

void test_unplugged_pad_is_quiet_and_not_a_fault() {
  Line line(APEX, 3);
  line.rest(20000);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  TEST_ASSERT_FALSE(line.ladder.faulted());
  TEST_ASSERT_TRUE(line.ladder.armed());
}

void test_short_circuit_faults_after_5s_without_repeats() {
  Line line = armedLine(STERNUM, 2);
  line.press(1, 4900);
  TEST_ASSERT_FALSE(line.ladder.faulted());
  line.press(1, 20000);
  TEST_ASSERT_TRUE(line.ladder.faulted());
  assertSingle(line, 1, LadderAction::Long);  // indistinguishable from a real long press

  line.rest(1000);
  TEST_ASSERT_FALSE(line.ladder.faulted());
  TEST_ASSERT_EQUAL_UINT32(1, line.events.size());
  line.press(2, 100);
  line.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(2, line.events.size());
  TEST_ASSERT_EQUAL_UINT8(2, line.events[1].button);
}

void test_line_shorted_at_boot_never_fires() {
  Line line(STERNUM, 2);
  line.press(1, 10000);
  TEST_ASSERT_EQUAL_UINT32(0, line.events.size());
  TEST_ASSERT_TRUE(line.ladder.faulted());
  TEST_ASSERT_FALSE(line.ladder.armed());
}

void test_held_k2_is_not_a_fault() {
  Line line = armedLine(STERNUM, 2);
  line.press(2, 10000);
  TEST_ASSERT_FALSE(line.ladder.faulted());
  assertSingle(line, 2, LadderAction::Long);
}

void test_double_window_zero_fires_short_on_release() {
  Line line(STERNUM, 2);
  LadderTiming t;
  t.doubleMs = 0;
  line.ladder.setTiming(t);
  line.rest(100);
  line.press(2, 100);
  line.rest(40);
  assertSingle(line, 2, LadderAction::Short);
}

void test_tap_button_fires_press_on_flank_without_short_or_double() {
  Line apex = armedLine(APEX, 3);
  apex.ladder.setTapButton(3);
  apex.press(3, 100);
  TEST_ASSERT_EQUAL_UINT32(1, apex.events.size());
  TEST_ASSERT_EQUAL_UINT32(130, apex.events[0].t);  // 100 ms rest + 30 ms debounce
  apex.rest(150);
  apex.press(3, 100);
  apex.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(2, apex.events.size());
  TEST_ASSERT_EQUAL_STRING("press", ladderActionName(apex.events[1].action));
}

void test_tap_button_long_press_still_fires_long() {
  Line apex = armedLine(APEX, 3);
  apex.ladder.setTapButton(3);
  apex.press(3, 900);
  apex.rest(500);
  TEST_ASSERT_EQUAL_UINT32(2, apex.events.size());
  TEST_ASSERT_EQUAL_STRING("press", ladderActionName(apex.events[0].action));
  TEST_ASSERT_EQUAL_STRING("long", ladderActionName(apex.events[1].action));
}

void test_tap_flushes_pending_short_of_other_button() {
  Line apex = armedLine(APEX, 3);
  apex.ladder.setTapButton(3);
  apex.press(1, 100);
  apex.rest(100);
  apex.press(3, 100);
  apex.rest(1000);
  TEST_ASSERT_EQUAL_UINT32(2, apex.events.size());
  TEST_ASSERT_EQUAL_UINT8(1, apex.events[0].button);
  TEST_ASSERT_EQUAL_STRING("short", ladderActionName(apex.events[0].action));
  TEST_ASSERT_EQUAL_STRING("press", ladderActionName(apex.events[1].action));
}

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_sternum_threshold_edges);
  RUN_TEST(test_apex_threshold_edges);
  RUN_TEST(test_nominal_levels_with_150mv_shift_keep_their_button);
  RUN_TEST(test_median_rejects_spikes);
  RUN_TEST(test_suggested_thresholds_are_midpoints);
  RUN_TEST(test_glitch_shorter_than_debounce_is_ignored);
  RUN_TEST(test_press_of_debounce_length_counts);
  RUN_TEST(test_short_press_fires_once_after_double_window);
  RUN_TEST(test_long_press_fires_once_while_held);
  RUN_TEST(test_double_press_fires_once_without_short);
  RUN_TEST(test_presses_further_apart_than_double_window_are_two_shorts);
  RUN_TEST(test_other_button_inside_double_window_flushes_short);
  RUN_TEST(test_rest_with_150mv_noise_and_spikes_gives_no_presses);
  RUN_TEST(test_presses_under_150mv_noise_are_recognised_once);
  RUN_TEST(test_unplugged_pad_is_quiet_and_not_a_fault);
  RUN_TEST(test_short_circuit_faults_after_5s_without_repeats);
  RUN_TEST(test_line_shorted_at_boot_never_fires);
  RUN_TEST(test_held_k2_is_not_a_fault);
  RUN_TEST(test_double_window_zero_fires_short_on_release);
  RUN_TEST(test_tap_button_fires_press_on_flank_without_short_or_double);
  RUN_TEST(test_tap_button_long_press_still_fires_long);
  RUN_TEST(test_tap_flushes_pending_short_of_other_button);
  return UNITY_END();
}
