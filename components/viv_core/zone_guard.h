#pragma once
// Per-zone safety rules, checked every second: over-temperature, a lost probe and a
// runaway (the zone heating with every linked heater off: a dimmer channel stuck on).

#include <cmath>
#include <cstdint>
#include <string>

#include "timing.h"

namespace esphome::viv_core {

/// Absolute ceiling for the over-temperature trip, inside the XY-MD0x probes' rated range
/// (-40..+60 C), whatever the max and margin settings add up to.
static constexpr float TRIP_CEILING = 58.0f;

struct ZoneState {
  const char *name{nullptr};              ///< for messages; nullptr: "Zone <n>"
  float temp{NAN};                        ///< what SCRAM follows, from the live probes; NAN if none
  bool fresh{false};                      ///< its probes report, or others stand in for a lost one
  uint32_t live{0};                       ///< which probes are live: a change isn't a rise
  std::string lost;                       ///< the probe that's lost, for messages; "": "probe"
  float max{NAN};                         ///< zone max setting
  float target{NAN};                      ///< current zone target, NAN if none
  float scram_margin{0.0f};               ///< trip at max + margin (capped at TRIP_CEILING)
  int linked{0};                          ///< heaters linked to this zone
  int only_heater{-1};                    ///< the one linked heater, or -1 if not exactly one
  const char *only_heater_name{nullptr};  ///< its name, for messages; nullptr: "Dimmer <n>"
  bool linked_active{false};              ///< a linked heater is not Off
  bool linked_all_off{true};              ///< every linked heater is commanded to 0
  bool scram_closed{false};
  bool lost_trips{true};  ///< a probe lost for `probe_lost_trip` trips SCRAM (else it's only reported)
};

struct Trip {
  bool trip{false};
  std::string reason;
  int stuck_heater{-1};  ///< heater named as stuck on, if known
  std::string notice;    ///< something to log once, with no trip ("" if none)
};

class ZoneGuard {
 public:
  explicit ZoneGuard(int zone = 0) : zone_(zone) {}
  Trip update(const ZoneState &s, uint32_t now, const Timing &t);
  /// One of its probes was recalibrated: that isn't a rise, so the runaway rule starts again.
  void recalibrated() { this->off_ = false; }

 protected:
  std::string label_(const ZoneState &s) const;
  void check_lost_(const ZoneState &s, uint32_t now, const Timing &t, Trip &trip);
  void check_runaway_(const ZoneState &s, uint32_t now, const Timing &t, bool reading, Trip &trip);
  int zone_;
  bool lost_{false};
  bool lost_reported_{false};
  uint32_t lost_since_{0};
  bool off_{false};
  uint32_t off_since_{0};
  float off_temp_{NAN};
  uint32_t off_live_{0};
};

}  // namespace esphome::viv_core
