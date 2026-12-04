#include "drlove_tempo.h"

namespace drlove {

namespace {
const uint32_t MIN_PERIOD = 60000UL / TEMPO_MAX_BPM;
const uint32_t MAX_PERIOD = 60000UL / TEMPO_MIN_BPM;
}

void TapTempo::clear() {
  count = 0;
  next = 0;
  hasLast = false;
  period = 0;
  gen++;
}

void TapTempo::tap(uint32_t now) {
  if (!hasLast) {
    hasLast = true;
    lastTap = anchor = now;
    count = next = 0;
    gen++;
    return;
  }
  const uint32_t interval = now - lastTap;
  if (interval < MIN_PERIOD * 3 / 4) return;  // bounce or a double hit
  lastTap = anchor = now;
  gen++;
  if (interval > TEMPO_GAP_MS || interval > MAX_PERIOD) {
    count = next = 0;  // keep the tempo, but this tap starts a new series and moves the phase
    return;
  }
  const uint32_t clamped = interval < MIN_PERIOD ? MIN_PERIOD : interval;
  if (count) {
    uint32_t sum = 0;
    for (uint8_t i = 0; i < count; i++) sum += samples[i];
    const uint32_t avg = sum / count;
    const uint32_t diff = clamped > avg ? clamped - avg : avg - clamped;
    if (diff * 100 > avg * TEMPO_OUTLIER_PCT) count = next = 0;  // a new tempo: follow at once
  }
  samples[next] = clamped;
  next = (next + 1) % TEMPO_WINDOW;
  if (count < TEMPO_WINDOW) count++;
  uint32_t sum = 0;
  for (uint8_t i = 0; i < count; i++) sum += samples[i];
  period = (sum + count / 2) / count;
}

uint32_t periodFromBpm(uint16_t bpm) {
  if (bpm < TEMPO_MIN_BPM) bpm = TEMPO_MIN_BPM;
  if (bpm > TEMPO_MAX_BPM) bpm = TEMPO_MAX_BPM;
  return 60000UL / bpm;
}

uint16_t beatPhase(uint32_t now, uint32_t anchor, uint32_t period) {
  if (!period) return 0;
  int32_t into = int32_t(now - anchor) % int32_t(period);
  if (into < 0) into += int32_t(period);
  return uint16_t(uint32_t(into) * 1000 / period);
}

uint8_t scaleSpeed(uint8_t base, uint32_t tapped, uint32_t ref) {
  if (!base || !tapped || !ref) return base;
  const uint32_t v = (uint32_t(base) * ref + tapped / 2) / tapped;
  return v < 1 ? 1 : v > 255 ? 255 : uint8_t(v);
}

uint8_t unscaleSpeed(uint8_t shown, uint32_t tapped, uint32_t ref) {
  return scaleSpeed(shown, ref, tapped);
}

uint16_t heartBpmFromSpeed(uint8_t speed) {
  return uint16_t(TEMPO_MIN_BPM + (uint32_t(speed) * 160 + 127) / 255);
}

uint8_t heartSpeedFromBpm(uint16_t bpm) {
  if (bpm <= TEMPO_MIN_BPM) return 0;
  if (bpm >= TEMPO_MAX_BPM) return 255;
  return uint8_t((uint32_t(bpm - TEMPO_MIN_BPM) * 255 + 80) / 160);
}

}  // namespace drlove
