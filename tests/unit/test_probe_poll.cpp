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
