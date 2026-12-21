#include <doctest/doctest.h>

#include "watch_sync.h"

using namespace esphome::viv_core::watch;

namespace {
const SyncTiming T;
constexpr uint32_t MIN = 60 * 1000;
}  // namespace

TEST_CASE("watcher sync: new settings are sent at once, then it's asked how it is") {
  WatchSync s;
  s.begin(0);
  CHECK(s.next(0) == SyncAction::NONE);  // nothing to send yet
  s.want(111, 0);
  REQUIRE(s.next(0) == SyncAction::SEND);
  s.started(SyncAction::SEND, 0);
  s.answered(111, 100);
  CHECK(s.state(100) == SyncState::IN_STEP);
  CHECK(s.next(1000) == SyncAction::NONE);
  CHECK(s.next(T.poll) == SyncAction::ASK);
  s.want(222, 2000);  // a zone changed
  CHECK(s.next(2000) == SyncAction::SEND);
  CHECK(s.state(2000) == SyncState::WAITING);
}

TEST_CASE("watcher sync: settings not taken are sent again every 5 min, and alarm after 10") {
  WatchSync s;
  s.begin(0);
  s.want(111, 0);
  s.started(SyncAction::SEND, 0);
  s.answered(999, 100);  // answers, but keeps other settings
  CHECK(s.state(100) == SyncState::WAITING);
  CHECK(s.next(200) == SyncAction::NONE);
  s.started(SyncAction::ASK, T.poll);
  s.answered(999, T.poll);
  CHECK(s.next(T.resend - 1) != SyncAction::SEND);
  CHECK(s.next(T.resend) == SyncAction::SEND);
  CHECK_FALSE(s.behind(10 * MIN - 1));
  CHECK(s.behind(10 * MIN));
  s.started(SyncAction::SEND, 10 * MIN);
  s.answered(111, 10 * MIN + 100);
  CHECK_FALSE(s.behind(10 * MIN + 100));  // taken: the alarm clears
}

TEST_CASE("watcher sync: unreachable, then resent as soon as it answers again") {
  WatchSync s;
  s.begin(0);
  s.want(111, 0);
  s.started(SyncAction::SEND, 0);
  s.failed(10);
  CHECK(s.state(10) == SyncState::UNREACHABLE);
  CHECK(s.next(T.poll) == SyncAction::ASK);
  s.started(SyncAction::ASK, T.poll);
  s.answered(5, T.poll + 10);  // back, with the old settings
  CHECK(s.state(T.poll + 10) == SyncState::WAITING);
  CHECK(s.next(T.poll + 10) == SyncAction::SEND);  // not 5 min later
  CHECK(s.behind(10 * MIN));                       // still not taken 10 min on
}

TEST_CASE("watcher sync: a watcher that drops its settings gets them again at once") {
  WatchSync s;
  s.begin(0);
  s.want(111, 0);
  s.started(SyncAction::SEND, 0);
  s.answered(111, 10);
  s.started(SyncAction::ASK, T.poll);
  s.answered(7, T.poll);  // now holds something else
  CHECK(s.next(T.poll) == SyncAction::SEND);
}

TEST_CASE("watcher sync: in step from an earlier start needs no send, and fitting it starts the clock again") {
  WatchSync s;
  s.begin(0);
  s.want(111, 0);
  s.started(SyncAction::SEND, 0);
  s.answered(111, 10);
  s.begin(20 * MIN);  // fitted again
  CHECK(s.wanted() == 111);
  CHECK(s.next(20 * MIN) == SyncAction::SEND);
  CHECK_FALSE(s.behind(29 * MIN));
  CHECK(s.behind(30 * MIN));
}

TEST_CASE("watcher sync: a watcher that speaks but never answers is deaf, not unreachable") {
  WatchSync s;
  s.begin(0);
  s.want(111, 0);
  s.started(SyncAction::SEND, 0);
  s.failed(10);
  CHECK(s.state(10) == SyncState::UNREACHABLE);
  s.spoke_unasked(20);
  CHECK(s.state(20) == SyncState::DEAF);
  CHECK(s.behind(10 * MIN));                                     // it still hasn't taken the settings
  CHECK(s.state(20 + T.unreachable) == SyncState::UNREACHABLE);  // and now it has stopped speaking
  s.spoke_unasked(10 * MIN);
  s.answered(111, 10 * MIN + 10);  // the wire is mended
  CHECK(s.state(10 * MIN + 10) == SyncState::IN_STEP);
}
