#include <doctest/doctest.h>

#include "watch_logic.h"

using namespace esphome::viv_core::watch;

namespace {
const WatchTiming T;
std::vector<WatchedZone> zones(float t1, uint32_t age1 = 1000) {
  return {{true, age1, t1, 57.0f}, {true, 1000, 30.0f, 52.0f}, {false, NEVER, NAN, 48.0f}};
}
}  // namespace

TEST_CASE("watcher: allows heating once every watched probe and the bus have been heard") {
  WatchLogic w;
  WatchDecision d = w.update(zones(30.0f, NEVER), NEVER, false, nullptr);
  CHECK_FALSE(d.allow);
  CHECK(d.status == "Waiting for zone 1 probe");
  d = w.update(zones(30.0f), NEVER, false, nullptr);
  CHECK(d.status == "Waiting for the bus");
  d = w.update(zones(30.0f), 500, false, nullptr);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating");
}

TEST_CASE("watcher: a zone at its cut-off cuts and latches") {
  WatchLogic w;
  std::string cut;
  WatchDecision d = w.update(zones(57.0f), 500, false, &cut);
  CHECK_FALSE(d.allow);
  CHECK(cut == "Zone 1 at 57.0 C (watcher cut-off 57.0 C)");
  d = w.update(zones(30.0f), 500, false, &cut);
  CHECK_FALSE(d.allow);  // latched
  CHECK(cut.empty());    // reported once
  CHECK(d.status == "Cut: Zone 1 at 57.0 C (watcher cut-off 57.0 C) (press Reset watcher)");
  w.reset();
  CHECK(w.update(zones(30.0f), 500, false, nullptr).allow);
}

TEST_CASE("watcher: silent probe, quiet bus, proof test, latched before a restart") {
  WatchLogic a;
  std::string cut;
  a.update(zones(30.0f, T.probe_silent + 1), 500, false, &cut);
  CHECK(cut == "Zone 1 probe silent for 10 minutes");
  WatchLogic b;
  b.update(zones(30.0f), T.bus_quiet + 1, false, &cut);
  CHECK(cut.find("Bus quiet") == 0);
  WatchLogic c;
  const WatchDecision d = c.update(zones(30.0f), 500, true, nullptr);
  CHECK_FALSE(d.allow);
  CHECK(d.status == "Open for the proof test");
  WatchLogic e;
  e.set_tripped(true);
  CHECK(e.update(zones(30.0f), 500, false, nullptr).status == "Cut: latched before a restart (press Reset watcher)");
}

TEST_CASE("watcher: unwatched zones are ignored") {
  WatchLogic w;
  auto z = zones(30.0f);
  z[2].temp = 70.0f;
  z[2].age_ms = 1000;
  CHECK(w.update(z, 500, false, nullptr).allow);
}

TEST_CASE("watcher: the controller box sensor is watched like a named zone") {
  auto with_box = [](float t, uint32_t age) {
    auto z = zones(30.0f);
    WatchedZone box{true, age, t, 60.0f};
    box.name = "Controller box";
    z.push_back(box);
    return z;
  };
  WatchLogic w;
  CHECK(w.update(with_box(NAN, NEVER), 500, false, nullptr).status == "Waiting for controller box sensor");
  CHECK(w.update(with_box(35.0f, 1000), 500, false, nullptr).allow);
  std::string cut;
  w.update(with_box(60.0f, 1000), 500, false, &cut);
  CHECK(cut == "Controller box at 60.0 C (watcher cut-off 60.0 C)");
  WatchLogic s;
  s.update(with_box(35.0f, T.probe_silent + 1), 500, false, &cut);
  CHECK(cut == "Controller box sensor silent for 10 minutes");
  WatchLogic off;  // not watched: ignored even when hot
  auto z = with_box(80.0f, 1000);
  z.back().watched = false;
  CHECK(off.update(z, 500, false, nullptr).allow);
}
