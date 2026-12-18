#pragma once
// The RS485 bus the zones' probes are on: asks each zone's probe for its temperature and humidity
// (viv_core/probe_poll.h decides what to send and reads the answers) and hands each answer to the
// controller. Only built when viv_control has a probe_bus: (the host tests simulate the probes).

#include "esphome/core/defines.h"

#ifdef VIV_PROBE_BUS

#include <vector>

#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"
#include "esphome/core/gpio.h"
#include "esphome/components/viv_core/probe_poll.h"

namespace esphome {
namespace viv_control {

class VivControl;

class ProbeBus : public Component, public uart::UARTDevice {
 public:
  void set_parent(VivControl *parent) { this->parent_ = parent; }
  /// DE/RE of an RS485 board that has them: high while sending.
  void set_flow_control_pin(GPIOPin *pin) { this->flow_control_pin_ = pin; }
  /// The probes to poll: one address per zone.
  void set_addresses(const std::vector<uint8_t> &addresses) { this->poller_.set_addresses(addresses); }
  void set_used(const std::vector<uint8_t> &used) { this->poller_.set_used(used); }
  /// For the page's Probes tab (main loop only).
  viv_core::ProbePoller *poller() { return &this->poller_; }
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

 protected:
  void send_(const std::vector<uint8_t> &frame);

  VivControl *parent_{nullptr};
  GPIOPin *flow_control_pin_{nullptr};
  viv_core::ProbePoller poller_;
};

}  // namespace viv_control
}  // namespace esphome

#endif  // VIV_PROBE_BUS
