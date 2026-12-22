#include <doctest/doctest.h>

#include <cmath>
#include <string>

#include "jobs.h"

using namespace esphome::viv_core::jobs;

TEST_CASE("jobs: invalid definitions are refused with a reason") {
  const char *bad[] = {
      "name=x;run=when;if=z1h<60",               // no do=
      "run=times;at=8:00;do=aux1",               // times needs for=
      "run=every;every=10;for=20m;do=aux1",      // runs longer than its period
      "run=when;if=z4t>3;do=aux1",               // no zone 4
      "run=window;do=aux1",                      // window needs from/to
      "run=always;do=ha",                        // nothing to do in HA
      "run=always;do=ha;entity=x;start=switch",  // bad entity / action
      "run=when;if=z1h<60;for=30s;do=aux1",      // for= with when needs rest=
      "run=bogus;do=aux1",
      "run=always;do=aux1;entity=switch.a",                                 // entity only for do=ha
      "run=always;do=aux1;wat=1",                                           // unknown key
      "run=when;if=alarm>3;do=aux1",                                        // a flag has no threshold
      "run=when;if=ha:sensor<3;do=aux1",                                    // not an entity id
      "run=when;if=z1t=3;do=aux1",                                          // = only for HA states
      "run=always;level=time:07:00=0;do=ha;entity=light.x;data=b={level}",  // one point
      "run=always;do=ha;entity=light",
      "run=always;step=2;do=aux1",                // step without level
      "run=always;level=z1d:0=30,3=100;do=aux1",  // level only for do=ha
      "run=times;at=18:00;for=1s;do=sound",       // sound job without a sound
      "run=always;do=aux1;sound=boop",            // unknown tune
      "run=every;every=2880;for=20s;do=aux1",     // longer than a day
      "run=always;rest=40000;do=aux1",            // over a week, once in minutes
  };
  for (const char *b : bad) {
    CAPTURE(b);
    const Job j = parse_job(b);
    CHECK_FALSE(j.valid);
    CHECK_FALSE(j.error.empty());
  }
}

TEST_CASE("jobs: a full definition") {
  const Job j = parse_job(
      "name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.fogger;"
      "data=a=1&msg=hi; there");
  REQUIRE(j.valid);
  CHECK(j.stop == "homeassistant.turn_off");
  REQUIRE(j.data.size() == 2);
  CHECK(j.data[1].second == "hi; there");  // data= takes the rest of the line
  CHECK(threshold_at(j, 7 * 60) == 85.0f);
  CHECK(threshold_at(j, 9 * 60) == 70.0f);
  CHECK(threshold_at(j, 21 * 60) == 85.0f);
  CHECK(j.rest_s == 1200);
  CHECK(j.for_s == 45);
}

TEST_CASE("jobs: stop actions") {
  CHECK(parse_job("run=always;do=ha;start=notify.mobile_app_x;data=message=hot").stop.empty());
  CHECK(parse_job("run=always;do=ha;entity=switch.a;start=switch.turn_on").stop == "switch.turn_off");
  const Job none = parse_job("run=always;do=ha;entity=switch.a;stop=none");
  CHECK(none.valid);
  CHECK(none.stop.empty());
  const Job light = parse_job(
      "name=Sunrise;run=window;from=07:00;to=20:00;do=ha;entity=light.uvb;start=light.turn_on;"
      "level=time:07:00=0,08:00=100,19:00=100,20:00=0;data=brightness_pct={level}");
  CHECK(light.valid);
  CHECK(light.stop == "light.turn_off");
}

TEST_CASE("jobs: Home Assistant inputs") {
  const Job a = parse_job(
      "name=Cold;run=when;if=ha:sensor.room_temperature<18;do=ha;entity=climate.room;"
      "start=climate.set_temperature;stop=none;data=temperature=21");
  REQUIRE(a.valid);
  CHECK(a.ha_entity == "sensor.room_temperature");
  CHECK(a.ha_attr.empty());
  CHECK(a.op == Op::LT);
  const Job b = parse_job("run=when;if=ha:climate.viv.current_temperature>30;do=aux1");
  CHECK(b.ha_entity == "climate.viv");
  CHECK(b.ha_attr == "current_temperature");
  const Job c = parse_job("run=when;if=ha:input_select.mode!=holiday;do=aux1");
  CHECK(c.op == Op::NE);
  CHECK(c.text == "holiday");
  const Job d = parse_job("run=when;if=!ha:binary_sensor.door;do=aux1");
  CHECK(d.negate);
  CHECK(d.op == Op::FLAG);
  CHECK(ha_number("on") == 1.0f);
  CHECK(ha_number("closed") == 0.0f);
  CHECK(std::isnan(ha_number("unavailable")));
  CHECK(ha_number("21.5") == 21.5f);
}

TEST_CASE("jobs: sounds") {
  CHECK(parse_job("name=Feed;run=times;at=18:00;for=1s;do=sound;sound=chime").valid);
  CHECK(parse_job("run=always;do=aux1;sound=x:d=8,o=6,b=140:c,e").valid);
  CHECK(parse_job("run=when;if=alarm;do=ha;entity=tts.piper;start=tts.speak;sound=alert;"
                  "data=media_player_entity_id=media_player.kitchen&message=Reptiles: {alarms}")
            .valid);
  CHECK(buzzer_tune("Chime") == buzzer_tune("chime"));
  CHECK(buzzer_tune("x:d=8,o=6,b=140:c") == "x:d=8,o=6,b=140:c");
}

TEST_CASE("jobs: midnight-crossing window") { CHECK(parse_job("run=window;from=20:00;to=08:00;do=aux1").valid); }

namespace {
struct Runner {
  Engine e;
  float hum{70.0f};
  float dev{-1.0f};
  std::string ha0{"19.0"};
  std::string ha1{"off"};
  uint32_t t{0};
  float minute{7 * 60 + 59};
  int ons[8]{};

  void step(int seconds) {
    for (int s = 0; s < seconds; s++) {
      this->t += 1000;
      this->minute += 1.0f / 60.0f;
      Engine::Inputs in;
      in.now_ms = this->t;
      in.minute = static_cast<int>(this->minute) % 1440;
      in.minute_f = this->minute;
      in.day = 1;
      in.value = [this](const Source &src) {
        if (src.kind == Src::HUM)
          return this->hum;
        if (src.kind == Src::DEV)
          return this->dev;
        return NAN;
      };
      in.ha_state = [this](int j) -> const std::string * {
        return j == 0 ? &this->ha0 : j == 1 ? &this->ha1 : nullptr;
      };
      this->e.tick(in);
      for (const auto &tr : this->e.take_transitions()) {
        if (tr.on) {
          this->ons[tr.job]++;
          this->e.level_sent(tr.job, this->t);
        }
      }
    }
  }
};
}  // namespace

TEST_CASE("engine: conditions, hysteresis, max run and rest, times, every, job chains") {
  Runner r;
  r.e.resize(4);
  r.e.set_def(0, "name=Fog;run=when;if=z1h<60;hys=5;max=10;rest=5;do=aux1");
  r.e.set_def(1, "run=times;at=08:00,12:00;for=30s;do=aux2");
  r.e.set_def(2, "run=every;from=08:00;to=10:00;every=30;for=1m;do=aux3");
  r.e.set_def(3, "run=when;if=job1;do=aux4");
  for (int i = 0; i < 4; i++)
    r.e.set_enabled(i, true);
  r.step(30);
  CHECK_FALSE(r.e.running(0));
  r.hum = 59;
  r.step(2);
  CHECK(r.e.running(0));
  r.step(2);
  CHECK(r.e.running(3));  // follows job 1
  r.hum = 62;
  r.step(5);
  CHECK(r.e.running(0));  // hysteresis
  r.step(600);
  CHECK_FALSE(r.e.running(0));  // max run 10 min
  r.hum = 66;
  r.step(400);
  CHECK_FALSE(r.e.running(0));
  r.hum = 50;
  r.step(10);
  CHECK(r.e.running(0));  // rest over
  CHECK(r.ons[1] == 1);   // 08:00
  CHECK(r.ons[2] >= 1);
  r.e.run_now(1, r.t);
  r.step(1);
  CHECK(r.e.running(1));
  r.step(31);
  CHECK_FALSE(r.e.running(1));
  r.e.set_enabled(0, false);
  r.step(1);
  CHECK_FALSE(r.e.running(0));
}

TEST_CASE("engine: Home Assistant inputs and levels") {
  Runner r;
  r.minute = 6 * 60 + 59;
  r.e.resize(4);
  r.e.set_def(0, "run=when;if=ha:sensor.room_temperature<18;hys=0.5;do=aux1");
  r.e.set_def(1, "run=when;if=ha:climate.viv=heat;do=aux2");
  r.e.set_def(2,
              "name=Sunrise;run=window;from=07:00;to=20:00;do=ha;entity=light.uvb;start=light.turn_on;"
              "level=time:07:00=0,08:00=100,19:00=100,20:00=0;step=5;data=brightness_pct={level}");
  r.e.set_def(3,
              "run=when;if=z2d>0;do=ha;entity=fan.viv2;start=fan.turn_on;level=z2d:0=30,3=100;step=5;"
              "data=percentage={level}");
  for (int i = 0; i < 4; i++)
    r.e.set_enabled(i, true);
  r.step(5);
  CHECK_FALSE(r.e.running(0));
  r.ha0 = "17.9";
  r.step(2);
  CHECK(r.e.running(0));
  r.ha0 = "18.3";
  r.step(2);
  CHECK(r.e.running(0));  // inside the hysteresis
  r.ha0 = "18.6";
  r.step(2);
  CHECK_FALSE(r.e.running(0));
  r.ha1 = "heat";
  r.step(2);
  CHECK(r.e.running(1));
  r.ha1 = "unavailable";
  r.step(2);
  CHECK_FALSE(r.e.running(1));  // a lost reading stops it
  r.step(120);
  CHECK(r.e.running(2));
  CHECK(r.e.level(2) == doctest::Approx(3.3f).epsilon(0.5));
  r.dev = 0.5f;
  r.step(2);
  CHECK(r.e.running(3));
  r.dev = 3.5f;
  r.step(15);
  CHECK(r.e.level(3) == doctest::Approx(100.0f));
}

TEST_CASE("formatting helpers") {
  CHECK(fmt_minute(0) == "00:00");
  CHECK(fmt_minute(8 * 60 + 5) == "08:05");
}

TEST_CASE("jobs: what a job may refer to follows the controller's own counts") {
  Limits five;
  five.zones = numbered("Zone", 5);
  five.heaters = 6;
  five.aux = 6;
  CHECK_FALSE(parse_job("run=when;if=z5t>30;do=aux1").valid);  // the standard controller has 3 zones
  CHECK(parse_job("run=when;if=z5t>30;do=aux1", five).valid);
  CHECK_FALSE(parse_job("run=when;if=z6t>30;do=aux1", five).valid);
  CHECK(parse_job("run=when;if=h6>50;do=aux6", five).valid);
  CHECK_FALSE(parse_job("run=always;do=aux5").valid);
  CHECK_FALSE(parse_job("run=when;if=job9;do=aux1").valid);
  CHECK(parse_job("run=when;if=z1h<60;do=aux1;data=x=1").error == "start, stop, entity and data are for do=ha");
}

TEST_CASE("jobs: relays and dimmers by their names now, and as earlier firmware wrote them") {
  for (const char *text : {"run=when;if=d2>50;do=relay3", "run=when;if=h2>50;do=aux3"}) {
    CAPTURE(text);
    const Job j = parse_job(text);
    REQUIRE(j.valid);
    CHECK(j.target == Target::AUX);
    CHECK(j.aux == 2);
    CHECK(j.src.kind == Src::HEAT);
    CHECK(j.src.idx == 1);
  }
  CHECK_FALSE(parse_job("run=always;do=relay9").valid);
}

TEST_CASE("engine: renaming a zone or job elsewhere doesn't disturb a job's state") {
  Limits lim;
  Engine e;
  e.resize(1);
  e.set_limits(lim);
  const std::string def = "run=always;max=1;do=aux1";
  const auto tick = [&](uint32_t s) {
    e.set_def(0, def);
    e.set_enabled(0, true);
    Engine::Inputs in;
    in.now_ms = s * 1000;
    e.tick(in);
  };
  tick(1);
  tick(62);
  REQUIRE_FALSE(e.running(0));  // stopped at its longest run
  lim.aux++;
  e.set_limits(lim);
  tick(63);
  CHECK_FALSE(e.running(0));
}

TEST_CASE("jobs: 24:00 ends the day in a level, and is midnight elsewhere") {
  const Job j = parse_job("run=always;level=time:12:00=100,24:00=0;do=ha;entity=light.x;data=b={level}");
  REQUIRE(j.valid);
  CHECK(j.level_pts.back().first == 1440.0f);
  CHECK(parse_job("run=window;from=20:00;to=24:00;do=aux1").to == 0);
}

TEST_CASE("engine: run now keeps to max=, for= added to a running job counts, and a rest never eats a run") {
  Runner r;
  r.e.resize(1);
  r.e.set_def(0, "run=when;if=z1h<10;max=30s;do=aux1");
  r.e.set_enabled(0, true);
  r.step(1);
  r.e.run_now(0, r.t);
  CHECK(r.e.running(0));
  r.step(32);
  CHECK_FALSE(r.e.running(0));

  r.e.set_def(0, "run=always;do=aux1");
  r.step(5);
  REQUIRE(r.e.running(0));
  r.e.set_def(0, "run=always;for=45s;rest=20;do=aux1");
  r.step(60);
  CHECK_FALSE(r.e.running(0));

  r.e.set_enabled(0, false);
  r.step(1);
  r.e.run_now(0, r.t);  // disabled: stays off
  CHECK_FALSE(r.e.running(0));
}
