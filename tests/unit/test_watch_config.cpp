#include <doctest/doctest.h>

#include <cmath>

#include "watch_config.h"
#include "zone_list.h"

using namespace esphome::viv_core;
using namespace esphome::viv_core::watch;

namespace {
ZoneDef zone(const char *name, uint8_t address, float max) {
  ZoneDef z;
  z.name = name;
  z.probes = {address};
  z.min = 18.0f;
  z.max = max;
  return z;
}
}  // namespace

TEST_CASE("watch config: the default cut-off is 2 °C above the zone's SCRAM point, at most 58 °C") {
  // The old fixed defaults (57, 52, 48 °C) were the starting zones' max (45, 40, 36) + the
  // default 10 °C SCRAM margin + 2: the default keeps that.
  CHECK(default_cut_off(45.0f, 10.0f) == 57.0f);
  CHECK(default_cut_off(40.0f, 10.0f) == 52.0f);
  CHECK(default_cut_off(36.0f, 10.0f) == 48.0f);
  CHECK(default_cut_off(55.0f, 10.0f) == 58.0f);  // SCRAM capped at 58, the watcher too
  CHECK(default_cut_off(20.0f, 2.0f) == 25.0f);   // never below the minimum
  CHECK(clamp_cut_off(NAN) == CUT_OFF_MAX);
  CHECK(clamp_box_cut_off(90.0f) == BOX_CUT_OFF_MAX);
}

TEST_CASE("watch config: only the probes of zones a dimmer heats are watched") {
  ZoneList l(4);
  uint16_t hot = 0;
  uint16_t cool = 0;
  uint16_t spare = 0;
  REQUIRE(l.add(zone("Hot end", 1, 45.0f), &hot).empty());
  REQUIRE(l.add(zone("Cool end", 2, 40.0f), &cool).empty());
  REQUIRE(l.add(zone("Spare probe", 3, 36.0f), &spare).empty());
  CHECK(config_from_zones(l, 10.0f, 65.0f).probes.empty());  // nothing heated: nothing watched

  REQUIRE(l.set_links(0, {hot}).empty());
  REQUIRE(l.set_links(2, {cool, hot}).empty());
  REQUIRE(l.set_watch_cut(cool, 50.0f).empty());
  const WatchConfig c = config_from_zones(l, 10.0f, 65.0f);
  REQUIRE(c.probes.size() == 2);
  CHECK(c.probes[0].address == 1);
  CHECK(c.probes[0].zone == "Hot end");
  CHECK(c.probes[0].cut_off == 57.0f);  // its default
  CHECK(c.probes[1].zone == "Cool end");
  CHECK(c.probes[1].cut_off == 50.0f);  // its own
  CHECK(c.box_cut_off == 65.0f);
}

TEST_CASE("watch config: the fingerprint follows every setting") {
  WatchConfig a;
  a.probes = {{1, "Hot end", 57.0f}};
  WatchConfig b = a;
  CHECK(fingerprint(a) == fingerprint(b));
  b.probes[0].cut_off = 56.5f;
  CHECK(fingerprint(a) != fingerprint(b));
  b = a;
  b.probes[0].zone = "Hot End";
  CHECK(fingerprint(a) != fingerprint(b));
  b = a;
  b.box_cut_off = 60.0f;
  CHECK(fingerprint(a) != fingerprint(b));
  b = a;
  b.probes.clear();
  CHECK(fingerprint(a) != fingerprint(b));
}

TEST_CASE("watch config: kept in flash and read back the same (it persists across a restart)") {
  WatchConfig c;
  c.probes = {{2, "Cool end", 52.0f}, {1, "A zone with a long name that won't fit", 56.3f}};
  c.box_cut_off = 62.5f;
  const WatchRecord r = to_record(c);
  WatchConfig back;
  REQUIRE(from_record(r, back));
  REQUIRE(back.probes.size() == 2);
  CHECK(back.probes[0].address == 1);
  CHECK(back.probes[0].zone == "A zone with a long name ");
  CHECK(back.probes[1].cut_off == 52.0f);
  CHECK(back.box_cut_off == 62.5f);
  CHECK(fingerprint(back) == fingerprint(sanitised(c)));

  WatchRecord junk{};
  WatchConfig untouched;
  untouched.box_cut_off = 50.0f;
  CHECK_FALSE(from_record(junk, untouched));
  CHECK(untouched.box_cut_off == 50.0f);
}

TEST_CASE("zone list: a watcher cut-off of its own must fit the zone") {
  ZoneList l(1);
  uint16_t id = 0;
  REQUIRE(l.add(zone("Hot end", 1, 45.0f), &id).empty());
  CHECK(l.set_watch_cut(id, 60.0f) == "the watcher cut-off must be 25–58 °C");
  CHECK(l.set_watch_cut(id, 45.0f) == "the watcher cut-off must be above the zone's max (45.0 °C)");
  CHECK(l.set_watch_cut(99, 50.0f) == "there's no such zone");
  REQUIRE(l.set_watch_cut(id, 50.0f).empty());
  // Editing the zone keeps it, and the max can't be raised to meet it.
  ZoneDef edit = zone("Hot end", 1, 48.0f);
  edit.id = id;
  REQUIRE(l.update(edit).empty());
  CHECK(l.find(id)->watch_cut == 50.0f);
  edit.max = 50.0f;
  CHECK(l.update(edit) == "max must be below its watcher cut-off (50.0 °C): change that first");
  REQUIRE(l.set_watch_cut(id, NAN).empty());  // back to the default
  CHECK(l.update(edit).empty());
  // One loaded from flash that no longer fits is dropped, not the zone.
  ZoneDef stored = zone("Cool end", 2, 40.0f);
  stored.watch_cut = 30.0f;
  uint16_t cool = 0;
  REQUIRE(l.add(stored, &cool).empty());
  CHECK(std::isnan(l.find(cool)->watch_cut));
}

TEST_CASE("watch config: every probe of a zone is watched, one that others stand in for only for its cut-off") {
  ZoneList l(1);
  uint16_t id = 0;
  ZoneDef z = zone("A name of twenty-four chr", 2, 40.0f);
  z.name = "Basking end of the viv";
  z.probes = {2, 5};
  REQUIRE(l.add(z, &id).empty());
  REQUIRE(l.set_links(0, {id}).empty());
  WatchConfig c = config_from_zones(l, 10.0f, 65.0f);
  REQUIRE(c.probes.size() == 2);
  CHECK(c.probes[0].zone == "Basking end of the vi #2");
  CHECK(c.probes[1].cut_off == c.probes[0].cut_off);
  c = config_from_zones(l, 10.0f, 65.0f, {5});
  REQUIRE(c.probes.size() == 2);
  CHECK_FALSE(c.probes[0].may_be_silent);
  CHECK(c.probes[1].may_be_silent);
  WatchConfig back;
  REQUIRE(from_record(to_record(c), back));
  CHECK(back.probes[1].may_be_silent);
}

TEST_CASE("watch config: a probe the zone's SCRAM doesn't follow is held to 58 °C, unless a cut-off is set") {
  ZoneDef z = zone("Viv", 2, 35.0f);
  z.probes = {2, 5};
  CHECK(probe_cut_off(z, 5, 10.0f) == 47.0f);  // the hottest counts: either could be it
  z.rules.scram = {ProbePick::ONE, 2};
  CHECK(probe_cut_off(z, 2, 10.0f) == 47.0f);
  CHECK(probe_cut_off(z, 5, 10.0f) == 58.0f);
  z.rules.scram = {ProbePick::COOLEST, 0};
  CHECK(probe_cut_off(z, 2, 10.0f) == 58.0f);
  z.watch_cut = 50.0f;
  CHECK(probe_cut_off(z, 5, 10.0f) == 50.0f);
}

TEST_CASE("watch config: a long name is never cut in the middle of a character") {
  ZoneDef z = zone("Serre tropicale c\xC3\xB4t\xC3\xA9", 2, 35.0f);
  z.probes = {2, 5};
  CHECK(watch_name(z, 2) == "Serre tropicale c\xC3\xB4t #2");
}
