#pragma once
// The controller's side of keeping the independent watcher's settings up to date (pure C++,
// unit-tested). It decides when to send the settings and when to ask the watcher how it is; the
// ESPHome side does the talking (watcher_link.cpp, over the wire) and reports back.
//
//   - New settings are sent at once; settings the watcher hasn't taken are sent again (every 5 s
//     on the wire: SyncTiming defaults are slower), and at once when the watcher answers again
//     after a send that didn't get through.
//   - In between, the watcher is asked how it is (every 2 s on the wire): its state and readings,
//     for the page, and which settings it has, by fingerprint.
//   - If it hasn't taken the latest settings 10 min after they changed (or after start-up, or
//     after it was fitted), that's an alarm.

#include <cstdint>

namespace esphome::viv_core::watch {

struct SyncTiming {
  uint32_t poll = 30 * 1000;               ///< ask the watcher how it is
  uint32_t resend = 5 * 60 * 1000;         ///< send settings it hasn't taken again
  uint32_t unreachable = 2 * 60 * 1000;    ///< no answer for this long: not reachable
  uint32_t behind_alarm = 10 * 60 * 1000;  ///< out of step this long: alarm
};

enum class SyncAction : uint8_t { NONE, SEND, ASK };
/// DEAF: it doesn't answer, but says by itself that it hears nothing.
enum class SyncState : uint8_t { IN_STEP, WAITING, UNREACHABLE, DEAF };

class WatchSync {
 public:
  explicit WatchSync(const SyncTiming &t = SyncTiming()) : t_(t) {}
  /// Start (again): at start-up, or when the watcher is fitted. Nothing is known about it yet.
  void begin(uint32_t now);
  /// The settings it should have now, by fingerprint.
  void want(uint32_t fingerprint, uint32_t now);
  /// What to do now.
  SyncAction next(uint32_t now) const;
  /// `a` is being done now.
  void started(SyncAction a, uint32_t now);
  /// The watcher answered, holding the settings with `fingerprint`.
  void answered(uint32_t fingerprint, uint32_t now);
  /// The watcher spoke without being asked: it runs, but hears nothing from here.
  void spoke_unasked(uint32_t now);
  /// The last action got no usable answer.
  void failed(uint32_t now);

  SyncState state(uint32_t now) const;
  /// It hasn't taken the latest settings for SyncTiming::behind_alarm.
  bool behind(uint32_t now) const;
  uint32_t wanted() const { return this->wanted_; }

 protected:
  void out_of_step_(uint32_t now);
  SyncTiming t_;
  uint32_t wanted_{0};
  bool have_wanted_{false};
  uint32_t acked_{0};
  bool answered_{false};  ///< since begin()
  uint32_t last_answer_{0};
  bool spoke_{false};  ///< unasked, since begin()
  uint32_t last_spoke_{0};
  bool last_failed_{false};
  bool send_pending_{true};
  bool sending_{false};      ///< the last action was a send, not yet answered
  bool send_failed_{false};  ///< a send didn't get through: resend when it answers again
  uint32_t last_send_{0};
  bool asked_{false};
  uint32_t last_ask_{0};
  bool in_step_{false};
  uint32_t out_since_{0};
};

}  // namespace esphome::viv_core::watch
