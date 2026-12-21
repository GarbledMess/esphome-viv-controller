#include "watcher_link.h"
#include "esphome/core/defines.h"

#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.watcher";
static constexpr uint32_t STEP_MS = 100;
/// The watcher answers within a few ms; at 9600 baud a full status is under 0.7 s.
static constexpr uint32_t ANSWER_WITHIN_MS = 1500;
/// While the proof test wants it open, PROOF_OPEN is repeated this often (the watcher closes
/// again by itself if it stops hearing it: viv_watcher.cpp PROOF_HOLD_MS).
static constexpr uint32_t PROOF_REPEAT_MS = 1000;
static constexpr int READ_BUDGET = 256;  // bytes per loop: never hog it
/// Bytes this recent from the watcher, with no valid answer, mean the wire works but what comes
/// back isn't an answer (another firmware, the wrong pin, interference).
static constexpr uint32_t HEARD_RECENTLY_MS = 10 * 1000;

using viv_core::watch::SyncAction;
using viv_core::watch::SyncState;
using viv_core::watch::WatchConfig;
using viv_core::watch::WireProbe;
using viv_core::watch::WireStatus;
using viv_core::watch::WireType;

namespace {

WatcherStatus from_wire(const WireStatus &s) {
  WatcherStatus out;
  out.known = true;
  out.state = s.state;
  out.allows = s.allows;
  out.tripped = s.tripped;
  out.box = s.has_box;
  out.box_temp = s.box_temp;
  out.box_cut_off = s.box_cut_off;
  for (const WireProbe &p : s.probes)
    out.probes.push_back({p.address, p.zone, p.cut_off, p.temp, p.age_s, p.held});
  return out;
}

}  // namespace

void WatcherLink::update(bool fitted, const WatchConfig &c, uint32_t now) {
  const uint32_t fp = viv_core::watch::fingerprint(c);
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (fitted && !this->fitted_)
    this->sync_.begin(now);  // the 10 min allowance starts again
  this->fitted_ = fitted;
  if (this->config_.empty() || fp != this->sync_.wanted()) {
    this->config_ = viv_core::watch::config_payload(c);
    this->sync_.want(fp, now);
  }
}

bool WatcherLink::request_reset() {
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (!this->fitted_)
    return false;
  this->reset_wanted_ = true;
  return true;
}

void WatcherLink::set_proof_open(bool open) {
  if (open != this->proof_open_)
    this->proof_changed_ = true;
  this->proof_open_ = open;
}

bool WatcherLink::behind(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->fitted_ && this->sync_.behind(now);
}

std::string WatcherLink::sync_state(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (!this->fitted_)
    return "off";
  switch (this->sync_.state(now)) {
    case SyncState::IN_STEP:
      return "in_step";
    case SyncState::DEAF:
      return "deaf";
    case SyncState::UNREACHABLE:
      return this->heard_ && now - this->heard_ms_ < HEARD_RECENTLY_MS ? "garbled" : "unreachable";
    default:
      return "waiting";
  }
}

WatcherStatus WatcherLink::status() {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->status_;
}

// ---------------------------------------------------------------------------
// The wire
// ---------------------------------------------------------------------------
void WatcherLink::loop(uint32_t now) {
  this->read_(now);
  if (now - this->step_ms_ >= STEP_MS) {
    this->step_ms_ = now;
    this->step_(now);
  }
}

void WatcherLink::read_(uint32_t now) {
#ifdef VIV_WATCHER_LINK
  if (this->uart_ == nullptr)
    return;
  uint8_t b;
  int budget = READ_BUDGET;
  bool any = false;
  while (budget-- > 0 && this->uart_->available() && this->uart_->read_byte(&b)) {
    any = true;
    WireStatus s;
    if (this->reader_.feed(b) && this->reader_.type() == WireType::STATUS && read_status(this->reader_.payload(), s))
      this->on_status_(s, now);
  }
  if (any) {
    std::lock_guard<std::mutex> lock(this->mutex_);
    this->heard_ = true;
    this->heard_ms_ = now;
  }
#endif
}

void WatcherLink::on_status_(const WireStatus &s, uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  this->status_ = from_wire(s);
  if (s.unasked) {
    this->sync_.spoke_unasked(now);
    return;
  }
  this->waiting_ = false;
  this->sync_.answered(s.fingerprint, now);
}

void WatcherLink::send_(WireType type, const std::vector<uint8_t> &payload) {
#ifdef VIV_WATCHER_LINK
  if (this->uart_ == nullptr)
    return;
  const std::vector<uint8_t> frame = viv_core::watch::wire_frame(type, payload);
  this->uart_->write_array(frame.data(), frame.size());
#endif
}

/// Every 100 ms: a missing answer, then the proof test and Reset, then what WatchSync says is due.
void WatcherLink::step_(uint32_t now) {
  bool fitted;
  {
    std::lock_guard<std::mutex> lock(this->mutex_);
    fitted = this->fitted_;
    if (this->waiting_ && now - this->asked_ms_ > ANSWER_WITHIN_MS) {
      this->waiting_ = false;
      this->sync_.failed(now);
      this->status_.known = this->status_.known && this->sync_.state(now) == SyncState::DEAF;
    }
  }
  if (!fitted)
    return;
  if (this->proof_changed_ || (this->proof_open_ && now - this->proof_sent_ms_ >= PROOF_REPEAT_MS)) {
    this->proof_changed_ = false;
    this->proof_sent_ms_ = now;
    this->send_(this->proof_open_ ? WireType::PROOF_OPEN : WireType::PROOF_CLOSE);
    ESP_LOGV(TAG, "Proof test: asked the watcher to %s", this->proof_open_ ? "open" : "close");
  }
  this->send_due_(now);
}

void WatcherLink::send_due_(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (this->reset_wanted_) {
    this->reset_wanted_ = false;
    this->send_(WireType::RESET);
    ESP_LOGI(TAG, "Reset watcher sent to the watcher");
  }
  if (this->waiting_)
    return;
  const SyncAction action = this->sync_.next(now);
  if (action == SyncAction::NONE)
    return;
  this->sync_.started(action, now);
  if (action == SyncAction::SEND)
    this->send_(WireType::CONFIG, this->config_);
  else
    this->send_(WireType::POLL);
  this->waiting_ = true;
  this->asked_ms_ = now;
}

void WatcherTestSwitch::write_state(bool state) {
  if (this->link_ != nullptr)
    this->link_->set_proof_open(state);
  this->publish_state(state);
}

}  // namespace viv_schedule
}  // namespace esphome
