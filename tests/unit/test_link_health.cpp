#include <doctest/doctest.h>

#include "link_health.h"

using namespace esphome::viv_core::watch;

namespace {
constexpr uint32_t S = 1000;

/// Answers over the wire every 2 s from `from` to `to`, updating as it goes.
void answer_by_wire(LinkHealth &h, uint32_t from, uint32_t to) {
  for (uint32_t t = from; t <= to; t += 2 * S) {
    h.wire_answered(t);
    h.update(t);
  }
}
}  // namespace

TEST_CASE("watcher link: no warning while the wire works, or in the first seconds") {
  LinkHealth h;
  h.begin(0);
  h.update(5 * S);
  CHECK(h.wire(5 * S) == WireState::STARTING);
  CHECK_FALSE(h.wire_down(5 * S));
  answer_by_wire(h, 6 * S, 60 * S);
  CHECK(h.wire(60 * S) == WireState::OK);
  CHECK_FALSE(h.warn());
}

TEST_CASE("watcher link: which way the wire is dead") {
  LinkHealth h;
  h.begin(0);
  CHECK(h.wire(10 * S) == WireState::SILENT);
  h.wire_bytes(10 * S);
  CHECK(h.wire(11 * S) == WireState::GARBLED);
  h.wire_unasked(11 * S);
  CHECK(h.wire(12 * S) == WireState::DEAF);
  CHECK(h.wire(21 * S) == WireState::SILENT);
}

TEST_CASE("watcher link: the warning lasts as long as the wire is down, and a minute more") {
  LinkHealth h;
  h.begin(0);
  for (uint32_t t = 0; t <= 3600 * S; t += S) {  // an hour on Wi-Fi alone
    h.wifi_answered(t);
    h.update(t);
  }
  CHECK(h.warn());
  CHECK(h.wifi(3600 * S));
  CHECK_FALSE(h.lost(3600 * S));
  answer_by_wire(h, 3601 * S, 3657 * S);
  CHECK(h.warn());
  answer_by_wire(h, 3659 * S, 3663 * S);
  CHECK_FALSE(h.warn());
}

TEST_CASE("watcher link: no contact once neither has worked for 30 s") {
  LinkHealth h;
  h.begin(0);
  CHECK_FALSE(h.lost(29 * S));
  CHECK(h.lost(30 * S));
  h.wifi_answered(31 * S);
  CHECK_FALSE(h.lost(32 * S));
  CHECK(h.lost(61 * S));
}
