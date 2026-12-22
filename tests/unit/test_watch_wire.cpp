#include <doctest/doctest.h>

#include "watch_wire.h"

using namespace esphome::viv_core::watch;

namespace {

/// Feeds `bytes`; the number of good frames found (the last in `r`).
int feed_all(WireReader &r, const std::vector<uint8_t> &bytes) {
  int frames = 0;
  for (const uint8_t b : bytes)
    frames += r.feed(b) ? 1 : 0;
  return frames;
}

WatchConfig two_probes() {
  WatchConfig c;
  c.probes = {{1, "Hot end", 57.0f}, {3, "Basking", 48.5f}};
  c.box_cut_off = 62.0f;
  return c;
}

}  // namespace

TEST_CASE("watcher wire: a frame without a payload goes through") {
  WireReader r;
  REQUIRE(feed_all(r, wire_frame(WireType::POLL)) == 1);
  CHECK(r.type() == WireType::POLL);
  CHECK(r.payload().empty());
}

TEST_CASE("watcher wire: a question can carry the controller box's temperature") {
  WireReader r;
  REQUIRE(feed_all(r, wire_frame(WireType::POLL, box_payload(41.3f))) == 1);
  CHECK(r.type() == WireType::POLL);
  CHECK(read_box(r.payload()) == doctest::Approx(41.3f));
  CHECK(std::isnan(read_box({})));  // a plain question
  CHECK(std::isnan(read_box({1})));
  CHECK(std::isnan(read_box(box_payload(NAN))));
}

TEST_CASE("watcher wire: settings go through and keep their fingerprint") {
  WireReader r;
  REQUIRE(feed_all(r, wire_frame(WireType::CONFIG, config_payload(two_probes()))) == 1);
  REQUIRE(r.type() == WireType::CONFIG);
  WatchConfig got;
  REQUIRE(read_config(r.payload(), got));
  CHECK(fingerprint(got) == fingerprint(two_probes()));
  REQUIRE(got.probes.size() == 2);
  CHECK(got.probes[1].zone == "Basking");
  CHECK(got.probes[1].cut_off == doctest::Approx(48.5f));
}

TEST_CASE("watcher wire: settings sent over the top are made safe as they're read") {
  WatchConfig c = two_probes();
  c.probes[0].cut_off = 80.0f;
  WatchConfig got;
  REQUIRE(read_config(config_payload(c), got));
  CHECK(got.probes[0].cut_off == doctest::Approx(CUT_OFF_MAX));
}

TEST_CASE("watcher wire: a status goes through") {
  WireStatus s;
  s.fingerprint = 0xDEADBEEF;
  s.allows = true;
  s.proof_open = true;
  s.has_box = true;
  s.unasked = true;
  s.wants_box = true;
  s.box_temp = 31.4f;
  s.box_cut_off = 65.0f;
  s.state = "Allowing heating";
  s.probes = {{1, "Hot end", 57.0f, 30.1f, 3, false}, {4, "Old hide", 50.0f, NAN, -1, true}};
  WireReader r;
  REQUIRE(feed_all(r, wire_frame(WireType::STATUS, status_payload(s))) == 1);
  WireStatus got;
  REQUIRE(read_status(r.payload(), got));
  CHECK(got.fingerprint == 0xDEADBEEF);
  CHECK(got.allows);
  CHECK_FALSE(got.tripped);
  CHECK(got.proof_open);
  CHECK(got.unasked);
  CHECK(got.wants_box);
  CHECK(got.box_temp == doctest::Approx(31.4f));
  CHECK(got.state == "Allowing heating");
  REQUIRE(got.probes.size() == 2);
  CHECK(got.probes[0].temp == doctest::Approx(30.1f));
  CHECK(got.probes[0].age_s == 3);
  CHECK(std::isnan(got.probes[1].temp));
  CHECK(got.probes[1].age_s == -1);
  CHECK(got.probes[1].held);
}

TEST_CASE("watcher wire: a damaged frame is dropped, and the next one is still found") {
  std::vector<uint8_t> bad = wire_frame(WireType::RESET);
  bad[2] ^= 0x01;                                          // length byte flipped: its CRC no longer matches
  std::vector<uint8_t> stream = {0x00, 0xA5, 0x13, 0xFF};  // noise, including a stray start byte
  stream.insert(stream.end(), bad.begin(), bad.end());
  const std::vector<uint8_t> good = wire_frame(WireType::PROOF_CLOSE);
  stream.insert(stream.end(), good.begin(), good.end());
  WireReader r;
  // A flipped length can swallow the good frame's bytes as its payload: send it again, as the
  // controller does every couple of seconds.
  stream.insert(stream.end(), good.begin(), good.end());
  CHECK(feed_all(r, stream) >= 1);
  CHECK(r.type() == WireType::PROOF_CLOSE);
  CHECK(r.dropped() >= 1);
}

TEST_CASE("watcher wire: a frame cut short never completes, and a bad CRC is never taken") {
  std::vector<uint8_t> f = wire_frame(WireType::RESET);
  f.pop_back();
  WireReader r;
  CHECK(feed_all(r, f) == 0);
  std::vector<uint8_t> g = wire_frame(WireType::RESET);
  g.back() ^= 0xFF;
  WireReader r2;
  CHECK(feed_all(r2, g) == 0);
  CHECK(r2.dropped() == 1);
}

TEST_CASE("watcher wire: a length over the limit is dropped at once") {
  WireReader r;
  feed_all(r, {WIRE_START, static_cast<uint8_t>(WireType::STATUS), 0xFF, 0xFF});
  CHECK(r.dropped() == 1);
  CHECK(feed_all(r, wire_frame(WireType::POLL)) == 1);
}

TEST_CASE("watcher wire: a short or over-long payload isn't read as settings or a status") {
  WatchConfig c;
  CHECK_FALSE(read_config({1, 2, 3}, c));
  WireStatus s;
  std::vector<uint8_t> p = status_payload(WireStatus{});
  p.pop_back();
  CHECK_FALSE(read_status(p, s));
  std::vector<uint8_t> q = status_payload(WireStatus{});
  q.push_back(0);
  CHECK_FALSE(read_status(q, s));
}

TEST_CASE("watcher wire: a status leaves out the probes that don't fit") {
  WireStatus s;
  s.state = "Allowing heating";
  for (int i = 0; i < 32; i++)
    s.probes.push_back({static_cast<uint8_t>(i + 2), "A zone with a long name", 50.0f, 30.0f, 1, false});
  const std::vector<uint8_t> p = status_payload(s, 400);
  CHECK(p.size() <= 400);
  WireStatus got;
  REQUIRE(read_status(p, got));
  CHECK(got.probes.size() >= 10);
  CHECK(got.probes.size() < 32);
}

TEST_CASE("watcher wire: a corrupted length on a short message loses only that message") {
  WireReader r;
  std::vector<uint8_t> bad = wire_frame(WireType::POLL);
  bad[3] = 0x03;  // 768 bytes to come
  for (const uint8_t b : bad)
    CHECK_FALSE(r.feed(b));
  bool got = false;
  for (const uint8_t b : wire_frame(WireType::POLL))
    got = r.feed(b);
  CHECK(got);
}

TEST_CASE("watcher wire: a corrupted length loses one message, not the ones after it") {
  WireReader r;
  std::vector<uint8_t> bad = wire_frame(WireType::CONFIG, config_payload(two_probes()));
  bad[3] ^= 0x02;  // 512 bytes longer
  r.arrived(1000);
  CHECK(feed_all(r, bad) == 0);
  r.arrived(3000);
  CHECK(feed_all(r, wire_frame(WireType::POLL)) == 1);
}
