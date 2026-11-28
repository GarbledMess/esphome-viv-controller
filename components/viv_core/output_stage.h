#pragma once
// Decides the power each heater actually gets, every 500 ms: its mode, the min boost, the max
// throttle, the probe and SCRAM gates, the lamp check and the soft start.

#include "types.h"
#include "zone_math.h"

namespace esphome::viv_core {

/// Fastest rise per 500 ms step (25 %/s, 0 to full in 4 s): cold filaments warm gradually, so
/// there's no inrush through the TRIACs or the SCRAM contacts. Falls are instant.
static constexpr float SOFT_START_STEP = 0.125f;

struct OutputRequest {
  HeaterMode mode;
  bool power_ok;        ///< SCRAM closed, settled, no relay test running
  LinkSummary zones;    ///< its linked zones
  float pid_demand;     ///< 0..1
  float freeze;         ///< held output while a zone-sharing heater self-tunes, or < 0
  float manual;         ///< 0..1, Manual mode
  bool lamp_check_off;  ///< switched off by the lamp check
};

class OutputStage {
 public:
  /// Runs one step; returns the lamp power to apply (0..1).
  float step(const OutputRequest &r);

  float applied() const { return this->applied_; }
  bool min_boost() const { return this->min_boost_; }
  /// For integrator tracking: the power the PID is being overridden to, or < 0 if the PID is
  /// in charge (the soft-start ramp doesn't count as an override).
  float override_level() const { return this->override_level_; }
  /// SCRAM trip: output to 0 at once.
  void cut() { this->applied_ = 0.0f; }

 protected:
  float wanted_(const OutputRequest &r) const;
  bool min_boost_{false};
  float applied_{0.0f};
  float override_level_{-1.0f};
};

}  // namespace esphome::viv_core
