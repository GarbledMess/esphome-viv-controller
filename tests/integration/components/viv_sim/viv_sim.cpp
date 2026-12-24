#include "viv_sim.h"

#include "esphome/components/viv_core/power_curve.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_sim {

static const char *const TAG = "viv_sim";
static constexpr float ROOM = 20.0f;
static constexpr float LAMP_RISE = 25.0f;
static constexpr float TAU_S = 60.0f;
static constexpr uint32_t PROBE_EVERY_MS = 5000;

void SimOutput::write_state(float state) {
  this->level_ = state;
  if (this->channel_ < 0 && state > 0.0f)
    ESP_LOGI(TAG, "buzz %.2f", state);
}

void VivSim::setup() {
  this->temp_.fill(22.0f);
  if (this->controller_ != nullptr)
    this->controller_->set_mains_source([this]() { return this->mains_() ? 100.0f : 0.0f; });
  this->register_service(&VivSim::fake, "fake", {"what", "heater", "flag"});
}

bool VivSim::mains_() const {
  const bool watcher_closed = !this->watcher_trip_ && !(this->watcher_test_ != nullptr && this->watcher_test_->state);
  return this->scram_ != nullptr && this->scram_->state && watcher_closed;
}

void VivSim::fake(std::string what, int32_t heater, bool flag) {
  const int h = heater - 1;
  if (what == "blown" && h >= 0 && h < 8)
    this->blown_[h] = flag;
  else if (what == "short" && h >= 0 && h < 8)
    this->shorted_[h] = flag;
  else if (what == "silent" && flag)
    this->silent_.insert(static_cast<uint8_t>(heater));
  else if (what == "silent")
    this->silent_.erase(static_cast<uint8_t>(heater));
  else if (what == "wtrip")
    this->watcher_trip_ = flag;
  else if (what == "box")
    this->box_temp_ = flag ? static_cast<float>(heater) : NAN;
  else if (what == "json")
    this->log_json_(heater);
  else if (what == "name" && this->schedule_ != nullptr)  // as the page's Dimmers tab names one
    ESP_LOGI(TAG, "name: [%s]", this->schedule_->queue_name("dimmer", heater, flag ? "Basking lamp" : "").c_str());
  else if (what == "calibrate" && this->schedule_ != nullptr)  // as the page's Probes tab does
    ESP_LOGI(TAG, "calibrate: [%s]", this->schedule_->queue_probe_offset(heater, {flag ? 3.0f : 0.0f, 0.0f}).c_str());
  else if (what == "warning" && this->schedule_ != nullptr)  // the page's "I understand"
    this->schedule_->queue_warning_read();
  else if (what == "watcher_reset" && this->schedule_ != nullptr)  // the page's Reset watcher button
    ESP_LOGI(TAG, "watcher reset: [%s]", this->schedule_->watcher_reset().c_str());
  ESP_LOGW(TAG, ">>> fake %s %d = %d", what.c_str(), (int) heater, (int) flag);
}

/// What the firmware answers for /api/state (0), /api/lists (1) or /api/history (2), in pieces short enough
/// for one log line.
void VivSim::log_json_(int which) {
  if (this->schedule_ == nullptr)
    return;
  static constexpr size_t PIECE = 200;
  const std::string json = which == 1   ? this->schedule_->lists_json()
                           : which == 2 ? this->schedule_->history_json(1)
                                        : this->schedule_->state_json();
  const size_t n = (json.size() + PIECE - 1) / PIECE;
  for (size_t i = 0; i < n; i++)
    ESP_LOGI(TAG, "json %u/%u %s|", static_cast<unsigned>(i + 1), static_cast<unsigned>(n),
             json.substr(i * PIECE, PIECE).c_str());
}

void VivSim::step_() {
  // Heater h heats probe h + 1's zone.
  for (size_t z = 0; z < this->probes_.size() && z < this->temp_.size(); z++) {
    float p = 0.0f;
    if (z < this->dimmers_.size())
      p = viv_core::power_at_setting(this->dimmers_[z]->level());
    if (this->blown_[z])
      p = 0.0f;
    if (this->shorted_[z])
      p = 1.0f;
    if (!this->mains_())
      p = 0.0f;
    this->temp_[z] += (ROOM + LAMP_RISE * p - this->temp_[z]) / TAU_S;
  }
}

void VivSim::report_(uint8_t address, float temp, uint32_t now) {
  const viv_core::ProbeAnswer a{address, this->silent_.count(address) == 0, roundf(temp * 10.0f) / 10.0f, 60.0f};
  if (this->controller_ != nullptr)
    this->controller_->probe_answer(a, now);
}

void VivSim::loop() {
  const uint32_t now = millis();
  if (now - this->last_step_ >= 1000) {
    this->last_step_ = now;
    this->step_();
    if (this->watcher_ok_ != nullptr)
      this->watcher_ok_->publish_state(!this->watcher_trip_ &&
                                       !(this->watcher_test_ != nullptr && this->watcher_test_->state));
  }
  if (now - this->last_report_ >= PROBE_EVERY_MS) {
    this->last_report_ = now;
    for (size_t z = 0; z < this->probes_.size() && z < this->temp_.size(); z++) {
      this->report_(this->probes_[z], this->temp_[z], now);
    }
    for (const Near &n : this->near_)
      this->report_(n.address, this->temp_[n.probe] + n.offset, now);
    if (this->box_sensor_ != nullptr)
      this->box_sensor_->publish_state(this->box_temp_);
  }
}

}  // namespace viv_sim
}  // namespace esphome
