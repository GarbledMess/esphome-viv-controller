#pragma once
// A probe's calibration: how much is added to what it reads, set by the user for each probe, so
// probes that disagree can be made to agree (pure C++, unit-tested). Everything the controller does
// uses the corrected reading. The watcher hears the probes for itself, so its cut-offs are moved the
// other way instead (watch_config.cpp).

#include <algorithm>
#include <cmath>
#include <string>

#include "zone_guard.h"  // TRIP_CEILING

namespace esphome::viv_core {

static constexpr float PROBE_OFFSET_TEMP_MAX = 20.0f;      ///< °C, either way
static constexpr float PROBE_OFFSET_HUMIDITY_MAX = 50.0f;  ///< % RH, either way

struct ProbeOffset {
  float temp{0.0f};      ///< added, °C
  float humidity{0.0f};  ///< added, % RH
  bool none() const { return this->temp == 0.0f && this->humidity == 0.0f; }
};

/// To a tenth, as the probes report: a corrected reading that hasn't changed stays exactly equal.
inline float to_tenth(float v) { return std::round(v * 10.0f) / 10.0f; }

/// A correction never hides a probe near the top of its own range (60 °C), where it may read no
/// higher: from TRIP_CEILING up, one that would lower the reading is ignored, and SCRAM trips.
inline float corrected_temp(float raw, float offset) {
  return raw >= TRIP_CEILING && offset < 0.0f ? raw : to_tenth(raw + offset);
}

inline float corrected_humidity(float raw, float offset) {
  return std::isnan(raw) ? raw : std::clamp(to_tenth(raw + offset), 0.0f, 100.0f);
}

/// Why `o` can't be a probe's correction ("" if it can).
std::string check_probe_offset(const ProbeOffset &o);

}  // namespace esphome::viv_core
