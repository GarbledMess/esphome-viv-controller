#include <doctest/doctest.h>

#include <cmath>
#include <vector>

#include "schedule.h"

using namespace esphome::viv_core::schedule;

namespace {
std::vector<SchedulePoint> parse(const char *text) {
  std::vector<SchedulePoint> p;
  REQUIRE(parse_schedule(text, p));
  return p;
}
float at(const std::vector<SchedulePoint> &p, float minute) {
  return target_at(p.data(), static_cast<int>(p.size()), minute);
}
}  // namespace

TEST_CASE("schedule: parse, sort and format") {
  const auto p = parse(" 19:30=24/smooth/90 ; 07:30=34/ease-in/90 ");
  REQUIRE(p.size() == 2);
  CHECK(p[0].minute == 450);
  CHECK(p[0].temp10 == 340);
  CHECK(p[0].style == RAMP_EASE_IN);
  CHECK(p[1].ramp == 90);
  CHECK(format_schedule(p.data(), 2) == "07:30=34/ease-in/90;19:30=24/smooth/90");
  const auto d = parse("08:00=30.5");
  CHECK(format_schedule(d.data(), 1) == "08:00=30.5/linear/0");
}

TEST_CASE("schedule: a later point at the same time replaces the earlier one") {
  const auto p = parse("08:00=30;08:00=32/step");
  REQUIRE(p.size() == 1);
  CHECK(p[0].temp10 == 320);
}

TEST_CASE("schedule: invalid text") {
  std::vector<SchedulePoint> p;
  for (const char *bad : {"", ";", "8=30", "24:00=30", "08:60=30", "08:00=4", "08:00=66", "08:00=30/wobble",
                          "08:00=30/linear/721", "08:00=30/linear/x", "08:00=abc"}) {
    CAPTURE(bad);
    CHECK_FALSE(parse_schedule(bad, p));
  }
  std::string many;
  for (int h = 0; h < 13; h++)
    many += (h ? ";" : "") + std::to_string(10 + h) + ":00=30";
  CHECK_FALSE(parse_schedule(many, p));  // 13 points: one too many
}

TEST_CASE("schedule: steps, ramps and wrapping round midnight") {
  const auto p = parse("08:00=34/linear/60;20:00=24/step/0");
  CHECK(at(p, 7 * 60) == doctest::Approx(24.0f));  // still the evening value
  CHECK(at(p, 8 * 60 + 30) == doctest::Approx(29.0f));
  CHECK(at(p, 9 * 60) == doctest::Approx(34.0f));
  CHECK(at(p, 20 * 60) == doctest::Approx(24.0f));
  CHECK(at(p, 1440 + 8 * 60 + 30) == doctest::Approx(29.0f));
  CHECK(at(p, -60) == doctest::Approx(24.0f));
}

TEST_CASE("schedule: an unfinished ramp chains into the next one") {
  // The 08:00 ramp is only half done at 08:30 when the next point starts from 29 C.
  const auto p = parse("08:00=34/linear/60;08:30=24/linear/60;20:00=24");
  CHECK(at(p, 8 * 60 + 30) == doctest::Approx(29.0f));
  CHECK(at(p, 9 * 60) == doctest::Approx(26.5f));
}

TEST_CASE("schedule: easing curves") {
  CHECK(ease(RAMP_STEP, 0.1f) == 1.0f);
  CHECK(ease(RAMP_LINEAR, 0.25f) == 0.25f);
  CHECK(ease(RAMP_SMOOTH, 0.5f) == 0.5f);
  CHECK(ease(RAMP_EASE_IN, 0.5f) == 0.25f);
  CHECK(ease(RAMP_EASE_OUT, 0.5f) == 0.75f);
  CHECK(ease(RAMP_LINEAR, -1.0f) == 0.0f);
  CHECK(ease(RAMP_LINEAR, 2.0f) == 1.0f);
  CHECK(parse_style("ease-out") == RAMP_EASE_OUT);
  CHECK(parse_style("nope") == -1);
}

TEST_CASE("schedule: single point, none, coolest") {
  const auto one = parse("12:00=28");
  CHECK(at(one, 3) == 28.0f);
  CHECK(std::isnan(target_at(nullptr, 0, 100.0f)));
  const auto p = parse("08:00=34;20:00=22;12:00=30");
  CHECK(coolest(p.data(), 3) == 22.0f);
  CHECK(std::isnan(coolest(nullptr, 0)));
}
