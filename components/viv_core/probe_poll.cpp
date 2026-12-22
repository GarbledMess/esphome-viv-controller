#include "probe_poll.h"

#include <algorithm>

namespace esphome::viv_core {

namespace {
constexpr float SCALE = 10.0f;

bool has(const std::vector<uint8_t> &list, uint8_t address) {
  return std::find(list.begin(), list.end(), address) != list.end();
}

/// Removes `address` from `list`; true if it was there.
bool drop(std::vector<uint8_t> &list, uint8_t address) {
  const auto it = std::find(list.begin(), list.end(), address);
  if (it == list.end())
    return false;
  list.erase(it);
  return true;
}
}  // namespace

ProbeAnswer ProbePoller::reading(uint8_t address, uint16_t temp_raw, uint16_t rh_raw) {
  const auto temp = static_cast<int16_t>(temp_raw);
  return {address, true, static_cast<float>(temp) / SCALE, static_cast<float>(rh_raw) / SCALE};
}

void ProbePoller::set_addresses(const std::vector<uint8_t> &addresses) {
  std::vector<Due> due;
  for (const uint8_t a : addresses) {
    const auto old = std::find_if(this->due_.begin(), this->due_.end(), [a](const Due &d) { return d.address == a; });
    due.push_back(old != this->due_.end() ? *old : Due{a, this->now_});
  }
  this->due_ = due;
}

bool ProbePoller::polled_(uint8_t address) const {
  return std::any_of(this->due_.begin(), this->due_.end(), [address](const Due &d) { return d.address == address; });
}

bool ProbePoller::is_used_(uint8_t address) const { return !this->used_known_ || has(this->used_addresses_, address); }

/// The zone's probe furthest past its time, or -1 if none is due.
int ProbePoller::most_overdue_(uint32_t now) const {
  int best = -1;
  uint32_t best_late = 0;
  for (size_t i = 0; i < this->due_.size(); i++) {
    const uint32_t late = now - this->due_[i].next;
    if (static_cast<int32_t>(late) < 0)
      continue;
    if (best < 0 || late > best_late) {
      best = static_cast<int>(i);
      best_late = late;
    }
  }
  return best;
}

ProbeRequest ProbePoller::ask_(uint8_t address, Ask why) {
  this->waiting_ = true;
  this->asked_ = address;
  this->why_ = why;
  return {address, false, 0};
}

ProbeRequest ProbePoller::next(uint32_t now) {
  this->now_ = now;
  if (this->waiting_)
    return {};
  const int i = this->most_overdue_(now);
  if (i >= 0)
    return this->ask_(this->due_[i].address, Ask::POLL);
  if (this->re_state_ == Readdress::PENDING) {
    this->re_state_ = Readdress::SENT;
    this->waiting_ = true;
    this->asked_ = this->re_from_;
    this->why_ = Ask::WRITE;
    return {this->re_from_, true, this->re_to_};
  }
  ProbeRequest r = this->new_due_(now);
  if (r.address == 0)
    r = this->scan_due_();
  if (r.address == 0)
    r = this->sweep_due_(now);
  return r;
}

/// Address 1, for a newly plugged-in probe, unless a zone uses it.
ProbeRequest ProbePoller::new_due_(uint32_t now) {
  if (this->polled_(PROBE_NEW_ADDRESS) || static_cast<int32_t>(now - this->new_next_) < 0)
    return {};
  const bool there = this->new_answers_ > 0 || this->new_told_;
  this->new_next_ = now + (there ? NEW_PROBE_SOON_MS : NEW_PROBE_EVERY_MS);
  return this->ask_(PROBE_NEW_ADDRESS, Ask::NEW);
}

ProbeRequest ProbePoller::scan_due_() {
  if (!this->scanning_)
    return {};
  while (this->scan_at_ < PROBE_ADDRESS_MAX) {
    const uint8_t a = ++this->scan_at_;
    if (!this->polled_(a))
      return this->ask_(a, Ask::SCAN);
  }
  this->scanning_ = false;
  return {};
}

/// The addresses the sweep asks: any a probe has had, and the likely ones the first time round.
bool ProbePoller::sweeps_(uint8_t address) const {
  if (address == PROBE_NEW_ADDRESS || this->polled_(address))
    return false;
  if ((!this->swept_ && address <= LIKELY_TO) || this->kept(address))
    return true;
  return std::any_of(this->found_.begin(), this->found_.end(),
                     [address](const ProbeAnswer &a) { return a.address == address; });
}

ProbeRequest ProbePoller::sweep_due_(uint32_t now) {
  if (this->swept_ && static_cast<int32_t>(now - this->sweep_next_) < 0)
    return {};
  for (int n = 0; n < PROBE_ADDRESS_MAX; n++) {
    if (this->sweep_at_ >= PROBE_ADDRESS_MAX) {
      this->sweep_at_ = PROBE_NEW_ADDRESS;
      this->swept_ = true;
    }
    const uint8_t a = ++this->sweep_at_;
    if (this->sweeps_(a)) {
      this->sweep_next_ = now + SWEEP_EVERY_MS;
      return this->ask_(a, Ask::SWEEP);
    }
  }
  this->swept_ = true;  // nothing to sweep (every address is a zone's)
  return {};
}

bool ProbePoller::answered(uint32_t now, uint16_t temp_raw, uint16_t rh_raw, ProbeAnswer &out) {
  if (!this->waiting_ || this->why_ == Ask::WRITE)
    return false;
  this->waiting_ = false;
  const ProbeAnswer r = reading(this->asked_, temp_raw, rh_raw);
  this->remember_(r);
  this->heard_at_(r.address);
  if (this->why_ == Ask::NEW)
    this->new_answered_();
  if (this->why_ != Ask::POLL)
    return false;
  this->poll_done_(now, true);
  out = r;
  return true;
}

bool ProbePoller::missed(uint32_t now, ProbeAnswer &out) {
  if (!this->waiting_ || this->why_ == Ask::WRITE)
    return false;
  this->waiting_ = false;
  const uint8_t a = this->asked_;
  if (this->why_ == Ask::NEW) {
    this->new_missed_();
    return false;
  }
  this->list_missed_(a);
  if (this->why_ != Ask::POLL)
    return false;
  this->poll_done_(now, false);
  out = {a, false, 0.0f, 0.0f, 0};
  return true;
}

void ProbePoller::written(bool ok) {
  if (!this->waiting_ || this->why_ != Ask::WRITE)
    return;
  this->waiting_ = false;
  // Kept for it either way: a probe can store an address and the confirmation still be lost.
  this->re_state_ = ok ? Readdress::NOT_YET : Readdress::UNCONFIRMED;
  this->add_given(this->re_to_);
  if (this->re_from_ == PROBE_NEW_ADDRESS)
    this->new_told_ = true;
}

/// When the zone's probe that was just asked is next asked.
void ProbePoller::poll_done_(uint32_t now, bool ok) {
  for (Due &d : this->due_) {
    if (d.address != this->asked_)
      continue;
    const bool slow = !ok && !this->is_used_(d.address);
    d.next = now + (slow ? POLL_UNUSED_RETRY_MS : POLL_PERIOD_MS);
  }
}

/// A probe answered at `address`: it's taken, and a change to it is done.
void ProbePoller::heard_at_(uint8_t address) {
  if (address != PROBE_NEW_ADDRESS)
    this->add_known(address);
  const bool changing = this->re_state_ == Readdress::NOT_YET || this->re_state_ == Readdress::UNCONFIRMED;
  if (changing && address == this->re_to_)
    this->re_state_ = Readdress::DONE;
}

void ProbePoller::new_answered_() {
  this->new_misses_ = 0;
  if (this->new_told_ || ++this->new_answers_ < NEW_PROBE_ANSWERS || !this->swept_)
    return;
  const uint8_t to = this->next_free();
  if (to != 0 && this->readdress(PROBE_NEW_ADDRESS, to))
    this->new_answers_ = 0;
}

void ProbePoller::new_missed_() {
  this->new_answers_ = 0;
  if (this->new_misses_ < NEW_GONE_MISSES)
    this->new_misses_++;
  if (this->new_misses_ >= GONE_MISSES)
    this->forget_(PROBE_NEW_ADDRESS);
  if (this->new_misses_ >= NEW_GONE_MISSES)
    this->new_told_ = false;
}

/// A probe on the list didn't answer.
void ProbePoller::list_missed_(uint8_t address) {
  for (ProbeAnswer &p : this->found_) {
    if (p.address != address)
      continue;
    if (p.missed < GONE_MISSES)
      p.missed++;
    if (p.missed >= GONE_MISSES)
      p.ok = false;
  }
}

void ProbePoller::remember_(const ProbeAnswer &a) {
  for (ProbeAnswer &p : this->found_) {
    if (p.address == a.address) {
      p = a;
      return;
    }
  }
  const auto at = std::find_if(this->found_.begin(), this->found_.end(),
                               [&a](const ProbeAnswer &p) { return p.address > a.address; });
  this->found_.insert(at, a);
}

void ProbePoller::forget_(uint8_t address) {
  this->found_.erase(std::remove_if(this->found_.begin(), this->found_.end(),
                                    [address](const ProbeAnswer &p) { return p.address == address; }),
                     this->found_.end());
}

uint8_t ProbePoller::next_free() const {
  for (int a = PROBE_NEW_ADDRESS + 1; a <= PROBE_ADDRESS_MAX; a++) {
    const auto address = static_cast<uint8_t>(a);
    if (!this->polled_(address) && !this->kept(address))
      return address;
  }
  return 0;
}

bool ProbePoller::kept(uint8_t address) const { return has(this->known_, address) || has(this->given_, address); }

void ProbePoller::add_known(uint8_t address) {
  const bool was_given = drop(this->given_, address);
  if (address == 0 || address == PROBE_NEW_ADDRESS || address > PROBE_ADDRESS_MAX || has(this->known_, address)) {
    if (was_given)
      this->kept_version_++;
    return;
  }
  this->known_.push_back(address);
  this->kept_version_++;
}

void ProbePoller::add_given(uint8_t address) {
  if (address == 0 || address == PROBE_NEW_ADDRESS || address > PROBE_ADDRESS_MAX || this->kept(address))
    return;
  this->given_.push_back(address);
  this->kept_version_++;
}

bool ProbePoller::free_address(uint8_t address) {
  if (address == PROBE_NEW_ADDRESS || this->polled_(address))
    return false;
  const bool answering = std::any_of(this->found_.begin(), this->found_.end(),
                                     [address](const ProbeAnswer &p) { return p.address == address && p.ok; });
  if (answering)
    return false;
  const bool was_known = drop(this->known_, address);
  const bool was_given = drop(this->given_, address);
  this->forget_(address);
  if (was_known || was_given)
    this->kept_version_++;
  return true;
}

void ProbePoller::start_scan() {
  this->scanning_ = true;
  this->scan_at_ = 0;
}

bool ProbePoller::readdress(uint8_t from, uint8_t to) {
  const bool busy = this->re_state_ == Readdress::PENDING || this->re_state_ == Readdress::SENT;
  if (busy || from == 0 || from > PROBE_ADDRESS_MAX || to <= PROBE_NEW_ADDRESS || to > PROBE_ADDRESS_MAX || from == to)
    return false;
  const bool again = from == this->re_from_ && to == this->re_to_;  // the same change, sent again
  if (this->kept(to) && !again)
    return false;
  this->re_from_ = from;
  this->re_to_ = to;
  this->re_state_ = Readdress::PENDING;
  return true;
}

}  // namespace esphome::viv_core
