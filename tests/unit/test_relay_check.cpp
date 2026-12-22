#include <doctest/doctest.h>

#include <cmath>

#include <string>
#include <vector>

#include "relay_check.h"

using namespace esphome::viv_core;

namespace {
const Timing T;
struct Log {
  std::vector<std::string> lines;
  std::function<void(const std::string &)> fn() {
    return [this](const std::string &s) { this->lines.push_back(s); };
  }
};
constexpr uint32_t BOOT = 0;
constexpr uint32_t LATER = 10 * SECOND_MS;
}  // namespace

TEST_CASE("relay monitor: welded contacts (mains with the relay off)") {
  RelayMonitor m;
  Log log;
  m.update(false, false, 100.0f, LATER, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NONE);  // must hold for relay_judge first
  m.update(false, false, 100.0f, LATER + T.relay_judge + 1, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::STUCK_CLOSED);
  REQUIRE(log.lines.size() == 1);
  CHECK(log.lines[0].find("SCRAM relay stuck closed") != std::string::npos);
  uint32_t now = LATER + T.relay_judge + 1000;
  m.update(false, false, 0.0f, now, BOOT, T, log.fn());
  m.update(false, false, 0.0f, now + T.relay_judge + 1, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NONE);
  CHECK(log.lines.back() == "Relay check OK again");
}

TEST_CASE("relay monitor: no mains with the relay on") {
  RelayMonitor m;
  Log log;
  m.update(true, false, 0.0f, LATER, BOOT, T, log.fn());  // relay just changed: waits
  CHECK(m.fault() == RelayFault::NONE);
  m.update(true, false, 0.0f, LATER + T.relay_judge + 1, BOOT, T, log.fn());
  m.update(true, false, 0.0f, LATER + 2 * T.relay_judge + 2, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NO_MAINS);
  m.update(true, false, 120.0f, LATER + 2 * T.relay_judge + 3, BOOT, T, log.fn());  // 60 Hz mains
  m.update(true, false, 120.0f, LATER + 3 * T.relay_judge + 4, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NONE);
}

TEST_CASE("relay monitor: the watcher's relay stuck closed") {
  RelayMonitor m;
  Log log;
  m.update(true, true, 100.0f, LATER, BOOT, T, log.fn());
  m.update(true, true, 100.0f, LATER + T.relay_judge + 1, BOOT, T, log.fn());
  m.update(true, true, 100.0f, LATER + 2 * T.relay_judge + 2, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::WATCHER_STUCK);
  m.update(true, true, 0.0f, LATER + 2 * T.relay_judge + 3, BOOT, T, log.fn());
  m.update(true, true, 0.0f, LATER + 3 * T.relay_judge + 4, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NONE);
}

TEST_CASE("relay monitor: nothing judged without a reading, or straight after boot") {
  RelayMonitor m;
  Log log;
  m.update(false, false, NAN, LATER, BOOT, T, log.fn());
  m.update(false, false, 100.0f, T.relay_boot_judge, BOOT, T, log.fn());
  CHECK(m.fault() == RelayFault::NONE);
  CHECK(log.lines.empty());
}

TEST_CASE("relay monitor: interference on the Z-C line is never taken for mains") {
  RelayMonitor m;
  Log log;
  uint32_t now = LATER;
  // Bursts and rates outside the mains band, as seen with a floating Z-C pin.
  const float noisy[] = {40.0f, 0.0f, 300.0f, 25.0f, 0.0f, 60.0f, 500.0f, 2.0f, 70.0f, 150.0f};
  for (int i = 0; i < 30; i++) {
    m.update(false, false, noisy[i % 10], now, BOOT, T, log.fn());
    now += SECOND_MS;
  }
  CHECK(m.fault() == RelayFault::NONE);
  CHECK(log.lines.empty());
}

TEST_CASE("relay monitor: a verdict that flickers is not reported") {
  RelayMonitor m;
  Log log;
  uint32_t now = LATER;
  for (int i = 0; i < 30; i++) {
    m.update(false, false, (i % 2 == 0) ? 100.0f : 0.0f, now, BOOT, T, log.fn());
    now += SECOND_MS;
  }
  CHECK(m.fault() == RelayFault::NONE);
  CHECK(log.lines.empty());
}

namespace {
const Cron NOON = [] {
  Cron c;
  c.parse("0 12 * * *");
  return c;
}();

/// Thursday 10 April, at hh:mm.
CalendarTime at(int hour, int minute = 0) {
  CalendarTime t;
  t.minute = minute;
  t.hour = hour;
  t.day_of_month = 10;
  t.month = 4;
  t.day_of_week = 4;
  t.day_of_year = 100;
  return t;
}

ProofTest::Input closed(RelayFault f = RelayFault::NONE) {
  ProofTest::Input in{};
  in.scram_closed = true;
  in.clock_valid = true;
  in.when = at(9);
  in.schedule = &NOON;
  in.relay_fault = f;
  in.mains_hz = 100.0f;
  in.watcher_ok = true;
  return in;
}
}  // namespace

TEST_CASE("proof test: the full sequence with a watcher") {
  ProofTest p;
  Log log;
  auto in = closed();
  in.watcher_fitted = true;
  p.request();
  uint32_t now = 1000;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::NONE);
  CHECK(p.running());
  CHECK(log.lines.back() == "Relay self-test started");
  now += T.proof_outputs_off + 1;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::OPEN_RELAY);
  now += T.proof_relay_open + 1;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::CLOSE_RELAY);
  now += T.proof_relay_closed + 1;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::WATCHER_OPEN);
  CHECK(log.lines.back() == "Relay self-test: SCRAM relay passed");
  in.mains_hz = 0.0f;
  in.watcher_ok = false;
  now += T.proof_watcher_open + 1;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::WATCHER_CLOSE);
  CHECK(log.lines.back() == "Relay self-test: watcher relay opened");
  CHECK(p.update(in, now + 100, T, log.fn()) == ProofTest::Command::NONE);
  in.watcher_ok = true;
  CHECK(p.update(in, now + 200, T, log.fn()) == ProofTest::Command::RESETTLE);
  CHECK(log.lines.back() == "Relay self-test: watcher back, passed");
  CHECK_FALSE(p.running());
}

TEST_CASE("proof test: failures are reported") {
  ProofTest p;
  Log log;
  p.request();
  auto in = closed(RelayFault::NO_MAINS);
  uint32_t now = 0;
  p.update(in, now, T, log.fn());
  now += T.proof_outputs_off + 1;
  p.update(in, now, T, log.fn());
  now += T.proof_relay_open + 1;
  p.update(in, now, T, log.fn());
  now += T.proof_relay_closed + 1;
  CHECK(p.update(in, now, T, log.fn()) == ProofTest::Command::NONE);
  CHECK(log.lines.back() == "Relay self-test: FAILED (no mains at dimmer with relay on)");
  CHECK_FALSE(p.running());

  ProofTest w;
  auto win = closed();
  win.watcher_fitted = true;
  w.request();
  now = 0;
  w.update(win, now, T, log.fn());
  for (uint32_t step : {T.proof_outputs_off, T.proof_relay_open, T.proof_relay_closed, T.proof_watcher_open}) {
    now += step + 1;
    w.update(win, now, T, log.fn());
  }
  CHECK(log.lines.back() == "Relay self-test: watcher relay FAILED to cut mains");
  win.watcher_ok = false;
  w.update(win, now + 1, T, log.fn());
  w.update(win, now + 2 + T.proof_watcher_back, T, log.fn());
  CHECK(log.lines.back() == "Relay self-test: watcher didn't allow heating again within 15 s");
}

TEST_CASE("proof test: on schedule (noon), once per due minute; waits for a self-tune; stops if SCRAM opens") {
  ProofTest p;
  Log log;
  auto in = closed();
  in.when = at(12);
  p.update(in, 0, T, log.fn());
  CHECK(p.running());
  in.scram_closed = false;
  p.update(in, 1, T, log.fn());
  CHECK_FALSE(p.running());
  CHECK(log.lines.back() == "Relay self-test stopped: SCRAM opened");
  in.scram_closed = true;
  p.update(in, 2, T, log.fn());
  CHECK_FALSE(p.running());  // already done this minute
  in.when = at(12, 1);
  p.update(in, 3, T, log.fn());
  CHECK_FALSE(p.running());  // the schedule says 12:00 only

  ProofTest q;
  auto tuning = closed();
  tuning.tuning = true;
  q.request();
  q.update(tuning, 0, T, log.fn());
  CHECK_FALSE(q.running());
  tuning.tuning = false;
  q.update(tuning, 1, T, log.fn());
  CHECK(q.running());

  ProofTest open;
  auto relay_open = closed();
  relay_open.scram_closed = false;
  open.request();
  open.update(relay_open, 0, T, log.fn());
  CHECK(log.lines.back() == "Relay self-test: relay open, no mains at dimmer: OK");
}

TEST_CASE("proof test: follows a weekly schedule") {
  Cron sundays;
  REQUIRE(sundays.parse("30 3 * * 0"));
  ProofTest p;
  Log log;
  auto in = closed();
  in.schedule = &sundays;
  in.when = at(3, 30);  // a Thursday
  p.update(in, 0, T, log.fn());
  CHECK_FALSE(p.running());
  in.when.day_of_week = 0;
  p.update(in, 1, T, log.fn());
  CHECK(p.running());
}
