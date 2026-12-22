#include <doctest/doctest.h>

#include "watch_logic.h"

using namespace esphome::viv_core::watch;

namespace {
const WatchTiming T;

WatchedZone probe(const char *name, float temp, uint32_t age = 1000, float cut_off = 57.0f) {
  WatchedZone z;
  z.name = name;
  z.age_ms = age;
  z.temp = temp;
  z.cut_off = cut_off;
  return z;
}

std::vector<WatchedZone> zones(float t1, uint32_t age1 = 1000) {
  return {probe("Hot end", t1, age1, 57.0f), probe("Cool end", 30.0f, 1000, 52.0f)};
}
}  // namespace

TEST_CASE("watcher: allows heating once every watched probe and the bus have been heard") {
  WatchLogic w;
  WatchDecision d = w.update(zones(30.0f, NEVER), NEVER, false, nullptr);
  CHECK_FALSE(d.allow);
  CHECK(d.status == "Waiting for Hot end probe");
  CHECK_FALSE(w.running());
  d = w.update(zones(30.0f), NEVER, false, nullptr);
  CHECK(d.status == "Waiting for the bus");
  d = w.update(zones(30.0f), 500, false, nullptr);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating");
  CHECK(w.running());
}

TEST_CASE("watcher: with no probe to watch it allows heating without the bus") {
  WatchLogic w;
  const WatchDecision d = w.update({}, NEVER, false, nullptr);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating");
  // Never watched a probe: a bus that stops doesn't matter.
  CHECK(w.update({}, T.bus_quiet + 1, false, nullptr).allow);
}

TEST_CASE("watched set: a vivarium unplugged with its dimmers Off cuts nothing, and gets 10 min when they're back") {
  WatchSet set;
  WatchLogic logic;
  WatchConfig on;
  on.probes = {{1, "Hot end", 57.0f}};
  WatchConfig off = on;
  off.probes[0].may_be_silent = true;
  set.load(on);
  set.heard(1, 30.0f, 50.0f, 1000);
  REQUIRE(logic.update(set.zones(1500), 500, false, nullptr).allow);
  set.apply(off, 2000, true);
  set.heard(1, 57.5f, 50.0f, 2500);  // still held to its cut-off
  CHECK_FALSE(logic.update(set.zones(2600), 100, false, nullptr).allow);
  logic.reset();
  set.heard(1, 30.0f, 50.0f, 3000);
  const uint32_t later = 3000 + 3 * T.probe_silent;
  CHECK(logic.update(set.zones(later), 3 * T.probe_silent, false, nullptr).allow);
  set.apply(on, later, true);
  CHECK(logic.update(set.zones(later + 1000), 500, false, nullptr).allow);
  CHECK_FALSE(logic.update(set.zones(later + T.probe_silent + 1), 500, false, nullptr).allow);
}

TEST_CASE("watcher: a zone at its cut-off cuts and latches") {
  WatchLogic w;
  std::string cut;
  WatchDecision d = w.update(zones(57.0f), 500, false, &cut);
  CHECK_FALSE(d.allow);
  CHECK(cut == "Hot end at 57.0 C (watcher cut-off 57.0 C)");
  d = w.update(zones(30.0f), 500, false, &cut);
  CHECK_FALSE(d.allow);  // latched
  CHECK(cut.empty());    // reported once
  CHECK(d.status == "Cut: Hot end at 57.0 C (watcher cut-off 57.0 C) (press Reset watcher)");
  w.reset();
  CHECK(w.update(zones(30.0f), 500, false, nullptr).allow);
}

TEST_CASE("watcher: silent probe, quiet bus, proof test, latched before a restart") {
  WatchLogic a;
  std::string cut;
  a.update(zones(30.0f, T.probe_silent + 1), 500, false, &cut);
  CHECK(cut == "Hot end probe silent for 10 minutes");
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

TEST_CASE("watcher: a held probe counts only for its cut-off") {
  auto held = [](float t, uint32_t age) {
    WatchedZone z = probe("Old zone", t, age);
    z.held = true;
    return std::vector<WatchedZone>{z};
  };
  WatchLogic w;
  CHECK(w.update(held(30.0f, T.probe_silent + 1), 500, false, nullptr).allow);  // silence doesn't cut
  CHECK(w.update(held(NAN, NEVER), 500, false, nullptr).allow);                 // nor does never hearing it
  std::string cut;
  CHECK_FALSE(w.update(held(57.5f, 1000), 500, false, &cut).allow);
  CHECK(cut == "Old zone at 57.5 C (watcher cut-off 57.0 C)");
}

TEST_CASE("watcher: the controller box sensor is optional, and cuts only at its cut-off") {
  auto with_box = [](float t, uint32_t age) {
    auto z = zones(30.0f);
    WatchedZone box = probe("Controller box", t, age, 60.0f);
    box.probe = false;
    z.push_back(box);
    return z;
  };
  WatchLogic w;
  std::string cut;
  // Not fitted, or not answering yet: heating isn't held up, and the state says so.
  WatchDecision d = w.update(with_box(NAN, NEVER), 500, false, &cut);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating (no box sensor reading)");
  d = w.update(with_box(35.0f, 1000), 500, false, &cut);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating");
  // It stops answering: no cut, even if its last reading was hot.
  d = w.update(with_box(70.0f, T.probe_silent + 1), 500, false, &cut);
  CHECK(d.allow);
  CHECK(d.status == "Allowing heating (no box sensor reading)");
  CHECK(cut.empty());
  // A probe is still waited for without it.
  WatchLogic p;
  auto unheard = with_box(NAN, NEVER);
  unheard[0].age_ms = NEVER;
  CHECK(p.update(unheard, 500, false, nullptr).status == "Waiting for Hot end probe");
  w.update(with_box(60.0f, 1000), 500, false, &cut);
  CHECK(cut == "Controller box at 60.0 C (watcher cut-off 60.0 C)");
  // By the controller's sensor it counts the same, and the state says whose it is.
  WatchLogic borrowed;
  std::vector<WatchedZone> z = with_box(35.0f, 1000);
  z.back().borrowed = true;
  CHECK(borrowed.update(z, 500, false, nullptr).status == "Allowing heating (box reading from the controller)");
  z.back().temp = 60.0f;
  CHECK_FALSE(borrowed.update(z, 500, false, nullptr).allow);
  // The box alone needs no bus.
  WatchLogic alone;
  WatchedZone box = probe("Controller box", 35.0f);
  box.probe = false;
  CHECK(alone.update({box}, NEVER, false, nullptr).allow);
}

// ---------------------------------------------------------------------------
// The watched set: settings from the controller, and the hold-off
// ---------------------------------------------------------------------------
namespace {
WatchConfig config(std::vector<WatchProbe> probes) {
  WatchConfig c;
  c.probes = std::move(probes);
  return c;
}

/// One decision with the set as it stands.
WatchDecision decide(WatchLogic &logic, WatchSet &set, uint32_t now, uint32_t bus_age = 500,
                     std::string *cut = nullptr) {
  set.expire(now);
  return logic.update(set.zones(now), bus_age, false, cut);
}
}  // namespace

TEST_CASE("watched set: no dimmer linked anywhere, so heating is allowed without the bus") {
  WatchSet set;
  WatchLogic logic;
  set.load(config({}));
  CHECK(decide(logic, set, 1000, NEVER).allow);
}

TEST_CASE("watched set: one linked probe heard allows heating; silent for 10 min it cuts") {
  WatchSet set;
  WatchLogic logic;
  set.load(config({{1, "Hot end", 57.0f}}));
  CHECK(decide(logic, set, 1000, NEVER).status == "Waiting for Hot end probe");
  CHECK_FALSE(set.heard(9, 30.0f, 50.0f, 2000));  // not watched: ignored
  CHECK(set.heard(1, 30.0f, 50.0f, 2000));
  CHECK(decide(logic, set, 2500).allow);
  std::string cut;
  CHECK(decide(logic, set, 2000 + T.probe_silent, 500, &cut).allow);
  CHECK_FALSE(decide(logic, set, 2001 + T.probe_silent, 500, &cut).allow);
  CHECK(cut == "Hot end probe silent for 10 minutes");
}

TEST_CASE("watched set: a push removing a heard probe keeps it watched through the hold-off") {
  WatchSet set;
  WatchLogic logic;
  set.load(config({{1, "Hot end", 57.0f}, {2, "Cool end", 52.0f}}));
  set.heard(1, 30.0f, 50.0f, 1000);
  set.heard(2, 30.0f, 50.0f, 1000);
  REQUIRE(decide(logic, set, 1500).allow);

  const uint32_t pushed = 60000;
  set.apply(config({{2, "Cool end", 52.0f}}), pushed, logic.running());
  CHECK(set.config().probes.size() == 1);  // stored settings: as sent
  REQUIRE(set.entries().size() == 2);      // but probe 1 is still watched
  CHECK(set.entries()[1].held);

  // Still cut for during the hold-off, even with its zone hot...
  set.heard(1, 58.0f, 50.0f, pushed + 1000);
  set.heard(2, 30.0f, 50.0f, pushed + 1000);
  std::string cut;
  CHECK_FALSE(decide(logic, set, pushed + 1000, 500, &cut).allow);
  CHECK(cut == "Hot end at 58.0 C (watcher cut-off 57.0 C)");

  // ...and a second push doesn't restart or end its hold-off.
  logic.reset();
  set.heard(1, 30.0f, 50.0f, pushed + 2000);
  set.apply(config({{2, "Cool end", 52.0f}}), pushed + 3000, logic.running());
  REQUIRE(set.entries().size() == 2);
  CHECK(set.entries()[1].held_until == pushed + T.hold_off);

  // Once the hold-off is over it's gone.
  set.heard(2, 30.0f, 50.0f, pushed + T.hold_off);
  CHECK(decide(logic, set, pushed + T.hold_off).allow);
  CHECK(set.entries().size() == 1);
}

TEST_CASE("watched set: a removed probe that's silent or never heard is dropped at once") {
  WatchSet set;
  set.load(config({{1, "Hot end", 57.0f}, {2, "Cool end", 52.0f}}));
  set.heard(1, 30.0f, 50.0f, 1000);
  set.apply(config({}), 1000 + T.probe_silent + 1, true);
  CHECK(set.entries().empty());
}

TEST_CASE("watched set: a probe put back during its hold-off is watched normally again") {
  WatchSet set;
  set.load(config({{1, "Hot end", 57.0f}}));
  set.heard(1, 30.0f, 50.0f, 1000);
  set.apply(config({}), 2000, true);
  REQUIRE(set.entries().size() == 1);
  set.apply(config({{1, "Hot end", 50.0f}}), 3000, true);
  REQUIRE(set.entries().size() == 1);
  CHECK_FALSE(set.entries()[0].held);
  CHECK(set.entries()[0].probe.cut_off == 50.0f);
  CHECK(set.entries()[0].heard);  // what it last said is kept
}

TEST_CASE("watched set: a probe added while running gets the silence allowance") {
  WatchSet set;
  WatchLogic logic;
  set.load(config({}));
  REQUIRE(decide(logic, set, 1000).allow);
  set.apply(config({{4, "Basking", 50.0f}}), 2000, logic.running());
  CHECK(decide(logic, set, 3000).allow);  // not held up waiting for it
  std::string cut;
  CHECK_FALSE(decide(logic, set, 2001 + T.probe_silent, 500, &cut).allow);
  CHECK(cut == "Basking probe silent for 10 minutes");
}

TEST_CASE("watched set: a probe added at start-up must be heard first") {
  WatchSet set;
  WatchLogic logic;
  set.load(config({{1, "Hot end", 57.0f}}));
  CHECK_FALSE(decide(logic, set, 1000).allow);  // still waiting
  set.apply(config({{1, "Hot end", 57.0f}, {2, "Cool end", 52.0f}}), 2000, logic.running());
  set.heard(1, 30.0f, 50.0f, 2500);
  CHECK(decide(logic, set, 3000).status == "Waiting for Cool end probe");
}

TEST_CASE("watched set: cut-offs over 58 °C are clamped, bad entries dropped") {
  WatchSet set;
  set.apply(config({{1, "Hot end", 70.0f}, {1, "Again", 40.0f}, {0, "No address", 40.0f}, {3, "Low", 1.0f}}), 1000,
            true);
  REQUIRE(set.config().probes.size() == 2);
  CHECK(set.config().probes[0].cut_off == CUT_OFF_MAX);
  CHECK(set.config().probes[1].cut_off == CUT_OFF_RAW_MIN);
  CHECK(CUT_OFF_MAX == 58.0f);
}

TEST_CASE("watched set: the stored settings apply again after a restart") {
  WatchSet before;
  before.apply(config({{2, "Cool end", 52.0f}, {1, "Hot end", 57.0f}}), 1000, true);
  const WatchConfig stored = before.config();  // what the watcher keeps in flash
  WatchSet after;
  WatchLogic logic;
  after.load(stored);
  CHECK(fingerprint(after.config()) == fingerprint(before.config()));
  REQUIRE(after.entries().size() == 2);
  CHECK(after.entries()[0].probe.address == 1);  // by address
  CHECK(decide(logic, after, 100, NEVER).status == "Waiting for Hot end probe, Cool end probe");
}
