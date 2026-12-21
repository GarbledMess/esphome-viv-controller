#pragma once
// The RS485 bus the probes are on, through ESPHome's modbus component: it does all the work on the
// bus (framing, CRC, timing, timeouts). viv_core/probe_poll.h decides what to ask it, one request
// at a time, and what the answers mean; each zone's reading goes on to the controller. Only built
// when viv_control has a probe_bus: (the host tests simulate the probes).

#include "esphome/core/defines.h"

#ifdef VIV_PROBE_BUS

#include <cstdint>
#include <span>
#include <vector>

#include "esphome/components/modbus/modbus.h"
#include "esphome/components/viv_core/probe_poll.h"
#include "esphome/core/component.h"

namespace esphome {
namespace viv_control {

class VivControl;

class ProbeBus : public Component, public modbus::ModbusClientDevice {
 public:
  void set_controller(VivControl *controller) { this->controller_ = controller; }
  /// The probes to poll: one address per zone.
  void set_addresses(const std::vector<uint8_t> &addresses) { this->poller_.set_addresses(addresses); }
  void set_used(const std::vector<uint8_t> &used) { this->poller_.set_used(used); }
  /// For the page's Probes tab (main loop only).
  viv_core::ProbePoller *poller() { return &this->poller_; }
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }

  // ESPHome's modbus component's answers to what was asked.
  void on_read_input_registers(uint16_t start_address, std::span<const uint16_t> registers,
                               modbus::ResponseStatus status) override;
  void on_write_single_register(uint16_t address, uint16_t value, modbus::ResponseStatus status) override;
  void on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                          modbus::ResponseStatus status) override;
  bool on_no_response(std::span<const uint8_t> request_pdu) override;
  void on_not_sent(std::span<const uint8_t> request_pdu) override;

 protected:
  void send_(const viv_core::ProbeRequest &r);
  void failed_();

  VivControl *controller_{nullptr};
  viv_core::ProbePoller poller_;
  bool in_flight_{false};
  bool writing_{false};
};

}  // namespace viv_control
}  // namespace esphome

#endif  // VIV_PROBE_BUS
