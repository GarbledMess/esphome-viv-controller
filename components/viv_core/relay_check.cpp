#include "relay_check.h"

#include <cmath>

#include "text.h"

namespace esphome::viv_core {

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

const char *proof_relay_result(RelayFault f) {
  switch (f) {
    case RelayFault::NONE:
    case RelayFault::WATCHER_STUCK:  // not the SCRAM relay's fault
      return "Relay self-test: SCRAM relay passed";
    case RelayFault::STUCK_CLOSED:
      return "Relay self-test: SCRAM relay FAILED (stuck closed)";
    default:
      return "Relay self-test: FAILED (no mains at dimmer with relay on)";
  }
}

/// The fault for what the mains detector sees, given the relays' states. A fault is kept until
/// the opposite is seen, so a borderline reading doesn't flicker it.
RelayFault judge_relay(RelayFault was, bool relay_on, bool watcher_open, float mains_hz) {
  const bool mains = mains_hz >= MAINS_MIN_HZ && mains_hz <= MAINS_MAX_HZ;
  const bool no_mains = mains_hz < MAINS_ABSENT_HZ;
  if (!relay_on && mains)
    return RelayFault::STUCK_CLOSED;
  if (relay_on && watcher_open && mains)
    return RelayFault::WATCHER_STUCK;  // the watcher's relay should have cut it
  if (relay_on && !watcher_open && no_mains)
    return RelayFault::NO_MAINS;
  const bool cleared = (was == RelayFault::STUCK_CLOSED && !relay_on && no_mains) ||
                       (was == RelayFault::NO_MAINS && relay_on && mains) ||
                       (was == RelayFault::WATCHER_STUCK && watcher_open && no_mains);
  return cleared ? RelayFault::NONE : was;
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

  const RelayFault f = judge_relay(this->fault_, relay_on, watcher_open, mains_hz);
  if (f == this->fault_) {
    this->candidate_ = f;
    return;
  }
  if (f != this->candidate_) {
    this->candidate_ = f;
    this->candidate_ms_ = now;
    return;
  }
  if (!elapsed(now, this->candidate_ms_, RELAY_CONFIRM_MS))
    return;
  this->fault_ = f;
  log(relay_fault_message(f));
}

ProofTest::Command ProofTest::update(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  if (this->phase_ != Phase::IDLE && (in.scram_latched || !in.scram_closed)) {
    this->phase_ = Phase::IDLE;
    log("Relay self-test stopped: SCRAM opened");
  }
  switch (this->phase_) {
    case Phase::IDLE:
      this->start_if_due_(in, now, log);
      return Command::NONE;
    case Phase::OUTPUTS_OFF:
      return this->advance_after_(now, t.proof_outputs_off, Phase::RELAY_OPEN, Command::OPEN_RELAY);
    case Phase::RELAY_OPEN:  // the monitor has judged "off" by now
      return this->advance_after_(now, t.proof_relay_open, Phase::RELAY_CLOSED, Command::CLOSE_RELAY);
    case Phase::RELAY_CLOSED:  // and "on"
      if (!elapsed(now, this->phase_ms_, t.proof_relay_closed))
        return Command::NONE;
      log(proof_relay_result(in.relay_fault));
      if (in.watcher_fitted && (in.relay_fault == RelayFault::NONE || in.relay_fault == RelayFault::WATCHER_STUCK))
        return this->advance_after_(now, 0, Phase::WATCHER_OPEN, Command::WATCHER_OPEN);
      this->phase_ = Phase::IDLE;
      return Command::NONE;
    case Phase::WATCHER_OPEN: {
      if (!elapsed(now, this->phase_ms_, t.proof_watcher_open))
        return Command::NONE;
      const bool opened = !std::isnan(in.mains_hz) && in.mains_hz < MAINS_ABSENT_HZ;
      log(opened ? "Relay self-test: watcher relay opened" : "Relay self-test: watcher relay FAILED to cut mains");
      return this->advance_after_(now, 0, Phase::WATCHER_BACK, Command::WATCHER_CLOSE);
    }
    case Phase::WATCHER_BACK:
      return this->watcher_back_(in, now, t, log);
  }
  return Command::NONE;
}

void ProofTest::start_if_due_(const Input &in, uint32_t now, const Log &log) {
  const bool due_now = in.clock_valid && in.schedule != nullptr && in.schedule->matches(in.when);
  const int slot = (in.when.day_of_year * 24 + in.when.hour) * 60 + in.when.minute;
  const bool scheduled = due_now && slot != this->last_slot_;
  if (due_now)
    this->last_slot_ = slot;
  if (!this->requested_ && !scheduled)
    return;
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
}

ProofTest::Command ProofTest::advance_after_(uint32_t now, uint32_t wait, Phase next, Command command) {
  if (wait != 0 && !elapsed(now, this->phase_ms_, wait))
    return Command::NONE;
  this->phase_ = next;
  this->phase_ms_ = now;
  return command;
}

ProofTest::Command ProofTest::watcher_back_(const Input &in, uint32_t now, const Timing &t, const Log &log) {
  if (in.watcher_ok) {
    log(in.relay_fault == RelayFault::NONE ? "Relay self-test: watcher back, passed" : "Relay self-test: watcher back");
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

}  // namespace esphome::viv_core
