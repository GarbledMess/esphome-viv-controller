#include <doctest/doctest.h>

#include "sim.h"
#include "zone_probes.h"

using namespace esphome::viv_core;
using sim::Vivarium;

namespace {
constexpr uint8_t A = 2;
constexpr uint8_t B = 3;
constexpr uint8_t C = 4;

/// A zone's probes on their own, a reading from each every 5 s.
struct Bench {
  ZoneProbes p;
  ProbeRules rules;
  Timing t;
  uint32_t now{1000};
  explicit Bench(const std::vector<uint8_t> &addresses) { this->p.set(addresses); }
  void run(float minutes, const std::vector<std::pair<uint8_t, float>> &readings) {
    const uint32_t end = this->now + static_cast<uint32_t>(minutes * 60000.0f);
    for (; this->now < end; this->now += 5000) {
      for (const auto &r : readings)
        this->p.reading(r.first, r.second, 50.0f + r.first, this->now);
      this->p.refresh(this->rules, this->now, this->t);
    }
  }
  const ZoneNow &z() const { return this->p.now(); }
};
}  // namespace

TEST_CASE("zone probes: one probe behaves as a zone always has") {
  Bench b({A});
  b.run(1, {});
  CHECK_FALSE(b.z().fresh);
  CHECK(std::isnan(b.z().heat));
  b.run(1, {{A, 30.0f}});
  CHECK(b.z().fresh);
  CHECK(b.z().heat == 30.0f);
  CHECK(b.z().scram == 30.0f);
  CHECK(b.z().humidity == 52.0f);
  b.run(1, {});
  CHECK_FALSE(b.z().fresh);
  CHECK(b.p.lost_name() == "probe");
}

TEST_CASE("zone probes: heating and SCRAM follow the hottest by default, or as set") {
  Bench b({A, B, C});
  const std::vector<std::pair<uint8_t, float>> readings{{A, 30.0f}, {B, 36.0f}, {C, 27.0f}};
  b.run(1, readings);
  CHECK(b.z().heat == 36.0f);
  CHECK(b.z().scram == 36.0f);
  b.rules.heat.pick = ProbePick::COOLEST;
  b.run(1, readings);
  CHECK(b.z().heat == 27.0f);
  CHECK(b.z().scram == 36.0f);  // each has its own choice
  b.rules.heat.pick = ProbePick::AVERAGE;
  b.run(1, readings);
  CHECK(b.z().heat == doctest::Approx(31.0f));
  b.rules.heat = {ProbePick::ONE, A};
  b.run(1, readings);
  CHECK(b.z().heat == 30.0f);
  CHECK(b.z().humidity == 52.0f);  // that probe's too
}

TEST_CASE("zone probes: a lost probe is stood in for when the others are close enough") {
  Bench b({A, B});
  b.run(10, {{A, 34.0f}, {B, 30.0f}});
  b.run(1, {{B, 30.0f}});
  CHECK(b.z().fresh);
  CHECK(b.z().standing_in);
  CHECK(b.z().heat == 30.0f);
  CHECK(b.p.stood_in() == std::vector<uint8_t>{A});
  b.run(1, {{A, 34.0f}, {B, 30.0f}});
  CHECK_FALSE(b.z().standing_in);
}

TEST_CASE("zone probes: a much hotter probe lost loses the zone; a much cooler one doesn't") {
  Bench hot({A, B});
  hot.run(10, {{A, 38.0f}, {B, 30.0f}});
  hot.run(1, {{B, 30.0f}});
  CHECK_FALSE(hot.z().fresh);
  CHECK(hot.p.lost_name() == "probe 2");
  CHECK(hot.z().scram == 30.0f);  // the live one still guards against overheating

  Bench cool({A, B});
  cool.run(10, {{A, 38.0f}, {B, 30.0f}});
  cool.run(1, {{A, 38.0f}});
  CHECK(cool.z().fresh);
  CHECK(cool.z().standing_in);
}

TEST_CASE("zone probes: the gap is judged on the last day, not the moment of the loss") {
  Bench b({A, B});
  b.run(120, {{A, 40.0f}, {B, 28.0f}});  // the lamp on
  b.run(600, {{A, 24.0f}, {B, 24.0f}});  // the night: no difference
  b.run(1, {{B, 24.0f}});
  CHECK_FALSE(b.z().fresh);

  Bench old({A, B});
  old.run(120, {{A, 40.0f}, {B, 28.0f}});
  old.run(25 * 60, {{A, 26.0f}, {B, 25.0f}});  // more than a day alike: the old gap's forgotten
  old.run(1, {{B, 25.0f}});
  CHECK(old.z().fresh);
}

TEST_CASE("zone probes: what's known of a lost probe doesn't fade while it's lost") {
  Bench b({A, B});
  b.run(30, {{A, 40.0f}, {B, 28.0f}});
  b.run(3 * 24 * 60, {{B, 28.0f}});
  CHECK_FALSE(b.z().fresh);
}

TEST_CASE("zone probes: with two lost, each must be covered by a probe that's live") {
  Bench b({A, B, C});
  b.run(30, {{A, 40.0f}, {B, 38.0f}, {C, 25.0f}});
  b.run(1, {{B, 38.0f}, {C, 25.0f}});
  CHECK(b.z().fresh);  // B covers A
  b.run(1, {{C, 25.0f}});
  CHECK_FALSE(b.z().fresh);  // C covers neither

  Bench once({A, B, C});
  once.run(30, {{A, 40.0f}, {B, 38.0f}, {C, 25.0f}});
  once.run(1, {{C, 25.0f}});  // both at once
  CHECK_FALSE(once.z().fresh);
}

TEST_CASE("zone probes: the gap and what losing one does can be set") {
  Bench wide({A, B});
  wide.rules.gap = 10.0f;
  wide.run(10, {{A, 38.0f}, {B, 30.0f}});
  wide.run(1, {{B, 30.0f}});
  CHECK(wide.z().fresh);

  Bench stop({A, B});
  stop.rules.lost = LostOne::STOP;
  stop.run(10, {{A, 31.0f}, {B, 30.0f}});
  stop.run(1, {{A, 31.0f}});
  CHECK_FALSE(stop.z().fresh);
}

TEST_CASE("zone probes: a probe never heard can't be stood in for, unless it's known from before") {
  Bench b({A, B});
  b.run(10, {{B, 30.0f}});
  CHECK_FALSE(b.z().fresh);
  b.p.seed_hotter_by(0, 1, 3.0f);  // as kept over a restart
  b.run(1, {{B, 30.0f}});
  CHECK(b.z().fresh);
  Bench far({A, B});
  far.p.seed_hotter_by(0, 1, 9.0f);
  far.run(1, {{B, 30.0f}});
  CHECK_FALSE(far.z().fresh);
}

TEST_CASE("zone probes: the chosen probe lost: the hottest of the rest is followed") {
  Bench b({A, B, C});
  b.rules.heat = {ProbePick::ONE, A};
  b.run(10, {{A, 30.0f}, {B, 32.0f}, {C, 29.0f}});
  b.run(1, {{B, 32.0f}, {C, 29.0f}});
  CHECK(b.z().fresh);
  CHECK(b.z().heat == 32.0f);
}

TEST_CASE("zone probes: a reading that can't be a temperature is ignored") {
  Bench b({A});
  b.run(1, {{A, 200.0f}});
  CHECK_FALSE(b.z().fresh);
  CHECK_FALSE(b.p.reading(99, 30.0f, 50.0f, b.now));  // not one of its probes
}

TEST_CASE("zone probes: changing the list keeps the readings of the ones that stay") {
  Bench b({A, B});
  b.run(10, {{A, 38.0f}, {B, 30.0f}});
  CHECK(b.p.set({A, B}).empty());
  CHECK(b.p.set({C, A, B}) == std::vector<uint8_t>{C});
  CHECK(b.p.hotter_by(1, 2) == doctest::Approx(8.0f));  // A over B, moved up one
  CHECK(std::isnan(b.p.hotter_by(0, 1)));
  CHECK(b.p.set({B}).empty());
  b.run(1, {{B, 30.0f}});
  CHECK(b.z().fresh);
  CHECK(b.p.lost_name() == "probe");
}

TEST_CASE("zone probes: rules that can't be used are refused") {
  ProbeRules r;
  CHECK(check_probe_rules(r, {A, B}).empty());
  r.scram = {ProbePick::ONE, C};
  CHECK(check_probe_rules(r, {A, B}) == "probe 4 isn't one of this zone's");
  r.scram = {};
  r.gap = 0.0f;
  CHECK_FALSE(check_probe_rules(r, {A, B}).empty());
  r.gap = NAN;
  CHECK_FALSE(check_probe_rules(r, {A, B}).empty());
}

// --- In the whole controller ---

TEST_CASE("several probes: a close one lost raises an alarm and heating carries on, for good") {
  Vivarium v;
  v.add_probe(0, 11, -3.0f);
  v.run(600);
  v.probe_ok[0] = false;  // the hotter one
  v.run(3600);
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->applied(0) > 0.0f);
  CHECK(v.ctl->alarms().find("Zone 1 probe 1 not reporting (heating on the rest)") != std::string::npos);
  CHECK(v.temp[0] < 34.5f);  // hotter than its target by no more than the probes were apart
}

TEST_CASE("several probes: the far hotter one lost: its dimmer to 0 at once, then the lost probe rule") {
  Vivarium v;
  v.add_probe(0, 11, -8.0f);
  v.run(600);
  v.probe_ok[0] = false;
  v.run(33);
  CHECK(v.ctl->applied(0) == 0.0f);
  CHECK(v.ctl->applied(1) > 0.0f);
  v.run(310);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason == "Zone 1 probe 1 lost for 5 min");
}

TEST_CASE("several probes: SCRAM trips on a live probe's temperature even while another is lost") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::LINKED_HEATERS;
  v.add_probe(0, 11, 8.0f);
  v.run(600);
  v.extra[0].ok = false;  // the hottest: the zone's lost
  v.run(40);
  CHECK_FALSE(v.ctl->zone_fresh(0));
  v.shorted[0] = true;
  v.in.zones[0].max = 30.0f;
  v.in.scram_margin = 5.0f;
  v.run(200);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason.find("Zone 1 over-temperature") == 0);
}

TEST_CASE("several probes: a hotter probe coming back isn't taken for a dimmer stuck on") {
  Vivarium v;
  v.add_probe(0, 11, 4.0f);
  v.run(600);
  v.extra[0].ok = false;
  v.run(60);
  v.in.heaters[0].mode = HeaterMode::MANUAL;  // on, at 0
  v.in.heaters[0].manual = 0.0f;
  v.temp[0] = 40.0f;
  v.run(10);
  v.extra[0].ok = true;  // its reading is 4 °C up on the other's
  v.run(20);
  CHECK_FALSE(v.ctl->scram_latched());
}

TEST_CASE("several probes: one stuck is stood in for like one that's silent") {
  Vivarium v;
  v.in.zones[0].min = 31.0f;  // swings the output, as the single stuck probe's test does
  v.add_probe(0, 11, 1.0f);
  v.run(120);
  v.stuck_probe[0] = true;
  v.in.zones[0].scheduled = 34.0f;
  v.run(1800);
  v.in.zones[0].scheduled = 25.0f;
  v.in.zones[0].min = 18.0f;
  v.run(4000);
  CHECK(v.logged("Zone 1 probe 1 stuck at 30.0 C"));
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->zone_fresh(0));
}
