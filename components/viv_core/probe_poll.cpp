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
constexpr uint8_t WRITE_REGISTER = 0x06;
constexpr uint16_t ADDRESS_REGISTER = 0x0101;
}  // namespace

ProbePoller::Frame ProbePoller::request_for(uint8_t address) {
  Frame f{address,
          READ_INPUT,
          static_cast<uint8_t>(FIRST_REGISTER >> 8),
          static_cast<uint8_t>(FIRST_REGISTER & 0xFF),
          static_cast<uint8_t>(REGISTERS >> 8),
          static_cast<uint8_t>(REGISTERS & 0xFF)};
  const uint16_t crc = watch::modbus_crc(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(crc & 0xFF));
  f.push_back(static_cast<uint8_t>(crc >> 8));
  return f;
}

ProbePoller::Frame ProbePoller::readdress_for(uint8_t from, uint8_t to) {
  Frame f{from,
          WRITE_REGISTER,
          static_cast<uint8_t>(ADDRESS_REGISTER >> 8),
          static_cast<uint8_t>(ADDRESS_REGISTER & 0xFF),
          0x00,
          to};
  const uint16_t crc = watch::modbus_crc(f.data(), f.size());
  f.push_back(static_cast<uint8_t>(crc & 0xFF));
  f.push_back(static_cast<uint8_t>(crc >> 8));
  return f;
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
/// address, then the next address of a scan.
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
    f = this->new_probe_due_(now);
  return f.empty() ? this->scan_due_(now) : f;
}

/// Address 1, for a newly plugged-in probe: not while a zone uses it (one that did before zones
/// couldn't), nor while a probe given an address from there is still waiting to be power-cycled
/// (it still answers at 1 until then).
ProbePoller::Frame ProbePoller::new_probe_due_(uint32_t now) {
  const bool waiting_for_replug = this->re_from_ == PROBE_NEW_ADDRESS &&
                                  (this->re_state_ == Readdress::PENDING || this->re_state_ == Readdress::CHECKING ||
                                   this->re_state_ == Readdress::NOT_YET);
  if (this->polled_(PROBE_NEW_ADDRESS) || waiting_for_replug || !reached(now, this->new_next_))
    return {};
  this->new_next_ = now + NEW_PROBE_EVERY_MS;
  return this->ask_(PROBE_NEW_ADDRESS, Ask::NEW, now);
}

uint8_t ProbePoller::next_free() const {
  for (int a = PROBE_NEW_ADDRESS + 1; a <= PROBE_ADDRESS_MAX; a++) {
    const auto address = static_cast<uint8_t>(a);
    const bool found = std::any_of(this->found_.begin(), this->found_.end(),
                                   [address](const ProbeAnswer &f) { return f.address == address; });
    if (!found && !this->polled_(address))
      return address;
  }
  return 0;
}

/// A new probe answered at address 1, on its own: it's given the next free address.
void ProbePoller::new_probe_answered_() {
  const uint8_t to = this->next_free();
  if (to != 0)
    this->readdress(PROBE_NEW_ADDRESS, to);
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
  this->heard_ = 0;
  this->sent_ = request_for(address);
  this->echo_at_ = 0;
  return this->sent_;
}

/// The change itself: no answer is waited for (the probe echoes it, or doesn't); the bus is left
/// quiet for a moment, then the new address is tried.
ProbePoller::Frame ProbePoller::readdress_due_(uint32_t now) {
  if (this->re_state_ != Readdress::PENDING)
    return {};
  this->re_state_ = Readdress::CHECKING;
  this->re_tries_ = 0;
  this->re_next_ = now + READDRESS_SETTLE_MS;
  this->quiet_until_ = now + READDRESS_SETTLE_MS;
  return readdress_for(this->re_from_, this->re_to_);
}

ProbePoller::Frame ProbePoller::verify_due_(uint32_t now) {
  const bool checking = this->re_state_ == Readdress::CHECKING || this->re_state_ == Readdress::NOT_YET;
  if (!checking || !reached(now, this->re_next_))
    return {};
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
  this->scanning_ = true;
  this->scan_at_ = 0;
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
  return true;
}

/// Kept for the probe list, by address (the latest answer wins).
void ProbePoller::remember_(const ProbeAnswer &a) {
  const auto it = std::find_if(this->found_.begin(), this->found_.end(),
                               [&a](const ProbeAnswer &f) { return f.address == a.address; });
  if (it != this->found_.end()) {
    *it = a;
    return;
  }
  const auto by_address = [](const ProbeAnswer &x, const ProbeAnswer &y) { return x.address < y.address; };
  this->found_.insert(std::upper_bound(this->found_.begin(), this->found_.end(), a, by_address), a);
}

bool ProbePoller::is_garbled_(uint8_t address) const {
  return std::find(this->garbled_.begin(), this->garbled_.end(), address) != this->garbled_.end();
}

void ProbePoller::set_garbled_(uint8_t address, bool garbled) {
  const auto it = std::lower_bound(this->garbled_.begin(), this->garbled_.end(), address);
  const bool listed = it != this->garbled_.end() && *it == address;
  if (garbled && !listed)
    this->garbled_.insert(it, address);
  else if (!garbled && listed)
    this->garbled_.erase(it);
}

/// A byte heard while waiting: the request's own echo first (if the board echoes), anything else
/// counts towards a garbled answer.
void ProbePoller::count_heard_(uint8_t b) {
  if (this->waiting_ == 0)
    return;
  if (this->echo_at_ < this->sent_.size() && b == this->sent_[this->echo_at_]) {
    this->echo_at_++;
    return;
  }
  this->echo_at_ = this->sent_.size();  // not an echo: none follows
  if (this->heard_ < UINT16_MAX)
    this->heard_++;
}

void ProbePoller::finish_(uint32_t now) {
  this->waiting_ = 0;
  this->quiet_until_ = now + POLL_GAP_MS;
}

bool ProbePoller::feed(uint8_t b, uint32_t now, ProbeAnswer &out) {
  this->count_heard_(b);
  watch::ModbusSniffer::Reply r{};
  if (!this->parser_.feed(b, r) || this->waiting_ == 0 || r.addr != this->waiting_ || r.count != ANSWER_BYTES)
    return false;
  const auto temp = static_cast<int16_t>((r.data[0] << 8) | r.data[1]);
  const auto rh = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]);
  out = {r.addr, true, static_cast<float>(temp) / SCALE, static_cast<float>(rh) / SCALE};
  this->remember_(out);  // the zones' probes are always listed, with their latest reading
  if (this->waiting_for_ == Ask::VERIFY)
    this->re_state_ = Readdress::DONE;
  const bool is_new = this->waiting_for_ == Ask::NEW;
  this->set_garbled_(r.addr, false);
  this->finish_(now);
  if (is_new)
    this->new_probe_answered_();
  return true;
}

bool ProbePoller::is_used_(uint8_t address) const {
  return !this->used_known_ ||
         std::find(this->used_addresses_.begin(), this->used_addresses_.end(), address) != this->used_addresses_.end();
}

bool ProbePoller::timed_out(uint32_t now, ProbeAnswer &out) {
  if (this->waiting_ == 0 || !elapsed(now, this->asked_ms_, POLL_TIMEOUT_MS))
    return false;
  out = {this->waiting_, false, 0.0f, 0.0f};
  const Ask why = this->waiting_for_;
  const bool garbled = this->heard_ >= GARBLED_MIN_BYTES;
  if (garbled)
    this->set_garbled_(this->waiting_, true);
  if (why == Ask::NEW && !garbled)
    this->forget_(PROBE_NEW_ADDRESS);  // nothing new there (any more)
  else if (why == Ask::VERIFY)
    this->verify_missed_(now);
  else if (why == Ask::POLL)
    this->poll_missed_();
  this->finish_(now);
  return why == Ask::POLL;  // a scan's or a check's silence is no zone's business
}

/// The changed address didn't answer: tried again soon, then (power-cycle it) every few seconds.
void ProbePoller::verify_missed_(uint32_t now) {
  if (this->re_tries_ >= READDRESS_TRIES)
    this->re_state_ = Readdress::NOT_YET;
  this->re_next_ = now + (this->re_state_ == Readdress::NOT_YET ? READDRESS_WAIT_MS : READDRESS_RETRY_MS);
}

/// A zone's probe didn't answer: one no heater uses is only asked again after a while.
void ProbePoller::poll_missed_() {
  if (this->is_used_(this->waiting_))
    return;
  for (Due &d : this->due_)
    if (d.address == this->waiting_)
      d.next = this->asked_ms_ + POLL_UNUSED_RETRY_MS;
}

}  // namespace esphome::viv_core
