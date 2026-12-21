#include <doctest/doctest.h>

#include "watch_radio.h"

using namespace esphome::viv_core::watch;

namespace {

using Packet = std::vector<uint8_t>;

/// A stand-in signature: enough to change with the key and with any byte. (The device's is
/// HMAC-SHA256.)
RadioEnd::Sign signer(uint64_t key) {
  return [key](const uint8_t *data, size_t len) {
    uint64_t h = 1469598103934665603ULL ^ key;
    for (size_t i = 0; i < len; i++)
      h = (h ^ data[i]) * 1099511628211ULL;
    RadioMac mac{};
    for (size_t i = 0; i < mac.size(); i++)
      mac[i] = static_cast<uint8_t>(h >> (8 * (i % 8)));
    return mac;
  };
}

struct Pair {
  uint64_t n{1};
  RadioEnd::Random next = [this] { return this->n++; };
  RadioEnd controller{RadioRole::CONTROLLER, signer(7), next};
  RadioEnd watcher{RadioRole::WATCHER, signer(7), next};

  /// The controller sends `frame`; returns whether the watcher would act on it, and answers.
  bool ask(const Packet &frame, Packet *sent = nullptr) {
    const Packet p = this->controller.seal(frame);
    if (sent != nullptr)
      *sent = p;
    RadioMessage at_watcher;
    REQUIRE(this->watcher.open(p.data(), p.size(), at_watcher));
    CHECK(at_watcher.frame == frame);
    const Packet a = this->watcher.seal({9}, at_watcher.fresh);
    RadioMessage back;
    REQUIRE(this->controller.open(a.data(), a.size(), back));
    CHECK(back.fresh);
    CHECK(back.taken == at_watcher.fresh);
    return at_watcher.fresh;
  }
};

}  // namespace

TEST_CASE("watcher radio: the first message only introduces them, then each is acted on") {
  Pair p;
  CHECK_FALSE(p.ask({1}));
  CHECK(p.ask({1, 2, 3}));
  CHECK(p.ask({4}));
}

TEST_CASE("watcher radio: a recorded message is never acted on again") {
  Pair p;
  p.ask({1});
  Packet recorded;
  REQUIRE(p.ask({5}, &recorded));
  RadioMessage m;
  for (int i = 0; i < 3; i++) {
    REQUIRE(p.watcher.open(recorded.data(), recorded.size(), m));
    CHECK_FALSE(m.fresh);
  }
  p.ask({1});  // the replay crossed them: one try to recover
  CHECK(p.ask({6}));
}

TEST_CASE("watcher radio: a late answer isn't taken for the answer to a newer request") {
  Pair p;
  const Packet first = p.controller.seal({1});
  RadioMessage m;
  REQUIRE(p.watcher.open(first.data(), first.size(), m));
  const Packet late = p.watcher.seal({9});
  p.controller.seal({2});
  REQUIRE(p.controller.open(late.data(), late.size(), m));
  CHECK_FALSE(m.fresh);
}

TEST_CASE("watcher radio: another key, a changed byte, our own message or a scrap is refused") {
  Pair p;
  const Packet good = p.controller.seal({1, 2, 3});
  RadioMessage m;
  RadioEnd stranger(RadioRole::WATCHER, signer(8), p.next);
  CHECK_FALSE(stranger.open(good.data(), good.size(), m));
  CHECK_FALSE(p.controller.open(good.data(), good.size(), m));
  for (size_t i = 0; i < good.size(); i++) {
    Packet bad = good;
    bad[i] ^= 1;
    CHECK_FALSE(p.watcher.open(bad.data(), bad.size(), m));
    CHECK_FALSE(p.watcher.open(good.data(), i, m));
  }
}

TEST_CASE("watcher radio: every settings message fits, and one too long isn't sent") {
  Pair p;
  CHECK(p.controller.seal(Packet(RADIO_MAX_PACKET - RADIO_OVERHEAD)).size() == RADIO_MAX_PACKET);
  CHECK(p.controller.seal(Packet(RADIO_MAX_PACKET - RADIO_OVERHEAD + 1)).empty());
}
