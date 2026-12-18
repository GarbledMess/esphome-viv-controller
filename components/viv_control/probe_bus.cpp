#include "probe_bus.h"
#include "esphome/core/defines.h"

#ifdef VIV_PROBE_BUS

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "viv_control.h"

namespace esphome {
namespace viv_control {

static const char *const TAG = "viv_control.probes";

void ProbeBus::setup() {
  if (this->flow_control_pin_ != nullptr) {
    this->flow_control_pin_->setup();
    this->flow_control_pin_->digital_write(false);
  }
}

void ProbeBus::loop() {
  const uint32_t now = millis();
  viv_core::ProbeAnswer answer;
  uint8_t b = 0;
  while (this->available() > 0 && this->read_byte(&b)) {
    if (this->poller_.feed(b, now, answer))
      this->parent_->probe_answer(answer, now);
  }
  if (this->poller_.timed_out(now, answer))
    this->parent_->probe_answer(answer, now);
  const auto frame = this->poller_.next_request(now);
  if (!frame.empty())
    this->send_(frame);
}

void ProbeBus::send_(const std::vector<uint8_t> &frame) {
  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(true);
  this->write_array(frame);
  this->flush();  // all of it out before the line is released
  if (this->flow_control_pin_ != nullptr)
    this->flow_control_pin_->digital_write(false);
}

void ProbeBus::dump_config() {
  ESP_LOGCONFIG(TAG, "Probe bus: XY-MD0x probes polled every %u s",
                static_cast<unsigned>(viv_core::POLL_PERIOD_MS / 1000));
  LOG_PIN("  Flow control pin: ", this->flow_control_pin_);
}

}  // namespace viv_control
}  // namespace esphome

#endif  // VIV_PROBE_BUS
