#pragma once
// The watcher link's messages (watch_wire.h) made safe to send over Wi-Fi, where anyone on the
// network could send or replay them (pure C++, unit-tested; components/viv_radio does the sending).
//
//   magic (4), role (1), sender's number (8), number echoed (8), taken (1), wire frame, MAC (16)
//
// Every packet is signed (MAC) with a key only the two boards have. It also carries the last number
// the other end gave out, and each number is good for one packet: a packet that echoes an old one
// is a replay (or crossed with another on the way), so it isn't acted on. Its answer still carries
// the current number, so the next try gets through.

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace esphome::viv_core::watch {

static constexpr size_t RADIO_MAX_PACKET = 508;  ///< ESPHome's udp component takes no more
static constexpr size_t RADIO_OVERHEAD = 38;

enum class RadioRole : uint8_t { CONTROLLER = 1, WATCHER = 2 };

using RadioMac = std::array<uint8_t, 16>;

struct RadioMessage {
  bool fresh{false};           ///< echoes our current number: neither old nor replayed
  bool taken{false};           ///< (from the watcher) it acted on what it's answering
  std::vector<uint8_t> frame;  ///< the wire frame
};

class RadioEnd {
 public:
  using Sign = std::function<RadioMac(const uint8_t *data, size_t len)>;
  using Random = std::function<uint64_t()>;
  RadioEnd(RadioRole role, Sign sign, Random random);

  /// A packet holding `frame`; empty if it's too long.
  std::vector<uint8_t> seal(const std::vector<uint8_t> &frame, bool taken = false);
  /// False if the packet isn't from the other end (wrong key, wrong role, damaged).
  bool open(const uint8_t *data, size_t len, RadioMessage &out);

 protected:
  RadioRole role_;
  Sign sign_;
  Random random_;
  uint64_t mine_;       // the number the other end must echo
  uint64_t theirs_{0};  // the last number the other end gave out
};

}  // namespace esphome::viv_core::watch
