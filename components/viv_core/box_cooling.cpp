#include "box_cooling.h"

#include <cmath>
#include <cstdio>

namespace esphome::viv_core::box {

namespace {
const char *whose(const BoxReading &r) { return r.borrowed ? " by the watcher's sensor" : ""; }
}  // namespace

CoolingDecision BoxCooling::update(const BoxReading &r, float on_at, bool always_on, float scram_at) {
  CoolingDecision d = this->fans_(r, on_at, always_on);
  const bool fresh = r.age_ms <= STALE_MS && !std::isnan(r.temp);  // NEVER is past STALE_MS too
  if (fresh && !std::isnan(scram_at) && r.temp >= scram_at) {
    char b[112];
    snprintf(b, sizeof(b), "Controller box at %.1f C%s (box SCRAM at %.1f C)", r.temp, whose(r), scram_at);
    d.trip = b;
  }
  return d;
}

CoolingDecision BoxCooling::fans_(const BoxReading &r, float on_at, bool always_on) {
  if (always_on) {
    this->on_ = true;
    return {true, "On (always on)", ""};
  }
  if (r.age_ms > STALE_MS || std::isnan(r.temp)) {  // NEVER (no reading yet) is past STALE_MS too
    this->on_ = true;
    return {true, "On (no reading from the box sensor)", ""};
  }
  if (std::isnan(on_at)) {
    this->on_ = true;
    return {true, "On (no switch-on temperature set)", ""};
  }
  if (r.temp >= on_at)
    this->on_ = true;
  else if (r.temp <= on_at - HYSTERESIS)
    this->on_ = false;

  char b[112];
  if (this->on_)
    snprintf(b, sizeof(b), "On (box %.1f C%s, off at %.1f C)", r.temp, whose(r), on_at - HYSTERESIS);
  else
    snprintf(b, sizeof(b), "Off (box %.1f C%s, on at %.1f C)", r.temp, whose(r), on_at);
  return {this->on_, b, ""};
}

}  // namespace esphome::viv_core::box
