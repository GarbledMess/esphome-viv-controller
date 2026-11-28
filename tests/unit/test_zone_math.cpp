#include <doctest/doctest.h>

#include <cmath>

#include "zone_math.h"

using namespace esphome::viv_core;

namespace {
ZoneReading zone(float temp, float target, bool fresh = true, float min = 20.0f, float max = 40.0f) {
  return {temp, target, min, max, fresh};
}
}  // namespace

TEST_CASE("summarise_links: throttle over the last degree below max") {
  const std::vector<ZoneReading> zones{zone(30.0f, 30.0f), zone(39.5f, 30.0f), zone(41.0f, 30.0f)};
  CHECK(summarise_links(IndexSet::of({0}), zones).limit == 1.0f);
  CHECK(summarise_links(IndexSet::of({1}), zones).limit == doctest::Approx(0.5f));
  CHECK(summarise_links(IndexSet::of({2}), zones).limit == 0.0f);
  CHECK(summarise_links(IndexSet::of({0, 1}), zones).limit == doctest::Approx(0.5f));  // the tightest wins
  CHECK(summarise_links(IndexSet::of({0, 1, 2}), zones).linked == 3);
}

TEST_CASE("summarise_links: stale or missing readings") {
  const std::vector<ZoneReading> zones{zone(30.0f, 30.0f, false), zone(NAN, 30.0f)};
  CHECK_FALSE(summarise_links(IndexSet::of({0}), zones).all_fresh);
  CHECK_FALSE(summarise_links(IndexSet::of({1}), zones).all_fresh);
  CHECK(summarise_links(IndexSet(), zones).linked == 0);
  CHECK(summarise_links(IndexSet(), zones).all_fresh);
}

TEST_CASE("summarise_links: min boost band") {
  const std::vector<ZoneReading> below{zone(19.0f, 25.0f)};
  const std::vector<ZoneReading> just_above{zone(20.2f, 25.0f)};
  const std::vector<ZoneReading> clear{zone(20.6f, 25.0f)};
  CHECK(summarise_links(IndexSet::of({0}), below).any_below_min);
  CHECK_FALSE(summarise_links(IndexSet::of({0}), just_above).any_below_min);
  CHECK_FALSE(summarise_links(IndexSet::of({0}), just_above).all_above_min_band);
  CHECK(summarise_links(IndexSet::of({0}), clear).all_above_min_band);
}

TEST_CASE("regulated_value: average, coolest, hottest") {
  const std::vector<ZoneReading> zones{zone(28.0f, 30.0f), zone(32.0f, 34.0f), zone(20.0f, 22.0f, false)};
  const Regulated avg = regulated_value(IndexSet::of({0, 1, 2}), Aggregate::AVERAGE, zones);
  CHECK(avg.temp == doctest::Approx(30.0f));  // the stale zone is left out
  CHECK(avg.target == doctest::Approx(32.0f));
  CHECK(regulated_value(IndexSet::of({0, 1}), Aggregate::COOLEST, zones).temp == 28.0f);
  CHECK(regulated_value(IndexSet::of({0, 1}), Aggregate::COOLEST, zones).target == 30.0f);
  CHECK(regulated_value(IndexSet::of({0, 1}), Aggregate::HOTTEST, zones).temp == 32.0f);
  CHECK(regulated_value(IndexSet::of({0, 1}), Aggregate::HOTTEST, zones).target == 34.0f);
  CHECK(std::isnan(regulated_value(IndexSet::of({2}), Aggregate::HOTTEST, zones).temp));
  CHECK(std::isnan(regulated_value(IndexSet(), Aggregate::AVERAGE, zones).target));
}

TEST_CASE("regulated_value: a zone without a target is left out") {
  const std::vector<ZoneReading> zones{zone(28.0f, NAN), zone(31.0f, 33.0f)};
  CHECK(regulated_value(IndexSet::of({0, 1}), Aggregate::COOLEST, zones).temp == 31.0f);
}

TEST_CASE("gain_share and zone_peers") {
  const std::vector<IndexSet> links{IndexSet::of({0}), IndexSet::of({0, 1}), IndexSet::of({2}), IndexSet::of({0})};
  const std::vector<HeaterMode> modes{HeaterMode::AUTO, HeaterMode::AUTO, HeaterMode::AUTO, HeaterMode::MANUAL};
  CHECK(gain_share(0, links, modes, 3) == 2);  // zone 1: heaters 1 and 2 in Auto
  CHECK(gain_share(1, links, modes, 3) == 2);
  CHECK(gain_share(2, links, modes, 3) == 1);
  CHECK(gain_share(3, links, modes, 3) == 2);  // a Manual heater still divides by the Auto ones
  CHECK(zone_peers(0, links, modes) == IndexSet::of({1}));
  CHECK(zone_peers(1, links, modes) == IndexSet::of({0}));
  CHECK(zone_peers(2, links, modes) == IndexSet());
  CHECK(zone_peers(3, links, modes) == IndexSet::of({0, 1}));
}

TEST_CASE("clamp_target") {
  CHECK(clamp_target(30.0f, 20.0f, 40.0f) == 30.0f);
  CHECK(clamp_target(15.0f, 20.0f, 40.0f) == 20.0f);
  CHECK(clamp_target(45.0f, 20.0f, 40.0f) == 39.0f);
  CHECK(clamp_target(30.04f, 20.0f, 40.0f) == doctest::Approx(30.0f));
  CHECK(std::isnan(clamp_target(NAN, 20.0f, 40.0f)));
}

TEST_CASE("IndexSet: any size, equal sets compare and fingerprint equal") {
  IndexSet a;
  CHECK(a.empty());
  a.add(40);  // well past 8 or 32 zones
  a.add(2);
  CHECK(a.has(40));
  CHECK(a.has(2));
  CHECK_FALSE(a.has(3));
  CHECK_FALSE(a.has(-1));
  CHECK(a == IndexSet::of({2, 40}));
  CHECK(a.fingerprint() == IndexSet::of({40, 2}).fingerprint());
  CHECK(a.fingerprint() != IndexSet::of({2}).fingerprint());
  CHECK(a.intersects(IndexSet::of({40})));
  CHECK_FALSE(a.intersects(IndexSet::of({1, 39})));
}

TEST_CASE("zone math: an IndexSet from a bitmask") {
  CHECK(IndexSet::from_mask(0).empty());
  CHECK(IndexSet::from_mask(0b1001) == IndexSet::of({0, 3}));
  CHECK(IndexSet::from_mask(0x80000000U) == IndexSet::of({31}));
}
