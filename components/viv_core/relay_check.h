#pragma once
// SCRAM relay checks. The dimmer's zero-cross pulses only exist while mains reaches it, so the
// pulse rate shows whether the relays really did what they were told.
//
//  * RelayMonitor runs all the time: relay off but pulses present = stuck closed (welded);
//    relay on but no pulses = not closing, or a fuse or wire to the dimmer is open; with the
//    watcher fitted, its relay is in series, so pulses with it open = it's stuck closed.
//  * ProofTest runs on its cron schedule (12:07 daily by default) or on request, while powered: outputs to 0, open the
//  SCRAM
//    relay (pulses must stop), close it (pulses must return); with a watcher fitted, then ask it
//    to open its relay (pulses must stop) and close it again. 15-35 s without heat.

#include <cstdint>
#include <functional>
#include <string>

#include "cron.h"
#include "timing.h"
#include "types.h"

namespace esphome::viv_core {

// The dimmer gives a pulse per zero crossing: 100/s on 50 Hz mains, 120/s on 60 Hz. Only a rate
// in that band counts as mains; anything else between "absent" and the band (or above it) is
// interference on the Z-C line, and nothing is judged from it.
static constexpr float MAINS_MIN_HZ = 80.0f;    ///< mains at the dimmer: at least this
static constexpr float MAINS_MAX_HZ = 135.0f;   ///< and at most this
static constexpr float MAINS_ABSENT_HZ = 5.0f;  ///< below this: none
/// A new verdict must still hold on the next 1 s pulse-rate reading before it's reported
/// (just under a second, so it is the next reading, not the same one seen twice).
static constexpr uint32_t RELAY_CONFIRM_MS = 900;

class RelayMonitor {
 public:
  using Log = std::function<void(const std::string &)>;
  /// `watcher_open`: a watcher is fitted and its relay should be open now.
  /// `mains_hz`: zero-cross pulse rate, NAN if unknown.
  void update(bool relay_on, bool watcher_open, float mains_hz, uint32_t now, uint32_t boot_ms, const Timing &t,
              const Log &log);
  RelayFault fault() const { return this->fault_; }
  /// No watcher is fitted (any more): it can't be stuck.
  void forget_watcher() {
    if (this->fault_ == RelayFault::WATCHER_STUCK)
      this->fault_ = RelayFault::NONE;
  }

 protected:
  RelayFault fault_{RelayFault::NONE};
  /// A different verdict must hold for RELAY_CONFIRM_MS before it replaces `fault_`, so a noisy
  /// Z-C line can't flip it reading by reading.
  RelayFault candidate_{RelayFault::NONE};
  uint32_t candidate_ms_{0};
  bool last_on_{false};
  bool last_watcher_open_{false};
  uint32_t changed_ms_{0};
};

class ProofTest {
 public:
  using Log = std::function<void(const std::string &)>;

  struct Input {
    bool scram_closed;
    bool scram_latched;
    bool tuning;  ///< a self-tune is running: wait for it
    bool clock_valid;
    CalendarTime when;     ///< local time now
    const Cron *schedule;  ///< when to test ("Self-test schedule")
    RelayFault relay_fault;
    bool watcher_fitted;
    bool watcher_ok;  ///< the watcher allows heating
    float mains_hz;
  };
  /// What the controller must do this step.
  enum class Command : uint8_t { NONE, OPEN_RELAY, CLOSE_RELAY, WATCHER_OPEN, WATCHER_CLOSE, RESETTLE };

  Command update(const Input &in, uint32_t now, const Timing &t, const Log &log);
  void request() { this->requested_ = true; }
  /// Stops a test in progress, and drops any request, without judging anything.
  void cancel() {
    this->phase_ = Phase::IDLE;
    this->requested_ = false;
  }
  /// Testing: outputs must be 0 and the PIDs held.
  bool running() const { return this->phase_ != Phase::IDLE; }

 protected:
  enum class Phase : uint8_t { IDLE, OUTPUTS_OFF, RELAY_OPEN, RELAY_CLOSED, WATCHER_OPEN, WATCHER_BACK };
  void start_if_due_(const Input &in, uint32_t now, const Log &log);
  /// Moves to `next` once `wait` has passed in this phase (at once for 0), returning `command`.
  Command advance_after_(uint32_t now, uint32_t wait, Phase next, Command command);
  Command watcher_back_(const Input &in, uint32_t now, const Timing &t, const Log &log);
  Phase phase_{Phase::IDLE};
  uint32_t phase_ms_{0};
  int last_slot_{-1};  ///< the minute of the year the last scheduled test was due
  bool requested_{false};
};

}  // namespace esphome::viv_core
