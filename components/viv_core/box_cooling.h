#pragma once
// Controller box fans and over-temperature SCRAM (pure C++, unit-tested on the PC).
//
// On/off with a fixed hysteresis: on at "Box fans on at", off once the box is HYSTERESIS below it.
// A fresh reading at or above "Box SCRAM at" asks for a SCRAM (the controller latches it).
// The fans fail on: with no recent reading (STALE_MS) from a box sensor they run, because a fan running
// for nothing costs little and a hot box with its fans off costs a lot.

#include <cmath>
#include <cstdint>
#include <string>

#include "box_reading.h"

namespace esphome::viv_core::box {

static constexpr float HYSTERESIS = 3.0f;  ///< °C below "on at" before the fans stop

struct CoolingDecision {
  bool fans_on;
  std::string status;  ///< for the "Box fans" entity
  std::string trip;    ///< non-empty: SCRAM, for this reason
};

class BoxCooling {
 public:
  /// `r`: the box's temperature, from this board's sensor or the watcher's; `on_at`: "Box fans on at", `always_on`:
  /// "Box fans always on", `scram_at`: "Box SCRAM at" (NAN: never).
  CoolingDecision update(const BoxReading &r, float on_at, bool always_on, float scram_at = NAN);

 protected:
  CoolingDecision fans_(const BoxReading &r, float on_at, bool always_on);
  bool on_{true};  // a sensor that never reads leaves them on
};

}  // namespace esphome::viv_core::box
