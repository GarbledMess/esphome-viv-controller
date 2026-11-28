#include "viv_watcher.h"

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_watcher {

static const char *const TAG = "viv_watcher";
static constexpr uint32_t PREF_HASH = 0x57415431;  // "WAT1": the latched cut
static constexpr uint32_t DECIDE_EVERY_MS = 1000;
static constexpr uint32_t PUBLISH_EVERY_MS = 10000;
static constexpr int READ_BUDGET = 256;     // bytes per loop: never hog it
static constexpr float PROBE_MIN = -40.0f;  // outside the probe's range: not a real reading
static constexpr float PROBE_MAX = 90.0f;

void ResetButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->reset();
}

void VivWatcher::setup() {
  this->pref_ = global_preferences->make_preference<bool>(PREF_HASH);
  bool tripped = false;
  if (this->pref_.load(&tripped))
    this->logic_.set_tripped(tripped);
}

void VivWatcher::save_tripped_(bool tripped) {
  this->pref_.save(&tripped);
  global_preferences->sync();  // now, not at the next flash_write_interval: a cut must survive a power cut
}

void VivWatcher::reset() {
  this->logic_.reset();
  this->save_tripped_(false);
  ESP_LOGW(TAG, "Trip reset by user");
  this->decide_(millis());
}

void VivWatcher::loop() {
  const uint32_t now = millis();
  this->read_bus_(now);
  if (now - this->decided_ms_ >= DECIDE_EVERY_MS) {
    this->decided_ms_ = now;
    this->decide_(now);
  }
}

void VivWatcher::read_bus_(uint32_t now) {
  uint8_t b;
  ModbusSniffer::Reply r;
  int budget = READ_BUDGET;
  while (budget-- > 0 && this->available() && this->read_byte(&b)) {
    // XY-MD0x: input registers 1 and 2 = temperature x10 (signed), humidity x10
    if (!this->sniff_.feed(b, r) || r.count != 4)
      continue;
    for (auto &z : this->zones_) {
      if (z.address != r.addr)
        continue;
      const float t = static_cast<int16_t>((r.data[0] << 8) | r.data[1]) / 10.0f;
      const float h = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]) / 10.0f;
      if (t < PROBE_MIN || t > PROBE_MAX)
        break;
      z.temp = t;
      z.rh = h;
      z.last_ms = now == 0 ? 1 : now;
      if (now - z.published_ms > PUBLISH_EVERY_MS || z.published_ms == 0) {
        z.published_ms = now;
        if (z.temperature != nullptr)
          z.temperature->publish_state(t);
        if (z.humidity != nullptr)
          z.humidity->publish_state(h);
      }
      break;
    }
  }
  if (this->sniff_.frames() != this->frames_seen_) {
    this->frames_seen_ = this->sniff_.frames();
    this->bus_last_ms_ = now == 0 ? 1 : now;
  }
}

uint32_t VivWatcher::age_ms_(const WatchZone &z, uint32_t now) const {
  return z.last_ms == 0 ? NEVER : now - z.last_ms;
}

void VivWatcher::decide_(uint32_t now) {
  std::vector<WatchedZone> in;
  for (const auto &z : this->zones_) {
    in.push_back({z.watched == nullptr || z.watched->state, this->age_ms_(z, now), z.temp,
                  z.cut_off != nullptr ? z.cut_off->state : NAN});
  }
  const uint32_t bus_age = this->bus_last_ms_ == 0 ? NEVER : now - this->bus_last_ms_;
  const bool test = this->test_line_ != nullptr && this->test_line_->state;
  const bool was_tripped = this->logic_.tripped();
  std::string cut;
  const WatchDecision d = this->logic_.update(in, bus_age, test, &cut);
  if (!cut.empty())
    ESP_LOGE(TAG, "CUT: %s", cut.c_str());
  if (this->logic_.tripped() != was_tripped)
    this->save_tripped_(this->logic_.tripped());

  if (this->relay_ != nullptr && d.allow != this->relay_->state) {
    if (d.allow) {
      this->relay_->turn_on();
    } else {
      this->relay_->turn_off();
    }
  }
  // "Allows heating" follows the relay, once it has closed.
  const bool ok = d.allow && this->relay_ != nullptr && this->relay_->state;
  if (this->ok_line_ != nullptr && ok != this->ok_line_->state) {
    if (ok) {
      this->ok_line_->turn_on();
    } else {
      this->ok_line_->turn_off();
    }
  }
  if (this->allowing_ != nullptr)
    this->allowing_->publish_state(ok);
  if (this->tripped_ != nullptr)
    this->tripped_->publish_state(this->logic_.tripped());
  if (this->state_ != nullptr && this->state_->state != d.status)
    this->state_->publish_state(d.status);
}

void VivWatcher::dump_config() {
  ESP_LOGCONFIG(TAG, "RS485 watcher (receive only): %d probes", (int) this->zones_.size());
  for (auto &z : this->zones_)
    ESP_LOGCONFIG(TAG, "  probe address %u", z.address);
}

}  // namespace viv_watcher
}  // namespace esphome
