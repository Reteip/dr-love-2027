// Dr Love resistor-ladder logic, free of Arduino/WLED so it runs in native unit tests.
#pragma once

#include <stddef.h>
#include <stdint.h>

namespace drlove {

constexpr uint8_t LADDER_MAX_BUTTONS = 4;
constexpr uint8_t LADDER_MAX_SAMPLES = 7;
constexpr uint16_t LADDER_REST_MV = 3300;

// Press fires at once on the debounced press of the tap button, which has no short or double.
enum class LadderAction : uint8_t { None = 0, Short, Long, Double, Press };

const char* ladderActionName(LadderAction action);

struct LadderEvent {
  uint8_t button = 0;  // 1-based
  LadderAction action = LadderAction::None;
};

// thresholds[k] is the upper bound of button k+1 and must be ascending.
// Returns 1..buttons, or 0 for rest. When two buttons are pressed, the lowest voltage wins.
uint8_t classifyMillivolts(uint16_t mv, const uint16_t* thresholds, uint8_t buttons);

// Median of up to LADDER_MAX_SAMPLES values; the input is left untouched.
uint16_t medianOf(const uint16_t* samples, uint8_t count);

// levels[0..buttons-1] = measured K1..Kn, levels[buttons] = rest; out gets the midpoints.
void suggestThresholds(const uint16_t* levels, uint8_t buttons, uint16_t* out);

// A voltage in the middle of a button's band (used by the simulator); button 0 = rest.
uint16_t bandCentreMillivolts(uint8_t button, const uint16_t* thresholds, uint8_t buttons,
                              uint16_t restMv = LADDER_REST_MV);

struct LadderTiming {
  uint16_t debounceMs = 30;
  uint16_t longMs = 600;
  uint16_t doubleMs = 350;  // 0 = no double press, short fires on release
  uint16_t faultMs = 5000;  // K1 held this long = shorted line or stuck button
};

// Debounce plus short/long/double state machine for one ladder line.
// A channel only acts after it has seen rest once, so a line that is shorted at boot never fires.
class LadderButtons {
 public:
  void setTiming(const LadderTiming& t) { timing = t; }
  const LadderTiming& getTiming() const { return timing; }
  // 1-based; 0 = none. This button sends Press on the flank plus Long, never Short or Double.
  void setTapButton(uint8_t button) { tapButton = button; }
  uint8_t getTapButton() const { return tapButton; }
  void reset();

  // Feed the classified reading (0 = rest); read resulting events with pop().
  void update(uint8_t reading, uint32_t nowMs);
  bool pop(LadderEvent& out);

  uint8_t stableButton() const { return stable; }
  bool faulted() const { return fault; }
  bool armed() const { return isArmed; }

 private:
  void push(uint8_t button, LadderAction action);
  void onPress(uint8_t button, uint32_t now);
  void onRelease(uint32_t now);
  void cancelPress();

  LadderTiming timing;
  uint8_t tapButton = 0;
  bool started = false;
  uint8_t candidate = 0;
  uint32_t candidateSince = 0;
  uint8_t stable = 0;
  uint32_t stableSince = 0;
  bool isArmed = false;
  bool fault = false;

  uint8_t held = 0;
  uint32_t heldSince = 0;
  bool longSent = false;
  bool secondPress = false;
  uint8_t pending = 0;
  uint32_t releasedAt = 0;

  static constexpr uint8_t QUEUE = 4;
  LadderEvent queue[QUEUE];
  uint8_t queueHead = 0;
  uint8_t queueCount = 0;
};

}  // namespace drlove
