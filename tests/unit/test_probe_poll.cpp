#include <doctest/doctest.h>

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
  CHECK(p.next_request(700).empty());  // quiet, then not due until 5 s after it was asked
  CHECK(p.next_request(4900).empty());
  CHECK_FALSE(p.next_request(5000).empty());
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
    if (!f.empty() && feed_all(p, answer(7, 250, 500), now + 20, a))
      read++;
  }
  CHECK(read >= 11);
}
