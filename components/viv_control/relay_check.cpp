#include "relay_check.h"

#include <cmath>

#include "text.h"

namespace esphome {
namespace viv_control {

namespace {

const char *relay_fault_message(RelayFault f) {
  switch (f) {
    case RelayFault::STUCK_CLOSED:
      return "SELF-TEST FAULT: SCRAM relay stuck closed (dimmer has mains with the relay off). Replace it.";
    case RelayFault::NO_MAINS:
      return "SELF-TEST FAULT: no mains at the dimmer with the SCRAM relay on (relay, fuse or wiring)";
    case RelayFault::WATCHER_STUCK:
      return "SELF-TEST FAULT: watcher relay stuck closed or bypassed (mains at the dimmer with the watcher open)";
    case RelayFault::NONE:
    default:
      return "Relay check OK again";
  }
}

}  // namespace

void RelayMonitor::update(bool relay_on, bool watcher_open, float mains_hz, uint32_t now, uint32_t boot_ms,
                          const Timing &t, const Log &log) {
  if (relay_on != this->last_on_ || watcher_open != this->last_watcher_open_) {
    this->last_on_ = relay_on;
    this->last_watcher_open_ = watcher_open;
    this->changed_ms_ = now;
  }
  if (std::isnan(mains_hz) || !elapsed(now, this->changed_ms_, t.relay_judge) ||
      !elapsed(now, boot_ms, t.relay_boot_judge))
    return;

  const bool mains = mains_hz > MAINS_PRESENT_HZ;
  const bool no_mains = mains_hz < MAINS_ABSENT_HZ;
  RelayFault f = this->fault_;
  if (!relay_on && mains) {
    f = RelayFault::STUCK_CLOSED;
  } else if (relay_on && watcher_open && mains) {
    f = RelayFault::WATCHER_STUCK;  // the watcher's relay should have cut it
  } else if (relay_on && !watcher_open && no_mains) {
    f = RelayFault::NO_MAINS;
  } else if ((f == RelayFault::STUCK_CLOSED && !relay_on && no_mains) ||
             (f == RelayFault::NO_MAINS && relay_on && mains) ||
             (f == RelayFault::WATCHER_STUCK && watcher_open && no_mains)) {
    f = RelayFault::NONE;
  }
  if (f != this->fault_) {
    this->fault_ = f;
    log(relay_fault_message(f));
  }
}

ProofTest::Command ProofTest::update(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  if (this->phase_ != Phase::IDLE && (in.scram_latched || !in.scram_closed)) {
    this->phase_ = Phase::IDLE;
    log("Relay self-test stopped: SCRAM opened");
  }

  switch (this->phase_) {
    case Phase::IDLE: {
      const bool daily = in.clock_valid && in.hour == DAILY_HOUR && in.day_of_year != this->last_day_;
      if (in.clock_valid && in.hour == DAILY_HOUR)
        this->last_day_ = in.day_of_year;
      if (!this->requested_ && !daily)
        return Command::NONE;
      this->requested_ = false;
      if (!in.scram_closed || in.scram_latched) {
        // The relay is open anyway: the monitor is already watching it.
        log(in.relay_fault == RelayFault::STUCK_CLOSED ? "Relay self-test: FAILED (stuck closed)"
                                                       : "Relay self-test: relay open, no mains at dimmer: OK");
      } else if (in.tuning) {
        this->requested_ = true;  // try again after the self-tune
      } else {
        this->phase_ = Phase::OUTPUTS_OFF;
        this->phase_ms_ = now;
        log("Relay self-test started");
      }
      return Command::NONE;
    }

    case Phase::OUTPUTS_OFF:
      if (!elapsed(now, this->phase_ms_, t.proof_outputs_off))
        return Command::NONE;
      this->phase_ = Phase::RELAY_OPEN;
      this->phase_ms_ = now;
      return Command::OPEN_RELAY;

    case Phase::RELAY_OPEN:  // the monitor has judged "off" by now
      if (!elapsed(now, this->phase_ms_, t.proof_relay_open))
        return Command::NONE;
      this->phase_ = Phase::RELAY_CLOSED;
      this->phase_ms_ = now;
      return Command::CLOSE_RELAY;

    case Phase::RELAY_CLOSED:  // and "on"
      if (!elapsed(now, this->phase_ms_, t.proof_relay_closed))
        return Command::NONE;
      log(in.relay_fault == RelayFault::NONE           ? "Relay self-test: SCRAM relay passed"
          : in.relay_fault == RelayFault::STUCK_CLOSED ? "Relay self-test: SCRAM relay FAILED (stuck closed)"
                                                       : "Relay self-test: FAILED (no mains at dimmer with relay on)");
      if (in.watcher_fitted && in.relay_fault == RelayFault::NONE) {
        this->phase_ = Phase::WATCHER_OPEN;
        this->phase_ms_ = now;
        return Command::WATCHER_OPEN;
      }
      this->phase_ = Phase::IDLE;
      return Command::NONE;

    case Phase::WATCHER_OPEN: {
      if (!elapsed(now, this->phase_ms_, t.proof_watcher_open))
        return Command::NONE;
      const bool opened = !std::isnan(in.mains_hz) && in.mains_hz < MAINS_ABSENT_HZ;
      log(opened ? "Relay self-test: watcher relay opened" : "Relay self-test: watcher relay FAILED to cut mains");
      this->phase_ = Phase::WATCHER_BACK;
      this->phase_ms_ = now;
      return Command::WATCHER_CLOSE;
    }

    case Phase::WATCHER_BACK:
      if (in.watcher_ok) {
        log("Relay self-test: watcher back, passed");
        this->phase_ = Phase::IDLE;
        return Command::RESETTLE;  // the watcher's contacts just closed: settle again
      }
      if (elapsed(now, this->phase_ms_, t.proof_watcher_back)) {
        log(format("Relay self-test: watcher didn't allow heating again within %s",
                   duration(t.proof_watcher_back).c_str()));
        this->phase_ = Phase::IDLE;
      }
      return Command::NONE;
  }
  return Command::NONE;
}

}  // namespace viv_control
}  // namespace esphome
