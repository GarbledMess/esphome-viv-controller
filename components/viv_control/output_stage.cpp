#include "output_stage.h"

#include <algorithm>
#include <cmath>

namespace esphome {
namespace viv_control {

float OutputStage::step(const OutputRequest &r) {
  const bool is_auto = r.mode == HeaterMode::AUTO;

  // Min boost (Auto only), with hysteresis.
  if (is_auto && r.zones.any_below_min)
    this->min_boost_ = true;
  if (!is_auto || r.zones.all_above_min_band)
    this->min_boost_ = false;

  float level = 0.0f;
  // No linked live probe = no heat in any mode: nothing could catch an overheat.
  if (r.power_ok && r.zones.linked > 0 && r.zones.all_fresh) {
    if (is_auto) {
      if (this->min_boost_) {
        level = 1.0f;
      } else if (r.freeze >= 0.0f) {
        level = r.freeze;
      } else {
        level = r.pid_demand;
      }
    } else if (r.mode == HeaterMode::MANUAL) {
      level = r.manual;
    }
    level *= r.zones.limit;  // the max limit always wins
    if (r.lamp_check_off)
      level = 0.0f;
  }
  if (std::isnan(level))
    level = 0.0f;
  level = std::clamp(level, 0.0f, 1.0f);

  this->override_level_ = (is_auto && fabsf(level - r.pid_demand) > 0.01f) ? level : -1.0f;

  level = std::min(level, this->applied_ + SOFT_START_STEP);
  this->applied_ = level;
  return level;
}

}  // namespace viv_control
}  // namespace esphome
