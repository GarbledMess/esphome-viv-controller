#include <doctest/doctest.h>

#include <cmath>

#include <string>
#include <vector>

#include "lamp_check.h"

using namespace esphome::viv_core;

namespace {
Timing fast() {
  Timing t;
  t.lamp_watch = 20 * MINUTE_MS;
  t.lamp_off = 5 * MINUTE_MS;
  t.lamp_retry = 2 * HOUR_MS;
  return t;
}

struct Log {
  std::vector<std::string> lines;
  LampCheck::Log fn() {
    return [this](const std::string &s) { this->lines.push_back(s); };
  }
};

LampCheck::Input in(float temp, float applied = 1.0f, bool usable = true) { return {usable, temp, 30.0f, applied}; }

/// Full power, 2 C under target and not warming for the watch time, then switched off.
uint32_t reach_off_check(LampCheck &c, const Timing &t, Log &log, uint32_t start) {
  c.update(in(28.0f), start, t, log.fn());
  c.update(in(28.0f), start + 1 + t.lamp_watch, t, log.fn());
  return start + 1 + t.lamp_watch;
}
}  // namespace

TEST_CASE("lamp check: a dead lamp (nothing changes when it's off) is 'no heat'") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  const uint32_t off = reach_off_check(c, t, log, 0);
  CHECK(c.forcing_off());
  REQUIRE(log.lines.size() == 1);
  CHECK(log.lines[0].find("off for 5 min to check its lamp") != std::string::npos);
  c.update(in(28.0f, 0.0f), off + 1 + t.lamp_off, t, log.fn());
  CHECK_FALSE(c.forcing_off());
  CHECK(c.fault() == LampFault::NO_HEAT);
  CHECK(log.lines.back().find("gives no heat") != std::string::npos);
}

TEST_CASE("lamp check: a working lamp that can't keep up is 'can't reach target'") {
  const Timing t = fast();
  LampCheck c(1);
  Log log;
  const uint32_t off = reach_off_check(c, t, log, 0);
  c.update(in(27.0f, 0.0f), off + 1 + t.lamp_off, t, log.fn());  // fell 1 C with it off
  CHECK(c.fault() == LampFault::CANT_REACH);
  CHECK(log.lines.back().find("Dimmer 2 works") != std::string::npos);
  c.update(in(29.6f), off + 2 + t.lamp_off, t, log.fn());  // within 0.5 C: cleared
  CHECK(c.fault() == LampFault::NONE);
}

TEST_CASE("lamp check: the trend it was already on is allowed for") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  c.update(in(28.2f), 0, t, log.fn());
  // Cooling 0.01 C/min with the lamp "on" (a dead lamp in a cooling room)
  c.update(in(28.0f), 1 + t.lamp_watch, t, log.fn());
  REQUIRE(c.forcing_off());
  // Over 5 more minutes it keeps the same trend: a dead lamp, not a working one
  c.update(in(27.95f, 0.0f), 2 + t.lamp_watch + t.lamp_off, t, log.fn());
  CHECK(c.fault() == LampFault::NO_HEAT);
}

TEST_CASE("lamp check: 'no heat' clears when the zone warms again with it on") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  const uint32_t off = reach_off_check(c, t, log, 0);
  c.update(in(28.0f, 0.0f), off + 1 + t.lamp_off, t, log.fn());
  REQUIRE(c.fault() == LampFault::NO_HEAT);
  c.update(in(27.5f, 0.0f, false), off + 2 + t.lamp_off, t, log.fn());
  c.update(in(28.4f, 0.5f, false), off + 3 + t.lamp_off, t, log.fn());
  CHECK(c.fault() == LampFault::NO_HEAT);  // 0.9 C above the lowest: not yet
  c.update(in(28.6f, 0.2f, false), off + 4 + t.lamp_off, t, log.fn());
  CHECK(c.fault() == LampFault::NO_HEAT);  // warmer, but at too little output to count
  c.update(in(28.6f, 0.5f, false), off + 5 + t.lamp_off, t, log.fn());
  CHECK(c.fault() == LampFault::NONE);
  CHECK(log.lines.back() == "Dimmer 1 heating again");
}

TEST_CASE("lamp check: warming, low output or leaving Auto restart the watch") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  c.update(in(28.0f), 0, t, log.fn());
  c.update(in(28.4f), t.lamp_watch / 2, t, log.fn());  // warming: watch restarts from here
  c.update(in(28.4f), 1 + t.lamp_watch, t, log.fn());
  CHECK_FALSE(c.forcing_off());
  c.update(in(28.4f, 0.6f), 2 + t.lamp_watch, t, log.fn());  // output dropped: back to watching
  c.update(in(28.4f), 3 + t.lamp_watch, t, log.fn());
  c.update(in(28.4f), 4 + 2 * t.lamp_watch, t, log.fn());
  REQUIRE(c.forcing_off());
  c.update(in(28.4f, 0.0f, false), 5 + 2 * t.lamp_watch, t, log.fn());  // left Auto mid-check
  CHECK_FALSE(c.forcing_off());
  CHECK(log.lines.back().find("Lamp check stopped") != std::string::npos);
  CHECK(c.fault() == LampFault::NONE);
}

TEST_CASE("lamp check: at most one off-check per retry period") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  uint32_t off = reach_off_check(c, t, log, 0);
  c.update(in(27.0f, 0.0f), off + 1 + t.lamp_off, t, log.fn());
  REQUIRE(c.fault() == LampFault::CANT_REACH);
  const uint32_t done = off + 1 + t.lamp_off;
  c.update(in(28.0f), done + 1, t, log.fn());
  c.update(in(28.0f), done + 2 + t.lamp_watch, t, log.fn());
  CHECK_FALSE(c.forcing_off());
  off = reach_off_check(c, t, log, done + t.lamp_retry);
  CHECK(c.forcing_off());
}

TEST_CASE("lamp check: stuck on is set by the runaway rule") {
  LampCheck c(3);
  c.set_stuck_on();
  CHECK(c.fault() == LampFault::STUCK_ON);
}

TEST_CASE("lamp check: still runs after weeks without one") {
  const Timing t = fast();
  LampCheck c(0);
  Log log;
  reach_off_check(c, t, log, 30U * 24 * HOUR_MS);
  CHECK(c.forcing_off());
}
