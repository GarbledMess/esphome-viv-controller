#include <doctest/doctest.h>

#include <cmath>

#include "calibration.h"
#include "sim.h"
#include "watch_config.h"
#include "zone_list.h"

using namespace esphome::viv_core;
using sim::Vivarium;

TEST_CASE("calibration: added to the reading, but never hides a probe near the top of its range") {
  CHECK(corrected_temp(27.3f, -2.1f) == doctest::Approx(25.2f));
  CHECK(corrected_temp(57.9f, -3.0f) == doctest::Approx(54.9f));
  CHECK(corrected_temp(58.0f, -20.0f) == 58.0f);
  CHECK(corrected_temp(58.0f, 3.0f) == 61.0f);
  CHECK(std::isnan(corrected_temp(NAN, 3.0f)));
  CHECK(corrected_humidity(97.0f, 5.0f) == 100.0f);
  CHECK(corrected_humidity(3.0f, -5.0f) == 0.0f);
  CHECK(std::isnan(corrected_humidity(NAN, 5.0f)));
}

TEST_CASE("calibration: up to 20 °C and 50 % either way") {
  CHECK(check_probe_offset({-20.0f, 50.0f}).empty());
  CHECK_FALSE(check_probe_offset({20.1f, 0.0f}).empty());
  CHECK_FALSE(check_probe_offset({0.0f, -50.1f}).empty());
  CHECK_FALSE(check_probe_offset({NAN, 0.0f}).empty());
  CHECK_FALSE(check_probe_offset({0.0f, NAN}).empty());
}

TEST_CASE("calibration: heating holds the corrected temperature") {
  Vivarium v;
  v.ctl->set_probe_offset(1, {3.0f, 0.0f});  // it reads 3 °C low
  v.run(1800);
  CHECK(v.temp[0] == doctest::Approx(27.0f).epsilon(0.03));  // 30 °C really
  CHECK(v.ctl->zone_probes(0).now().heat == doctest::Approx(30.0f).epsilon(0.03));
  CHECK(v.temp[1] == doctest::Approx(30.0f).epsilon(0.03));  // the others are as they were
}

TEST_CASE("calibration: SCRAM trips on the corrected temperature") {
  Vivarium v;
  v.in.heaters[0].mode = HeaterMode::MANUAL;
  v.run(60);
  v.temp[0] = 44.0f;  // under max + margin as it reads
  v.run(10);
  CHECK_FALSE(v.ctl->scram_latched());
  v.ctl->set_probe_offset(1, {20.0f, 0.0f});
  v.run(2);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason.find("over-temperature") != std::string::npos);
}

TEST_CASE("calibration: a probe that says 58 °C trips SCRAM whatever its correction") {
  Vivarium v;
  v.ctl->set_probe_offset(1, {-20.0f, 0.0f});
  v.run(60);
  v.temp[0] = 60.0f;
  v.run(6);
  CHECK(v.ctl->scram_latched());
}

TEST_CASE("calibration: changing it isn't taken for a dimmer stuck on") {
  Vivarium v;
  v.run(60);
  v.in.zones[0].scheduled = 18.5f;  // below the room: lamp off, zone above its target
  v.temp[0] = 24.0f;
  v.run(1200);
  REQUIRE(v.setting[0] == 0.0f);
  v.ctl->set_probe_offset(1, {8.0f, 0.0f});
  v.run(3500);
  CHECK_FALSE(v.ctl->scram_latched());
  v.ctl->set_probe_offset(1, {15.0f, 0.0f});  // and again, just before the hour is out
  v.run(1200);
  CHECK_FALSE(v.ctl->scram_latched());
}

TEST_CASE("calibration: a real stuck dimmer is still caught afterwards") {
  Vivarium v;
  v.run(60);
  v.in.zones[0].scheduled = 18.5f;
  v.run(900);
  v.ctl->set_probe_offset(1, {2.0f, 0.0f});
  v.shorted[0] = true;
  CHECK(v.run_until([&] { return v.ctl->scram_latched(); }, 1800));
}

TEST_CASE("calibration: a self-tune it upsets is dropped, and the old gains kept") {
  Vivarium v;
  v.run(60);
  v.ctl->request_retune(0);
  REQUIRE(v.run_until([&] { return v.ctl->tuning(0); }, 600));
  v.ctl->set_probe_offset(2, {1.0f, 0.0f});  // another zone's probe: no matter
  CHECK(v.ctl->tuning(0));
  v.ctl->set_probe_offset(1, {1.0f, 0.0f});
  CHECK_FALSE(v.ctl->tuning(0));
  CHECK(v.logged("self-tune stopped: a probe it follows was recalibrated"));
  CHECK(v.in.heaters[0].kp == 0.07f);
}

TEST_CASE("calibration: what's known of the gap between two probes moves with it, and a stuck one stays stuck") {
  ZoneProbes p;
  p.set({2, 3});
  const ProbeRules rules;
  const Timing t;
  uint32_t now = 1000;
  const auto read = [&](float a, float b, float power) {
    p.reading(2, a, 50.0f, now);
    p.reading(3, b, 50.0f, now);
    p.refresh(rules, now, t);
    p.check_stuck(0, power, now, t);
    now += 5000;
  };
  read(33.0f, 30.0f, 0.0f);
  CHECK(p.hotter_by(0, 1) == doctest::Approx(3.0f));
  REQUIRE(p.recalibrate(2, -3.0f));
  CHECK(p.hotter_by(0, 1) == doctest::Approx(0.0f));
  CHECK(p.hotter_by(1, 0) == doctest::Approx(0.0f));
  CHECK(p.temp(0) == doctest::Approx(30.0f));
  CHECK_FALSE(p.recalibrate(9, 1.0f));

  for (int i = 0; i < 800; i++)  // over an hour at one value, its lamp swinging
    read(30.0f, 30.0f, i % 2 == 0 ? 0.0f : 1.0f);
  REQUIRE(p.stuck(0));
  p.recalibrate(2, 1.3f);
  read(corrected_temp(33.0f, -1.7f), 30.0f, 0.0f);  // the same reading, corrected the new way
  CHECK(p.stuck(0));
}

TEST_CASE("calibration: the watcher's cut-offs are what each probe itself reads there") {
  ZoneList l(4);
  ZoneDef z;
  z.name = "Hot end";
  z.probes = {2, 3, 4};
  z.min = 18.0f;
  z.max = 40.0f;
  uint16_t id = 0;
  REQUIRE(l.add(z, &id).empty());
  REQUIRE(l.set_links(0, {id}).empty());
  const auto c = watch::config_from_zones(l, 10.0f, 65.0f, {}, {{2, {20.0f, 0.0f}}, {3, {-20.0f, 0.0f}}});
  REQUIRE(c.probes.size() == 3);
  CHECK(c.probes[0].cut_off == 32.0f);               // 52 °C
  CHECK(c.probes[1].cut_off == watch::CUT_OFF_MAX);  // 72 as it reads: never past the top of its range
  CHECK(c.probes[2].cut_off == 52.0f);
  watch::WatchConfig back;
  REQUIRE(watch::from_record(watch::to_record(c), back));
  CHECK(watch::fingerprint(back) == watch::fingerprint(c));
}
