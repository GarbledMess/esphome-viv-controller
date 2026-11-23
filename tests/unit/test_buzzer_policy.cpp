#include <doctest/doctest.h>

#include <cmath>

#include "buzzer_policy.h"

using namespace esphome::viv_control;

namespace {
const Timing T;
}

TEST_CASE("buzzer: SCRAM beeps every 30 s") {
  BuzzerPolicy b;
  CHECK(b.update(BuzzerMode::JOBS_SCRAM, true, "", 1000, T) == "scram");
  CHECK(b.update(BuzzerMode::JOBS_SCRAM, true, "", 2000, T) == "");
  CHECK(b.update(BuzzerMode::JOBS_SCRAM, true, "", 1000 + T.buzz_scram, T) == "scram");
}

TEST_CASE("buzzer: alarms alert at once, then every 5 minutes, only in the loudest mode") {
  BuzzerPolicy b;
  CHECK(b.update(BuzzerMode::JOBS_SCRAM, false, "Zone 1 below min", 1000, T) == "");
  CHECK(b.update(BuzzerMode::ALL, false, "Zone 1 below min", 2000, T) == "alert");
  CHECK(b.update(BuzzerMode::ALL, false, "Zone 1 below min", 3000, T) == "");
  CHECK(b.update(BuzzerMode::ALL, false, "Zone 1 below min", 2000 + T.buzz_alarm, T) == "alert");
}

TEST_CASE("buzzer: silence quietens what's showing; something new sounds again") {
  BuzzerPolicy b;
  CHECK(b.update(BuzzerMode::ALL, false, "A", 1000, T) == "alert");
  b.silence(false, "A");
  CHECK(b.update(BuzzerMode::ALL, false, "A", 1000 + T.buzz_alarm, T) == "");
  CHECK(b.update(BuzzerMode::ALL, false, "A; B", 2000 + T.buzz_alarm, T) == "alert");
}

TEST_CASE("buzzer: Off or Jobs only never sound alarms; clearing resets") {
  BuzzerPolicy b;
  CHECK(b.update(BuzzerMode::OFF, true, "A", 1000, T) == "");
  CHECK(b.update(BuzzerMode::JOBS, true, "A", 2000, T) == "");
  CHECK(b.update(BuzzerMode::ALL, false, "A", 3000, T) == "alert");
  b.silence(false, "A");
  CHECK(b.update(BuzzerMode::ALL, false, "", 4000, T) == "");  // cleared: forgets the silence
  CHECK(b.update(BuzzerMode::ALL, false, "A", 5000, T) == "alert");
}

TEST_CASE("buzzer: who may play") {
  CHECK_FALSE(BuzzerPolicy::may_play(BuzzerMode::OFF, false, false));
  CHECK(BuzzerPolicy::may_play(BuzzerMode::JOBS, false, false));
  CHECK(BuzzerPolicy::may_play(BuzzerMode::JOBS, true, false));
  CHECK_FALSE(BuzzerPolicy::may_play(BuzzerMode::ALL, true, true));  // SCRAM beeps come first
}
