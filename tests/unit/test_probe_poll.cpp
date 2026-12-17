#include <doctest/doctest.h>

#include <cstdint>
#include <vector>

#include "probe_poll.h"
#include "timing.h"

using namespace esphome::viv_core;

namespace {
HeaterInput heater(HeaterMode mode, IndexSet links) {
  HeaterInput h;
  h.mode = mode;
  h.links = links;
  return h;
}
}  // namespace

TEST_CASE("probe polling: a zone is in use while a heater that isn't Off is linked to it") {
  const std::vector<HeaterInput> hs = {heater(HeaterMode::AUTO, IndexSet::of({0})),
                                       heater(HeaterMode::OFF, IndexSet::of({1})),
                                       heater(HeaterMode::MANUAL, IndexSet::of({2, 3}))};
  CHECK(zone_in_use(hs, 0));
  CHECK_FALSE(zone_in_use(hs, 1));  // linked, but its heater is Off
  CHECK(zone_in_use(hs, 2));
  CHECK(zone_in_use(hs, 3));
  CHECK_FALSE(zone_in_use(hs, 4));  // no link at all
  CHECK_FALSE(zone_in_use({}, 0));
}

TEST_CASE("probe polling: a probe a heater uses is tried on every poll") {
  CHECK(offline_skip_updates(true, 5 * SECOND_MS, MINUTE_MS) == 0);
}

TEST_CASE("probe polling: an unused slot is tried about once per retry period") {
  // 5 s polls, 60 s retry: skip 11, try on the 12th
  CHECK(offline_skip_updates(false, 5 * SECOND_MS, MINUTE_MS) == 11);
  CHECK(offline_skip_updates(false, 10 * SECOND_MS, MINUTE_MS) == 5);
}

TEST_CASE("probe polling: never skips below one poll") {
  CHECK(offline_skip_updates(false, MINUTE_MS, MINUTE_MS) == 0);
  CHECK(offline_skip_updates(false, 2 * MINUTE_MS, MINUTE_MS) == 0);
}

TEST_CASE("probe polling: no interval or no polling skips nothing") {
  CHECK(offline_skip_updates(false, 0, MINUTE_MS) == 0);
  CHECK(offline_skip_updates(false, UINT32_MAX, MINUTE_MS) == 0);
}

TEST_CASE("probe polling: a huge retry period is capped") {
  CHECK(offline_skip_updates(false, 1, UINT32_MAX) == UINT16_MAX);
}
