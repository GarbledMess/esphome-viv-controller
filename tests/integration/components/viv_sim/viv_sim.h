#pragma once
// Test-only: a simulated vivarium for the host build (tests/integration). Lamps heat zones,
// probes answer as they would on the RS485 bus, the relays and the watcher behave like the real ones, and Home
// Assistant (the test) can break things through the "fake" action. fake("box", <°C>, true) sets the controller box
// temperature (false: its sensor stops reading); fake("name", h, on) names heater h "Basking lamp" (off: its own name
// again) as the page does; fake("calibrate", address, on) adds 3 °C to what that probe reads (off: nothing), as the
// page does; fake("warning") presses its "I understand"; fake("json") logs the page's /api/state in numbered pieces
// ("json <i>/<n> <text>").

#include <array>
#include <cmath>
#include <string>
#include <set>
#include <vector>

#include "esphome/components/api/custom_api_device.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/viv_control/viv_control.h"
#include "esphome/components/viv_schedule/viv_schedule.h"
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
  void add_probe(uint8_t address) { this->probes_.push_back(address); }
  void add_near(uint8_t address, size_t probe, float offset) { this->near_.push_back({address, probe, offset}); }
  void add_dimmer(SimOutput *o) { this->dimmers_.push_back(o); }
  void set_relays(switch_::Switch *scram, switch_::Switch *watcher_test, binary_sensor::BinarySensor *watcher_ok) {
    this->scram_ = scram;
    this->watcher_test_ = watcher_test;
    this->watcher_ok_ = watcher_ok;
  }
  void set_box(sensor::Sensor *temp) { this->box_sensor_ = temp; }
  void set_schedule(viv_schedule::VivSchedule *s) { this->schedule_ = s; }
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void fake(std::string what, int32_t heater, bool flag);
  bool mains_() const;
  void step_();
  void log_json_(int which);

  viv_control::VivControl *controller_{nullptr};
  std::vector<uint8_t> probes_;
  struct Near {
    uint8_t address;
    size_t probe;
    float offset;
  };
  std::vector<Near> near_;
  std::set<uint8_t> silent_;  // unplugged: fake("silent", address)
  void report_(uint8_t address, float temp, uint32_t now);
  std::vector<SimOutput *> dimmers_;
  switch_::Switch *scram_{nullptr};
  switch_::Switch *watcher_test_{nullptr};
  binary_sensor::BinarySensor *watcher_ok_{nullptr};
  std::array<float, 8> temp_{};
  std::array<bool, 8> blown_{};
  std::array<bool, 8> shorted_{};
  bool watcher_trip_{false};
  sensor::Sensor *box_sensor_{nullptr};
  viv_schedule::VivSchedule *schedule_{nullptr};
  float box_temp_{NAN};  // no box sensor until fake("box")
  uint32_t last_step_{0};
  uint32_t last_report_{0};
};

}  // namespace viv_sim
}  // namespace esphome
