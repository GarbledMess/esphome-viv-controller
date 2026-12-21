#include "viv_radio.h"

#include <algorithm>

#include "esphome/components/hmac_sha256/hmac_sha256.h"
#include "esphome/components/network/util.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_radio {

static const char *const TAG = "viv_radio";

using viv_core::watch::RadioMac;
using viv_core::watch::RadioMessage;
using viv_core::watch::RadioRole;

namespace {

uint64_t random_number() {
  std::array<uint8_t, 8> b{};
  random_bytes(b.data(), b.size());
  uint64_t v = 0;
  for (const uint8_t byte : b)
    v = (v << 8) | byte;
  return v;
}

}  // namespace

VivRadio::VivRadio(udp::UDPComponent *udp, RadioRole role)
    : udp_(udp),
      end_(role, [this](const uint8_t *data, size_t len) { return this->sign_(data, len); }, random_number) {}

void VivRadio::setup() {
  this->udp_->add_listener([this](std::span<const uint8_t> packet) { this->receive_(packet); });
}

void VivRadio::dump_config() { ESP_LOGCONFIG(TAG, "Watcher link over Wi-Fi: only while the wire is down"); }

RadioMac VivRadio::sign_(const uint8_t *data, size_t len) const {
  hmac_sha256::HmacSHA256 hmac;
  hmac.init(this->key_.data(), this->key_.size());
  hmac.add(data, len);
  hmac.calculate();
  std::array<uint8_t, 32> digest{};
  hmac.get_bytes(digest.data());
  RadioMac mac{};
  std::copy_n(digest.begin(), mac.size(), mac.begin());
  return mac;
}

bool VivRadio::send(const std::vector<uint8_t> &frame, bool taken) {
  if (!network::is_connected())
    return false;
  const std::vector<uint8_t> packet = this->end_.seal(frame, taken);
  return !packet.empty() && this->udp_->send_packet(packet);
}

void VivRadio::receive_(std::span<const uint8_t> packet) {
  RadioMessage m;
  if (this->listener_ && this->end_.open(packet.data(), packet.size(), m))
    this->listener_(m);
}

}  // namespace viv_radio
}  // namespace esphome
