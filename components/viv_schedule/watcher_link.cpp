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

using viv_core::watch::SyncAction;
using viv_core::watch::SyncState;
using viv_core::watch::WatchConfig;
using viv_core::watch::WireProbe;
using viv_core::watch::WireState;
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
  if (fitted && !this->fitted_) {
    this->sync_.begin(now);  // the 10 min allowance starts again
    this->health_.begin(now);
  }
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
    case SyncState::UNREACHABLE:
      return "unreachable";
    default:
      return "waiting";
  }
}

std::string WatcherLink::wire_state(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  switch (this->health_.wire(now)) {
    case WireState::OK:
      return "ok";
    case WireState::STARTING:
      return "starting";
    case WireState::DEAF:
      return "deaf";
    case WireState::GARBLED:
      return "garbled";
    default:
      return "silent";
  }
}

bool WatcherLink::wifi(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->health_.wifi(now);
}

bool WatcherLink::wire_warning() {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->fitted_ && this->health_.warn();
}

bool WatcherLink::lost(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->fitted_ && this->health_.lost(now);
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
      this->on_status_(s, false, now);
  }
  if (any) {
    std::lock_guard<std::mutex> lock(this->mutex_);
    this->health_.wire_bytes(now);
  }
#endif
}

void WatcherLink::on_status_(const WireStatus &s, bool by_wifi, uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  this->status_ = from_wire(s);
  if (s.unasked) {
    this->health_.wire_unasked(now);
    return;
  }
  if (by_wifi)
    this->health_.wifi_answered(now);
  else
    this->health_.wire_answered(now);
  this->waiting_ = false;
  this->sync_.answered(s.fingerprint, now);
}

#ifdef VIV_WATCHER_RADIO
void WatcherLink::set_radio(viv_radio::VivRadio *radio) {
  this->radio_ = radio;
  radio->set_listener([this](const viv_core::watch::RadioMessage &m) { this->on_radio_(m); });
}

/// The watcher's answer over Wi-Fi. One that doesn't echo our last request is late or replayed.
void WatcherLink::on_radio_(const viv_core::watch::RadioMessage &m) {
  viv_core::watch::WireReader reader;
  bool whole = false;
  for (const uint8_t b : m.frame)
    whole = reader.feed(b);
  WireStatus s;
  if (!m.fresh || !whole || reader.type() != WireType::STATUS || !read_status(reader.payload(), s))
    return;
  if (this->radio_sent_ == WireType::RESET && !m.taken) {
    std::lock_guard<std::mutex> lock(this->mutex_);
    this->reset_wanted_ = true;  // it had restarted, say: this answer lets the next try through
  }
  this->on_status_(s, true, millis());
}
#endif

/// Over the wire always, and over Wi-Fi too while the wire is down.
void WatcherLink::send_(WireType type, const std::vector<uint8_t> &payload) {
#ifdef VIV_WATCHER_LINK
  const std::vector<uint8_t> frame = viv_core::watch::wire_frame(type, payload);
  if (this->uart_ != nullptr)
    this->uart_->write_array(frame.data(), frame.size());
#ifdef VIV_WATCHER_RADIO
  if (this->radio_ != nullptr && this->health_.wire_down(millis())) {
    this->radio_sent_ = type;
    this->radio_->send(frame);
  }
#endif
#endif
}

/// Every 100 ms: a missing answer, then the proof test and Reset, then what WatchSync says is due.
void WatcherLink::step_(uint32_t now) {
  bool fitted;
  {
    std::lock_guard<std::mutex> lock(this->mutex_);
    fitted = this->fitted_;
    if (fitted)
      this->health_.update(now);
    if (this->waiting_ && now - this->asked_ms_ > ANSWER_WITHIN_MS) {
      this->waiting_ = false;
      this->sync_.failed(now);
      this->status_.known = this->status_.known && this->health_.wire(now) == WireState::DEAF;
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
    this->waiting_ = true;  // nothing else until it has answered (or not)
    this->asked_ms_ = now;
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
