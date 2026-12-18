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

ProbePoller::Frame ProbePoller::next_request(uint32_t now) {
  if (this->waiting_ != 0 || !reached(now, this->quiet_until_))
    return {};
  const int i = this->most_overdue_(now);
  if (i < 0)
    return {};
  Due &d = this->due_[static_cast<size_t>(i)];
  d.asked = true;
  d.next = now + POLL_PERIOD_MS;
  this->waiting_ = d.address;
  this->asked_ms_ = now;
  return request_for(d.address);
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
  if (!this->is_used_(this->waiting_)) {
    for (Due &d : this->due_)
      if (d.address == this->waiting_)
        d.next = this->asked_ms_ + POLL_UNUSED_RETRY_MS;
  }
  this->finish_(now);
  return true;
}

}  // namespace esphome::viv_core
