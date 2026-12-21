#pragma once
// Independent watcher: listens to the RS485 probe bus (receive only, never transmits), reads each
// probe's answers to the main controller, and drives its own relay from watch_logic.cpp.
//
// What it watches comes from the main controller over a wire of its own (viv_core/watch_wire.h:
// controller pin 42 -> C3 pin 7, C3 pin 10 -> controller pin 18) and is kept in flash, so it
// applies after a restart even with the wire unplugged. Each message from the controller gets a
// STATUS back: which settings it holds, its state and readings. While it hears nothing from the
// controller it sends STATUS by itself, so the controller can tell which of the two wires is dead.

#include "esphome/core/defines.h"

#include <string>
#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#ifdef VIV_WATCHER_RADIO
#include "esphome/components/viv_radio/viv_radio.h"
#endif
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/viv_core/modbus_sniff.h"
#include "esphome/components/viv_core/watch_config.h"
#include "esphome/components/viv_core/watch_logic.h"
#include "esphome/components/viv_core/watch_wire.h"

namespace esphome {
namespace viv_watcher {

// The watcher's decisions, its settings and the bus parser (components/viv_core).
using viv_core::watch::ModbusSniffer;
using viv_core::watch::NEVER;
using viv_core::watch::WatchConfig;
using viv_core::watch::WatchDecision;
using viv_core::watch::WatchedZone;
using viv_core::watch::WatchLogic;
using viv_core::watch::WatchSet;
using viv_core::watch::WatchTiming;

class VivWatcher;

class ResetButton : public button::Button {
 public:
  void set_parent(VivWatcher *parent) { this->parent_ = parent; }

 protected:
  void press_action() override;
  VivWatcher *parent_{nullptr};
};

/// The wire from the controller (and back): just a UART device; VivWatcher reads and answers it.
class ControllerLink : public uart::UARTDevice {};

class VivWatcher : public Component, public uart::UARTDevice {
 public:
  void set_outputs(switch_::Switch *relay, switch_::Switch *ok_line) {
    this->relay_ = relay;
    this->ok_line_ = ok_line;
  }
  void set_link(ControllerLink *link) { this->link_ = link; }
#ifdef VIV_WATCHER_RADIO
  void set_radio(viv_radio::VivRadio *radio);
#endif
  void set_status(binary_sensor::BinarySensor *allowing, binary_sensor::BinarySensor *tripped,
                  text_sensor::TextSensor *state) {
    this->allowing_ = allowing;
    this->tripped_ = tripped;
    this->state_ = state;
  }
  /// On while the controller's messages arrive on pin 7 (optional).
  void set_hears(binary_sensor::BinarySensor *hears) { this->hears_ = hears; }
  /// The controller box's own sensor, watched like a zone (optional).
  void set_box(sensor::Sensor *temperature) { this->box_sensor_ = temperature; }
  /// The probe addresses the firmware before this one watched as "Zone 1", "Zone 2"…: their
  /// stored cut-offs are the settings until the controller sends some.
  void set_old_addresses(const std::vector<uint8_t> &a) { this->old_addresses_ = a; }
  void set_timing(const WatchTiming &t) {
    this->logic_ = WatchLogic(t);
    this->set_.set_timing(t);
  }
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  void reset();

 protected:
  void load_settings_();
  bool import_old_settings_(WatchConfig &c) const;
  void apply_settings_(const WatchConfig &c);
  void save_tripped_(bool tripped);
  void read_bus_(uint32_t now);
  void read_link_(uint32_t now);
  void report_link_(uint32_t now);
  void act_(viv_core::watch::WireType type, const std::vector<uint8_t> &payload, uint32_t now);
  void speak_up_(uint32_t now);
  void send_status_(uint32_t now, bool unasked);
  viv_core::watch::WireStatus status_(uint32_t now) const;
#ifdef VIV_WATCHER_RADIO
  void on_radio_(const viv_core::watch::RadioMessage &m);
  viv_radio::VivRadio *radio_{nullptr};
#endif
  bool proof_open_(uint32_t now) const;
  void decide_(uint32_t now);
  void publish_(const WatchDecision &d);
  std::vector<WatchedZone> watched_(uint32_t now) const;

  ModbusSniffer sniff_;
  WatchLogic logic_;
  WatchSet set_;
  ESPPreferenceObject pref_;
  ESPPreferenceObject settings_pref_;
  std::vector<uint8_t> old_addresses_;
  switch_::Switch *relay_{nullptr};
  switch_::Switch *ok_line_{nullptr};
  ControllerLink *link_{nullptr};
  viv_core::watch::WireReader reader_;
  uint32_t proof_until_{0};  // open for the proof test until then (0 = not open)
  uint32_t link_bytes_{0};   // from the controller since the last report
  uint32_t link_messages_{0};
  uint32_t link_report_ms_{0};
  bool link_heard_{false};  // a valid message from the controller within LINK_SILENT_MS
  uint32_t link_heard_ms_{0};
  uint32_t status_sent_ms_{0};
  WatchDecision last_{};
  binary_sensor::BinarySensor *allowing_{nullptr};
  binary_sensor::BinarySensor *tripped_{nullptr};
  binary_sensor::BinarySensor *hears_{nullptr};
  text_sensor::TextSensor *state_{nullptr};
  sensor::Sensor *box_sensor_{nullptr};
  float box_temp_{NAN};
  uint32_t box_last_ms_{0};  // 0 = never read
  uint32_t bus_last_ms_{0};
  uint32_t frames_seen_{0};
  uint32_t decided_ms_{0};
};

}  // namespace viv_watcher
}  // namespace esphome
