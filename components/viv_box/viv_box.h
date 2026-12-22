#pragma once
// Controller box fans and over-temperature SCRAM: switches every fan output from the box sensor's
// temperature, and trips the controller's SCRAM if the box gets too hot. The decisions are in
// components/viv_core/box_cooling.cpp. The watcher's box sensor stands in for one that isn't there,
// and this one for the watcher's (box_reading.h).

#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/output/binary_output.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/component.h"
#include "esphome/components/viv_control/viv_control.h"
#include "esphome/components/viv_core/box_cooling.h"
#include "esphome/components/viv_core/box_reading.h"
#include "esphome/components/viv_schedule/viv_schedule.h"

namespace esphome {
namespace viv_box {

using viv_core::box::BoxCooling;
using viv_core::box::BoxReadings;
using viv_core::box::CoolingDecision;

class VivBox : public Component {
 public:
  void set_temperature(sensor::Sensor *s) { this->temperature_ = s; }
  void add_fan(output::BinaryOutput *fan) { this->fans_.push_back(fan); }
  void set_controller(viv_control::VivControl *controller) { this->controller_ = controller; }
  /// The link to the watcher, to share box readings over.
  void set_schedule(viv_schedule::VivSchedule *schedule) { this->schedule_ = schedule; }
  void set_controls(number::Number *on_at, switch_::Switch *always_on, number::Number *scram_at) {
    this->on_at_ = on_at;
    this->always_on_ = always_on;
    this->scram_at_ = scram_at;
  }
  void set_status(binary_sensor::BinarySensor *running, text_sensor::TextSensor *state) {
    this->running_ = running;
    this->state_ = state;
  }
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void decide_(uint32_t now);
  void drive_(bool on);

  BoxCooling logic_;
  sensor::Sensor *temperature_{nullptr};
  std::vector<output::BinaryOutput *> fans_;
  viv_control::VivControl *controller_{nullptr};
  viv_schedule::VivSchedule *schedule_{nullptr};
  number::Number *on_at_{nullptr};
  switch_::Switch *always_on_{nullptr};
  number::Number *scram_at_{nullptr};
  binary_sensor::BinarySensor *running_{nullptr};
  text_sensor::TextSensor *state_{nullptr};
  BoxReadings readings_;
  uint32_t decided_ms_{0};
  int8_t driven_{-1};  // -1: not driven yet
};

}  // namespace viv_box
}  // namespace esphome
