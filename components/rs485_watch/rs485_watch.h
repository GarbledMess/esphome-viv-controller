#pragma once
// Independent watcher: listens to the RS485 probe bus (receive only, never transmits), reads each
// probe's answers to the main controller, and drives its own relay from watch_logic.cpp.

#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "modbus_sniff.h"
#include "watch_logic.h"

namespace esphome {
namespace rs485_watch {

struct WatchZone {
  uint8_t address{0};
  sensor::Sensor *temperature{nullptr};
  sensor::Sensor *humidity{nullptr};
  number::Number *cut_off{nullptr};
  switch_::Switch *watched{nullptr};
  float temp{NAN};
  float rh{NAN};
  uint32_t last_ms{0};  // 0 = never heard
  uint32_t published_ms{0};
};

class RS485Watch;

class ResetButton : public button::Button {
 public:
  void set_parent(RS485Watch *parent) { this->parent_ = parent; }

 protected:
  void press_action() override;
  RS485Watch *parent_{nullptr};
};

class RS485Watch : public Component, public uart::UARTDevice {
 public:
  void add_zone(const WatchZone &z) { this->zones_.push_back(z); }
  void set_outputs(switch_::Switch *relay, switch_::Switch *ok_line, binary_sensor::BinarySensor *test_line) {
    this->relay_ = relay;
    this->ok_line_ = ok_line;
    this->test_line_ = test_line;
  }
  void set_status(binary_sensor::BinarySensor *allowing, binary_sensor::BinarySensor *tripped,
                  text_sensor::TextSensor *state) {
    this->allowing_ = allowing;
    this->tripped_ = tripped;
    this->state_ = state;
  }
  void set_timing(const WatchTiming &t) { this->logic_ = WatchLogic(t); }
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void reset();

 protected:
  void read_bus_(uint32_t now);
  void decide_(uint32_t now);
  uint32_t age_ms_(const WatchZone &z, uint32_t now) const;

  ModbusSniffer sniff_;
  WatchLogic logic_;
  ESPPreferenceObject pref_;
  std::vector<WatchZone> zones_;
  switch_::Switch *relay_{nullptr};
  switch_::Switch *ok_line_{nullptr};
  binary_sensor::BinarySensor *test_line_{nullptr};
  binary_sensor::BinarySensor *allowing_{nullptr};
  binary_sensor::BinarySensor *tripped_{nullptr};
  text_sensor::TextSensor *state_{nullptr};
  uint32_t bus_last_ms_{0};
  uint32_t frames_seen_{0};
  uint32_t decided_ms_{0};
};

}  // namespace rs485_watch
}  // namespace esphome
