#include "output_stage.h"

#include <algorithm>
#include <cmath>

namespace esphome::viv_core {

float OutputStage::step(const OutputRequest &r) {
  const bool is_auto = r.mode == HeaterMode::AUTO;

  // Min boost (Auto only), with hysteresis.
  if (is_auto && r.zones.any_below_min)
    this->min_boost_ = true;
  if (!is_auto || r.zones.all_above_min_band)
    this->min_boost_ = false;

  // No linked live probe = no heat in any mode: nothing could catch an overheat.
  float level = 0.0f;
  if (r.power_ok && r.zones.linked > 0 && r.zones.all_fresh && !r.lamp_check_off)
    level = this->wanted_(r) * r.zones.limit;  // the max limit always wins
  if (std::isnan(level))
    level = 0.0f;
  level = std::clamp(level, 0.0f, 1.0f);

  this->override_level_ = (is_auto && fabsf(level - r.pid_demand) > 0.01f) ? level : -1.0f;

  level = std::min(level, this->applied_ + SOFT_START_STEP);
  this->applied_ = level;
  return level;
}

/// The level the mode asks for, before the max limit: min boost, a self-tune's frozen level or
/// the PID in Auto; the set level in Manual; 0 when Off.
float OutputStage::wanted_(const OutputRequest &r) const {
  if (r.mode == HeaterMode::MANUAL)
    return r.manual;
  if (r.mode != HeaterMode::AUTO)
    return 0.0f;
  if (this->min_boost_)
    return 1.0f;
  return r.freeze >= 0.0f ? r.freeze : r.pid_demand;
}

}  // namespace esphome::viv_core
