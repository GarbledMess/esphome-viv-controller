#include <doctest/doctest.h>

#include <algorithm>
#include <vector>

#include "probe_poll.h"

using namespace esphome::viv_core;

namespace {
/// A probe's answer to the read: temperature and humidity x10, with its CRC.
std::vector<uint8_t> answer(uint8_t address, int16_t temp10, uint16_t rh10) {
  std::vector<uint8_t> f{address,
                         0x04,
                         0x04,
                         static_cast<uint8_t>(static_cast<uint16_t>(temp10) >> 8),
                         static_cast<uint8_t>(temp10 & 0xFF),
                         static_cast<uint8_t>(rh10 >> 8),
                         static_cast<uint8_t>(rh10 & 0xFF)};
  const uint16_t c = watch::modbus_crc(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(c & 0xFF));
  f.push_back(static_cast<uint8_t>(c >> 8));
  return f;
}

bool feed_all(ProbePoller &p, const std::vector<uint8_t> &bytes, uint32_t now, ProbeAnswer &out) {
  bool got = false;
  for (const uint8_t b : bytes)
    got |= p.feed(b, now, out);
  return got;
}
}  // namespace

TEST_CASE("probe poll: the XY-MD0x read request (as its manual gives it)") {
  CHECK(ProbePoller::request_for(1) == std::vector<uint8_t>{0x01, 0x04, 0x00, 0x01, 0x00, 0x02, 0x20, 0x0B});
}

TEST_CASE("probe poll: asks each probe in turn, reads its answer, signed temperature") {
  ProbePoller p;
  p.set_addresses({1, 2});
  auto r = p.next_request(0);
  REQUIRE(r.size() == 8);
  CHECK(r[0] == 1);
  CHECK(p.next_request(10).empty());  // one at a time
  ProbeAnswer a;
  REQUIRE(feed_all(p, answer(1, 305, 546), 50, a));
  CHECK(a.address == 1);
  CHECK(a.ok);
  CHECK(a.temperature == doctest::Approx(30.5f));
  CHECK(a.humidity == doctest::Approx(54.6f));
  CHECK(p.next_request(100).empty());  // the bus's quiet time
  r = p.next_request(260);
  REQUIRE(!r.empty());
  CHECK(r[0] == 2);
  REQUIRE(feed_all(p, answer(2, -205, 900), 300, a));
  CHECK(a.temperature == doctest::Approx(-20.5f));
  CHECK(p.next_request(600).empty());  // both asked: next due 5 s after each was asked
  r = p.next_request(5000);
  REQUIRE(!r.empty());
  CHECK(r[0] == 1);
}

TEST_CASE("probe poll: a probe that doesn't answer times out, and an answer from another is ignored") {
  ProbePoller p;
  p.set_addresses({3});
  REQUIRE(!p.next_request(0).empty());
  ProbeAnswer a;
  CHECK_FALSE(feed_all(p, answer(4, 200, 500), 20, a));  // not the one asked
  CHECK_FALSE(p.timed_out(400, a));
  REQUIRE(p.timed_out(600, a));
  CHECK(a.address == 3);
  CHECK_FALSE(a.ok);
  // Asked again 5 s after it was asked, give or take one check of address 1 for a new probe.
  uint32_t again = 0;
  for (uint32_t now = 700; now < 7000 && again == 0; now += 10) {
    const ProbePoller::Frame f = p.next_request(now);
    if (!f.empty() && f[0] == 3)
      again = now;
    p.timed_out(now, a);
  }
  CHECK(again >= 5000);
  CHECK(again <= 5000 + POLL_TIMEOUT_MS + POLL_GAP_MS);
}

TEST_CASE("probe poll: a corrupted answer is dropped; a new address is asked at once; a dropped one forgotten") {
  ProbePoller p;
  p.set_addresses({1});
  REQUIRE(!p.next_request(0).empty());
  auto bad = answer(1, 250, 600);
  bad[4] ^= 0x01;
  ProbeAnswer a;
  CHECK_FALSE(feed_all(p, bad, 30, a));
  REQUIRE(p.timed_out(600, a));
  p.set_addresses({1, 9});
  const auto r = p.next_request(900);
  REQUIRE(!r.empty());
  CHECK(r[0] == 9);      // never asked: first
  p.set_addresses({1});  // 9 removed while it was being asked
  CHECK_FALSE(feed_all(p, answer(9, 250, 600), 950, a));
  CHECK_FALSE(p.timed_out(2000, a));
  CHECK(p.next_request(5000)[0] == 1);
}

TEST_CASE("probe poll: a silent probe no heater uses is asked once a minute; a used one every poll") {
  ProbePoller p;
  p.set_addresses({1, 2});
  p.set_used({1});  // a heater uses probe 1's zone; nothing uses probe 2's
  ProbeAnswer a;
  uint32_t now = 0;
  int asked1 = 0;
  int asked2 = 0;
  for (; now < 120 * 1000; now += 50) {
    const ProbePoller::Frame f = p.next_request(now);
    if (!f.empty())
      (f[0] == 1 ? asked1 : asked2)++;
    p.timed_out(now, a);  // neither ever answers
  }
  CHECK(asked1 >= 20);  // every 5 s for 2 min
  CHECK(asked2 <= 3);   // at start, then about once a minute
  CHECK(asked2 >= 2);
}

TEST_CASE("probe poll: an unused probe that answers is still read every poll") {
  ProbePoller p;
  p.set_addresses({7});
  p.set_used({});
  ProbeAnswer a;
  int read = 0;
  for (uint32_t now = 0; now < 60 * 1000; now += 50) {
    const ProbePoller::Frame f = p.next_request(now);
    if (!f.empty() && f[0] == 7 && feed_all(p, answer(7, 250, 500), now + 20, a))
      read++;
    p.timed_out(now, a);  // address 1, checked for a new probe: nothing there
  }
  CHECK(read >= 11);
}

TEST_CASE("probe poll: the address change is the XY-MD02 datasheet's own example") {
  // XY-MD02 datasheet: "0x01 0x06 0x01 0x01 0x00 0x08 0xD8 0x30" changes address 1 to 8.
  const ProbePoller::Frame f = ProbePoller::readdress_for(1, 8);
  CHECK(f == ProbePoller::Frame{0x01, 0x06, 0x01, 0x01, 0x00, 0x08, 0xD8, 0x30});
}

namespace {
/// Runs the poller for `ms`, answering for every address in `present` (temperature 25.0 °C).
void run_bus(ProbePoller &p, const std::vector<uint8_t> &present, uint32_t &now, uint32_t ms) {
  ProbeAnswer a;
  for (const uint32_t end = now + ms; now < end; now += 10) {
    const ProbePoller::Frame f = p.next_request(now);
    const bool there = !f.empty() && f[1] == 0x04 && std::count(present.begin(), present.end(), f[0]) > 0;
    if (there)
      feed_all(p, answer(f[0], 250, 500), now + 5, a);
    p.timed_out(now, a);
  }
}
}  // namespace

TEST_CASE("probe poll: a scan finds every probe on the bus, zones' probes included, then stops") {
  ProbePoller p;
  p.set_addresses({1});
  p.start_scan();
  uint32_t now = 0;
  run_bus(p, {1, 9, 200}, now, 240 * 1000);
  CHECK_FALSE(p.scanning());
  CHECK(p.scan_position() == PROBE_ADDRESS_MAX);
  REQUIRE(p.found().size() == 3);
  CHECK(p.found()[0].address == 1);
  CHECK(p.found()[1].address == 9);
  CHECK(p.found()[2].address == 200);
  CHECK(p.found()[1].temperature == doctest::Approx(25.0f));
}

TEST_CASE("probe poll: a scan never holds up the zones' own probes") {
  ProbePoller p;
  p.set_addresses({1});
  p.start_scan();
  ProbeAnswer a;
  uint32_t last_poll = 0;
  uint32_t worst_gap = 0;
  for (uint32_t now = 0; now < 60 * 1000; now += 10) {
    const ProbePoller::Frame f = p.next_request(now);
    if (!f.empty() && f[0] == 1) {
      worst_gap = std::max(worst_gap, now - last_poll);
      last_poll = now;
      feed_all(p, answer(1, 250, 500), now + 5, a);
    }
    p.timed_out(now, a);
  }
  CHECK(worst_gap <= POLL_PERIOD_MS + POLL_TIMEOUT_MS + POLL_GAP_MS);
}

TEST_CASE("probe poll: a changed address is checked, and a probe that needs a power cycle says so") {
  ProbePoller p;
  uint32_t now = 0;
  REQUIRE(p.readdress(1, 5));
  CHECK_FALSE(p.readdress(1, 6));  // one at a time
  const ProbePoller::Frame f = p.next_request(now);
  CHECK(f == ProbePoller::readdress_for(1, 5));
  run_bus(p, {5}, now, 5000);  // it answers at 5 at once
  CHECK(p.readdress_state() == Readdress::DONE);

  ProbePoller q;
  now = 0;
  REQUIRE(q.readdress(1, 6));
  run_bus(q, {1}, now, 10 * 1000);  // still answers only at 1 (needs a power cycle)
  CHECK(q.readdress_state() == Readdress::NOT_YET);
  CHECK(q.readdress(1, 6));  // can be tried again
}

TEST_CASE("probe poll: bad address changes are refused") {
  ProbePoller p;
  CHECK_FALSE(p.readdress(0, 5));
  CHECK_FALSE(p.readdress(1, 248));
  CHECK_FALSE(p.readdress(3, 3));
  CHECK(p.readdress_state() == Readdress::IDLE);
}

TEST_CASE("probe poll: a scan's silences aren't reported as a zone's probe") {
  ProbePoller p;
  p.start_scan();
  ProbeAnswer a;
  bool reported = false;
  for (uint32_t now = 0; now < 5000; now += 10) {
    p.next_request(now);
    reported |= p.timed_out(now, a);
  }
  CHECK_FALSE(reported);
}

namespace {
/// Two probes answering at once: on RS485 the line is driven both ways where they differ, and the
/// controller reads a mix; here each bit low wins (any mix that breaks the CRC does the same).
std::vector<uint8_t> collided(const std::vector<uint8_t> &x, const std::vector<uint8_t> &y) {
  std::vector<uint8_t> out;
  for (size_t i = 0; i < x.size(); i++)
    out.push_back(static_cast<uint8_t>(x[i] & y[i]));
  return out;
}
}  // namespace

TEST_CASE("probe poll: probes answering together at one address are flagged, and kept from a change") {
  ProbePoller p;
  p.set_addresses({1});
  ProbeAnswer a;
  REQUIRE_FALSE(p.next_request(0).empty());
  CHECK_FALSE(feed_all(p, collided(answer(1, 251, 560), answer(1, 236, 610)), 20, a));
  CHECK(p.timed_out(600, a));
  CHECK_FALSE(a.ok);
  CHECK(p.garbled() == std::vector<uint8_t>{1});
  CHECK_FALSE(p.readdress(1, 5));  // it would change every probe there

  REQUIRE_FALSE(p.next_request(5000).empty());
  REQUIRE(feed_all(p, answer(1, 251, 560), 5020, a));  // only one left
  CHECK(p.garbled().empty());
  CHECK(p.readdress(1, 5));
}

TEST_CASE("probe poll: the request's own echo and a stray byte aren't a garbled answer") {
  ProbePoller p;
  p.set_addresses({3});
  ProbeAnswer a;
  const ProbePoller::Frame f = p.next_request(0);
  feed_all(p, f, 5, a);       // an RS485 board that hears itself
  feed_all(p, {0x00}, 6, a);  // and one glitch
  CHECK(p.timed_out(600, a));
  CHECK(p.garbled().empty());
}

TEST_CASE("probe poll: a scan flags garbled addresses afresh") {
  ProbePoller p;
  p.start_scan();
  ProbeAnswer a;
  REQUIRE(p.next_request(0) == ProbePoller::request_for(1));
  feed_all(p, collided(answer(1, 200, 500), answer(1, 210, 400)), 10, a);
  p.timed_out(600, a);
  CHECK(p.garbled() == std::vector<uint8_t>{1});
  p.start_scan();
  CHECK(p.garbled().empty());
}

TEST_CASE("probe poll: the zones' probes are listed without a scan, with their latest reading") {
  ProbePoller p;
  p.set_addresses({1});
  ProbeAnswer a;
  REQUIRE_FALSE(p.next_request(0).empty());
  REQUIRE(feed_all(p, answer(1, 251, 560), 20, a));
  REQUIRE(p.found().size() == 1);
  CHECK(p.found()[0].address == 1);
  REQUIRE_FALSE(p.next_request(5000).empty());
  REQUIRE(feed_all(p, answer(1, 262, 540), 5020, a));
  REQUIRE(p.found().size() == 1);
  CHECK(p.found()[0].temperature == doctest::Approx(26.2f));
}

namespace {
/// A probe bus where each probe has the address it answers at; a readdress frame is remembered
/// and only taken at the next power-on (power_cycle), as an XY-MD02 does.
struct Bus {
  std::vector<uint8_t> at;       // each probe's address now
  std::vector<uint8_t> pending;  // each probe's address after its next power-on
  void plug(uint8_t address) {
    at.push_back(address);
    pending.push_back(address);
  }
  void power_cycle() { at = pending; }
  void run(ProbePoller &p, uint32_t &now, uint32_t ms) {
    ProbeAnswer a;
    for (const uint32_t end = now + ms; now < end; now += 10) {
      const ProbePoller::Frame f = p.next_request(now);
      if (!f.empty() && f[1] == 0x06) {
        for (size_t i = 0; i < at.size(); i++)
          if (at[i] == f[0])
            pending[i] = f[5];  // every probe at that address takes it
      } else if (!f.empty()) {
        const auto n = std::count(at.begin(), at.end(), f[0]);
        if (n == 1)
          feed_all(p, answer(f[0], 250, 500), now + 5, a);
        else if (n > 1)
          feed_all(p, collided(answer(f[0], 250, 500), answer(f[0], 213, 671)), now + 5, a);
      }
      p.timed_out(now, a);
    }
  }
};

bool listed(const ProbePoller &p, uint8_t address) {
  return std::any_of(p.found().begin(), p.found().end(),
                     [address](const ProbeAnswer &f) { return f.address == address; });
}
}  // namespace

TEST_CASE("probe poll: a new probe at address 1 is given the next free address by itself") {
  ProbePoller p;
  p.set_addresses({2});  // a zone's probe at 2
  Bus bus;
  bus.plug(2);
  uint32_t now = 0;
  bus.run(p, now, 10 * 1000);
  CHECK_FALSE(listed(p, 1));
  bus.plug(1);  // a new one
  bus.run(p, now, 10 * 1000);
  CHECK(bus.pending.back() == 3);  // 2 is the zone's: the lowest free one is 3
  CHECK(p.readdress_state() == Readdress::NOT_YET);
  CHECK(listed(p, 1));  // answers at 1 until it's power-cycled...
  bus.run(p, now, 30 * 1000);
  CHECK(bus.pending.back() == 3);  // ...and isn't readdressed again meanwhile
  bus.power_cycle();
  bus.run(p, now, 10 * 1000);
  CHECK(p.readdress_state() == Readdress::DONE);
  CHECK(listed(p, 3));
  CHECK_FALSE(listed(p, 1));  // gone from 1
  bus.plug(1);                // the next new one gets the next address
  bus.run(p, now, 10 * 1000);
  CHECK(bus.pending.back() == 4);
}

TEST_CASE("probe poll: two new probes plugged in together are left alone and flagged") {
  ProbePoller p;
  Bus bus;
  bus.plug(1);
  bus.plug(1);
  uint32_t now = 0;
  bus.run(p, now, 20 * 1000);
  CHECK(bus.pending == std::vector<uint8_t>{1, 1});  // no change sent: both would take it
  CHECK(p.garbled() == std::vector<uint8_t>{1});
  bus.at.pop_back();  // one unplugged
  bus.pending.pop_back();
  bus.run(p, now, 10 * 1000);
  CHECK(bus.pending == std::vector<uint8_t>{2});
  CHECK(p.garbled().empty());
}

TEST_CASE("probe poll: nothing is ever given address 1, and a zone at 1 is left alone") {
  ProbePoller p;
  CHECK_FALSE(p.readdress(5, PROBE_NEW_ADDRESS));
  ProbePoller old;
  old.set_addresses({1});  // a zone set up before zones couldn't use 1
  Bus bus;
  bus.plug(1);
  uint32_t now = 0;
  bus.run(old, now, 20 * 1000);
  CHECK(bus.pending == std::vector<uint8_t>{1});
}
