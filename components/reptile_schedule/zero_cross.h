#pragma once
// Counts the dimmer's zero-cross pulses in the ESP32's hardware pulse counter (PCNT) to tell
// whether mains is reaching the dimmer, i.e. whether the SCRAM relay is passing power.
//
// It only routes the pin to the counter (ESP-IDF's pulse_cnt driver: input enable, GPIO matrix,
// weak pull-up). It never reconfigures the pin's interrupt, so the ac_dimmer component's own
// zero-cross interrupt on the same pin keeps working whatever the setup order.

#include <cmath>
#include <cstdint>

#ifdef REPTILE_ZC
#include "driver/pulse_cnt.h"
#endif

namespace esphome {
namespace reptile_schedule {

class ZeroCrossMonitor {
 public:
  void set_pin(int pin) { this->pin_ = pin; }
  bool configured() const { return this->pin_ >= 0; }
  void setup();
  /// Call often; measures over ~1 s windows.
  void poll(uint32_t now_ms);
  /// Rising edges per second over the last window, NAN until the first one (or if unavailable).
  float hz() const { return this->hz_; }

 protected:
  int pin_{-1};
  float hz_{NAN};
  uint32_t last_ms_{0};
#ifdef REPTILE_ZC
  pcnt_unit_handle_t unit_{nullptr};
  pcnt_channel_handle_t chan_{nullptr};
#endif
};

}  // namespace reptile_schedule
}  // namespace esphome
