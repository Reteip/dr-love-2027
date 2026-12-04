// Dr Love tap tempo, free of Arduino/WLED so it runs in native unit tests.
#pragma once

#include <stdint.h>

namespace drlove {

constexpr uint16_t TEMPO_MIN_BPM = 40;
constexpr uint16_t TEMPO_MAX_BPM = 200;
constexpr uint32_t TEMPO_GAP_MS = 2000;     // a longer pause starts a new series
constexpr uint8_t TEMPO_WINDOW = 6;         // intervals averaged
constexpr uint8_t TEMPO_OUTLIER_PCT = 35;   // a jump this large starts a new series

// Averages the intervals between taps. The last tap anchors the beat phase.
class TapTempo {
 public:
  void tap(uint32_t nowMs);
  void clear();
  bool active() const { return period != 0; }
  uint32_t periodMs() const { return period; }
  uint16_t bpm() const { return period ? uint16_t((60000UL + period / 2) / period) : 0; }
  uint32_t anchorMs() const { return anchor; }
  uint8_t intervals() const { return count; }
  // Bumped whenever the tempo or phase changes.
  uint32_t generation() const { return gen; }

 private:
  uint32_t samples[TEMPO_WINDOW] = {};
  uint8_t count = 0;
  uint8_t next = 0;
  bool hasLast = false;
  uint32_t lastTap = 0;
  uint32_t anchor = 0;
  uint32_t period = 0;
  uint32_t gen = 0;
};

uint32_t periodFromBpm(uint16_t bpm);

// Position within the beat, 0..999, with the beat itself at 0.
uint16_t beatPhase(uint32_t nowMs, uint32_t anchorMs, uint32_t periodMs);

// Effect speed scaled by reference/tapped period, limited to 1..255; 0 stays 0.
uint8_t scaleSpeed(uint8_t base, uint32_t tappedPeriodMs, uint32_t refPeriodMs);
// Inverse of scaleSpeed, used when someone moves the speed slider while a tempo is active.
uint8_t unscaleSpeed(uint8_t shown, uint32_t tappedPeriodMs, uint32_t refPeriodMs);

// The Dr Love Heart speed slider maps 0..255 to 40..200 BPM.
uint16_t heartBpmFromSpeed(uint8_t speed);
uint8_t heartSpeedFromBpm(uint16_t bpm);

}  // namespace drlove
