#include <doctest/doctest.h>

#include <cstring>

#include "self_tune.h"

using namespace esphome::viv_core;

namespace {
TuneRecord tuned() {
  TuneRecord r;
  r.tuned = true;
  r.links = IndexSet::of({0}).fingerprint();
  r.peers = IndexSet().fingerprint();
  r.hold = 0.5f;
  r.target = 30.0f;
  r.day = 1000;
  return r;
}
TuneSituation now(float hold = 0.5f, long day = 1010) {
  return {IndexSet::of({0}).fingerprint(), IndexSet().fingerprint(), hold, 30.0f, day};
}
bool reason_is(const char *r, const char *want) { return r != nullptr && std::strcmp(r, want) == 0; }
}  // namespace

TEST_CASE("tune reasons") {
  CHECK(reason_is(tune_reason(TuneRecord(), now(), 60), "first tune"));
  TuneRecord moved = tuned();
  moved.links = IndexSet::of({0, 1}).fingerprint();
  CHECK(reason_is(tune_reason(moved, now(), 60), "zone links changed"));
  CHECK(tune_reason(tuned(), now(), 60) == nullptr);
  CHECK(reason_is(tune_reason(tuned(), now(0.5f, 1060), 60), "due for its periodic retune"));
  CHECK(reason_is(tune_reason(tuned(), now(0.7f), 60), "holding power changed"));
  TuneSituation other_target = now(0.7f);
  other_target.target = 32.0f;
  CHECK(tune_reason(tuned(), other_target, 60) == nullptr);  // a different target explains it
  TuneSituation other_peers = now(0.7f);
  other_peers.peers = IndexSet::of({1}).fingerprint();
  CHECK(tune_reason(tuned(), other_peers, 60) == nullptr);
}

TEST_CASE("Ziegler-Nichols PID -> PI") {
  const Gains g = zn_pid_to_pi(0.6f, 0.01f);
  CHECK(g.kp == doctest::Approx(0.45f));
  CHECK(g.ki == doctest::Approx(0.0045f));
}

TEST_CASE("relay band is centred on the holding power") {
  RelayBand b = relay_band(0.73f);
  CHECK(b.positive == doctest::Approx(1.0f));
  CHECK(b.negative == doctest::Approx(0.46f));
  b = relay_band(0.3f);
  CHECK(b.positive == doctest::Approx(0.6f));
  CHECK(b.negative == doctest::Approx(0.0f));
  b = relay_band(0.02f);
  CHECK(b.positive == doctest::Approx(0.12f));
  CHECK(b.negative == doctest::Approx(0.0f));
}

TEST_CASE("smoothed holding power") {
  CHECK(smooth_hold(-1.0f, 0.4f) == doctest::Approx(0.4f));
  CHECK(smooth_hold(0.4f, 0.6f) == doctest::Approx(0.41f));
}

TEST_CASE("flat schedule") {
  auto flat = [](int, float) { return 30.0f; };
  auto ramp = [](int zone, float minute) { return zone == 1 && minute > 600.0f ? 34.0f : 30.0f; };
  CHECK(schedule_flat(IndexSet::of({0, 1}), 2, 300.0f, flat));
  CHECK(schedule_flat(IndexSet::of({0}), 2, 500.0f, ramp));
  CHECK_FALSE(schedule_flat(IndexSet::of({1}), 2, 500.0f, ramp));
  CHECK(schedule_flat(IndexSet::of({1}), 2, 700.0f, ramp));
}

TEST_CASE("self-tune: records from the previous firmware carry over") {
  TuneRecordV1 never;
  CHECK_FALSE(upgrade(never).tuned);

  TuneRecordV1 old;
  old.links = 0b101;  // zones 1 and 3
  old.peers = 0b10;   // heater 2
  old.hold = 0.4f;
  old.target = 31.0f;
  old.day = 20000;
  const TuneRecord r = upgrade(old);
  CHECK(r.tuned);
  CHECK(r.links == IndexSet::of({0, 2}).fingerprint());
  CHECK(r.peers == IndexSet::of({1}).fingerprint());
  CHECK(r.hold == doctest::Approx(0.4f));
  CHECK(r.target == doctest::Approx(31.0f));
  CHECK(r.day == 20000);
  // Same links and peers as before the update: no retune for "links changed".
  const TuneSituation now{IndexSet::of({0, 2}).fingerprint(), IndexSet::of({1}).fingerprint(), 0.4f, 31.0f, 20001};
  CHECK(tune_reason(r, now, 60) == nullptr);
}
