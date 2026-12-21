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
  r = p.next_request(600);  // both asked: next due 5 s after each was asked
  CHECK((r.empty() || r[0] > 2));
  p.timed_out(1200, a);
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
      asked1 += f[0] == 1 ? 1 : 0;
    if (!f.empty())
      asked2 += f[0] == 2 ? 1 : 0;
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
  run_bus(q, {1}, now, 10 * 1000);                       // still answers only at 1 (needs a power cycle)
  CHECK(q.readdress_state() == Readdress::UNCONFIRMED);  // and won't say what it's stored
  CHECK(q.readdress(1, 6));                              // can be tried again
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
  std::vector<uint8_t> at;           // each probe's address now
  std::vector<uint8_t> pending;      // each probe's address after its next power-on
  uint32_t latency{20};              // from the request to the first byte of the answer, ms
  int agree{0};                      // this many answers from probes sharing an address are identical
  int lose{0};                       // this many answers never arrive
  bool zeros{false};                 // the controller hears a zero for each byte it sends
  bool shows_pending{true};          // the address register reads back the new address before a power cycle
  bool readable{true};               // the address register can be read at all
  bool stores{true};                 // a change of address is stored
  uint32_t busy{0};                  // a probe is silent this long after storing an address, ms
  std::vector<uint32_t> busy_until;  // per probe
  int writes{0};                     // changes of address asked for
  struct Byte {
    uint32_t when;
    uint8_t value;
  };
  std::vector<Byte> line;  // what's on its way to the controller

  void plug(uint8_t address) {
    at.push_back(address);
    pending.push_back(address);
    busy_until.push_back(0);
  }
  void unplug_last() {
    at.pop_back();
    pending.pop_back();
    busy_until.pop_back();
  }
  void unplug_all() {
    at.clear();
    pending.clear();
    busy_until.clear();
  }
  void power_cycle() { at = pending; }

  void take_address(const ProbePoller::Frame &f, uint32_t now) {
    writes++;
    for (size_t i = 0; i < at.size(); i++)
      if (at[i] == f[0])
        busy_until[i] = now + busy;
    for (size_t i = 0; i < at.size(); i++)
      if (at[i] == f[0] && stores)
        pending[i] = f[5];  // every probe at that address takes it
  }
  void read(uint8_t address, uint32_t now) {
    for (uint32_t i = 0; zeros && i < 8; i++)
      line.push_back({now + 1 + i, 0x00});
    const auto n = std::count(at.begin(), at.end(), address);
    if (n == 0 || quiet(address, now) || (lose > 0 && lose-- > 0))
      return;
    const auto one = answer(address, 250, 500);
    const bool clean = n == 1 || (agree > 0 && agree-- > 0);
    uint32_t when = now + latency;
    for (const uint8_t b : clean ? one : collided(one, answer(address, 213, 671)))
      line.push_back({when++, b});  // 9600 baud: about a byte a ms
  }
  bool quiet(uint8_t address, uint32_t now) const {
    for (size_t i = 0; i < at.size(); i++)
      if (at[i] == address && now < busy_until[i])
        return true;
    return false;
  }
  /// Function 0x03, register 0x0101: the address it holds.
  void read_stored(uint8_t address, uint32_t now) {
    std::vector<uint8_t> all;
    for (size_t i = 0; i < at.size(); i++)
      if (at[i] == address)
        all.push_back(shows_pending ? pending[i] : at[i]);
    if (all.empty() || !readable || quiet(address, now))
      return;
    std::vector<uint8_t> f{address, 0x03, 0x02, 0x00, all[0]};
    const uint16_t crc = watch::modbus_crc(f.data(), f.size());
    f.push_back(static_cast<uint8_t>(crc & 0xFF));
    f.push_back(static_cast<uint8_t>(crc >> 8));
    if (all.size() > 1)
      f = collided(f, answer(address, 213, 671));
    uint32_t when = now + latency;
    for (const uint8_t b : f)
      line.push_back({when++, b});
  }
  void deliver(ProbePoller &p, uint32_t now) {
    ProbeAnswer a;
    for (const Byte &b : line)
      if (b.when <= now)
        p.feed(b.value, now, a);
    line.erase(std::remove_if(line.begin(), line.end(), [now](const Byte &b) { return b.when <= now; }), line.end());
  }
  void run(ProbePoller &p, uint32_t &now, uint32_t ms) {
    ProbeAnswer a;
    for (const uint32_t end = now + ms; now < end; now += 5) {
      deliver(p, now);
      p.timed_out(now, a);
      const ProbePoller::Frame f = p.next_request(now);
      if (!f.empty() && f[1] == 0x06)
        take_address(f, now);
      else if (!f.empty() && f[1] == 0x03)
        read_stored(f[0], now);
      else if (!f.empty())
        read(f[0], now);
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

namespace {
/// An address in poller.found(), and whether it's answering now.
bool answering(const ProbePoller &p, uint8_t address) {
  return std::any_of(p.found().begin(), p.found().end(),
                     [address](const ProbeAnswer &f) { return f.address == address && f.ok; });
}

/// How long a scan takes on `bus`, in ms (up to 5 minutes).
uint32_t scan_time(ProbePoller &p, Bus &bus, uint32_t &now) {
  const uint32_t start = now;
  p.start_scan();
  while (p.scanning() && now - start < 300 * 1000)
    bus.run(p, now, 100);
  return now - start;
}
}  // namespace

TEST_CASE("probe poll: the collision warning goes when the probes are unplugged") {
  ProbePoller p;
  Bus bus;
  bus.plug(1);
  bus.plug(1);
  uint32_t now = 0;
  bus.run(p, now, 10 * 1000);
  REQUIRE(p.garbled() == std::vector<uint8_t>{1});
  bus.unplug_all();
  bus.run(p, now, 10 * 1000);
  CHECK(p.garbled().empty());
}

TEST_CASE("probe poll: the collision warning goes when the one probe left has its own address") {
  ProbePoller p;
  Bus bus;
  bus.plug(1);
  bus.plug(1);
  uint32_t now = 0;
  bus.run(p, now, 10 * 1000);
  bus.unplug_all();
  bus.plug(5);  // one given an address before
  bus.run(p, now, 10 * 1000);
  CHECK(p.garbled().empty());
  scan_time(p, bus, now);
  CHECK(answering(p, 5));
}

TEST_CASE("probe poll: a collision a scan finds away from address 1 clears without another scan") {
  ProbePoller p;
  Bus bus;
  bus.plug(12);
  bus.plug(12);
  uint32_t now = 0;
  scan_time(p, bus, now);
  REQUIRE(p.garbled() == std::vector<uint8_t>{12});
  bus.unplug_last();
  bus.run(p, now, 10 * 1000);
  CHECK(p.garbled().empty());
  CHECK(answering(p, 12));
}

TEST_CASE("probe poll: a probe that's unplugged stops being shown as there, but keeps its address") {
  ProbePoller p;
  Bus bus;
  bus.plug(2);
  bus.plug(3);
  uint32_t now = 0;
  scan_time(p, bus, now);
  REQUIRE(answering(p, 2));
  REQUIRE(answering(p, 3));
  bus.unplug_last();
  bus.run(p, now, 15 * 1000);
  CHECK(answering(p, 2));
  CHECK_FALSE(answering(p, 3));
  CHECK(p.next_free() == 4);  // 3 may be plugged back in
}

TEST_CASE("probe poll: a new probe is dealt with even if the one before was never plugged back in") {
  ProbePoller p;
  Bus bus;
  bus.plug(1);
  uint32_t now = 0;
  bus.run(p, now, 15 * 1000);
  REQUIRE(bus.pending.back() == 2);
  bus.unplug_all();  // put aside, before it's powered up at 2
  bus.run(p, now, 5 * 1000);
  bus.plug(1);  // another new one
  bus.run(p, now, 15 * 1000);
  CHECK(bus.pending.back() == 3);  // not 2: that's the first one's
  bus.power_cycle();
  bus.plug(2);  // and the first comes back
  bus.run(p, now, 15 * 1000);
  CHECK(answering(p, 2));
  CHECK(answering(p, 3));
}

TEST_CASE("probe poll: two new probes that happen to agree once aren't taken for one") {
  ProbePoller p;
  Bus bus;
  bus.plug(1);
  bus.plug(1);
  bus.agree = 1;  // their first answers are the same, byte for byte
  uint32_t now = 0;
  bus.run(p, now, 20 * 1000);
  CHECK(bus.pending == std::vector<uint8_t>{1, 1});
  CHECK(p.garbled() == std::vector<uint8_t>{1});
}

TEST_CASE("probe poll: a scan takes under a minute, and is done with the low addresses in seconds") {
  ProbePoller p;
  p.set_addresses({2});
  Bus bus;
  bus.plug(2);
  bus.plug(6);
  bus.plug(240);
  uint32_t now = 0;
  p.start_scan();
  bus.run(p, now, 5 * 1000);
  CHECK(answering(p, 6));
  const uint32_t took = scan_time(p, bus, now);
  MESSAGE("a scan takes ", took, " ms");
  CHECK(took < 60 * 1000);
  CHECK(answering(p, 2));
  CHECK(answering(p, 6));
  CHECK(answering(p, 240));
}

TEST_CASE("probe poll: a scan finds a probe that's slow to answer") {
  for (const uint32_t latency : {20u, 80u, 130u, 200u, 350u, 450u}) {
    CAPTURE(latency);
    ProbePoller p;
    Bus bus;
    bus.latency = latency;
    bus.plug(7);
    bus.plug(100);
    uint32_t now = 0;
    scan_time(p, bus, now);
    CHECK(answering(p, 7));
    CHECK(answering(p, 100));
    CHECK(p.found().size() == 2);
    CHECK(p.garbled().empty());  // a late answer isn't a garbled one from the next address
  }
}

TEST_CASE("probe poll: a scan asks again where probes are usually put, so one lost answer isn't a miss") {
  ProbePoller p;
  Bus bus;
  bus.plug(4);
  bus.lose = 1;
  uint32_t now = 0;
  scan_time(p, bus, now);
  CHECK(answering(p, 4));
}

TEST_CASE("probe poll: a probe given an address before a restart is found again by itself") {
  Bus bus;
  bus.zeros = true;
  bus.plug(2);    // given 2, and power-cycled, before the controller restarted
  ProbePoller p;  // the restart: nothing remembered
  uint32_t now = 0;
  bus.run(p, now, 15 * 1000);
  CHECK(answering(p, 2));
  CHECK(p.garbled().empty());
}

TEST_CASE("probe poll: zeros heard while sending are never a garbled answer") {
  Bus bus;
  bus.zeros = true;
  ProbePoller p;
  uint32_t now = 0;
  bus.run(p, now, 10 * 1000);  // nothing plugged in at all
  CHECK(p.garbled().empty());
  bus.plug(1);
  bus.run(p, now, 10 * 1000);
  CHECK(bus.pending.back() == 2);
}

TEST_CASE("probe poll: a new probe never gets the address of one that's on the shelf, even after a restart") {
  Bus bus;
  bus.plug(1);
  ProbePoller p;
  p.add_known(2);  // kept over the restart; not plugged in
  uint32_t now = 0;
  bus.run(p, now, 20 * 1000);
  CHECK(bus.pending.back() == 3);
  CHECK(p.known() == std::vector<uint8_t>{2, 3});
}

TEST_CASE("probe poll: after a restart with nothing kept, a new probe doesn't get a plugged-in one's address") {
  Bus bus;
  bus.zeros = true;
  bus.plug(2);
  bus.plug(1);
  ProbePoller p;
  uint32_t now = 0;
  bus.run(p, now, 20 * 1000);
  CHECK(bus.pending == std::vector<uint8_t>{2, 3});
}

TEST_CASE("probe poll: an answer is read, and a collision still noticed, after any number of zeros") {
  for (size_t zeros = 0; zeros <= 20; zeros++) {
    CAPTURE(zeros);
    ProbePoller p;
    p.set_addresses({4});
    REQUIRE_FALSE(p.next_request(0).empty());
    ProbeAnswer a;
    feed_all(p, std::vector<uint8_t>(zeros, 0x00), 10, a);
    CHECK(feed_all(p, answer(4, 250, 500), 40, a));
    REQUIRE_FALSE(p.next_request(5000).empty());
    feed_all(p, std::vector<uint8_t>(zeros, 0x00), 5010, a);
    feed_all(p, collided(answer(4, 250, 500), answer(4, 213, 671)), 5040, a);
    p.timed_out(5600, a);
    CHECK(p.garbled() == std::vector<uint8_t>{4});
  }
}

TEST_CASE("probe poll: asking which address is stored (XY-MD02, holding register 0x0101)") {
  const auto f = ProbePoller::stored_request_for(1);
  REQUIRE(f.size() == 8);
  CHECK(std::vector<uint8_t>(f.begin(), f.begin() + 6) == std::vector<uint8_t>{0x01, 0x03, 0x01, 0x01, 0x00, 0x01});
  CHECK(watch::modbus_crc(f.data(), f.size()) == 0);
}

TEST_CASE("probe poll: a probe told before a restart is recognised, not told again") {
  Bus bus;
  bus.plug(1);
  bus.pending.back() = 13;
  ProbePoller p;
  uint32_t now = 0;
  bus.run(p, now, 60 * 1000);
  CHECK(bus.writes == 0);
  CHECK(p.readdress_state() == Readdress::NOT_YET);
  CHECK(p.readdress_to() == 13);
  CHECK(p.next_free() == 2);
}

TEST_CASE("probe poll: new probes can be swapped in one after another, each plugged in only once") {
  ProbePoller p;
  uint32_t now = 0;
  std::vector<uint8_t> stored;
  for (int i = 0; i < 4; i++) {
    Bus bus;
    bus.zeros = true;
    bus.busy = 1500;
    bus.plug(1);
    bus.run(p, now, 20 * 1000);
    CHECK(p.readdress_state() == Readdress::NOT_YET);
    CHECK(bus.writes == 1);
    stored.push_back(bus.pending.back());
  }
  CHECK(stored == std::vector<uint8_t>{2, 3, 4, 5});
  Bus all;  // then all of them together
  all.zeros = true;
  for (const uint8_t a : stored)
    all.plug(a);
  all.run(p, now, 30 * 1000);
  for (const uint8_t a : stored)
    CHECK(answering(p, a));
}

TEST_CASE("probe poll: a probe that doesn't store, or won't say, isn't told over and over") {
  uint32_t now = 0;
  Bus deaf;
  deaf.stores = false;
  deaf.plug(1);
  ProbePoller p;
  deaf.run(p, now, 120 * 1000);
  CHECK(deaf.writes == 1);
  CHECK(p.readdress_state() == Readdress::UNCONFIRMED);
  Bus hidden;  // stores it, but shows the old one until it's power-cycled
  hidden.shows_pending = false;
  hidden.plug(1);
  ProbePoller q;
  hidden.run(q, now, 120 * 1000);
  CHECK(hidden.writes == 1);
  CHECK(q.readdress_state() == Readdress::UNCONFIRMED);
  hidden.power_cycle();
  hidden.run(q, now, 15 * 1000);
  CHECK(q.readdress_state() == Readdress::DONE);
  Bus mute;
  mute.readable = false;
  mute.plug(1);
  ProbePoller r;
  mute.run(r, now, 60 * 1000);
  CHECK(mute.writes == 0);
  CHECK(r.readdress_state() == Readdress::UNREADABLE);
}

TEST_CASE("probe poll: one new probe is given one address, even if it goes quiet after storing it") {
  for (const uint32_t busy : {0u, 1500u, 3000u, 8000u}) {
    CAPTURE(busy);
    Bus bus;
    bus.busy = busy;
    bus.zeros = true;
    bus.plug(1);
    ProbePoller p;
    uint32_t now = 0;
    bus.run(p, now, 120 * 1000);
    CHECK(bus.writes == 1);
    CHECK(bus.pending.back() == 2);
  }
}

TEST_CASE("probe poll: an address only handed out isn't kept; one a probe took is, for good") {
  Bus bus;
  bus.stores = false;  // never takes it
  bus.shows_pending = false;
  bus.plug(1);
  ProbePoller p;
  uint32_t now = 0;
  bus.run(p, now, 20 * 1000);
  REQUIRE(bus.writes == 1);
  const auto offered = static_cast<uint8_t>(p.readdress_to());
  CHECK(p.readdress_state() == Readdress::UNCONFIRMED);
  CHECK(std::find(p.known().begin(), p.known().end(), offered) == p.known().end());
  bus.unplug_all();  // out and back in: offered the same address, not the next
  bus.run(p, now, 10 * 1000);
  bus.plug(1);
  bus.run(p, now, 20 * 1000);
  CHECK(bus.writes == 2);
  CHECK(p.readdress_to() == offered);
  Bus good;
  good.plug(1);
  ProbePoller q;
  good.run(q, now, 20 * 1000);
  CHECK(q.known() == std::vector<uint8_t>{2});
  good.unplug_all();
  good.run(q, now, 120 * 1000);  // gone for a long time: still its address
  CHECK(q.next_free() == 3);
}

namespace {
/// Zone polls that went unanswered while running the bus (a live zone must never miss one).
struct ZoneWatch {
  int asked{0};
  int missed{0};
};
void run_watching(ProbePoller &p, Bus &bus, uint32_t &now, uint32_t ms, ZoneWatch &w) {
  ProbeAnswer a;
  for (const uint32_t end = now + ms; now < end; now += 5) {
    bus.deliver(p, now);
    if (p.timed_out(now, a)) {
      w.missed++;
    }
    const ProbePoller::Frame f = p.next_request(now);
    if (f.empty())
      continue;
    if (f[1] == 0x06)
      bus.take_address(f, now);
    else if (f[1] == 0x03)
      bus.read_stored(f[0], now);
    else
      bus.read(f[0], now);
  }
}
}  // namespace

TEST_CASE("probe poll: new probes added one by one while zones' probes are connected and read") {
  for (const bool restart : {false, true}) {  // hot-plugged, or added with the box switched off
    CAPTURE(restart);
    Bus bus;
    bus.zeros = true;
    bus.busy = 1500;
    for (const uint8_t a : std::vector<uint8_t>{2, 3, 4})
      bus.plug(a);
    ProbePoller p;
    p.set_addresses({2, 3, 4});
    p.set_used({2, 3, 4});
    uint32_t now = 0;
    ZoneWatch w;
    run_watching(p, bus, now, 20 * 1000, w);
    std::vector<uint8_t> given;
    for (int i = 0; i < 3; i++) {
      if (restart) {  // the controller restarts; the zones and the saved addresses come back
        const std::vector<uint8_t> kept = p.known();
        p = ProbePoller{};
        p.set_addresses({2, 3, 4});
        p.set_used({2, 3, 4});
        for (const uint8_t k : kept)
          p.add_known(k);
        bus.power_cycle();
      }
      bus.plug(1);
      run_watching(p, bus, now, 30 * 1000, w);
      CHECK(p.readdress_state() == Readdress::NOT_YET);
      given.push_back(bus.pending.back());
      bus.unplug_last();  // out it comes; the next goes in
      bus.line.clear();
    }
    CHECK(given == std::vector<uint8_t>{5, 6, 7});
    CHECK(bus.writes == 3);
    CHECK(w.missed == 0);                                  // the zones' probes were read all the way through
    for (const uint8_t a : std::vector<uint8_t>{5, 6, 7})  // then all connected in place
      bus.plug(a);
    bus.power_cycle();
    run_watching(p, bus, now, 30 * 1000, w);
    for (const uint8_t a : std::vector<uint8_t>{2, 3, 4, 5, 6, 7})
      CHECK(answering(p, a));
    CHECK(w.missed == 0);
    CHECK(p.garbled().empty());
  }
}

TEST_CASE("probe poll: a new probe never takes the address of a connected probe that's in no zone") {
  Bus bus;
  for (const uint8_t a :
       std::vector<uint8_t>{2, 9})  // 9: connected, not in a zone, not saved (first start after updating)
    bus.plug(a);
  bus.plug(1);
  ProbePoller p;
  p.set_addresses({2});
  uint32_t now = 0;
  bus.run(p, now, 30 * 1000);
  CHECK(bus.pending.back() == 3);
  CHECK(std::find(p.known().begin(), p.known().end(), 9) != p.known().end());
}
