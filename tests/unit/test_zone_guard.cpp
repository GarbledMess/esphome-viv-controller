#include <doctest/doctest.h>

#include <cmath>

#include "zone_guard.h"
#include "zone_probes.h"

using namespace esphome::viv_core;

namespace {
const Timing T;

ZoneState state(float temp) {
  ZoneState s{};
  s.temp = temp;
  s.fresh = true;
  s.max = 40.0f;
  s.target = 30.0f;
  s.scram_margin = 10.0f;
  s.linked = 1;
  s.only_heater = 0;
  s.linked_active = true;
  s.linked_all_off = false;
  s.scram_closed = true;
  s.lost_trips = true;
  return s;
}
}  // namespace

TEST_CASE("zone guard: over-temperature at max + margin, capped at 58 C") {
  ZoneGuard g(0);
  CHECK_FALSE(g.update(state(49.9f), 1000, T).trip);
  const Trip t = g.update(state(50.0f), 2000, T);
  CHECK(t.trip);
  CHECK(t.reason == "Zone 1 over-temperature (50.0 C)");
  auto high = state(57.0f);
  high.max = 55.0f;
  CHECK_FALSE(g.update(high, 3000, T).trip);
  high.temp = 58.0f;
  CHECK(g.update(high, 4000, T).trip);
}

TEST_CASE("zone guard: a lost probe trips after 5 minutes with an active dimmer") {
  ZoneGuard g(1);
  auto s = state(NAN);
  s.fresh = false;
  CHECK_FALSE(g.update(s, 1000, T).trip);
  CHECK_FALSE(g.update(s, 1000 + T.probe_lost_trip, T).trip);
  const Trip t = g.update(s, 1001 + T.probe_lost_trip, T);
  CHECK(t.trip);
  CHECK(t.reason == "Zone 2 probe lost for 5 min");
}

TEST_CASE("zone guard: a lost probe with no active dimmer, or one that comes back, doesn't trip") {
  ZoneGuard g(0);
  auto s = state(NAN);
  s.fresh = false;
  s.linked_active = false;
  CHECK_FALSE(g.update(s, 1000, T).trip);
  CHECK_FALSE(g.update(s, 1000 + 2 * T.probe_lost_trip, T).trip);
  s.linked_active = true;
  g.update(s, 10000, T);
  g.update(state(30.0f), 20000, T);  // back: the timer restarts
  CHECK_FALSE(g.update(s, 30000, T).trip);
  CHECK_FALSE(g.update(s, 20000 + T.probe_lost_trip, T).trip);
}

TEST_CASE("zone guard: a lost probe set not to trip is reported once, and again when it's back") {
  ZoneGuard g(1);
  auto s = state(NAN);
  s.fresh = false;
  s.lost_trips = false;
  CHECK(g.update(s, 1000, T).notice.empty());
  const Trip t = g.update(s, 1001 + T.probe_lost_trip, T);
  CHECK_FALSE(t.trip);
  CHECK(t.notice ==
        "Zone 2 probe lost for 5 min: its dimmers stay off until it reports again (SCRAM not tripped, as set)");
  CHECK(g.update(s, 2000 + T.probe_lost_trip, T).notice.empty());  // only once
  // Becoming unconfirmed later trips at once: the timer has already run.
  s.lost_trips = true;
  CHECK(g.update(s, 3000 + T.probe_lost_trip, T).trip);
  s.lost_trips = false;
  const Trip back = g.update(state(30.0f), 4000 + T.probe_lost_trip, T);
  CHECK(back.notice == "Zone 2 probe reporting again: its dimmers resume");
}

TEST_CASE("zone guard: runaway names the only linked dimmer") {
  ZoneGuard g(2);
  auto s = state(30.0f);
  s.linked_all_off = true;
  CHECK_FALSE(g.update(s, 1000, T).trip);
  s.temp = 32.5f;
  CHECK_FALSE(g.update(s, 1000 + T.runaway, T).trip);  // not yet long enough
  const Trip t = g.update(s, 1001 + T.runaway, T);
  CHECK(t.trip);
  CHECK(t.stuck_heater == 0);
  CHECK(t.reason == "Dimmer 1 stuck on: Zone 3 kept rising with it off (32.5 C)");
}

TEST_CASE("zone guard: runaway with several dimmers, and the conditions that rule it out") {
  ZoneGuard g(0);
  auto s = state(30.0f);
  s.linked_all_off = true;
  s.linked = 2;
  s.only_heater = -1;
  g.update(s, 0, T);
  s.temp = 32.5f;
  Trip t = g.update(s, 1 + T.runaway, T);
  CHECK(t.trip);
  CHECK(t.stuck_heater == -1);
  CHECK(t.reason.find("all its dimmers off") != std::string::npos);

  ZoneGuard below(0);
  s = state(25.0f);
  s.linked_all_off = true;
  below.update(s, 0, T);
  s.temp = 28.0f;  // rose 3 C but still below the 30 C target: warming from the room, not runaway
  CHECK_FALSE(below.update(s, 1 + T.runaway, T).trip);

  ZoneGuard on(0);
  s = state(30.0f);
  s.linked_all_off = true;
  on.update(s, 0, T);
  s.linked_all_off = false;  // a heater came on: the watch restarts
  on.update(s, 1000, T);
  s.linked_all_off = true;
  s.temp = 33.0f;
  CHECK_FALSE(on.update(s, 2000 + T.runaway, T).trip);
}

TEST_CASE("zone guard: a room warming slowly isn't a stuck channel; a rise from the night's low is") {
  ZoneGuard g(0);
  ZoneState s = state(31.0f);
  s.linked_all_off = true;
  uint32_t now = 0;
  const auto drift = [&](float per_hour, int minutes) {
    for (int m = 0; m < minutes; m++) {
      now += MINUTE_MS;
      s.temp += per_hour / 60.0f;
      if (g.update(s, now, T).trip)
        return true;
    }
    return false;
  };
  CHECK_FALSE(drift(1.0f, 480));   // 8 °C over a hot day
  CHECK_FALSE(drift(-6.0f, 120));  // down to 27 °C at night
  s.target = 22.0f;
  CHECK(drift(12.0f, 30));  // the channel sticks on
  CHECK(s.temp < 30.0f);
}

TEST_CASE("stuck probe: unchanged for an hour while the dimmers swing") {
  StuckProbe p;
  CHECK(p.update(30.0f, 0.2f, 0, T) == StuckProbe::Change::NONE);
  CHECK(p.update(30.0f, 0.9f, 1000, T) == StuckProbe::Change::NONE);
  CHECK(p.update(30.0f, 0.5f, 1 + T.probe_stuck, T) == StuckProbe::Change::STUCK);
  CHECK(p.stuck());
  CHECK(p.update(30.0f, 0.5f, 2 + T.probe_stuck, T) == StuckProbe::Change::NONE);
  CHECK(p.update(30.1f, 0.5f, 3 + T.probe_stuck, T) == StuckProbe::Change::UNSTUCK);
  CHECK_FALSE(p.stuck());
}

TEST_CASE("stuck probe: steady dimmers, or a changing reading, aren't stuck") {
  StuckProbe p;
  p.update(30.0f, 0.5f, 0, T);
  CHECK(p.update(30.0f, 0.6f, 1 + T.probe_stuck, T) == StuckProbe::Change::NONE);
  StuckProbe q;
  q.update(NAN, 0.1f, 0, T);
  CHECK(q.update(NAN, 0.9f, 1 + T.probe_stuck, T) == StuckProbe::Change::NONE);
}
