#include "zero_cross.h"
#include "esphome/core/defines.h"

#include "esphome/core/log.h"

namespace esphome {
namespace viv_control {

static const char *const TAG = "viv_control.zero_cross";

void ZeroCrossMonitor::setup() {
#ifdef VIV_ZERO_CROSS
  if (this->pin_ < 0)
    return;
  pcnt_unit_config_t ucfg{};
  ucfg.low_limit = -1;
  ucfg.high_limit = 30000;  // ~100 pulses/s at 50 Hz: never reached in a 1 s window
  if (pcnt_new_unit(&ucfg, &this->unit_) != ESP_OK) {
    ESP_LOGE(TAG, "No free pulse counter unit: zero-cross monitor disabled");
    this->unit_ = nullptr;
    return;
  }
  pcnt_glitch_filter_config_t filt{};
  filt.max_glitch_ns = 1000;
  pcnt_unit_set_glitch_filter(this->unit_, &filt);
  pcnt_chan_config_t ccfg{};
  ccfg.edge_gpio_num = this->pin_;
  ccfg.level_gpio_num = -1;
  if (pcnt_new_channel(this->unit_, &ccfg, &this->chan_) != ESP_OK) {
    ESP_LOGE(TAG, "Could not attach pulse counter to GPIO%d", this->pin_);
    pcnt_del_unit(this->unit_);
    this->unit_ = nullptr;
    return;
  }
  pcnt_channel_set_edge_action(this->chan_, PCNT_CHANNEL_EDGE_ACTION_INCREASE, PCNT_CHANNEL_EDGE_ACTION_HOLD);
  pcnt_unit_enable(this->unit_);
  pcnt_unit_clear_count(this->unit_);
  pcnt_unit_start(this->unit_);
  ESP_LOGI(TAG, "Zero-cross monitor on GPIO%d", this->pin_);
#endif
}

void ZeroCrossMonitor::poll(uint32_t now_ms) {
#ifdef VIV_ZERO_CROSS
  if (this->unit_ == nullptr)
    return;
  if (this->last_ms_ == 0) {
    this->last_ms_ = now_ms;
    pcnt_unit_clear_count(this->unit_);
    return;
  }
  const uint32_t dt = now_ms - this->last_ms_;
  if (dt < 1000)
    return;
  int count = 0;
  pcnt_unit_get_count(this->unit_, &count);
  pcnt_unit_clear_count(this->unit_);
  this->last_ms_ = now_ms;
  this->hz_ = count * 1000.0f / dt;
#endif
}

}  // namespace viv_control
}  // namespace esphome
