#include "watch_sync.h"

namespace esphome::viv_core::watch {

void WatchSync::begin(uint32_t now) {
  const uint32_t wanted = this->wanted_;
  const bool have = this->have_wanted_;
  *this = WatchSync(this->t_);
  this->wanted_ = wanted;
  this->have_wanted_ = have;
  this->out_since_ = now;
}

void WatchSync::out_of_step_(uint32_t now) {
  if (this->in_step_)
    this->out_since_ = now;
  this->in_step_ = false;
}

void WatchSync::want(uint32_t fingerprint, uint32_t now) {
  if (this->have_wanted_ && fingerprint == this->wanted_)
    return;
  this->wanted_ = fingerprint;
  this->have_wanted_ = true;
  this->send_pending_ = true;
  if (this->answered_ && this->acked_ == fingerprint)
    this->in_step_ = true;
  else
    this->out_of_step_(now);
}

SyncAction WatchSync::next(uint32_t now) const {
  if (!this->have_wanted_)
    return SyncAction::NONE;
  if (this->send_pending_ && !this->in_step_)
    return SyncAction::SEND;
  if (!this->in_step_ && now - this->last_send_ >= this->t_.resend)
    return SyncAction::SEND;
  if (!this->asked_ || now - this->last_ask_ >= this->t_.poll)
    return SyncAction::ASK;
  return SyncAction::NONE;
}

void WatchSync::started(SyncAction a, uint32_t now) {
  // Every exchange also tells how the watcher is, so it counts as asking.
  this->asked_ = true;
  this->last_ask_ = now;
  if (a != SyncAction::SEND)
    return;
  this->send_pending_ = false;
  this->sending_ = true;
  this->last_send_ = now;
}

void WatchSync::answered(uint32_t fingerprint, uint32_t now) {
  const bool changed = this->answered_ && fingerprint != this->acked_;
  const bool resend = this->send_failed_ && !this->sending_;
  this->sending_ = false;
  this->send_failed_ = false;
  this->answered_ = true;
  this->last_answer_ = now;
  this->last_failed_ = false;
  this->acked_ = fingerprint;
  if (fingerprint == this->wanted_) {
    this->in_step_ = true;
    return;
  }
  this->out_of_step_(now);
  // Back after a send that didn't get through, or holding other settings than it did (its flash
  // was wiped, say): send again now rather than at the next resend.
  if (resend || changed)
    this->send_pending_ = true;
}

void WatchSync::spoke_unasked(uint32_t now) {
  this->spoke_ = true;
  this->last_spoke_ = now;
}

void WatchSync::failed(uint32_t now) {
  (void) now;
  this->last_failed_ = true;
  this->send_failed_ = this->send_failed_ || this->sending_;
  this->sending_ = false;
}

SyncState WatchSync::state(uint32_t now) const {
  const bool silent = !this->answered_ || now - this->last_answer_ >= this->t_.unreachable;
  if (this->last_failed_ && silent) {
    const bool speaks = this->spoke_ && now - this->last_spoke_ < this->t_.unreachable;
    return speaks ? SyncState::DEAF : SyncState::UNREACHABLE;
  }
  return this->in_step_ ? SyncState::IN_STEP : SyncState::WAITING;
}

bool WatchSync::behind(uint32_t now) const {
  return !this->in_step_ && now - this->out_since_ >= this->t_.behind_alarm;
}

}  // namespace esphome::viv_core::watch
