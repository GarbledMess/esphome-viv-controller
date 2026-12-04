#include "zone_guard.h"

#include <algorithm>
#include <cmath>

#include "text.h"

namespace esphome::viv_core {

StuckProbe::Change StuckProbe::update(float temp, float power, uint32_t now, const Timing &t) {
  // NAN never equals itself, so a missing reading restarts the watch.
  if (std::isnan(temp) || temp != this->value_) {
    this->value_ = temp;
    this->since_ = now;
    this->power_min_ = this->power_max_ = power;
    if (this->stuck_) {
      this->stuck_ = false;
      return Change::UNSTUCK;
    }
    return Change::NONE;
  }
  this->power_min_ = std::min(this->power_min_, power);
  this->power_max_ = std::max(this->power_max_, power);
  if (!this->stuck_ && elapsed(now, this->since_, t.probe_stuck) &&
      this->power_max_ - this->power_min_ > STUCK_POWER_SWING) {
    this->stuck_ = true;
    return Change::STUCK;
  }
  return Change::NONE;
}

Trip ZoneGuard::update(const ZoneState &s, uint32_t now, const Timing &t) {
  Trip trip;
  const bool reading = s.fresh && !std::isnan(s.temp);
  // 1. Over-temperature: always armed.
  const float trip_at = std::min(s.max + s.scram_margin, TRIP_CEILING);
  if (reading && s.temp >= trip_at) {
    trip.trip = true;
    trip.reason = format("Zone %d over-temperature (%.1f C)", this->zone_ + 1, s.temp);
    return trip;
  }
  this->check_lost_(s, now, t, trip);
  this->check_runaway_(s, now, t, reading, trip);
  return trip;
}

// 2. Probe lost for a while on a zone an active heater is linked to. Its heaters are already at 0
//    (output stage); this decides whether every other heater goes off too. A probe no active
//    heater uses never gets here.
void ZoneGuard::check_lost_(const ZoneState &s, uint32_t now, const Timing &t, Trip &trip) {
  const int n = this->zone_ + 1;
  if (!s.linked_active || s.fresh) {
    if (this->lost_ && this->lost_reported_)
      trip.notice = format("Zone %d probe reporting again: its heaters resume", n);
    this->lost_ = false;
    this->lost_reported_ = false;
    return;
  }
  if (!this->lost_) {
    this->lost_ = true;
    this->lost_reported_ = false;
    this->lost_since_ = now;
    return;
  }
  if (!elapsed(now, this->lost_since_, t.probe_lost_trip))
    return;
  const std::string what = format("Zone %d probe lost for %s", n, duration(t.probe_lost_trip).c_str());
  if (s.lost_trips) {
    trip.trip = true;
    trip.reason = what;
  } else if (!this->lost_reported_) {
    this->lost_reported_ = true;
    trip.notice = what + ": its heaters stay off until it reports again (SCRAM not tripped, as set)";
  }
}

// 3. Runaway: every linked heater commanded off for a while, yet the zone rose and is above
//    target: probably a shorted TRIAC.
void ZoneGuard::check_runaway_(const ZoneState &s, uint32_t now, const Timing &t, bool reading, Trip &trip) {
  if (s.linked == 0 || !reading || !s.scram_closed || !s.linked_all_off) {
    this->off_ = false;
    return;
  }
  if (!this->off_) {
    this->off_ = true;
    this->off_since_ = now;
    this->off_temp_ = s.temp;
    return;
  }
  const bool rose = s.temp - this->off_temp_ > t.runaway_rise && !std::isnan(s.target) && s.temp > s.target;
  if (!elapsed(now, this->off_since_, t.runaway) || !rose)
    return;
  const int n = this->zone_ + 1;
  trip.trip = true;
  trip.stuck_heater = s.only_heater;
  if (s.only_heater >= 0) {
    trip.reason = format("Heater %d dimmer channel stuck on: zone %d kept rising with it off (%.1f C)",
                         s.only_heater + 1, n, s.temp);
  } else {
    trip.reason = format("Zone %d rising with all its heaters off (%.1f C): a dimmer channel stuck on", n, s.temp);
  }
}

}  // namespace esphome::viv_core
