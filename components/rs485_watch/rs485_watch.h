#pragma once
// Independent watcher: listens to the RS485 probe bus (receive only) and reports each probe's
// temperature and humidity as the probes answer the main controller. Never transmits.
#include <vector>

#include "esphome/core/component.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/uart/uart.h"
#include "modbus_sniff.h"

namespace esphome {
namespace rs485_watch {

struct WatchZone {
  uint8_t address;
  sensor::Sensor *temperature{nullptr};
  sensor::Sensor *humidity{nullptr};
  float temp{NAN};
  float rh{NAN};
  uint32_t last_ms{0};  // 0 = never heard
  uint32_t published_ms{0};
};

class RS485Watch : public Component, public uart::UARTDevice {
 public:
  void add_zone(uint8_t address, sensor::Sensor *t, sensor::Sensor *h) {
    WatchZone z;
    z.address = address;
    z.temperature = t;
    z.humidity = h;
    this->zones_.push_back(z);
  }
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  int zone_count() const { return (int) this->zones_.size(); }
  /// Latest temperature from zone i's probe (NaN if never heard).
  float temperature(int i) const { return i < (int) this->zones_.size() ? this->zones_[i].temp : NAN; }
  /// Milliseconds since zone i's probe last answered; UINT32_MAX if never.
  uint32_t age_ms(int i) const;
  /// Milliseconds since any valid frame on the bus; UINT32_MAX if never.
  uint32_t bus_age_ms() const;

 protected:
  ModbusSniffer sniff_;
  std::vector<WatchZone> zones_;
  uint32_t bus_last_ms_{0};
  uint32_t frames_seen_{0};
};

}  // namespace rs485_watch
}  // namespace esphome
