#include "box_cooling.h"

#include <cmath>
#include <cstdio>

namespace esphome::viv_core::box {

CoolingDecision BoxCooling::update(float temp, uint32_t age_ms, float on_at, bool always_on, float scram_at) {
  CoolingDecision d = this->fans_(temp, age_ms, on_at, always_on);
  const bool fresh = age_ms <= STALE_MS && !std::isnan(temp);  // NEVER is past STALE_MS too
  if (fresh && !std::isnan(scram_at) && temp >= scram_at) {
    char b[64];
    snprintf(b, sizeof(b), "Controller box at %.1f C (box SCRAM at %.1f C)", temp, scram_at);
    d.trip = b;
  }
  return d;
}

CoolingDecision BoxCooling::fans_(float temp, uint32_t age_ms, float on_at, bool always_on) {
  if (always_on) {
    this->on_ = true;
    return {true, "On (always on)", ""};
  }
  if (age_ms > STALE_MS || std::isnan(temp)) {  // NEVER (no reading yet) is past STALE_MS too
    this->on_ = true;
    return {true, "On (no reading from the box sensor)", ""};
  }
  if (std::isnan(on_at)) {
    this->on_ = true;
    return {true, "On (no switch-on temperature set)", ""};
  }
  if (temp >= on_at)
    this->on_ = true;
  else if (temp <= on_at - HYSTERESIS)
    this->on_ = false;

  char b[64];
  if (this->on_)
    snprintf(b, sizeof(b), "On (box %.1f C, off at %.1f C)", temp, on_at - HYSTERESIS);
  else
    snprintf(b, sizeof(b), "Off (box %.1f C, on at %.1f C)", temp, on_at);
  return {this->on_, b, ""};
}

}  // namespace esphome::viv_core::box
