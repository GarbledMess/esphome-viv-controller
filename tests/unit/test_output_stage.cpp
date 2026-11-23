#include <doctest/doctest.h>

#include <cmath>

#include "output_stage.h"

using namespace esphome::viv_control;

namespace {
OutputRequest request(HeaterMode mode, float demand) {
  OutputRequest r{};
  r.mode = mode;
  r.power_ok = true;
  r.zones.linked = 1;
  r.pid_demand = demand;
  r.freeze = -1.0f;
  r.manual = 0.0f;
  return r;
}

/// Steps until the soft start has settled.
float settle(OutputStage &s, const OutputRequest &r) {
  float level = 0.0f;
  for (int i = 0; i < 20; i++)
    level = s.step(r);
  return level;
}
}  // namespace

TEST_CASE("output stage: soft start rises 12.5 % a step, falls at once") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, 1.0f);
  CHECK(s.step(r) == doctest::Approx(0.125f));
  CHECK(s.step(r) == doctest::Approx(0.25f));
  CHECK(settle(s, r) == 1.0f);
  r.pid_demand = 0.0f;
  CHECK(s.step(r) == 0.0f);
}

TEST_CASE("output stage: no heat without power, links or a live probe") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, 0.8f);
  r.power_ok = false;
  CHECK(settle(s, r) == 0.0f);
  r = request(HeaterMode::AUTO, 0.8f);
  r.zones.linked = 0;
  CHECK(settle(s, r) == 0.0f);
  r = request(HeaterMode::MANUAL, 0.0f);
  r.manual = 0.5f;
  r.zones.all_fresh = false;
  CHECK(settle(s, r) == 0.0f);
}

TEST_CASE("output stage: modes, throttle and the lamp check") {
  OutputStage s;
  auto r = request(HeaterMode::MANUAL, 0.0f);
  r.manual = 0.6f;
  CHECK(settle(s, r) == doctest::Approx(0.6f));
  r.zones.limit = 0.5f;
  CHECK(settle(s, r) == doctest::Approx(0.3f));
  r.lamp_check_off = true;
  CHECK(s.step(r) == 0.0f);
  r = request(HeaterMode::OFF, 1.0f);
  CHECK(settle(s, r) == 0.0f);
}

TEST_CASE("output stage: min boost with hysteresis, Auto only") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, 0.2f);
  r.zones.any_below_min = true;
  r.zones.all_above_min_band = false;
  CHECK(settle(s, r) == 1.0f);
  CHECK(s.min_boost());
  r.zones.any_below_min = false;  // above min but inside the band: still boosting
  CHECK(settle(s, r) == 1.0f);
  r.zones.all_above_min_band = true;
  CHECK(settle(s, r) == doctest::Approx(0.2f));
  CHECK_FALSE(s.min_boost());
  auto manual = request(HeaterMode::MANUAL, 0.0f);
  manual.zones.any_below_min = true;
  manual.zones.all_above_min_band = false;
  settle(s, manual);
  CHECK_FALSE(s.min_boost());
}

TEST_CASE("output stage: freeze holds the output while a peer self-tunes") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, 0.9f);
  r.freeze = 0.4f;
  CHECK(settle(s, r) == doctest::Approx(0.4f));
}

TEST_CASE("output stage: override level for integrator tracking") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, 0.5f);
  settle(s, r);
  CHECK(s.override_level() < 0.0f);  // the PID is in charge
  r.zones.limit = 0.2f;
  s.step(r);
  CHECK(s.override_level() == doctest::Approx(0.1f));
  r = request(HeaterMode::MANUAL, 0.5f);
  s.step(r);
  CHECK(s.override_level() < 0.0f);  // only Auto heaters have a PID to track
}

TEST_CASE("output stage: NAN demand and cut") {
  OutputStage s;
  auto r = request(HeaterMode::AUTO, NAN);
  CHECK(settle(s, r) == 0.0f);
  r.pid_demand = 1.0f;
  settle(s, r);
  s.cut();
  CHECK(s.applied() == 0.0f);
}
