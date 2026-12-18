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
  return f.empty() ? this->scan_due_(now) : f;
}

ProbePoller::Frame ProbePoller::ask_(uint8_t address, Ask why, uint32_t now) {
  this->waiting_ = address;
  this->waiting_for_ = why;
  this->asked_ms_ = now;
  return request_for(address);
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
  if (this->re_state_ != Readdress::CHECKING || !reached(now, this->re_next_))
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
}

bool ProbePoller::readdress(uint8_t from, uint8_t to) {
  const auto valid = [](uint8_t a) { return a >= 1 && a <= PROBE_ADDRESS_MAX; };
  const bool busy = this->re_state_ == Readdress::PENDING || this->re_state_ == Readdress::CHECKING;
  if (!valid(from) || !valid(to) || from == to || busy)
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

void ProbePoller::finish_(uint32_t now) {
  this->waiting_ = 0;
  this->quiet_until_ = now + POLL_GAP_MS;
}

bool ProbePoller::feed(uint8_t b, uint32_t now, ProbeAnswer &out) {
  watch::ModbusSniffer::Reply r{};
  if (!this->parser_.feed(b, r) || this->waiting_ == 0 || r.addr != this->waiting_ || r.count != ANSWER_BYTES)
    return false;
  const auto temp = static_cast<int16_t>((r.data[0] << 8) | r.data[1]);
  const auto rh = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]);
  out = {r.addr, true, static_cast<float>(temp) / SCALE, static_cast<float>(rh) / SCALE};
  if (this->scanning_ || this->waiting_for_ != Ask::POLL)
    this->remember_(out);
  if (this->waiting_for_ == Ask::VERIFY)
    this->re_state_ = Readdress::DONE;
  this->finish_(now);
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
  if (why == Ask::VERIFY) {
    this->re_next_ = now + READDRESS_RETRY_MS;
    if (this->re_tries_ >= READDRESS_TRIES)
      this->re_state_ = Readdress::NOT_YET;
  } else if (why == Ask::POLL && !this->is_used_(this->waiting_)) {
    for (Due &d : this->due_)
      if (d.address == this->waiting_)
        d.next = this->asked_ms_ + POLL_UNUSED_RETRY_MS;
  }
  this->finish_(now);
  return why == Ask::POLL;  // a scan's or a check's silence is no zone's business
}

}  // namespace esphome::viv_core
