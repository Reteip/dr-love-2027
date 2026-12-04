#include "drlove_ladder_logic.h"

namespace drlove {

const char* ladderActionName(LadderAction action) {
  switch (action) {
    case LadderAction::Short:  return "short";
    case LadderAction::Long:   return "long";
    case LadderAction::Double: return "double";
    case LadderAction::Press:  return "press";
    default:                   return "none";
  }
}

uint8_t classifyMillivolts(uint16_t mv, const uint16_t* thresholds, uint8_t buttons) {
  for (uint8_t k = 0; k < buttons; k++) {
    if (mv < thresholds[k]) return k + 1;
  }
  return 0;
}

uint16_t medianOf(const uint16_t* samples, uint8_t count) {
  if (count == 0) return 0;
  if (count > LADDER_MAX_SAMPLES) count = LADDER_MAX_SAMPLES;
  uint16_t sorted[LADDER_MAX_SAMPLES];
  for (uint8_t i = 0; i < count; i++) {
    uint8_t j = i;
    for (; j > 0 && sorted[j - 1] > samples[i]; j--) sorted[j] = sorted[j - 1];
    sorted[j] = samples[i];
  }
  return sorted[count / 2];
}

void suggestThresholds(const uint16_t* levels, uint8_t buttons, uint16_t* out) {
  for (uint8_t k = 0; k < buttons; k++) out[k] = uint16_t((uint32_t(levels[k]) + levels[k + 1] + 1) / 2);
}

uint16_t bandCentreMillivolts(uint8_t button, const uint16_t* thresholds, uint8_t buttons, uint16_t restMv) {
  if (button == 0 || button > buttons) return restMv;
  const uint32_t low = button == 1 ? 0 : thresholds[button - 2];
  return uint16_t((low + thresholds[button - 1]) / 2);
}

void LadderButtons::reset() {
  const LadderTiming keep = timing;
  const uint8_t tap = tapButton;
  *this = LadderButtons();
  timing = keep;
  tapButton = tap;
}

void LadderButtons::push(uint8_t button, LadderAction action) {
  if (queueCount == QUEUE) {  // drop the oldest; cannot happen at 10 ms sampling
    queueHead = (queueHead + 1) % QUEUE;
    queueCount--;
  }
  LadderEvent& ev = queue[(queueHead + queueCount) % QUEUE];
  ev.button = button;
  ev.action = action;
  queueCount++;
}

bool LadderButtons::pop(LadderEvent& out) {
  if (!queueCount) return false;
  out = queue[queueHead];
  queueHead = (queueHead + 1) % QUEUE;
  queueCount--;
  return true;
}

void LadderButtons::cancelPress() {
  held = 0;
  longSent = false;
  secondPress = false;
  pending = 0;
}

void LadderButtons::onPress(uint8_t button, uint32_t now) {
  if (fault || !isArmed) return;
  if (button == tapButton) {
    if (pending) push(pending, LadderAction::Short);
    pending = 0;
    secondPress = false;
    held = button;
    heldSince = now;
    longSent = false;
    push(button, LadderAction::Press);
    return;
  }
  if (pending && pending == button && now - releasedAt <= timing.doubleMs) {
    secondPress = true;
  } else {
    if (pending) push(pending, LadderAction::Short);
    secondPress = false;
  }
  pending = 0;
  held = button;
  heldSince = now;
  longSent = false;
}

void LadderButtons::onRelease(uint32_t now) {
  if (!held) return;
  const uint8_t button = held;
  held = 0;
  if (longSent || button == tapButton) {
    secondPress = false;
    return;
  }
  if (secondPress) {
    secondPress = false;
    push(button, LadderAction::Double);
    return;
  }
  if (timing.doubleMs == 0) {
    push(button, LadderAction::Short);
    return;
  }
  pending = button;
  releasedAt = now;
}

void LadderButtons::update(uint8_t reading, uint32_t now) {
  if (!started) {
    started = true;
    candidate = reading;
    candidateSince = now;
    stableSince = now;
  } else if (reading != candidate) {
    candidate = reading;
    candidateSince = now;
  }

  const bool settled = now - candidateSince >= timing.debounceMs;
  if (settled && candidate != stable) {
    if (stable) onRelease(candidateSince);
    stable = candidate;
    stableSince = candidateSince;
    if (stable) onPress(stable, candidateSince);
  }

  if (stable == 0 && settled) {
    if (fault) cancelPress();
    fault = false;
    isArmed = true;
  }

  if (stable == 1 && !fault && now - stableSince >= timing.faultMs) {
    fault = true;
    cancelPress();
  }

  if (held && !longSent && now - heldSince >= timing.longMs) {
    longSent = true;
    secondPress = false;
    push(held, LadderAction::Long);
  }
  if (pending && now - releasedAt > timing.doubleMs) {
    push(pending, LadderAction::Short);
    pending = 0;
  }
}

}  // namespace drlove
