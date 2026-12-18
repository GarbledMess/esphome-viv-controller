#pragma once
// Independent watcher: listens to the RS485 probe bus (receive only, never transmits), reads each
// probe's answers to the main controller, and drives its own relay from watch_logic.cpp.
//
// What it watches comes from the main controller over Wi-Fi (POST /api/watch, behind the web
// server's login) and is kept in flash, so it applies after a restart without Wi-Fi. GET
// /api/watch tells the controller how it is; POST /api/watch/reset is "Reset watcher".

#include <mutex>
#include <string>
#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/uart/uart.h"
#include "esphome/components/web_server_base/web_server_base.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"
#include "esphome/components/viv_core/modbus_sniff.h"
#include "esphome/components/viv_core/watch_config.h"
#include "esphome/components/viv_core/watch_logic.h"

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

/// /api/watch: the controller sends settings and asks how the watcher is. Runs on the web
/// server's task: changes go to the main loop.
class WatchWebHandler : public AsyncWebHandler {
 public:
  explicit WatchWebHandler(VivWatcher *parent) : parent_(parent) {}
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  void handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total) override;
  bool isRequestHandlerTrivial() const override { return false; }

 protected:
  void post_settings_(AsyncWebServerRequest *request);
  VivWatcher *parent_;
  std::string body_;
};

class VivWatcher : public Component, public uart::UARTDevice {
 public:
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

  // --- From the web server's task ---
  /// Applies settings from the controller on the main loop. Returns their fingerprint, as they'll
  /// be applied (made safe first: watch_config.h sanitised()).
  uint32_t queue_settings(const WatchConfig &c);
  void queue_reset();
  /// How it is, as JSON (built on the main loop every second).
  std::string status_json();

 protected:
  void load_settings_();
  bool import_old_settings_(WatchConfig &c) const;
  void apply_settings_(const WatchConfig &c);
  void save_tripped_(bool tripped);
  void read_bus_(uint32_t now);
  void decide_(uint32_t now);
  void publish_(const WatchDecision &d);
  void build_status_(const WatchDecision &d, uint32_t now);
  std::vector<WatchedZone> watched_(uint32_t now) const;

  ModbusSniffer sniff_;
  WatchLogic logic_;
  WatchSet set_;
  ESPPreferenceObject pref_;
  ESPPreferenceObject settings_pref_;
  std::vector<uint8_t> old_addresses_;
  switch_::Switch *relay_{nullptr};
  switch_::Switch *ok_line_{nullptr};
  binary_sensor::BinarySensor *test_line_{nullptr};
  binary_sensor::BinarySensor *allowing_{nullptr};
  binary_sensor::BinarySensor *tripped_{nullptr};
  text_sensor::TextSensor *state_{nullptr};
  sensor::Sensor *box_sensor_{nullptr};
  float box_temp_{NAN};
  uint32_t box_last_ms_{0};  // 0 = never read
  uint32_t bus_last_ms_{0};
  uint32_t frames_seen_{0};
  uint32_t decided_ms_{0};
  std::mutex status_mutex_;
  std::string status_;
};

}  // namespace viv_watcher
}  // namespace esphome
