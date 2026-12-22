#include <doctest/doctest.h>

#include <string>
#include <vector>

#include "zone_list.h"

using namespace esphome::viv_core;

namespace {
ZoneDef zone(const char *name, uint8_t address, float min = 20.0f, float max = 40.0f) {
  ZoneDef z;
  z.name = name;
  z.probes = {address};
  z.min = min;
  z.max = max;
  return z;
}

/// Records what a publisher hears.
struct Heard : ListPublisher {
  std::vector<std::string> said;
  void added(uint16_t id) override { this->said.push_back("added " + std::to_string(id)); }
  void changed(uint16_t id) override { this->said.push_back("changed " + std::to_string(id)); }
  void removed(uint16_t id) override { this->said.push_back("removed " + std::to_string(id)); }
};
}  // namespace

TEST_CASE("zone list: ids are stable and never reused") {
  ZoneList l(4);
  uint16_t a = 0;
  uint16_t b = 0;
  uint16_t c = 0;
  REQUIRE(l.add(zone("Hot end", 1), &a).empty());
  REQUIRE(l.add(zone("Cool end", 2), &b).empty());
  CHECK(a == 1);
  CHECK(b == 2);
  REQUIRE(l.remove(a).empty());
  REQUIRE(l.add(zone("Basking", 3), &c).empty());
  CHECK(c == 3);  // not 1 again
  CHECK(l.index_of(b) == 0);
  CHECK(l.index_of(c) == 1);
  CHECK(l.index_of(a) == -1);
  CHECK(l.next_id() == 4);
}

TEST_CASE("zone list: a stored zone keeps its id when loaded") {
  ZoneList l;
  ZoneDef z = zone("Hot end", 1);
  z.id = 5;
  REQUIRE(l.add(z).empty());
  CHECK(l.find(5) != nullptr);
  CHECK(l.next_id() == 6);
  z.id = 5;
  z.probes = {2};
  z.name = "Other";
  CHECK(l.add(z) == "zone id 5 is in use");
}

TEST_CASE("zone list: what a zone may be") {
  ZoneList l;
  REQUIRE(l.add(zone("Hot end", 1)).empty());
  CHECK(l.add(zone("  ", 2)) == "a zone needs a name");
  CHECK(l.add(zone("hot END", 2)) == "there's already a zone called Hot end");
  CHECK(l.add(zone("Cool end", 1)) == "probe 1 is already Hot end's");
  CHECK(l.add(zone("Cool end", 0)) == "the probe address must be 1–247");
  CHECK(l.add(zone("Cool end", 248)) == "the probe address must be 1–247");
  CHECK(l.add(zone("Cool end", 2, 4.0f)) == "min must be 5–50 °C");
  CHECK(l.add(zone("Cool end", 2, 20.0f, 56.0f)) == "max must be 20–55 °C");
  CHECK(l.add(zone("Cool end", 2, 30.0f, 30.5f)) == "max must be at least 1 °C above min");
  CHECK(l.add(zone("A name far too long for a zone", 2)) == "the name must be 1–24 ordinary characters");
  CHECK(l.add(zone(" Cool end ", 2)).empty());
  CHECK(l.zones()[1].name == "Cool end");  // trimmed
}

TEST_CASE("zone list: at most MAX_ZONES") {
  ZoneList l;
  for (int i = 0; i < MAX_ZONES; i++)
    REQUIRE(l.add(zone(("Z" + std::to_string(i)).c_str(), static_cast<uint8_t>(i + 1))).empty());
  CHECK(l.add(zone("One more", 100)) == "there are already 16 zones, the most there can be");
}

TEST_CASE("zone list: editing keeps the id; the zone may keep its own name and address") {
  ZoneList l;
  uint16_t a = 0;
  REQUIRE(l.add(zone("Hot end", 1), &a).empty());
  REQUIRE(l.add(zone("Cool end", 2)).empty());
  ZoneDef z = *l.find(a);
  z.max = 45.0f;
  CHECK(l.update(z).empty());
  CHECK(l.find(a)->max == 45.0f);
  z.probes = {2};
  CHECK(l.update(z) == "probe 2 is already Cool end's");
  z.id = 99;
  CHECK(l.update(z) == "there's no such zone");
}

TEST_CASE("zone list: dimmer links by id; removing a zone drops every link to it") {
  ZoneList l(4);
  uint16_t a = 0;
  uint16_t b = 0;
  uint16_t c = 0;
  REQUIRE(l.add(zone("A", 1), &a).empty());
  REQUIRE(l.add(zone("B", 2), &b).empty());
  REQUIRE(l.add(zone("C", 3), &c).empty());
  CHECK(l.set_links(0, {a, c, a}).empty());
  CHECK(l.links(0) == std::vector<uint16_t>{a, c});  // duplicates dropped
  CHECK(l.set_links(1, {a}).empty());
  CHECK(l.set_links(2, {b}).empty());
  CHECK(l.set_links(3, {42}) == "there's no zone 42");
  CHECK(l.set_links(4, {a}) == "there's no such dimmer");
  CHECK(l.link_indices(0) == IndexSet::of({0, 2}));
  std::vector<int> unlinked;
  REQUIRE(l.remove(a, &unlinked).empty());
  CHECK(unlinked == std::vector<int>{0, 1});
  CHECK(l.links(0) == std::vector<uint16_t>{c});
  CHECK(l.links(1).empty());
  CHECK(l.link_indices(0) == IndexSet::of({1}));  // C has moved up
  CHECK(l.link_indices(2) == IndexSet::of({0}));
  CHECK(l.remove(a) == "there's no such zone");
}

TEST_CASE("zone list: publishers hear of every change, after it's made") {
  ZoneList l;
  Heard heard;
  l.add_publisher(&heard);
  uint16_t a = 0;
  REQUIRE(l.add(zone("A", 1), &a).empty());
  ZoneDef z = *l.find(a);
  z.name = "Renamed";
  REQUIRE(l.update(z).empty());
  CHECK_FALSE(l.add(zone("A", 1)).empty());  // refused: nothing to hear
  REQUIRE(l.remove(a).empty());
  CHECK(heard.said == std::vector<std::string>{"added 1", "changed 1", "removed 1"});
}

TEST_CASE("zone list: several probes in a zone") {
  ZoneList l(1);
  uint16_t a = 0;
  ZoneDef z = zone("Hot end", 2);
  z.probes = {2, 5, 7};
  CHECK(l.add(z, &a).empty());
  CHECK(l.by_address(5)->id == a);
  CHECK(l.add(zone("Cool end", 7)) == "probe 7 is already Hot end's");
  z = *l.find(a);
  z.probes = {2, 2};
  CHECK(l.update(z) == "probe 2 is there twice");
  z.probes = {};
  CHECK(l.update(z) == "a zone needs a probe");
  z.probes = {2, 3, 4, 5, 6, 7, 8, 9, 10};
  CHECK(l.update(z) == "a zone can have 8 probes at most");
  z.probes = {2, 5};
  z.rules.heat = {ProbePick::ONE, 7};
  CHECK(l.update(z) == "probe 7 isn't one of this zone's");
  z.rules.heat.address = 5;
  CHECK(l.update(z).empty());
  CHECK(l.find(a)->rules.heat.address == 5);
  CHECK(l.by_address(7) == nullptr);
}

TEST_CASE("zone list: probes across every zone are limited to what the bus can poll in time") {
  ZoneList l(1);
  ZoneDef z = zone("One", 2);
  z.probes = {2, 3, 4, 5, 6, 7, 8, 9};
  CHECK(l.add(z).empty());
  z.name = "Two";
  z.probes = {10, 11, 12, 13, 14, 15, 16, 17};
  CHECK(l.add(z).empty());
  CHECK(l.add(zone("Three", 18)) == "zones can have 16 probes between them at most");
}
