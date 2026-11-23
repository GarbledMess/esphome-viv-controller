#include <doctest/doctest.h>

#include <cmath>

#include "power_curve.h"

using namespace esphome::viv_control;

TEST_CASE("power curve: ends and middle") {
  CHECK(power_at_setting(0.0f) == doctest::Approx(0.0f));
  CHECK(power_at_setting(1.0f) == doctest::Approx(1.0f).epsilon(1e-6));
  CHECK(power_at_setting(0.5f) == doctest::Approx(0.5f).epsilon(1e-6));
}

TEST_CASE("power curve: setting_for_power inverts power_at_setting") {
  for (float p = 0.01f; p < 1.0f; p += 0.01f)
    CHECK(power_at_setting(setting_for_power(p)) == doctest::Approx(p).epsilon(1e-4));
}

TEST_CASE("power curve: out of range and NAN") {
  CHECK(setting_for_power(-0.5f) == 0.0f);
  CHECK(setting_for_power(0.0f) == 0.0f);
  CHECK(setting_for_power(1.0f) == 1.0f);
  CHECK(setting_for_power(2.0f) == 1.0f);
  CHECK(setting_for_power(NAN) == 0.0f);
}

TEST_CASE("power curve: low power needs a proportionally larger setting") {
  // P = L - sin(2 pi L)/2 pi is flat near 0: 10 % power needs about a 26 % setting.
  CHECK(setting_for_power(0.1f) == doctest::Approx(0.259f).epsilon(0.01));
}
