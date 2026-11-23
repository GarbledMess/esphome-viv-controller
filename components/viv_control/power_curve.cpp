#include "power_curve.h"

#include <cmath>

namespace esphome {
namespace viv_control {

namespace {
constexpr float TWO_PI = 6.2831853f;
constexpr int BISECTION_STEPS = 18;  // resolution 1/2^18: far finer than the dimmer's own
}  // namespace

float power_at_setting(float setting) { return setting - sinf(TWO_PI * setting) / TWO_PI; }

float setting_for_power(float power) {
  if (!(power > 0.0f))  // also catches NaN
    return 0.0f;
  if (power >= 1.0f)
    return 1.0f;
  // power_at_setting() rises monotonically from 0 to 1, so bisection always converges.
  float lo = 0.0f;
  float hi = 1.0f;
  for (int k = 0; k < BISECTION_STEPS; k++) {
    const float mid = 0.5f * (lo + hi);
    if (power_at_setting(mid) < power) {
      lo = mid;
    } else {
      hi = mid;
    }
  }
  return 0.5f * (lo + hi);
}

}  // namespace viv_control
}  // namespace esphome
