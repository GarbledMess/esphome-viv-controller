#pragma once
// Sends and receives the watcher link's messages over Wi-Fi, for when the wire is down.
// Everything runs on the main loop.

#include <array>
#include <functional>
#include <span>
#include <vector>

#include "esphome/core/component.h"  // before udp_component.h, which needs it

#include "esphome/components/udp/udp_component.h"
#include "esphome/components/viv_core/watch_radio.h"

namespace esphome {
namespace viv_radio {

class VivRadio : public Component {
 public:
  using Listener = std::function<void(const viv_core::watch::RadioMessage &)>;
  VivRadio(udp::UDPComponent *udp, viv_core::watch::RadioRole role);
  void set_key(const std::array<uint8_t, 32> &key) { this->key_ = key; }
  /// Called with every message from the other end.
  void set_listener(Listener listener) { this->listener_ = std::move(listener); }
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA; }
  /// False if there's no network, or the frame is too long.
  bool send(const std::vector<uint8_t> &frame, bool taken = false);

 protected:
  void receive_(std::span<const uint8_t> packet);
  viv_core::watch::RadioMac sign_(const uint8_t *data, size_t len) const;

  udp::UDPComponent *udp_;
  std::array<uint8_t, 32> key_{};
  viv_core::watch::RadioEnd end_;
  Listener listener_;
};

}  // namespace viv_radio
}  // namespace esphome
