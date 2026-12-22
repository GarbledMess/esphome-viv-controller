// The whole controller against a simulated vivarium (sim.h).
#include <doctest/doctest.h>

#include "sim.h"

using namespace esphome::viv_core;
using sim::Vivarium;

namespace {
/// Faster faults and checks than the real ones, so scenarios run in a few simulated minutes.
Timing quick() {
  Timing t;
  t.lamp_settle = 20 * SECOND_MS;
  t.lamp_watch = MINUTE_MS;
  t.lamp_off = 40 * SECOND_MS;
  t.lamp_retry = 3 * MINUTE_MS;
  t.runaway = MINUTE_MS;
  t.tune_hold = 2 * MINUTE_MS;
  return t;
}
}  // namespace

TEST_CASE("boot: SCRAM closes once the probes report, then the zones reach their targets") {
  Vivarium v;
  v.in.auto_tune = false;  // the gentle default gains
  v.run(10);
  CHECK_FALSE(v.ctl->scram_closed());  // waits 15 s after boot
  v.run(10);
  CHECK(v.ctl->scram_closed());
  CHECK(v.relay);
  CHECK(v.reason == "Normal");
  v.run(3600);
  for (int z = 0; z < 3; z++)
    CHECK(v.temp[z] == doctest::Approx(30.0f).epsilon(0.01));
  CHECK(v.ctl->alarms().empty());
  CHECK(v.ctl->self_test_summary() == "All OK");
}

TEST_CASE("no dimmer active: SCRAM stays open") {
  Vivarium v;
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
  v.run(60);
  CHECK_FALSE(v.ctl->scram_closed());
  CHECK_FALSE(v.relay);
}

TEST_CASE("targets follow the schedule, clamped inside min .. max - 1") {
  Vivarium v;
  v.in.zones[0].scheduled = 50.0f;
  v.in.zones[1].scheduled = 10.0f;
  v.in.zones[2].scheduled = NAN;
  v.run(1);
  CHECK(v.ctl->zone_target(0) == 44.0f);
  CHECK(v.ctl->zone_target(1) == 18.0f);
  CHECK(std::isnan(v.ctl->zone_target(2)));
}

TEST_CASE("over-temperature trips SCRAM and latches until reset") {
  Vivarium v;
  v.run(30);
  v.temp[1] = 62.0f;  // max 45 + margin 10 = 55, and it cools a little before the probe's next answer
  v.run(6);
  CHECK(v.ctl->scram_latched());
  CHECK_FALSE(v.relay);
  CHECK(v.reason.find("Zone 2 over-temperature") == 0);
  CHECK(v.logged("SCRAM TRIP: Zone 2 over-temperature"));
  CHECK(v.stored.scram_latched);
  v.temp[1] = 30.0f;
  v.run(30);
  CHECK_FALSE(v.ctl->scram_closed());  // latched
  v.ctl->reset_scram();
  CHECK(v.reason == "Reset by user");
  v.run(5);
  CHECK(v.ctl->scram_closed());
}

TEST_CASE("a trip latched before a restart stays latched") {
  Vivarium v;
  v.stored.scram_latched = true;
  v.ctl->begin(0, v.stored);
  v.run(60);
  CHECK_FALSE(v.ctl->scram_closed());
  CHECK(v.ctl->alarms().find("SCRAM tripped: Tripped before restart") == 0);
}

TEST_CASE("a lost probe cuts its dimmer at once and trips SCRAM after 5 minutes") {
  Vivarium v;
  v.run(120);
  v.probe_ok[0] = false;
  v.run(40);
  CHECK(v.ctl->applied(0) == 0.0f);
  CHECK(v.ctl->applied(1) > 0.0f);
  CHECK(v.ctl->alarms().find("Zone 1 probe not reporting") != std::string::npos);
  CHECK_FALSE(v.ctl->scram_latched());
  v.run(300);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason == "Zone 1 probe lost for 5 min");
}

TEST_CASE("lost probe, only its own dimmers off: the others keep heating, nothing latches") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::LINKED_HEATERS;
  v.run(120);
  v.probe_ok[0] = false;
  v.run(600);
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->applied(0) == 0.0f);
  CHECK(v.ctl->applied(1) > 0.0f);
  CHECK(v.logged("Zone 1 probe lost for 5 min: its dimmers stay off"));
  v.probe_ok[0] = true;
  v.run(30);
  CHECK(v.ctl->applied(0) > 0.0f);
  CHECK(v.logged("Zone 1 probe reporting again"));
}

TEST_CASE("lost probe, stepped: with nothing to confirm its dimmer is off, SCRAM trips") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::STEPPED;
  v.run(120);
  v.probe_ok[0] = false;  // heater 1 heats only zone 1: no other probe can see it
  v.run(40);
  CHECK_FALSE(v.ctl->scram_latched());
  v.run(300);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason == "Zone 1 probe lost for 5 min");
}

TEST_CASE("lost probe, stepped: a second probe on the dimmer keeps the rest heating, and catches a stuck channel") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::STEPPED;
  v.in.heaters[0].links = IndexSet::of({0, 1});  // heater 1 heats zones 1 and 2 (e.g. basking and cool end)
  v.in.heaters[1].mode = HeaterMode::OFF;
  v.run(300);
  v.probe_ok[0] = false;
  v.run(600);
  CHECK_FALSE(v.ctl->scram_latched());  // zone 2's probe can see heater 1 is off
  CHECK(v.ctl->applied(0) == 0.0f);
  CHECK(v.ctl->applied(2) > 0.0f);  // zone 3 carries on
  v.shorted[0] = true;              // heater 1's TRIAC fails on: zone 2 heats with it "off"
  v.run(900);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason.find("stuck on") != std::string::npos);
}

TEST_CASE("lost probe, stepped: the witness's own dimmer running means it can't confirm") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::STEPPED;
  v.in.heaters[0].links = IndexSet::of({0, 1});  // heater 1 on zones 1 and 2; heater 2 also heats zone 2
  v.run(300);
  v.probe_ok[0] = false;
  v.run(400);
  CHECK(v.ctl->scram_latched());
}

TEST_CASE("a probe stuck at one value for an hour while its dimmer swings is treated as failed") {
  Vivarium v;
  v.in.zones[0].scheduled = 34.0f;
  v.stuck_probe[0] = true;    // reads 30.0, under target: the heater runs flat out
  v.in.zones[0].min = 31.0f;  // and the min boost swings it... make the output change:
  v.run(10);
  v.in.heaters[0].mode = HeaterMode::MANUAL;
  v.in.heaters[0].manual = 0.1f;
  v.run(1200);
  v.in.heaters[0].manual = 0.9f;
  v.run(2500);
  CHECK_FALSE(v.ctl->zone_stuck(0));  // an hour from the swing, not from its last change
  v.run(1200);
  CHECK(v.ctl->zone_stuck(0));
  CHECK(v.logged("Zone 1 probe stuck at 30.0 C for 1 h"));
  CHECK(v.ctl->self_test_summary().find("Zone 1 probe stuck") != std::string::npos);
  CHECK(v.ctl->applied(0) == 0.0f);
}

TEST_CASE("a blown lamp is found from the heat: 'gives no heat', then cleared when it heats again") {
  Vivarium v(quick());
  v.blown[0] = true;
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(0) == LampFault::NO_HEAT; }, 600));
  CHECK(v.logged("Dimmer 1 at full power"));
  CHECK(v.logged("SELF-TEST FAULT: Dimmer 1 gives no heat"));
  CHECK(v.ctl->alarms().find("Dimmer 1 gives no heat") != std::string::npos);
  CHECK(v.ctl->lamp_fault(1) == LampFault::NONE);
  v.blown[0] = false;  // lamp replaced
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(0) == LampFault::NONE; }, 600));
  CHECK(v.logged("Dimmer 1 heating again"));
}

TEST_CASE("a lamp too weak for its target: 'can't reach target'") {
  Vivarium v(quick());
  v.in.heaters[2].kp = 0.5f;  // tuned gains: full power when it's well short
  v.in.heaters[2].ki = 0.005f;
  v.in.zones[2].max = 55.0f;
  v.in.zones[2].scheduled = 48.0f;  // full power only reaches 45 C
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(2) == LampFault::CANT_REACH; }, 1200));
  CHECK(v.logged("Dimmer 3 works"));
  v.in.zones[2].scheduled = 40.0f;
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(2) == LampFault::NONE; }, 600));
}

TEST_CASE("a dimmer channel stuck on: the zone keeps rising with it off, SCRAM names it") {
  Vivarium v(quick());
  v.run(300);
  v.shorted[1] = true;
  REQUIRE(v.run_until([&] { return v.ctl->scram_latched(); }, 900));
  CHECK(v.reason.find("Dimmer 2 stuck on: Zone 2 kept rising with it off") == 0);
  CHECK(v.ctl->lamp_fault(1) == LampFault::STUCK_ON);
  CHECK(v.ctl->self_test_summary().find("Dimmer 2 stuck on") != std::string::npos);
}

TEST_CASE("a dimmer's own name is used in its messages, alarms and SCRAM's reason") {
  Vivarium v(quick());
  v.ctl->set_heater_name(0, "Basking lamp");
  v.ctl->set_heater_name(1, "Cool end mat");
  CHECK(v.ctl->heater_name(0) == "Basking lamp");
  v.blown[0] = true;
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(0) == LampFault::NO_HEAT; }, 600));
  CHECK(v.logged("Basking lamp at full power"));
  CHECK(v.logged("SELF-TEST FAULT: Basking lamp gives no heat"));
  CHECK(v.ctl->alarms().find("Basking lamp gives no heat") != std::string::npos);
  CHECK(v.ctl->alarms().find("Dimmer 1") == std::string::npos);
  v.shorted[1] = true;
  REQUIRE(v.run_until([&] { return v.ctl->scram_latched(); }, 900));
  CHECK(v.reason.find("Cool end mat stuck on") == 0);
  v.ctl->set_heater_name(1, "");  // cleared: back to its number
  CHECK(v.ctl->heater_name(1) == "Dimmer 2");
}

TEST_CASE("proof test: SCRAM relay and watcher pass, heating resumes") {
  Vivarium v;
  v.watcher_fitted_hw = true;
  v.in.watcher_fitted = true;
  v.run(300);
  const float before = v.temp[0];
  v.ctl->request_self_test();
  REQUIRE(v.run_until([&] { return v.logged("Relay self-test: watcher back, passed"); }, 60));
  CHECK(v.logged("Relay self-test: SCRAM relay passed"));
  CHECK(v.logged("Relay self-test: watcher relay opened"));
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->relay_fault() == RelayFault::NONE);
  v.run(120);
  CHECK(v.temp[0] == doctest::Approx(before).epsilon(0.03));
}

TEST_CASE("proof test: a welded SCRAM relay is found") {
  Vivarium v;
  v.run(300);
  v.relay_welded = true;
  v.ctl->request_self_test();
  REQUIRE(v.run_until([&] { return v.logged("Relay self-test: SCRAM relay FAILED (stuck closed)"); }, 60));
  CHECK(v.ctl->relay_fault() == RelayFault::STUCK_CLOSED);
  CHECK(v.ctl->alarms().find("SCRAM relay stuck closed") != std::string::npos);
}

TEST_CASE("no mains at the dimmer with the relay on") {
  Vivarium v;
  v.watcher_fitted_hw = true;  // wired in and holding its relay open, but not switched on here
  v.watcher_cut = true;
  v.run(60);
  CHECK(v.ctl->relay_fault() == RelayFault::NO_MAINS);
  CHECK(v.logged("no mains at the dimmer with the SCRAM relay on"));
}

TEST_CASE("the watcher cutting power on its own trips SCRAM") {
  Vivarium v;
  v.watcher_fitted_hw = true;
  v.in.watcher_fitted = true;
  v.run(60);
  REQUIRE(v.ctl->scram_closed());
  v.watcher_cut = true;
  v.run(3);
  CHECK_FALSE(v.ctl->scram_closed());  // off at once, and latched once it isn't just a restart
  v.run(62);
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason == "Independent watcher cut the power");
  CHECK(v.ctl->alarms().find("Watcher not allowing heating") != std::string::npos);
}

TEST_CASE("the watcher restarting isn't a trip: heating resumes, unless it does it again within the hour") {
  Vivarium v;
  v.watcher_fitted_hw = v.in.watcher_fitted = true;
  v.run(60);
  REQUIRE(v.ctl->scram_closed());
  v.watcher_cut = true;
  v.run(20);
  CHECK_FALSE(v.ctl->scram_closed());
  v.watcher_cut = false;
  v.run(20);
  CHECK(v.ctl->scram_closed());
  CHECK_FALSE(v.ctl->scram_latched());
  v.watcher_cut = true;
  v.run(3);
  CHECK(v.ctl->scram_latched());
}

TEST_CASE("an alarm when the watcher hasn't taken the latest settings, only while it's fitted") {
  Vivarium v;
  v.watcher_fitted_hw = true;
  v.in.watcher_fitted = true;
  v.in.watcher_behind = true;
  v.run(5);
  CHECK(v.ctl->alarms().find("Watcher hasn't taken the latest settings") != std::string::npos);
  CHECK_FALSE(v.ctl->scram_latched());
  v.in.watcher_fitted = false;
  v.watcher_fitted_hw = false;
  v.run(5);
  CHECK(v.ctl->alarms().find("Watcher hasn't") == std::string::npos);
}

TEST_CASE("an alarm for as long as the watcher's wire is failing, and another when nothing gets through") {
  Vivarium v;
  v.watcher_fitted_hw = true;
  v.in.watcher_fitted = true;
  v.in.watcher_wire_down = true;
  v.run(5);
  CHECK(v.ctl->alarms().find("Watcher's wire is failing: using Wi-Fi instead") != std::string::npos);
  v.in.watcher_lost = true;
  v.run(5);
  CHECK(v.ctl->alarms().find("No contact with the watcher") != std::string::npos);
  CHECK(v.ctl->alarms().find("using Wi-Fi") == std::string::npos);
  CHECK_FALSE(v.ctl->scram_latched());
}

TEST_CASE("SCRAM doesn't close while a fitted watcher isn't allowing heating") {
  Vivarium v;
  v.watcher_fitted_hw = true;
  v.watcher_cut = true;
  v.in.watcher_fitted = true;
  v.run(60);
  CHECK_FALSE(v.ctl->scram_closed());
  CHECK_FALSE(v.ctl->scram_latched());
}

TEST_CASE("buzzer: SCRAM beeps every 30 s in 'Jobs and SCRAM'; silence stops it") {
  Vivarium v;
  v.in.buzzer = BuzzerMode::JOBS_SCRAM;
  v.run(30);
  v.ctl->trip("Manual test trip");
  v.run(65);
  CHECK(std::count(v.tunes.begin(), v.tunes.end(), "scram") == 3);
  v.ctl->silence_buzzer();
  v.run(65);
  CHECK(std::count(v.tunes.begin(), v.tunes.end(), "scram") == 3);
  CHECK(v.logged("Buzzer silenced"));
}

TEST_CASE("job sounds wait for SCRAM beeps, and need a fitted buzzer") {
  Vivarium v;
  CHECK_FALSE(v.ctl->play_if_allowed("chime", BuzzerMode::OFF));
  CHECK(v.ctl->play_if_allowed("chime", BuzzerMode::JOBS));
  v.ctl->trip("test");
  CHECK_FALSE(v.ctl->play_if_allowed("chime", BuzzerMode::JOBS));  // still playing, SCRAM showing
  v.playing = false;
  CHECK(v.ctl->play_if_allowed("chime", BuzzerMode::JOBS));
}

namespace {
/// A vivarium with every heater off, so only the aux relays need SCRAM.
void heaters_off(Vivarium &v) {
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
}
}  // namespace

TEST_CASE("relays: Off, On, or switched by jobs, once SCRAM has closed and settled") {
  Vivarium v;
  heaters_off(v);
  v.in.aux_modes = {AuxMode::OFF, AuxMode::ON, AuxMode::JOBS, AuxMode::JOBS};
  v.in.aux_job_demand = {true, false, true, false};
  v.run(10);  // before the boot delay: SCRAM still open, so no aux relay closes
  CHECK_FALSE(v.relay);
  CHECK_FALSE(v.aux[1]);
  v.run(10);  // SCRAM closes for the aux relays alone (no heater active)...
  CHECK(v.relay);
  v.run(3);  // ...and they close once it has settled
  CHECK_FALSE(v.aux[0]);
  CHECK(v.aux[1]);
  CHECK(v.aux[2]);
  CHECK_FALSE(v.aux[3]);
  v.in.aux_job_demand[2] = false;
  v.run(2);
  CHECK_FALSE(v.aux[2]);
}

TEST_CASE("relays: open before SCRAM, on a trip and when none is wanted") {
  Vivarium v;
  heaters_off(v);
  v.in.aux_modes = {AuxMode::ON, AuxMode::OFF, AuxMode::OFF, AuxMode::OFF};
  v.run(25);
  REQUIRE(v.aux[0]);
  v.ctl->trip("test");
  CHECK_FALSE(v.aux[0]);
  CHECK_FALSE(v.relay);
  v.run(30);
  CHECK_FALSE(v.aux[0]);  // latched: stays off until reset
  v.ctl->reset_scram();
  v.run(5);
  CHECK(v.aux[0]);
  v.in.aux_modes[0] = AuxMode::OFF;
  v.run(1.0f);
  CHECK_FALSE(v.aux[0]);
  CHECK(v.relay);  // the aux relay drops first...
  v.run(1.0f);
  CHECK_FALSE(v.relay);  // ...then SCRAM, with nothing left behind it
}

TEST_CASE("relays: off for the proof test, back after it") {
  Vivarium v;
  heaters_off(v);
  v.in.aux_modes = {AuxMode::ON, AuxMode::OFF, AuxMode::OFF, AuxMode::OFF};
  v.run(25);
  REQUIRE(v.aux[0]);
  v.ctl->request_self_test();
  v.run(1.5f);
  CHECK_FALSE(v.aux[0]);
  v.run(60);
  CHECK(v.aux[0]);
  CHECK(v.ctl->self_test_summary() == "All OK");
}

TEST_CASE("clock battery: a clock that lost time while off is reported once network time arrives") {
  Vivarium v;
  v.ctl->network_time_synced();  // first ever sync: just remembers the clock has been set
  CHECK(v.stored.rtc_ever_set);
  CHECK_FALSE(v.ctl->clock_battery_fault());

  Vivarium after_restart;
  after_restart.stored.rtc_ever_set = true;
  after_restart.ctl->begin(0, after_restart.stored);
  after_restart.ctl->set_clock_ok_at_boot(false);
  after_restart.ctl->network_time_synced();
  CHECK(after_restart.ctl->clock_battery_fault());
  CHECK(after_restart.logged("check the DS3231 battery"));
}

TEST_CASE("self-tune: first tune once the target's been held, PI gains stored, peers held") {
  Vivarium v(quick());
  v.in.heaters[3].mode = HeaterMode::AUTO;  // heater 4 shares zone 1 with heater 1
  v.in.heaters[3].links = IndexSet::of({0});
  REQUIRE(v.run_until([&] { return v.ctl->tuning(0) || v.ctl->tuning(3); }, 3600));
  const int h = v.ctl->tuning(0) ? 0 : 3;
  CHECK(v.logged("self-tune started (first tune)"));
  CHECK(v.logged("dimmers sharing its zones held"));
  REQUIRE(v.run_until([&] { return !v.ctl->tuning(h); }, 3600));
  CHECK(v.logged("self-tune done"));
  CHECK(v.in.heaters[h].kp == doctest::Approx(0.15f));  // 0.75 x the autotuner's 0.2
  CHECK(v.in.heaters[h].ki == doctest::Approx(0.0009f));
  CHECK(v.stored.tuned[h].tuned);
  CHECK(v.stored.tuned[h].links == IndexSet::of({0}).fingerprint());
  CHECK(v.stored.tuned[h].peers != IndexSet().fingerprint());
  v.run(60);
  CHECK(v.pids[h].kp() == doctest::Approx(0.075f));  // shared between the two Auto heaters on zone 1
}

TEST_CASE("self-tune: 'retune now' starts at once; a request for a dimmer not in Auto is dropped") {
  Vivarium v;
  v.in.auto_tune = false;
  v.run(300);
  v.ctl->request_retune(3);
  v.run(20);
  CHECK(v.logged("Retune request dropped: dimmer not in Auto"));
  v.ctl->request_retune(1);
  v.run(20);
  CHECK(v.ctl->tuning(1));
  CHECK(v.logged("Dimmer 2 self-tune started (requested)"));
}

TEST_CASE("self-tune: dropped when its dimmer leaves Auto, its schedule moves on, or it takes too long") {
  Timing t = quick();
  t.tune_max = HOUR_MS;
  Vivarium v(t);
  v.in.auto_tune = false;
  const auto start = [&v] {
    v.run(300);
    v.ctl->request_retune(0);
    v.run(20);
    REQUIRE(v.ctl->tuning(0));
  };
  start();
  v.in.heaters[0].mode = HeaterMode::OFF;
  v.run(20);
  CHECK_FALSE(v.ctl->tuning(0));
  v.ctl->request_self_test();  // isn't put off for ever
  v.run(5);
  CHECK(v.logged("Relay self-test started"));

  v.in.heaters[0].mode = HeaterMode::AUTO;
  start();
  v.in.zones[0].scheduled = 24.0f;
  v.run(60);
  CHECK_FALSE(v.ctl->tuning(0));
  CHECK(v.pids[0].target() == 24.0f);
  CHECK_FALSE(v.ctl->persistent().tuned[0].tuned);

  start();
  v.blown[0] = true;  // never crosses the target, so the test can't finish
  v.run(3700);
  CHECK_FALSE(v.ctl->tuning(0));
  CHECK(v.logged("self-tune stopped: it took too long"));
  CHECK(v.ctl->persistent().tuned[0].tuned);  // not tried again until something changes
}

TEST_CASE("alarms: below min, at max, job faults") {
  Vivarium v;
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
  v.in.zones[0].min = 25.0f;
  v.in.zones[2].max = 43.0f;
  v.temp[2] = 47.0f;
  v.run(6);  // past the probes' first answers
  v.in.job_faults = "Job 2: switch.fogger didn't turn on";
  v.run(1);
  CHECK(v.ctl->zone_below_min(0));
  CHECK(v.ctl->zone_at_max(2));
  CHECK(v.ctl->alarms().find("Zone 1 below min") == 0);
  CHECK(v.ctl->alarms().find("; Zone 3 at max") != std::string::npos);
  CHECK(v.ctl->alarms().find("; Job 2: switch.fogger didn't turn on") != std::string::npos);
  CHECK(v.logged("Alarm raised: Zone 1 below min"));
  v.in.zones[0].min = 18.0f;
  v.in.job_faults.clear();
  v.temp[2] = 30.0f;
  v.run(7);
  CHECK(v.ctl->alarms().empty());
  CHECK(v.logged("All alarms cleared"));
}

TEST_CASE("a dimmer active with no zone linked gets no power and is reported; the others heat") {
  Vivarium v;
  v.in.heaters[0].links = IndexSet();
  v.run(300);
  CHECK(v.ctl->no_zone_linked(0));
  CHECK(v.setting[0] == 0.0f);
  CHECK(v.ctl->alarms() == "Dimmer 1 has no zone linked");
  CHECK(v.temp[1] > 26.0f);
}

TEST_CASE("boot with a probe already lost: only its own dimmer stays off, if that's the setting") {
  Vivarium v;
  v.in.lost_probe = LostProbeAction::LINKED_HEATERS;
  v.probe_ok[0] = false;
  v.run(600);
  CHECK(v.setting[0] == 0.0f);
  CHECK(v.temp[1] > 26.0f);
  Vivarium w;  // the default waits, then trips
  w.probe_ok[0] = false;
  w.run(60);
  CHECK_FALSE(w.ctl->scram_closed());
  w.run(300);
  CHECK(w.ctl->scram_latched());
}

TEST_CASE("alarms: a changing reading doesn't make an alarm new again (buzzer, silence)") {
  Vivarium v;
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
  v.in.zones[0].min = 25.0f;  // zone 1 is below min and cooling, so its reading keeps changing
  v.in.buzzer = BuzzerMode::ALL;
  v.run(90);
  CHECK(std::count(v.tunes.begin(), v.tunes.end(), "alert") == 1);  // once, then every 5 min
  v.ctl->silence_buzzer();
  v.tunes.clear();
  v.run(400);
  CHECK(v.tunes.empty());  // silenced stays silenced while the same alarms show
}

TEST_CASE("controller: as many zones and dimmers as configured (well past 8)") {
  constexpr int ZONES = 12;
  constexpr int HEATERS = 10;
  Vivarium v(ZONES, HEATERS, 2);
  v.in.heaters[9].links = IndexSet::of({9, 11});  // the last heater also heats the last zone
  v.in.zones[11].scheduled = 30.0f;
  v.run(1800);
  CHECK(v.temp[9] == doctest::Approx(30.0f).epsilon(0.03));
  CHECK_FALSE(v.ctl->scram_latched());
  v.temp[11] = 62.0f;  // the 12th zone over max + margin trips SCRAM like any other
  v.run(6);
  CHECK(v.ctl->scram_latched());
  CHECK(v.ctl->scram_reason().find("Zone 12") != std::string::npos);
}

TEST_CASE("self-test schedule: bad text raises an alarm and keeps the last good schedule") {
  Vivarium v;
  CHECK(v.ctl->set_test_schedule("30 3 * * 0"));
  CHECK_FALSE(v.ctl->set_test_schedule("every sunday"));
  v.run(2);
  CHECK(v.ctl->alarms().find("Self-test schedule not understood") != std::string::npos);
  CHECK(v.ctl->alarms().find("still using \"30 3 * * 0\"") != std::string::npos);
  CHECK(v.ctl->test_schedule().text() == "30 3 * * 0");
  CHECK(v.ctl->set_test_schedule("0 12 * * *"));
  v.run(2);
  CHECK(v.ctl->alarms().find("Self-test schedule") == std::string::npos);
}

TEST_CASE("tests settings: the lamp check can be turned off, which drops its findings") {
  Vivarium v(quick());
  v.blown[0] = true;
  REQUIRE(v.run_until([&] { return v.ctl->lamp_fault(0) == LampFault::NO_HEAT; }, 600));
  v.in.tests.lamp_check = false;
  v.run(2);
  CHECK(v.ctl->lamp_fault(0) == LampFault::NONE);
  v.run(600);
  CHECK(v.ctl->lamp_fault(0) == LampFault::NONE);  // and stays off
}

TEST_CASE("tests settings: a welded SCRAM relay set to stop holds dimmers at 0 and opens the relays") {
  Vivarium v;
  v.in.aux_modes = {AuxMode::ON, AuxMode::OFF, AuxMode::OFF, AuxMode::OFF};
  v.in.tests.weld = WeldPolicy::STOP;
  v.run(300);
  REQUIRE(v.aux[0]);
  v.relay_welded = true;
  v.ctl->request_self_test();
  REQUIRE(v.run_until([&] { return v.ctl->relay_fault() == RelayFault::STUCK_CLOSED; }, 60));
  v.run(60);  // past the self-test, which holds everything off anyway
  for (int h = 0; h < 4; h++)
    CHECK(v.ctl->applied(h) == 0.0f);
  CHECK_FALSE(v.aux[0]);
  CHECK(v.ctl->alarms().find("dimmers and relays stopped until it's replaced") != std::string::npos);
}

TEST_CASE("proof test: stopped part way, the watcher and SCRAM go back to normal") {
  Vivarium v;
  v.watcher_fitted_hw = v.in.watcher_fitted = true;
  v.run(300);
  v.ctl->request_self_test();
  REQUIRE(v.run_until([&] { return v.watcher_test; }, 60));
  v.ctl->trip("test");
  v.run(2);
  CHECK_FALSE(v.watcher_test);
  v.ctl->reset_scram();
  v.run(5);
  CHECK(v.ctl->scram_closed());

  v.ctl->request_self_test();
  REQUIRE(v.run_until([&] { return !v.relay; }, 60));
  v.in.tests.relay_test = RelayTest::HELD_OPEN;
  v.run(2);
  v.in.tests.relay_test = RelayTest::AUTOMATIC;
  v.run(5);
  CHECK(v.relay);
}

TEST_CASE("proof test: a welded watcher relay is an alarm until a later test sees it open") {
  Vivarium v;
  v.watcher_fitted_hw = v.in.watcher_fitted = v.watcher_welded = true;
  v.run(300);
  v.ctl->request_self_test();
  v.run(60);
  CHECK(v.ctl->alarms() == "Watcher relay stuck closed");
  v.watcher_welded = false;
  v.ctl->request_self_test();
  v.run(60);
  CHECK(v.ctl->alarms().empty());
}

TEST_CASE("manual relay test: held open cuts heat and aux, no trip; automatic carries on") {
  Vivarium v;
  v.in.aux_modes = {AuxMode::ON, AuxMode::OFF, AuxMode::OFF, AuxMode::OFF};
  v.run(300);
  REQUIRE(v.relay);
  v.in.tests.relay_test = RelayTest::HELD_OPEN;
  v.run(10);
  CHECK_FALSE(v.relay);
  CHECK_FALSE(v.aux[0]);
  for (int h = 0; h < 4; h++)
    CHECK(v.ctl->applied(h) == 0.0f);
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->relay_fault() == RelayFault::NONE);  // relay open, no mains: as it should be
  CHECK(v.ctl->alarms().find("Manual relay test on") != std::string::npos);
  v.in.tests.relay_test = RelayTest::AUTOMATIC;
  REQUIRE(v.run_until([&] { return v.relay && v.aux[0]; }, 60));
  CHECK(v.logged("Manual relay test ended"));
}

TEST_CASE("manual relay test: held closed with nothing on gives mains at the dimmer, outputs at 0") {
  Vivarium v;
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
  v.watcher_fitted_hw = true;  // and a watcher that isn't allowing heating: no trip in the test
  v.in.watcher_fitted = true;
  v.run(60);
  REQUIRE_FALSE(v.relay);
  v.in.tests.relay_test = RelayTest::HELD_CLOSED;
  v.run(30);
  CHECK(v.relay);
  for (int h = 0; h < 4; h++)
    CHECK(v.ctl->applied(h) == 0.0f);
  CHECK_FALSE(v.ctl->scram_latched());
  v.in.tests.relay_test = RelayTest::AUTOMATIC;
  v.run(10);
  CHECK_FALSE(v.relay);  // nothing wants it: back open
}

TEST_CASE("manual relay test: a welded relay is found by holding it open") {
  Vivarium v;
  for (auto &h : v.in.heaters)
    h.mode = HeaterMode::OFF;
  v.relay_welded = true;
  v.in.tests.relay_test = RelayTest::HELD_OPEN;
  REQUIRE(v.run_until([&] { return v.ctl->relay_fault() == RelayFault::STUCK_CLOSED; }, 60));
}

TEST_CASE("manual relay test: ends itself after 30 min") {
  Vivarium v;
  v.run(300);
  v.in.tests.relay_test = RelayTest::HELD_OPEN;
  v.run(29 * 60);
  CHECK_FALSE(v.ctl->relay_test_timed_out());
  CHECK_FALSE(v.relay);
  v.run(2 * 60);
  CHECK(v.ctl->relay_test_timed_out());
  CHECK(v.relay);                                // normal control again (the heaters are on Auto)
  v.in.tests.relay_test = RelayTest::AUTOMATIC;  // what the glue does next
  v.run(1);
  CHECK_FALSE(v.ctl->relay_test_timed_out());
}

TEST_CASE("tests settings: times and limits apply, clamped to their ranges, NAN keeps the default") {
  Vivarium v;
  v.in.tests.lamp_watch_min = 30;
  v.in.tests.runaway_rise = 9;       // above the 5 °C ceiling
  v.in.tests.probe_lost_min = 0.1f;  // below the 1 min floor
  v.run(2);
  CHECK(v.ctl->timing().lamp_watch == 30 * MINUTE_MS);
  CHECK(v.ctl->timing().runaway_rise == 5.0f);
  CHECK(v.ctl->timing().probe_lost_trip == MINUTE_MS);
  CHECK(v.ctl->timing().lamp_off == Timing().lamp_off);
  v.in.tests.lamp_watch_min = NAN;
  v.run(2);
  CHECK(v.ctl->timing().lamp_watch == Timing().lamp_watch);
}

// ---------------------------------------------------------------------------
// The zone list changing while the controller runs (zones added and removed on the page)
// ---------------------------------------------------------------------------
TEST_CASE("zones: one added at run time reports, can be linked, and heats; the others carry on") {
  Vivarium v;
  v.in.auto_tune = false;
  v.run(300);
  v.add_zone(7, "Basking", 4);  // id 7: ids aren't positions
  v.run(1);
  CHECK(v.ctl->zones() == 4);
  CHECK(v.ctl->zone_index(7) == 3);
  CHECK(v.ctl->scram_closed());  // nothing linked to it yet: no reason to stop
  v.run(10);
  CHECK(v.ctl->zone_fresh(3));  // its probe reports
  v.in.heaters[3].mode = HeaterMode::AUTO;
  v.in.heaters[3].links = IndexSet::of({3});
  v.in.heaters[3].kp = 0.07f;
  v.in.heaters[3].ki = 0.0001f;
  v.run(3600);
  CHECK(v.temp[3] == doctest::Approx(30.0f).epsilon(0.02));
  CHECK(v.temp[0] == doctest::Approx(30.0f).epsilon(0.02));
  CHECK(v.ctl->alarms().empty());
  CHECK_FALSE(v.ctl->scram_latched());
}

TEST_CASE("zones: a new zone whose probe never answers is reported by its name, and trips nothing unlinked") {
  Vivarium v;
  v.run(120);
  v.add_zone(4, "Hide", 9);
  v.probe_ok[3] = false;
  v.run(600);
  CHECK(v.ctl->alarms().find("Hide probe not reporting") != std::string::npos);
  CHECK_FALSE(v.ctl->scram_latched());  // no active heater uses it
}

TEST_CASE("zones: removing one with dimmers linked sets them to 0 at once, drops the links, trips nothing") {
  Vivarium v;
  v.in.auto_tune = false;
  v.in.heaters[3].mode = HeaterMode::AUTO;  // heater 4 heats zones 1 and 3
  v.in.heaters[3].links = IndexSet::of({0, 2});
  v.in.heaters[3].kp = 0.07f;
  v.in.heaters[3].ki = 0.0001f;
  v.in.zones[0].scheduled = 40.0f;  // so heater 1 is well on when the zone goes
  v.run(600);
  REQUIRE(v.ctl->applied(0) > 0.1f);
  v.remove_zone(0);
  CHECK(v.setting[0] == 0.0f);  // straight away, before the next loop
  CHECK(v.ctl->applied(0) == 0.0f);
  CHECK(v.logged("Dimmer 1 set to 0: Zone 1, a zone it heats, removed"));
  CHECK(v.logged("Dimmer 4 set to 0: Zone 1, a zone it heats, removed"));
  v.run(1);
  CHECK(v.ctl->zones() == 2);
  CHECK(v.ctl->zone_id(0) == 2);
  v.run(900);                           // well past the 5 min a lost probe takes to trip
  CHECK_FALSE(v.ctl->scram_latched());  // a removed zone isn't a lost probe
  CHECK(v.ctl->scram_closed());         // heaters 2 and 4 still heat
  CHECK(v.ctl->applied(0) == 0.0f);     // heater 1 has no zone left: it stays at 0
  CHECK(v.ctl->no_zone_linked(0));
  CHECK(v.ctl->alarms().find("Zone 1") == std::string::npos);
  CHECK(v.ctl->applied(3) > 0.0f);  // heater 4 carries on with Zone 3
}

TEST_CASE("zones: a new probe address is a lost probe until the new address reports") {
  Vivarium v;
  v.run(300);
  v.in.zones[1].probes = {12};  // nothing answers on 12 yet
  v.probe_ok[1] = false;
  v.run(2);
  CHECK(v.logged("Zone 2 now reads probe 12: lost until it reports"));
  CHECK_FALSE(v.ctl->zone_fresh(1));
  v.run(1);
  CHECK(v.ctl->applied(1) == 0.0f);  // its heater at once
  CHECK(v.ctl->applied(0) > 0.0f);
  v.run(310);  // the lost-probe rule applies as to any lost probe (here: SCRAM)
  CHECK(v.ctl->scram_latched());
  CHECK(v.reason == "Zone 2 probe lost for 5 min");
}

TEST_CASE("zones: a new probe address that answers is live again at its next report") {
  Vivarium v;
  v.run(300);
  v.in.zones[1].probes = {12};  // the probe was readdressed and answers on 12
  v.run(1);
  CHECK_FALSE(v.ctl->zone_fresh(1));
  v.run(6);
  CHECK(v.ctl->zone_fresh(1));
  v.run(600);
  CHECK_FALSE(v.ctl->scram_latched());
  CHECK(v.ctl->applied(1) > 0.0f);
}

TEST_CASE("zones: a dimmer's tune stays valid when another zone is removed, and not when its own links change") {
  Vivarium v(quick());
  v.in.zones[0].scheduled = 30.0f;
  REQUIRE(v.run_until([&] { return v.stored.tuned.size() > 2 && v.stored.tuned[2].tuned; }, 7200));
  const uint32_t tuned_links = v.stored.tuned[2].links;
  CHECK(tuned_links == IndexSet::of({2}).fingerprint());  // zone id 3, as firmware with fixed zones stored it
  v.remove_zone(0);                                       // heater 3 heats zone id 3, now at position 1
  v.run(2);
  const int tunes = v.pids[2].autotunes;
  v.run(1800);
  CHECK(v.pids[2].autotunes == tunes);  // nothing it heats changed: no retune
  CHECK(v.stored.tuned[2].links == tuned_links);
}

TEST_CASE("buzzer: a second SCRAM after a silenced one beeps, whatever other alarm stays") {
  BuzzerPolicy b;
  const Timing t;
  CHECK(b.update(BuzzerMode::ALL, true, "SCRAM tripped: x; Hide below min", 1000, t) == "scram");
  b.silence(true, "SCRAM tripped: x; Hide below min");
  CHECK(b.update(BuzzerMode::ALL, true, "SCRAM tripped: x; Hide below min", 100000, t).empty());
  CHECK(b.update(BuzzerMode::ALL, false, "Hide below min", 101000, t).empty());  // reset
  CHECK(b.update(BuzzerMode::ALL, true, "SCRAM tripped: x; Hide below min", 102000, t) == "scram");
  // An alarm whose text is part of another's is still new.
  BuzzerPolicy c;
  CHECK(c.update(BuzzerMode::ALL, false, "Wet hide below min", 1000, t) == "alert");
  CHECK(c.update(BuzzerMode::ALL, false, "Wet hide below min; hide below min", 2000, t) == "alert");
}
