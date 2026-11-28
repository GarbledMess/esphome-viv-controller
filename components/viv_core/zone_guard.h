#pragma once
// Per-zone safety rules, checked every second: over-temperature, a lost probe, a stuck probe,
// and a runaway (the zone heating with every linked heater off: a dimmer channel stuck on).

#include <cmath>
#include <cstdint>
#include <string>

#include "timing.h"

namespace esphome::viv_core {

/// Absolute ceiling for the over-temperature trip, inside the XY-MD0x probes' rated range
/// (-40..+60 C), whatever the max and margin settings add up to.
static constexpr float TRIP_CEILING = 58.0f;
/// A runaway needs the zone to rise this much with its heaters off, and to be above target.
static constexpr float RUNAWAY_RISE = 2.0f;
/// A stuck probe: its heaters' combined output swung by more than this while it didn't change.
static constexpr float STUCK_POWER_SWING = 0.3f;

/// A probe that reports the same value for an hour while its heaters swing can't be real.
class StuckProbe {
 public:
  enum class Change : uint8_t { NONE, STUCK, UNSTUCK };
  /// `power` = combined output of the active heaters linked to the zone.
  Change update(float temp, float power, uint32_t now, const Timing &t);
  bool stuck() const { return this->stuck_; }

 protected:
  float value_{NAN};
  uint32_t since_{0};
  float power_min_{0.0f};
  float power_max_{0.0f};
  bool stuck_{false};
};

struct ZoneState {
  float temp;           ///< NAN if no reading
  bool fresh;           ///< reporting recently and not stuck
  float max;            ///< zone max setting
  float target;         ///< current zone target, NAN if none
  float scram_margin;   ///< trip at max + margin (capped at TRIP_CEILING)
  int linked;           ///< heaters linked to this zone
  int only_heater;      ///< the one linked heater, or -1 if not exactly one
  bool linked_active;   ///< a linked heater is not Off
  bool linked_all_off;  ///< every linked heater is commanded to 0
  bool scram_closed;
  bool lost_trips;  ///< a probe lost for `probe_lost_trip` trips SCRAM (else it's only reported)
};

struct Trip {
  bool trip{false};
  std::string reason;
  int stuck_heater{-1};  ///< heater named as stuck on, if known
  std::string notice;    ///< something to log once, with no trip ("" if none)
};

class ZoneGuard {
 public:
  ZoneGuard(int zone) : zone_(zone) {}
  Trip update(const ZoneState &s, uint32_t now, const Timing &t);

 protected:
  int zone_;
  bool lost_{false};
  bool lost_reported_{false};
  uint32_t lost_since_{0};
  bool off_{false};
  uint32_t off_since_{0};
  float off_temp_{NAN};
};

}  // namespace esphome::viv_core
