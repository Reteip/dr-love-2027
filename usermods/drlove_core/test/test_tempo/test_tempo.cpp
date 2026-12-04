#include <unity.h>

#include "drlove_tempo.h"

using namespace drlove;

void setUp() {}
void tearDown() {}

static void tapEvery(TapTempo& t, uint32_t start, uint32_t interval, int taps) {
  for (int i = 0; i < taps; i++) t.tap(start + uint32_t(i) * interval);
}

void test_no_tempo_until_second_tap() {
  TapTempo t;
  TEST_ASSERT_FALSE(t.active());
  t.tap(1000);
  TEST_ASSERT_FALSE(t.active());
  t.tap(1500);
  TEST_ASSERT_TRUE(t.active());
  TEST_ASSERT_EQUAL_UINT16(120, t.bpm());
  TEST_ASSERT_EQUAL_UINT32(1500, t.anchorMs());
}

void test_averages_jittery_taps() {
  TapTempo t;
  const uint32_t times[] = {0, 490, 1010, 1500, 1995, 2500, 3000};
  for (uint32_t ms : times) t.tap(ms);
  TEST_ASSERT_EQUAL_UINT16(120, t.bpm());
  TEST_ASSERT_EQUAL_UINT8(6, t.intervals());
}

void test_window_follows_slow_change() {
  TapTempo t;
  tapEvery(t, 0, 500, 7);
  tapEvery(t, 3000 + 450, 450, 7);  // 450 is within 35% of 500, so no restart
  TEST_ASSERT_EQUAL_UINT32(450, t.periodMs());
}

void test_outlier_starts_new_series() {
  TapTempo t;
  tapEvery(t, 0, 500, 5);
  t.tap(2000 + 1000);  // 1000 ms after the last tap: more than 35% off
  TEST_ASSERT_EQUAL_UINT8(1, t.intervals());
  TEST_ASSERT_EQUAL_UINT16(60, t.bpm());
}

void test_long_pause_keeps_tempo_but_moves_phase() {
  TapTempo t;
  tapEvery(t, 0, 500, 4);
  t.tap(10000);
  TEST_ASSERT_EQUAL_UINT16(120, t.bpm());
  TEST_ASSERT_EQUAL_UINT8(0, t.intervals());
  TEST_ASSERT_EQUAL_UINT32(10000, t.anchorMs());
  t.tap(10400);
  TEST_ASSERT_EQUAL_UINT16(150, t.bpm());
}

void test_bounce_ignored_and_fast_taps_clamped() {
  TapTempo t;
  t.tap(0);
  t.tap(100);  // bounce
  TEST_ASSERT_FALSE(t.active());
  TEST_ASSERT_EQUAL_UINT32(0, t.anchorMs());
  t.tap(250);  // 240 BPM, clamped to 200
  TEST_ASSERT_EQUAL_UINT16(200, t.bpm());
}

void test_clear() {
  TapTempo t;
  tapEvery(t, 0, 500, 3);
  const uint32_t gen = t.generation();
  t.clear();
  TEST_ASSERT_FALSE(t.active());
  TEST_ASSERT_NOT_EQUAL(gen, t.generation());
  t.tap(5000);
  TEST_ASSERT_FALSE(t.active());
}

void test_beat_phase() {
  TEST_ASSERT_EQUAL_UINT16(0, beatPhase(1000, 1000, 500));
  TEST_ASSERT_EQUAL_UINT16(500, beatPhase(1250, 1000, 500));
  TEST_ASSERT_EQUAL_UINT16(0, beatPhase(2000, 1000, 500));
  TEST_ASSERT_EQUAL_UINT16(800, beatPhase(900, 1000, 500));  // anchor slightly in the future
  TEST_ASSERT_EQUAL_UINT16(500, beatPhase(5, uint32_t(5) - 750u, 500));  // millis wrap
}

void test_scale_speed() {
  TEST_ASSERT_EQUAL_UINT8(128, scaleSpeed(128, 500, 500));
  TEST_ASSERT_EQUAL_UINT8(255, scaleSpeed(128, 250, 500));
  TEST_ASSERT_EQUAL_UINT8(64, scaleSpeed(128, 1000, 500));
  TEST_ASSERT_EQUAL_UINT8(1, scaleSpeed(1, 1500, 300));
  TEST_ASSERT_EQUAL_UINT8(0, scaleSpeed(0, 250, 500));
  TEST_ASSERT_EQUAL_UINT8(128, unscaleSpeed(64, 1000, 500));
}

void test_heart_speed_roundtrip() {
  TEST_ASSERT_EQUAL_UINT16(40, heartBpmFromSpeed(0));
  TEST_ASSERT_EQUAL_UINT16(200, heartBpmFromSpeed(255));
  TEST_ASSERT_EQUAL_UINT16(72, heartBpmFromSpeed(51));
  for (uint16_t bpm = 40; bpm <= 200; bpm++) {
    TEST_ASSERT_UINT16_WITHIN(1, bpm, heartBpmFromSpeed(heartSpeedFromBpm(bpm)));
  }
  TEST_ASSERT_EQUAL_UINT32(500, periodFromBpm(120));
  TEST_ASSERT_EQUAL_UINT32(300, periodFromBpm(250));
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_no_tempo_until_second_tap);
  RUN_TEST(test_averages_jittery_taps);
  RUN_TEST(test_window_follows_slow_change);
  RUN_TEST(test_outlier_starts_new_series);
  RUN_TEST(test_long_pause_keeps_tempo_but_moves_phase);
  RUN_TEST(test_bounce_ignored_and_fast_taps_clamped);
  RUN_TEST(test_clear);
  RUN_TEST(test_beat_phase);
  RUN_TEST(test_scale_speed);
  RUN_TEST(test_heart_speed_roundtrip);
  return UNITY_END();
}
