#include "probe_bus.h"
#include "esphome/core/defines.h"

#ifdef VIV_PROBE_BUS

#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#include "viv_control.h"

namespace esphome {
namespace viv_control {

static const char *const TAG = "viv_control.probes";

void ProbeBus::loop() {
  if (this->in_flight_)
    return;  // ESPHome's modbus component answers every request it takes, one way or another
  const viv_core::ProbeRequest r = this->poller_.next(millis());
  if (r.address != 0)
    this->send_(r);
}

void ProbeBus::send_(const viv_core::ProbeRequest &r) {
  this->set_address(r.address);
  this->writing_ = r.write;
  if (r.write) {
    ESP_LOGI(TAG, "Asking the probe at address %u to take address %u", r.address, r.new_address);
    this->in_flight_ = this->write_single_register(viv_core::PROBE_ADDRESS_REGISTER, r.new_address);
  } else {
    this->in_flight_ = this->read_input_registers(viv_core::PROBE_FIRST_REGISTER, viv_core::PROBE_REGISTERS);
  }
  if (!this->in_flight_)
    this->failed_();  // refused, so no answer will come
}

/// No answer, or one that can't be used.
void ProbeBus::failed_() {
  this->in_flight_ = false;
  if (this->writing_) {
    this->poller_.written(false);
    return;
  }
  viv_core::ProbeAnswer out;
  if (this->poller_.missed(millis(), out))
    this->controller_->probe_answer(out, millis());
}

void ProbeBus::on_read_input_registers(uint16_t start_address, std::span<const uint16_t> registers,
                                       modbus::ResponseStatus status) {
  if (!modbus::succeeded(status) || registers.size() < viv_core::PROBE_REGISTERS) {
    this->failed_();
    return;
  }
  this->in_flight_ = false;
  viv_core::ProbeAnswer out;
  if (this->poller_.answered(millis(), registers[0], registers[1], out))
    this->controller_->probe_answer(out, millis());
}

void ProbeBus::on_write_single_register(uint16_t address, uint16_t value, modbus::ResponseStatus status) {
  this->in_flight_ = false;
  const bool ok = modbus::succeeded(status) && address == viv_core::PROBE_ADDRESS_REGISTER;
  ESP_LOGI(TAG, ok ? "The probe confirmed address %u" : "The probe didn't confirm address %u", value);
  this->poller_.written(ok);
}

void ProbeBus::on_custom_response(std::span<const uint8_t> request_pdu, std::span<const uint8_t> response_pdu,
                                  modbus::ResponseStatus status) {
  ESP_LOGW(TAG, "An answer that isn't what was asked for (%u bytes)", static_cast<unsigned>(response_pdu.size()));
  this->failed_();
}

bool ProbeBus::on_no_response(std::span<const uint8_t> request_pdu) {
  this->failed_();
  return false;  // not sent again: the poller decides what to ask next
}

void ProbeBus::on_not_sent(std::span<const uint8_t> request_pdu) { this->failed_(); }

void ProbeBus::dump_config() {
  ESP_LOGCONFIG(TAG, "Probe bus: XY-MD0x probes through ESPHome's modbus, each zone's every %u s",
                static_cast<unsigned>(viv_core::POLL_PERIOD_MS / 1000));
}

}  // namespace viv_control
}  // namespace esphome

#endif  // VIV_PROBE_BUS
