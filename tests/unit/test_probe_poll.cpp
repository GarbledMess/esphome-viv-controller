#include <doctest/doctest.h>

#include <algorithm>
#include <map>
#include <vector>

#include "probe_poll.h"

using namespace esphome::viv_core;

namespace {

/// One XY-MD0x probe: it answers at `uses`; a written address is stored, and used from its next
/// power-up (XY-MD02 manual).
struct Probe {
  uint8_t uses{PROBE_NEW_ADDRESS};
  uint8_t stored{PROBE_NEW_ADDRESS};
  bool plugged{true};
  int16_t temp10{250};
  uint16_t rh10{600};
};

/// What ESPHome's modbus component hands back for each request: an answer, a miss, or a write's
/// confirmation. Two probes at one address collide: their replies fail the CRC, which the hub
/// counts as no answer.
struct Bus {
  std::vector<Probe> probes;
  bool confirms_writes{true};
  std::vector<std::pair<uint8_t, uint8_t>> writes;  // from, to
  std::vector<ProbeAnswer> to_controller;
  std::vector<uint8_t> asked;

  Probe *at(uint8_t address, int *count) {
    Probe *one = nullptr;
    *count = 0;
    for (Probe &p : this->probes) {
      if (p.plugged && p.uses == address) {
        one = &p;
        (*count)++;
      }
    }
    return one;
  }

  /// One request, answered at once; false if nothing was due.
  bool step(ProbePoller &poller, uint32_t now) {
    const ProbeRequest r = poller.next(now);
    if (r.address == 0)
      return false;
    this->asked.push_back(r.address);
    int count = 0;
    Probe *p = this->at(r.address, &count);
    if (r.write) {
      this->writes.emplace_back(r.address, r.new_address);
      if (count >= 1) {
        for (Probe &q : this->probes) {
          if (q.plugged && q.uses == r.address)
            q.stored = r.new_address;
        }
      }
      poller.written(count == 1 && this->confirms_writes);
      return true;
    }
    ProbeAnswer out;
    const bool for_controller =
        count == 1 ? poller.answered(now, static_cast<uint16_t>(p->temp10), p->rh10, out) : poller.missed(now, out);
    if (for_controller)
      this->to_controller.push_back(out);
    return true;
  }

  /// Runs the bus from `from` to `to`, each request taking `each` ms.
  void run(ProbePoller &poller, uint32_t from, uint32_t to, uint32_t each = 300) {
    for (uint32_t now = from; now < to;)
      now += this->step(poller, now) ? each : 10;
  }

  /// Runs the bus for `ms` from `t`, and moves `t` on.
  void run_for(ProbePoller &poller, uint32_t &t, uint32_t ms) {
    this->run(poller, t, t + ms);
    t += ms;
  }

  static void replug(Probe &p) {
    p.plugged = true;
    p.uses = p.stored;
  }
};

bool contains(const std::vector<uint8_t> &v, uint8_t a) { return std::find(v.begin(), v.end(), a) != v.end(); }

}  // namespace

TEST_CASE("probe poll: readings from the two registers, signed temperature (XY-MD02 manual)") {
  const ProbeAnswer a = ProbePoller::reading(2, 0x0131, 0x0222);  // 30.5 °C, 54.6 %
  CHECK(a.address == 2);
  CHECK(a.ok);
  CHECK(a.temperature == doctest::Approx(30.5f));
  CHECK(a.humidity == doctest::Approx(54.6f));
  CHECK(ProbePoller::reading(2, 0xFF33, 0).temperature == doctest::Approx(-20.5f));
}

TEST_CASE("probe poll: one request at a time, zones' probes first") {
  ProbePoller p;
  p.set_addresses({2, 3});
  const ProbeRequest r = p.next(0);
  CHECK(r.address == 2);
  CHECK_FALSE(r.write);
  CHECK(p.next(10).address == 0);  // waiting for its answer
  ProbeAnswer out;
  REQUIRE(p.answered(20, 250, 600, out));
  CHECK(out.address == 2);
  CHECK(p.next(30).address == 3);
}

TEST_CASE("probe poll: every zone's probe is read every 5 s, among everything else") {
  Bus bus;
  bus.probes = {{2, 2}, {3, 3}};
  ProbePoller p;
  p.set_addresses({2, 3});
  bus.run(p, 0, 60000);
  int twos = 0;
  for (const ProbeAnswer &a : bus.to_controller) {
    CHECK(a.ok);
    twos += a.address == 2;
  }
  CHECK(twos >= 11);
  CHECK(twos <= 13);
}

TEST_CASE("probe poll: a zone's probe that stops answering is reported; unused, it's asked once a minute") {
  Bus bus;
  bus.probes = {{4, 4}};
  ProbePoller p;
  p.set_addresses({4});
  p.set_used({});
  bus.run(p, 0, 1000);
  REQUIRE(!bus.to_controller.empty());
  CHECK(bus.to_controller.back().ok);
  bus.probes[0].plugged = false;
  bus.to_controller.clear();
  bus.run(p, 1000, 120000);
  REQUIRE(!bus.to_controller.empty());
  CHECK_FALSE(bus.to_controller.back().ok);
  CHECK(bus.to_controller.size() <= 3);
}

TEST_CASE("probe poll: a new probe is given the first free address once, and keeps it after a replug") {
  Bus bus;
  bus.probes = {Probe{}};
  ProbePoller p;
  bus.run(p, 0, 30000);
  REQUIRE(bus.writes.size() == 1);
  CHECK(bus.writes[0] == std::make_pair(uint8_t{1}, uint8_t{2}));
  CHECK(p.readdress_state() == Readdress::NOT_YET);
  CHECK(contains(p.given(), 2));
  CHECK(p.next_free() == 3);
  bus.run(p, 30000, 120000);  // left plugged in: never told again
  CHECK(bus.writes.size() == 1);
  bus.probes[0].plugged = false;
  bus.run(p, 120000, 130000);
  Bus::replug(bus.probes[0]);
  bus.run(p, 130000, 150000);
  CHECK(p.readdress_state() == Readdress::DONE);
  CHECK(contains(p.known(), 2));
  CHECK_FALSE(contains(p.given(), 2));
  CHECK(bus.writes.size() == 1);
  CHECK(p.found().size() == 1);
  CHECK(p.found()[0].address == 2);
  CHECK(p.found()[0].ok);
}

TEST_CASE("probe poll: nothing is given out before every likely address has been asked") {
  Bus bus;
  bus.probes = {Probe{}, {5, 5}};
  ProbePoller p;
  bus.run(p, 0, 30000);
  REQUIRE(bus.writes.size() == 1);
  CHECK(bus.writes[0].second == 2);  // 5 was found first, so it isn't handed out
  CHECK(p.next_free() == 3);
  CHECK(contains(p.known(), 5));
}

TEST_CASE("probe poll: a probe that keeps coming back at 1 uses one address per replug, never more") {
  Bus bus;
  bus.probes = {Probe{}};
  ProbePoller p;
  uint32_t t = 0;
  for (int replug = 0; replug < 3; replug++) {
    bus.run(p, t, t + 60000);
    bus.probes[0].plugged = false;
    bus.run(p, t + 60000, t + 70000);
    bus.probes[0].plugged = true;
    bus.probes[0].uses = PROBE_NEW_ADDRESS;  // as if it never took the address
    t += 70000;
  }
  CHECK(bus.writes.size() == 3);
  CHECK(p.given() == std::vector<uint8_t>{2, 3, 4});
}

TEST_CASE("probe poll: a write that isn't confirmed keeps its address, and isn't sent again") {
  Bus bus;
  bus.probes = {Probe{}};
  bus.confirms_writes = false;
  ProbePoller p;
  bus.run(p, 0, 120000);
  CHECK(bus.writes.size() == 1);
  CHECK(p.readdress_state() == Readdress::UNCONFIRMED);
  CHECK(contains(p.given(), 2));
  bus.probes[0].plugged = false;
  bus.run(p, 120000, 130000);
  Bus::replug(bus.probes[0]);  // it had taken it after all
  bus.run(p, 130000, 150000);
  CHECK(p.readdress_state() == Readdress::DONE);
  CHECK(contains(p.known(), 2));
}

TEST_CASE("probe poll: new probes added one by one while zones' probes are connected and read") {
  Bus bus;
  bus.probes = {{2, 2}, {3, 3}, {4, 4}};
  ProbePoller p;
  p.set_addresses({2, 3, 4});
  uint32_t t = 0;
  bus.run_for(p, t, 20000);
  for (int n = 0; n < 3; n++) {
    bus.probes.push_back(Probe{});
    bus.run_for(p, t, 30000);
    bus.probes.back().plugged = false;
    bus.run_for(p, t, 10000);
    Bus::replug(bus.probes.back());
    bus.run_for(p, t, 20000);
  }
  REQUIRE(bus.writes.size() == 3);
  CHECK(bus.writes[0].second == 5);
  CHECK(bus.writes[1].second == 6);
  CHECK(bus.writes[2].second == 7);
  for (const ProbeAnswer &a : bus.to_controller)
    CHECK(a.ok);  // no zone's reading lost
  CHECK(p.known() == std::vector<uint8_t>{2, 3, 4, 5, 6, 7});
}

TEST_CASE("probe poll: after a restart, the stored addresses are never handed out again") {
  Bus bus;
  bus.probes = {Probe{}};
  ProbePoller p;
  p.add_known(2);
  p.add_given(3);
  bus.run(p, 0, 30000);
  REQUIRE(bus.writes.size() == 1);
  CHECK(bus.writes[0].second == 4);
}

TEST_CASE("probe poll: an address can be freed, unless a probe answers there or a zone uses it") {
  Bus bus;
  bus.probes = {{2, 2}, {5, 5}};
  ProbePoller p;
  p.set_addresses({5});
  p.add_given(9);
  bus.run(p, 0, 20000);
  CHECK_FALSE(p.free_address(2));  // answering
  CHECK_FALSE(p.free_address(5));  // a zone's
  CHECK_FALSE(p.free_address(PROBE_NEW_ADDRESS));
  const uint32_t before = p.kept_version();
  CHECK(p.free_address(9));
  CHECK(p.kept_version() != before);
  CHECK_FALSE(contains(p.given(), 9));
  bus.probes[0].plugged = false;
  bus.run(p, 20000, 40000);
  REQUIRE(!p.found().empty());
  CHECK_FALSE(p.found()[0].ok);
  CHECK(p.free_address(2));  // gone now
  CHECK(p.next_free() == 2);
  CHECK(std::none_of(p.found().begin(), p.found().end(), [](const ProbeAnswer &a) { return a.address == 2; }));
}

TEST_CASE("probe poll: two new probes at once collide at 1, and neither is given an address") {
  Bus bus;
  bus.probes = {Probe{}, Probe{}};
  ProbePoller p;
  bus.run(p, 0, 60000);
  CHECK(bus.writes.empty());
  bus.probes[1].plugged = false;  // one unplugged: the other gets one
  bus.run(p, 60000, 90000);
  CHECK(bus.writes.size() == 1);
}

TEST_CASE("probe poll: a zone using address 1 turns off new-probe handling") {
  Bus bus;
  bus.probes = {Probe{}};
  ProbePoller p;
  p.set_addresses({PROBE_NEW_ADDRESS});
  bus.run(p, 0, 60000);
  CHECK(bus.writes.empty());
  REQUIRE(!bus.to_controller.empty());
  CHECK(bus.to_controller.back().address == PROBE_NEW_ADDRESS);
}

TEST_CASE("probe poll: changing an address by hand") {
  ProbePoller p;
  p.add_known(6);
  CHECK_FALSE(p.readdress(2, PROBE_NEW_ADDRESS));
  CHECK_FALSE(p.readdress(2, 2));
  CHECK_FALSE(p.readdress(0, 3));
  CHECK_FALSE(p.readdress(2, 0));
  CHECK_FALSE(p.readdress(2, 6));  // kept for another probe
  REQUIRE(p.readdress(2, 8));
  CHECK_FALSE(p.readdress(3, 9));  // one at a time
  const ProbeRequest r = p.next(0);
  CHECK(r.address == 2);
  CHECK(r.write);
  CHECK(r.new_address == 8);
  CHECK(p.readdress_state() == Readdress::SENT);
  p.written(true);
  CHECK(p.readdress_state() == Readdress::NOT_YET);
  CHECK(contains(p.given(), 8));
  CHECK(p.readdress(2, 8));  // the same change may be sent again
}

TEST_CASE("probe poll: Find probes asks every address up to 247 once, skipping the zones'") {
  Bus bus;
  bus.probes = {{200, 200}};
  ProbePoller p;
  p.set_addresses({3});
  bus.run(p, 0, 20000);  // the first sweep
  bus.asked.clear();
  p.start_scan();
  CHECK(p.scanning());
  bus.run(p, 20000, 200000, 50);
  CHECK_FALSE(p.scanning());
  CHECK(p.scan_position() == PROBE_ADDRESS_MAX);
  CHECK(contains(p.known(), 200));
  CHECK(std::count(bus.asked.begin(), bus.asked.end(), 247) >= 1);
  // Found once, it's swept with the likely addresses from then on.
  bus.probes[0].plugged = false;
  bus.run(p, 200000, 260000);
  CHECK_FALSE(p.found().back().ok);
}

TEST_CASE("probe poll: answers and misses outside a request are ignored") {
  ProbePoller p;
  ProbeAnswer out;
  CHECK_FALSE(p.answered(0, 1, 1, out));
  CHECK_FALSE(p.missed(0, out));
  p.written(true);
  CHECK(p.readdress_state() == Readdress::IDLE);
}

TEST_CASE("probe poll: an address added after weeks of running is asked at once") {
  ProbePoller p;
  const uint32_t now = 30U * 24 * 3600 * 1000;
  ProbeAnswer out;
  p.next(now);
  p.missed(now, out);
  p.set_addresses({5});
  CHECK(p.next(now + 10).address == 5);
}
