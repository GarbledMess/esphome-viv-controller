#include <doctest/doctest.h>

#include <cmath>

#include "box_cooling.h"

using namespace esphome::viv_core::box;

TEST_CASE("box fans: on at the set point, off once HYSTERESIS below it") {
  BoxCooling b;
  CHECK_FALSE(b.update({30.0f, 1000}, 40.0f, false).fans_on);
  CHECK(b.update({40.0f, 1000}, 40.0f, false).fans_on);
  CHECK(b.update({38.0f, 1000}, 40.0f, false).fans_on);  // inside the band: stays on
  const CoolingDecision d = b.update({37.0f, 1000}, 40.0f, false);
  CHECK_FALSE(d.fans_on);
  CHECK(d.status == "Off (box 37.0 C, on at 40.0 C)");
  CHECK_FALSE(b.update({39.0f, 1000}, 40.0f, false).fans_on);  // inside the band: stays off
}

TEST_CASE("box fans: fail on with no reading, a stale one, or no set point") {
  BoxCooling a;
  CHECK(a.update({NAN, NEVER}, 40.0f, false).status == "On (no reading from the box sensor)");
  BoxCooling b;
  CHECK_FALSE(b.update({25.0f, 1000}, 40.0f, false).fans_on);
  CHECK(b.update({25.0f, STALE_MS + 1}, 40.0f, false).fans_on);
  CHECK_FALSE(b.update({25.0f, 1000}, 40.0f, false).fans_on);  // fresh again: back to normal
  BoxCooling c;
  CHECK(c.update({25.0f, 1000}, NAN, false).fans_on);
}

TEST_CASE("box fans: always on overrides a cool box") {
  BoxCooling b;
  const CoolingDecision d = b.update({20.0f, 1000}, 40.0f, true);
  CHECK(d.fans_on);
  CHECK(d.status == "On (always on)");
  CHECK_FALSE(b.update({20.0f, 1000}, 40.0f, false).fans_on);
}

TEST_CASE("box SCRAM: only on a fresh reading at or above the SCRAM temperature") {
  BoxCooling b;
  CHECK(b.update({59.9f, 1000}, 40.0f, false, 60.0f).trip.empty());
  const CoolingDecision d = b.update({60.0f, 1000}, 40.0f, false, 60.0f);
  CHECK(d.fans_on);
  CHECK(d.trip == "Controller box at 60.0 C (box SCRAM at 60.0 C)");
  CHECK(b.update({70.0f, STALE_MS + 1}, 40.0f, false, 60.0f).trip.empty());  // stale: fans on, no trip
  CHECK(b.update({70.0f, 1000}, 40.0f, false, NAN).trip.empty());            // no SCRAM temperature
}

TEST_CASE("box SCRAM and fans: say so when the reading is the watcher's") {
  BoxCooling b;
  CHECK(b.update({30.0f, 1000, true}, 40.0f, false).status == "Off (box 30.0 C by the watcher's sensor, on at 40.0 C)");
  const CoolingDecision d = b.update({60.0f, 1000, true}, 40.0f, false, 60.0f);
  CHECK(d.status == "On (box 60.0 C by the watcher's sensor, off at 37.0 C)");
  CHECK(d.trip == "Controller box at 60.0 C by the watcher's sensor (box SCRAM at 60.0 C)");
}

TEST_CASE("box readings: a board's own sensor first, then the other board's") {
  BoxReadings r;
  CHECK(r.needs_other(0));
  CHECK(r.current(0).age_ms == NEVER);
  r.other(31.0f, 1000);
  CHECK(r.current(2000).temp == 31.0f);
  CHECK(r.current(2000).age_ms == 1000);
  CHECK(r.current(2000).borrowed);
  CHECK(std::isnan(r.to_share(2000)));  // a borrowed reading is never passed back
  r.own(35.0f, 3000);
  CHECK(r.current(4000).temp == 35.0f);
  CHECK_FALSE(r.current(4000).borrowed);
  CHECK(r.to_share(4000) == 35.0f);
}

TEST_CASE("box readings: the other board's stands in for a sensor that goes quiet, until it's back") {
  BoxReadings r;
  r.own(35.0f, 0);
  r.own(NAN, 20000);  // a failed read isn't a reading
  CHECK(r.to_share(SHARE_MS) == 35.0f);
  CHECK(std::isnan(r.to_share(SHARE_MS + 1)));
  r.other(40.0f, STALE_MS);
  CHECK(r.current(STALE_MS).temp == 35.0f);
  CHECK(r.current(STALE_MS + 1).temp == 40.0f);
  r.own(36.0f, STALE_MS + 5000);
  CHECK(r.current(STALE_MS + 5000).temp == 36.0f);
}

TEST_CASE("box readings: with neither sensor reading, nothing counts as recent") {
  BoxReadings r;
  r.other(70.0f, 0);
  r.other(NAN, 60000);
  CHECK(r.current(STALE_MS).borrowed);
  CHECK_FALSE(r.current(STALE_MS + 1).borrowed);
  CHECK(r.current(STALE_MS + 1).age_ms == NEVER);
}
