#pragma once
// Lamp and dimmer check, from the heat itself (no extra parts).
//
// An Auto heater at 80 %+ for a while, still a degree under target and not warming at all, is
// switched off for a few minutes. If its zone then cools faster than the trend it was already
// on, the lamp works but can't keep up ("can't reach target"). If nothing changes, the lamp
// gives no heat: blown, unplugged, or the dimmer channel's dead. (A channel stuck on is caught
// by the runaway rule in zone_guard.)

#include <cmath>
#include <cstdint>
#include <functional>
#include <string>

#include "timing.h"
#include "types.h"

namespace esphome::viv_core {

static constexpr float LAMP_CHECK_POWER = 0.8f;    ///< checked from this output up
static constexpr float LAMP_CHECK_RELEASE = 0.7f;  ///< watching stops below this
static constexpr float LAMP_WARMING = 0.3f;        ///< a rise this big counts as warming
static constexpr float LAMP_EXTRA_DROP = 0.3f;     ///< "works" if it fell this much more with it off
static constexpr float LAMP_RECOVER_RISE = 1.0f;   ///< "no heat" clears on this rise with it on
static constexpr float LAMP_RECOVER_POWER = 0.3f;  ///< ... at this output or more
static constexpr float LAMP_REACHED = 0.5f;        ///< "can't reach target" clears this close

class LampCheck {
 public:
  using Log = std::function<void(const std::string &)>;

  struct Input {
    bool usable;    ///< Auto, heater power settled, not self-tuning or held for one
    float temp;     ///< its regulated temperature
    float target;   ///< its regulated target
    float applied;  ///< power it's getting (0..1)
  };

  explicit LampCheck(int heater) : name_("Dimmer " + std::to_string(heater + 1)) {}
  /// What its messages call the heater.
  void set_name(const std::string &name) { this->name_ = name; }
  void update(const Input &in, uint32_t now, const Timing &t, const Log &log);

  /// Switched off to watch its zone cool.
  bool forcing_off() const { return this->phase_ == Phase::OFF_CHECK; }
  LampFault fault() const { return this->fault_; }
  /// The runaway rule named this heater as stuck on.
  void set_stuck_on() { this->fault_ = LampFault::STUCK_ON; }
  /// SCRAM was reset: it's found again if it's still so.
  void clear_stuck_on() {
    if (this->fault_ == LampFault::STUCK_ON)
      this->fault_ = LampFault::NONE;
  }
  /// The lamp check, or the heater, is turned off: stop any check and forget its findings (a stuck-on channel,
  /// found by the runaway rule, stays).
  void disable() {
    this->phase_ = Phase::WATCHING;
    if (this->fault_ != LampFault::STUCK_ON)
      this->fault_ = LampFault::NONE;
  }

 protected:
  enum class Phase : uint8_t { WATCHING, FULL_NOT_WARMING, OFF_CHECK };
  void clear_faults_(const Input &in, const Log &log);
  void watch_full_(const Input &in, uint32_t now, const Timing &t, const Log &log);
  void judge_off_check_(const Input &in, uint32_t now, const Timing &t, const Log &log);
  std::string name_;
  Phase phase_{Phase::WATCHING};
  LampFault fault_{LampFault::NONE};
  uint32_t since_{0};
  uint32_t next_{0};  ///< no off-check before this; 0 = one may run now
  float temp_{0.0f};
  float slope_{0.0f};       ///< C/min the zone was moving just before the off-check
  float fault_temp_{0.0f};  ///< lowest temperature since "no heat" was found
};

}  // namespace esphome::viv_core
