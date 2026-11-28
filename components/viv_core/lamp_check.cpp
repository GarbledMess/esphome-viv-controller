#include "lamp_check.h"

#include <algorithm>

#include "text.h"

namespace esphome::viv_core {

// Clearing: "no heat" once its zone climbs with it on; "can't reach target" once it gets close.
void LampCheck::clear_faults_(const Input &in, const Log &log) {
  if (std::isnan(in.temp))
    return;
  if (this->fault_ == LampFault::NO_HEAT) {
    this->fault_temp_ = std::min(this->fault_temp_, in.temp);
    if (in.applied >= LAMP_RECOVER_POWER && in.temp > this->fault_temp_ + LAMP_RECOVER_RISE) {
      this->fault_ = LampFault::NONE;
      log(format("Heater %d heating again", this->heater_ + 1));
    }
  }
  if (this->fault_ == LampFault::CANT_REACH && !std::isnan(in.target) && in.temp >= in.target - LAMP_REACHED)
    this->fault_ = LampFault::NONE;
}

void LampCheck::update(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  this->clear_faults_(in, log);

  if (!in.usable || std::isnan(in.temp) || std::isnan(in.target)) {
    if (this->phase_ == Phase::OFF_CHECK)
      log("Lamp check stopped (heater left Auto, self-tune or SCRAM)");
    this->phase_ = Phase::WATCHING;
    return;
  }

  switch (this->phase_) {
    case Phase::WATCHING:
      if (in.applied >= LAMP_CHECK_POWER && in.temp < in.target - LAMP_CHECK_SHORTFALL && reached(now, this->next_)) {
        this->phase_ = Phase::FULL_NOT_WARMING;
        this->since_ = now;
        this->temp_ = in.temp;
      }
      break;
    case Phase::FULL_NOT_WARMING:
      this->watch_full_(in, now, t, log);
      break;
    case Phase::OFF_CHECK:
      if (elapsed(now, this->since_, t.lamp_off))
        this->judge_off_check_(in, now, t, log);
      break;
  }
}

/// At full power: back to watching if it's no longer needed, restart if warming, or switch the
/// lamp off for a check if it hasn't warmed for the whole watch time.
void LampCheck::watch_full_(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  if (in.applied < LAMP_CHECK_RELEASE || in.temp >= in.target - LAMP_CHECK_SHORTFALL) {
    this->phase_ = Phase::WATCHING;
  } else if (in.temp > this->temp_ + LAMP_WARMING) {
    // Warming: fine, keep watching from here.
    this->since_ = now;
    this->temp_ = in.temp;
  } else if (elapsed(now, this->since_, t.lamp_watch)) {
    this->slope_ = (in.temp - this->temp_) / (static_cast<float>(now - this->since_) / MINUTE_MS);
    this->phase_ = Phase::OFF_CHECK;
    this->since_ = now;
    this->temp_ = in.temp;
    log(format("Heater %d at full power for %s without warming: off for %s to check its lamp", this->heater_ + 1,
               duration(t.lamp_watch).c_str(), duration(t.lamp_off).c_str()));
  }
}

/// The off check is over: how much further the zone fell than the trend it was already on (a
/// dead lamp's zone was already cooling; a working lamp's zone falls faster once it's off).
void LampCheck::judge_off_check_(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  const int n = this->heater_ + 1;
  const float expected = this->temp_ + this->slope_ * (static_cast<float>(now - this->since_) / MINUTE_MS);
  const float drop = expected - in.temp;
  this->phase_ = Phase::WATCHING;
  this->next_ = now + t.lamp_retry;
  if (drop >= LAMP_EXTRA_DROP) {
    this->fault_ = LampFault::CANT_REACH;
    log(format("Heater %d works (zone fell %.1f C more with it off) but can't reach target", n, drop));
    return;
  }
  this->fault_ = LampFault::NO_HEAT;
  this->fault_temp_ = in.temp;
  log(
      format("SELF-TEST FAULT: heater %d gives no heat (switching it off changed nothing): lamp blown or "
             "unplugged, or dimmer channel dead",
             n));
}

}  // namespace esphome::viv_core
