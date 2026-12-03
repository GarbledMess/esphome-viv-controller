#pragma once
// Test-only: a simulated vivarium for the host build (tests/integration). Lamps heat zones,
// probes report, the relays and the watcher behave like the real ones, and Home Assistant
// (the test) can break things through the "fake" action. fake("box", <°C>, true) sets the
// controller box temperature.

#include <array>
#include <string>
#include <vector>

#include "esphome/components/api/custom_api_device.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/viv_control/viv_control.h"
#include "esphome/core/component.h"

namespace esphome {
namespace viv_sim {

class VivSim;

/// A dimmer channel (or the buzzer): remembers its level.
class SimOutput : public output::FloatOutput {
 public:
  void set_channel(int channel) { this->channel_ = channel; }
  float level() const { return this->level_; }

 protected:
  void write_state(float state) override;
  int channel_{0};  // heater index, or -1 for the buzzer
  float level_{0.0f};
};

class VivSim : public Component, public api::CustomAPIDevice {
 public:
  void set_controller(viv_control::VivControl *c) { this->controller_ = c; }
  void add_zone(sensor::Sensor *temp, sensor::Sensor *humidity) {
    this->temp_sensors_.push_back(temp);
    this->humidity_sensors_.push_back(humidity);
  }
  void add_dimmer(SimOutput *o) { this->dimmers_.push_back(o); }
  void set_relays(switch_::Switch *scram, switch_::Switch *watcher_test, binary_sensor::BinarySensor *watcher_ok) {
    this->scram_ = scram;
    this->watcher_test_ = watcher_test;
    this->watcher_ok_ = watcher_ok;
  }
  void set_box(sensor::Sensor *temp) { this->box_sensor_ = temp; }
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void fake(std::string what, int32_t heater, bool flag);
  bool mains_() const;
  void step_();

  viv_control::VivControl *controller_{nullptr};
  std::vector<sensor::Sensor *> temp_sensors_;
  std::vector<sensor::Sensor *> humidity_sensors_;
  std::vector<SimOutput *> dimmers_;
  switch_::Switch *scram_{nullptr};
  switch_::Switch *watcher_test_{nullptr};
  binary_sensor::BinarySensor *watcher_ok_{nullptr};
  std::array<float, 8> temp_{};
  std::array<bool, 8> blown_{};
  std::array<bool, 8> shorted_{};
  bool watcher_trip_{false};
  sensor::Sensor *box_sensor_{nullptr};
  float box_temp_{25.0f};
  uint32_t last_step_{0};
  uint32_t last_report_{0};
};

}  // namespace viv_sim
}  // namespace esphome
