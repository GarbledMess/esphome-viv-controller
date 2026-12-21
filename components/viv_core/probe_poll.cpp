#include "probe_poll.h"

#include <algorithm>

#include "timing.h"

namespace esphome::viv_core {

namespace {
constexpr uint8_t READ_INPUT = 0x04;
constexpr uint16_t FIRST_REGISTER = 0x0001;  // temperature, then humidity
constexpr uint16_t REGISTERS = 2;
constexpr uint8_t ANSWER_BYTES = 2 * REGISTERS;
constexpr float SCALE = 10.0f;
constexpr uint8_t READ_HOLDING = 0x03;
constexpr uint8_t WRITE_REGISTER = 0x06;
constexpr uint16_t ADDRESS_REGISTER = 0x0101;
constexpr size_t HEARD_MAX = 16;
constexpr size_t STORED_REPLY = 7;  // address, 0x03, 2, the register (2 bytes), CRC (2)

bool has(const std::vector<uint8_t> &list, uint8_t address) {
  return std::find(list.begin(), list.end(), address) != list.end();
}

/// A request: probe, function, register, and the register count or value, with its CRC.
ProbePoller::Frame frame(uint8_t address, uint8_t function, uint16_t reg, uint16_t value) {
  ProbePoller::Frame f{address,
                       function,
                       static_cast<uint8_t>(reg >> 8),
                       static_cast<uint8_t>(reg & 0xFF),
                       static_cast<uint8_t>(value >> 8),
                       static_cast<uint8_t>(value & 0xFF)};
  const uint16_t crc = watch::modbus_crc(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(crc & 0xFF));
  f.push_back(static_cast<uint8_t>(crc >> 8));
  return f;
}
}  // namespace

ProbePoller::Frame ProbePoller::request_for(uint8_t address) {
  return frame(address, READ_INPUT, FIRST_REGISTER, REGISTERS);
}

ProbePoller::Frame ProbePoller::readdress_for(uint8_t from, uint8_t to) {
  return frame(from, WRITE_REGISTER, ADDRESS_REGISTER, to);
}

ProbePoller::Frame ProbePoller::stored_request_for(uint8_t address) {
  return frame(address, READ_HOLDING, ADDRESS_REGISTER, 1);
}

void ProbePoller::set_addresses(const std::vector<uint8_t> &addresses) {
  std::vector<Due> due;
  for (const uint8_t a : addresses) {
    const auto old = std::find_if(this->due_.begin(), this->due_.end(), [a](const Due &d) { return d.address == a; });
    due.push_back(old != this->due_.end() ? *old : Due{a, 0, false});
  }
  this->due_ = due;
  const bool still =
      std::any_of(this->due_.begin(), this->due_.end(), [this](const Due &d) { return d.address == this->waiting_; });
  if (!still)
    this->waiting_ = 0;
}

/// The probe furthest past its time (a new one first), or -1 if none is due.
int ProbePoller::most_overdue_(uint32_t now) const {
  int best = -1;
  int32_t best_late = -1;
  for (size_t i = 0; i < this->due_.size(); i++) {
    const Due &d = this->due_[i];
    const int32_t late = d.asked ? static_cast<int32_t>(now - d.next) : INT32_MAX;
    if (late >= 0 && late > best_late) {
      best = static_cast<int>(i);
      best_late = late;
    }
  }
  return best;
}

/// The bus is free: an address change first, then the zones' own probes, then checking a changed
/// address, then a scan, or without one, looking for new probes and rechecking the listed ones.
ProbePoller::Frame ProbePoller::next_request(uint32_t now) {
  if (this->waiting_ != 0 || !reached(now, this->quiet_until_))
    return {};
  Frame f = this->readdress_due_(now);
  if (!f.empty())
    return f;
  const int i = this->most_overdue_(now);
  if (i >= 0) {
    Due &d = this->due_[static_cast<size_t>(i)];
    d.asked = true;
    d.next = now + POLL_PERIOD_MS;
    return this->ask_(d.address, Ask::POLL, now);
  }
  f = this->verify_due_(now);
  if (f.empty())
    f = this->scan_due_(now);
  if (f.empty())
    f = this->new_probe_due_(now);
  if (f.empty())
    f = this->recheck_due_(now);
  return f.empty() ? this->sweep_due_(now) : f;
}

/// Address 1, for a newly plugged-in probe: not while a zone uses it (one that did before zones
/// couldn't).
ProbePoller::Frame ProbePoller::new_probe_due_(uint32_t now) {
  if (this->polled_(PROBE_NEW_ADDRESS) || !reached(now, this->new_next_))
    return {};
  if (this->new_check_) {
    this->new_check_ = false;
    return this->ask_(PROBE_NEW_ADDRESS, Ask::STORED, now);
  }
  this->new_next_ = now + (this->new_told_ ? NEW_PROBE_SOON_MS : NEW_PROBE_EVERY_MS);
  return this->ask_(PROBE_NEW_ADDRESS, Ask::NEW, now);
}

/// The probes no zone polls: the ones listed, the garbled addresses, and those given an address
/// they haven't answered at yet.
std::vector<uint8_t> ProbePoller::to_recheck_() const {
  std::vector<uint8_t> all = this->garbled_;
  for (const ProbeAnswer &f : this->found_)
    all.push_back(f.address);
  all.erase(
      std::remove_if(all.begin(), all.end(), [this](uint8_t a) { return a == PROBE_NEW_ADDRESS || this->polled_(a); }),
      all.end());
  all.insert(all.end(), this->given_.begin(), this->given_.end());
  std::sort(all.begin(), all.end());
  return all;
}

/// The next of them in turn, so the list shows what's plugged in now, not what once answered.
ProbePoller::Frame ProbePoller::recheck_due_(uint32_t now) {
  if (!reached(now, this->recheck_next_))
    return {};
  const std::vector<uint8_t> all = this->to_recheck_();
  if (all.empty())
    return {};
  const auto next = std::upper_bound(all.begin(), all.end(), this->recheck_at_);
  this->recheck_at_ = next == all.end() ? all.front() : *next;
  this->recheck_next_ = now + RECHECK_EVERY_MS;
  return this->ask_(this->recheck_at_, Ask::RECHECK, now);
}

/// The next likely address nothing else asks.
ProbePoller::Frame ProbePoller::sweep_due_(uint32_t now) {
  if (this->swept_ && !reached(now, this->sweep_next_))
    return {};
  const std::vector<uint8_t> others = this->to_recheck_();
  while (this->sweep_at_ < LIKELY_TO) {
    this->sweep_at_++;
    if (this->polled_(this->sweep_at_) || has(others, this->sweep_at_))
      continue;
    this->sweep_next_ = now + SWEEP_EVERY_MS;
    return this->ask_(this->sweep_at_, Ask::SWEEP, now);
  }
  this->sweep_at_ = PROBE_NEW_ADDRESS;  // round again
  this->swept_ = true;
  return {};
}

void ProbePoller::add_known(uint8_t address) {
  if (address != PROBE_NEW_ADDRESS && !has(this->known_, address))
    this->known_.push_back(address);
}

uint8_t ProbePoller::next_free() const {
  for (int a = PROBE_NEW_ADDRESS + 1; a <= PROBE_ADDRESS_MAX; a++) {
    const auto address = static_cast<uint8_t>(a);
    if (!this->polled_(address) && !has(this->known_, address))
      return address;
  }
  return 0;
}

/// A probe answered at address 1: once it's surely on its own, it's asked what it has stored.
void ProbePoller::new_probe_answered_() {
  this->new_missed_ = 0;
  if (++this->new_answers_ < NEW_PROBE_ANSWERS || !this->swept_)
    return;
  this->new_answers_ = 0;
  this->new_check_ = true;
}

/// No clean answer at address 1: after a few, whatever answers there next may be another probe.
void ProbePoller::new_probe_missed_() {
  this->new_answers_ = 0;
  this->new_check_ = false;
  if (this->new_missed_ < NEW_GONE_MISSES)
    this->new_missed_++;
  if (this->new_missed_ >= GONE_MISSES)
    this->forget_(PROBE_NEW_ADDRESS);
  if (this->new_missed_ >= NEW_GONE_MISSES)
    this->new_told_ = false;
}

/// A byte of the answer to "which address have you stored?": true when it's whole.
bool ProbePoller::stored_fed_(uint8_t b) {
  if (this->waiting_ == 0 || this->waiting_for_ != Ask::STORED)
    return false;
  Frame &f = this->stored_reply_;
  f.push_back(b);
  if (f.size() > STORED_REPLY)
    f.erase(f.begin());  // zeros or noise ahead of it
  return f.size() == STORED_REPLY && f[0] == this->waiting_ && f[1] == READ_HOLDING && f[2] == 2 &&
         watch::modbus_crc(f.data(), f.size()) == 0;
}

/// The probe being asked has `holds` stored as its address.
void ProbePoller::stored_answered_(uint8_t holds, uint32_t now) {
  const uint8_t at = this->waiting_;
  this->finish_(now, POLL_GAP_MS);
  if (this->re_state_ == Readdress::CHECKING && at == this->re_from_) {
    if (holds != this->re_to_)
      return;  // it may be using it already: the new address is tried next
    this->reads_back_ = true;
    this->re_state_ = Readdress::NOT_YET;
    this->add_known(this->re_to_);
    return;
  }
  if (at == PROBE_NEW_ADDRESS)
    this->give_address_(holds);
}

/// The probe on its own at address 1 has `holds` stored: a new one is given an address, one that
/// already has another just needs power-cycling.
void ProbePoller::give_address_(uint8_t holds) {
  if (holds > PROBE_NEW_ADDRESS && holds <= PROBE_ADDRESS_MAX) {
    this->reads_back_ = true;
    this->new_told_ = true;
    this->re_from_ = PROBE_NEW_ADDRESS;
    this->re_to_ = holds;
    this->re_state_ = Readdress::NOT_YET;
    this->add_known(holds);
    if (!has(this->given_, holds))
      this->given_.push_back(holds);
    return;
  }
  if (this->new_told_ && !this->reads_back_)
    return;  // told already, and it doesn't show what it's stored: don't keep telling it
  // An address offered but never confirmed is offered again rather than a new one used up.
  const bool again = this->re_state_ == Readdress::UNCONFIRMED && this->re_from_ == PROBE_NEW_ADDRESS &&
                     !has(this->known_, this->re_to_) && !this->polled_(this->re_to_);
  const uint8_t to = again ? this->re_to_ : this->next_free();
  if (to != 0)
    this->readdress(PROBE_NEW_ADDRESS, to);
}

/// No answer to "which address have you stored?".
void ProbePoller::stored_missed_() {
  if (this->re_state_ == Readdress::CHECKING || this->new_told_)
    return;
  this->re_from_ = PROBE_NEW_ADDRESS;
  this->re_to_ = 0;
  this->re_state_ = Readdress::UNREADABLE;
}

/// Something answered cleanly at `address`: it's no longer garbled, and a change to it is done.
void ProbePoller::answered_at_(uint8_t address) {
  this->set_garbled_(address, false);
  this->given_.erase(std::remove(this->given_.begin(), this->given_.end(), address), this->given_.end());
  const bool changing = this->re_state_ == Readdress::CHECKING || this->re_state_ == Readdress::NOT_YET ||
                        this->re_state_ == Readdress::UNCONFIRMED;
  if (!changing || address != this->re_to_)
    return;
  this->re_state_ = Readdress::DONE;
  if (this->re_from_ == PROBE_NEW_ADDRESS)
    this->new_told_ = false;
}

/// A listed probe didn't answer.
void ProbePoller::missed_(uint8_t address) {
  for (ProbeAnswer &f : this->found_) {
    if (f.address != address || !f.ok)
      continue;
    f.missed++;
    f.ok = f.missed < GONE_MISSES;
  }
}

/// No longer listed (an address that's gone quiet).
void ProbePoller::forget_(uint8_t address) {
  this->found_.erase(std::remove_if(this->found_.begin(), this->found_.end(),
                                    [address](const ProbeAnswer &f) { return f.address == address; }),
                     this->found_.end());
}

ProbePoller::Frame ProbePoller::ask_(uint8_t address, Ask why, uint32_t now) {
  this->waiting_ = address;
  this->waiting_for_ = why;
  this->asked_ms_ = now;
  this->heard_.clear();
  this->parser_ = watch::ModbusSniffer{};  // noise since the last answer mustn't hide this one
  this->stored_reply_.clear();
  this->sent_ = why == Ask::STORED ? stored_request_for(address) : request_for(address);
  this->echo_at_ = 0;
  return this->sent_;
}

/// The change itself: no answer is waited for (the probe echoes it, or doesn't); the bus is left
/// quiet for a moment, then the probe is asked what it stored, then the new address is tried.
ProbePoller::Frame ProbePoller::readdress_due_(uint32_t now) {
  if (this->re_state_ != Readdress::PENDING)
    return {};
  this->re_state_ = Readdress::CHECKING;
  this->re_tries_ = 0;
  this->re_read_ = false;
  this->re_next_ = now + READDRESS_SETTLE_MS;
  this->quiet_until_ = now + READDRESS_SETTLE_MS;
  return readdress_for(this->re_from_, this->re_to_);
}

ProbePoller::Frame ProbePoller::verify_due_(uint32_t now) {
  if (this->re_state_ != Readdress::CHECKING || !reached(now, this->re_next_))
    return {};
  if (!this->re_read_) {
    this->re_read_ = true;
    return this->ask_(this->re_from_, Ask::STORED, now);
  }
  this->re_tries_++;
  return this->ask_(this->re_to_, Ask::VERIFY, now);
}

ProbePoller::Frame ProbePoller::scan_due_(uint32_t now) {
  while (this->scanning_) {
    if (this->scan_at_ >= PROBE_ADDRESS_MAX) {
      this->scanning_ = false;
      break;
    }
    this->scan_at_++;
    if (!this->polled_(this->scan_at_))  // the zones' probes are read anyway
      return this->ask_(this->scan_at_, Ask::SCAN, now);
  }
  return {};
}

bool ProbePoller::polled_(uint8_t address) const {
  return std::any_of(this->due_.begin(), this->due_.end(), [address](const Due &d) { return d.address == address; });
}

void ProbePoller::start_scan() {
  if (this->waiting_for_ == Ask::SCAN)
    this->waiting_ = 0;  // started afresh
  this->scanning_ = true;
  this->scan_at_ = 0;
  this->scan_again_ = false;
  this->found_.clear();
  this->garbled_.clear();
}

bool ProbePoller::readdress(uint8_t from, uint8_t to) {
  const auto valid = [](uint8_t a) { return a >= 1 && a <= PROBE_ADDRESS_MAX; };
  const bool busy = this->re_state_ == Readdress::PENDING || this->re_state_ == Readdress::CHECKING;
  if (!valid(from) || !valid(to) || to == PROBE_NEW_ADDRESS || from == to || busy || this->is_garbled_(from))
    return false;
  this->re_from_ = from;
  this->re_to_ = to;
  this->re_state_ = Readdress::PENDING;
  if (!has(this->given_, to))
    this->given_.push_back(to);
  if (from == PROBE_NEW_ADDRESS)
    this->new_told_ = true;
  return true;
}

/// Kept for the probe list, by address (the latest answer wins).
void ProbePoller::remember_(const ProbeAnswer &a) {
  this->add_known(a.address);
  const auto it = std::find_if(this->found_.begin(), this->found_.end(),
                               [&a](const ProbeAnswer &f) { return f.address == a.address; });
  if (it != this->found_.end()) {
    *it = a;
    return;
  }
  const auto by_address = [](const ProbeAnswer &x, const ProbeAnswer &y) { return x.address < y.address; };
  this->found_.insert(std::upper_bound(this->found_.begin(), this->found_.end(), a, by_address), a);
}

bool ProbePoller::is_garbled_(uint8_t address) const { return has(this->garbled_, address); }

void ProbePoller::set_garbled_(uint8_t address, bool garbled) {
  const auto it = std::lower_bound(this->garbled_.begin(), this->garbled_.end(), address);
  const bool listed = it != this->garbled_.end() && *it == address;
  if (garbled && !listed)
    this->garbled_.insert(it, address);
  else if (!garbled && listed)
    this->garbled_.erase(it);
}

/// A byte heard while waiting: first what the board hears of its own sending (the request's echo,
/// or zeros), anything after that counts towards a garbled answer. An answer never starts with a
/// zero: that would be address 0.
void ProbePoller::count_heard_(uint8_t b, uint32_t now) {
  if (this->waiting_ == 0)
    return;
  if (this->echo_at_ < this->sent_.size() && b == this->sent_[this->echo_at_]) {
    this->echo_at_++;
    return;
  }
  if (b == 0x00 && this->heard_.empty())
    return;
  this->echo_at_ = this->sent_.size();  // not an echo: none follows
  this->heard_ms_ = now;
  if (this->heard_.size() < HEARD_MAX)
    this->heard_.push_back(b);
}

void ProbePoller::finish_(uint32_t now, uint32_t gap) {
  this->waiting_ = 0;
  this->quiet_until_ = now + gap;
}

bool ProbePoller::feed(uint8_t b, uint32_t now, ProbeAnswer &out) {
  this->count_heard_(b, now);
  if (this->stored_fed_(b)) {
    this->stored_answered_(this->stored_reply_[4], now);
    return false;
  }
  watch::ModbusSniffer::Reply r{};
  if (!this->parser_.feed(b, r) || r.count != ANSWER_BYTES)
    return false;
  const bool awaited = this->waiting_ != 0 && r.addr == this->waiting_;
  const auto temp = static_cast<int16_t>((r.data[0] << 8) | r.data[1]);
  const auto rh = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]);
  out = {r.addr, true, static_cast<float>(temp) / SCALE, static_cast<float>(rh) / SCALE};
  this->remember_(out);  // the zones' probes are always listed, with their latest reading
  this->answered_at_(r.addr);
  if (!awaited) {  // a slow probe, after the next was asked: not a garbled answer from that one
    this->heard_.clear();
    return false;
  }
  this->scan_again_ = false;
  this->finish_(now, POLL_GAP_MS);
  if (this->waiting_for_ == Ask::NEW) {
    this->new_next_ = now + NEW_PROBE_SOON_MS;
    this->new_probe_answered_();
  }
  return true;
}

bool ProbePoller::is_used_(uint8_t address) const { return !this->used_known_ || has(this->used_addresses_, address); }

/// The time to answer isn't up, or an answer is still coming in.
bool ProbePoller::still_waiting_(uint32_t now) const {
  const bool quick = this->waiting_for_ == Ask::SCAN || this->waiting_for_ == Ask::SWEEP;
  const uint32_t limit = quick ? SCAN_TIMEOUT_MS : POLL_TIMEOUT_MS;
  if (!elapsed(now, this->asked_ms_, limit))
    return true;
  const bool receiving = !this->heard_.empty() && !elapsed(now, this->heard_ms_, RECEIVING_MS);
  return receiving && !elapsed(now, this->asked_ms_, limit + SCAN_TIMEOUT_MS);  // constant noise ends too
}

bool ProbePoller::timed_out(uint32_t now, ProbeAnswer &out) {
  if (this->waiting_ == 0 || this->still_waiting_(now))
    return false;
  out = {this->waiting_, false, 0.0f, 0.0f};
  const Ask why = this->waiting_for_;
  const bool garbled = this->heard_.size() >= GARBLED_MIN_BYTES;
  if (why != Ask::STORED) {                       // (that one may be refused with a short error reply)
    this->set_garbled_(this->waiting_, garbled);  // silence clears it: nothing's colliding there now
    if (garbled)
      this->garbled_reply_ = this->heard_;
    this->missed_(this->waiting_);
  }
  if (why == Ask::NEW)
    this->new_probe_missed_();
  else if (why == Ask::STORED)
    this->stored_missed_();
  else if (why == Ask::VERIFY)
    this->verify_missed_(now);
  else if (why == Ask::SCAN)
    this->scan_missed_(garbled);
  else if (why == Ask::POLL)
    this->poll_missed_();
  this->finish_(now, (why == Ask::SCAN || why == Ask::SWEEP) && this->heard_.empty() ? SCAN_GAP_MS : POLL_GAP_MS);
  return why == Ask::POLL;  // a scan's or a check's silence is no zone's business
}

/// A silent address is asked once more if it's a likely one.
void ProbePoller::scan_missed_(bool garbled) {
  this->scan_again_ = !this->scan_again_ && !garbled && this->waiting_ <= LIKELY_TO;
  if (this->scan_again_)
    this->scan_at_--;
}

/// The changed address didn't answer: tried again soon, then it's left as unconfirmed (it's
/// rechecked with the listed probes meanwhile).
void ProbePoller::verify_missed_(uint32_t now) {
  if (this->re_tries_ >= READDRESS_TRIES)
    this->re_state_ = Readdress::UNCONFIRMED;  // not kept as taken: offered again next time
  this->re_next_ = now + READDRESS_RETRY_MS;
}

/// A zone's probe didn't answer: one no heater uses is only asked again after a while (once it's
/// surely gone, if it was there).
void ProbePoller::poll_missed_() {
  const bool there = std::any_of(this->found_.begin(), this->found_.end(),
                                 [this](const ProbeAnswer &f) { return f.address == this->waiting_ && f.ok; });
  if (there || this->is_used_(this->waiting_))
    return;
  for (Due &d : this->due_)
    if (d.address == this->waiting_)
      d.next = this->asked_ms_ + POLL_UNUSED_RETRY_MS;
}

}  // namespace esphome::viv_core
