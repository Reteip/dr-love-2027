// State shared by the Dr Love usermods (core, ladder, games); defined in drlove_core.cpp.
#pragma once

#include "tempo/drlove_tempo.h"

namespace drlove {

struct Shared {
  TapTempo tempo;           // tapped on AD; cleared when another preset loads
  uint8_t flashPreset = 0;  // loading this preset never resets the tempo (flash sync)
  uint8_t restorePreset = 0;  // the ladder is restoring this preset after a flash: keep the tempo once
  uint32_t presetLoads = 0;   // bumped by core on every preset load
  bool gameActive = false;    // games draw their own overlay; no beat pulse meanwhile
};

extern Shared shared;

}  // namespace drlove
