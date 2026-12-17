#include "viv_box.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_box {

static const char *const TAG = "viv_box";
static constexpr uint32_t DECIDE_EVERY_MS = 1000;

void VivBox::setup() {
  if (this->temperature_ != nullptr) {
    this->temperature_->add_on_state_callback([this](float t) {
      if (std::isnan(t))
        return;  // a failed read: let the last good one age
      this->temp_ = t;
      const uint32_t now = millis();
      this->last_ms_ = now == 0 ? 1 : now;
    });
  }
  this->decide_(millis());  // fans on from the start, until the sensor says otherwise
}

void VivBox::loop() {
  const uint32_t now = millis();
  if (now - this->decided_ms_ >= DECIDE_EVERY_MS) {
    this->decided_ms_ = now;
    this->decide_(now);
  }
}

void VivBox::decide_(uint32_t now) {
  const uint32_t age = this->last_ms_ == 0 ? NEVER : now - this->last_ms_;
  const float on_at = this->on_at_ != nullptr ? this->on_at_->state : NAN;
  const bool always_on = this->always_on_ != nullptr && this->always_on_->state;
  const float scram_at = this->scram_at_ != nullptr ? this->scram_at_->state : NAN;
  const CoolingDecision d = this->logic_.update(this->temp_, age, on_at, always_on, scram_at);
  this->drive_(d.fans_on);
  if (!d.trip.empty() && this->controller_ != nullptr)
    this->controller_->trip(d.trip);  // latched by the controller: repeats are ignored
  if (this->state_ != nullptr && this->state_->state != d.status)
    this->state_->publish_state(d.status);
}

void VivBox::drive_(bool on) {
  if (this->driven_ == static_cast<int8_t>(on))
    return;
  this->driven_ = static_cast<int8_t>(on);
  for (auto *fan : this->fans_) {
    if (on)
      fan->turn_on();
    else
      fan->turn_off();
  }
  ESP_LOGI(TAG, "Box fans %s", on ? "on" : "off");
  if (this->running_ != nullptr)
    this->running_->publish_state(on);
}

void VivBox::dump_config() { ESP_LOGCONFIG(TAG, "Controller box fans: %d outputs", (int) this->fans_.size()); }

}  // namespace viv_box
}  // namespace esphome
