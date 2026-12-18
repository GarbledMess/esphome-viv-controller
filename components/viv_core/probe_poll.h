#pragma once
// Polls XY-MD0x temperature/humidity probes on the RS485 bus, by Modbus address, for whatever
// zones the user has set up. One request at a time; each address is asked every POLL_PERIOD_MS.
//
// XY-MD02 register map (its manual, "XY-MD02 temperature and humidity transmitter"):
//   function 0x04 "Read input register"
//     input register 0x0001  temperature, signed, x10   (0xFF33 = -20.5 °C)
//     input register 0x0002  humidity, x10              (0x0222 = 54.6 %)
//   function 0x03 / 0x06     holding register 0x0101 = the probe's address (1-247)
//   Example: "01 04 00 01 00 02 20 0B" reads both from address 1; the reply is
//   "01 04 04 <temp hi> <temp lo> <RH hi> <RH lo> <crc lo> <crc hi>".
// The same registers packages/hardware/xymd-probe.yaml read through ESPHome's modbus_controller
// before zones could be added on the page.
//
// Pure C++: the bytes go out and come in through the caller, so it's unit-tested on a PC. Replies
// are found by modbus_sniff.h's parser (the one the watcher listens with), CRC and all.

#include <cstdint>
#include <vector>

#include "modbus_sniff.h"

namespace esphome::viv_core {

/// How often each probe is asked (the old modbus_controller update_interval).
static constexpr uint32_t POLL_PERIOD_MS = 5000;
/// How long a probe has to answer before it's counted as not answering.
static constexpr uint32_t POLL_TIMEOUT_MS = 500;
/// Quiet time on the bus after an answer or a timeout, before the next request (the old
/// modbus send_wait_time).
static constexpr uint32_t POLL_GAP_MS = 200;
/// A probe that isn't answering and that no heater uses is only asked again after this, so an
/// unplugged or spare probe doesn't fill the bus and the log. One a heater uses is asked every
/// POLL_PERIOD_MS, so a glitch heals long before it counts as lost (Timing::probe_fresh).
static constexpr uint32_t POLL_UNUSED_RETRY_MS = 60 * 1000;

struct ProbeAnswer {
  uint8_t address{0};
  bool ok{false};  ///< false: no (valid) answer in time
  float temperature{0.0f};
  float humidity{0.0f};
};

class ProbePoller {
 public:
  using Frame = std::vector<uint8_t>;
  /// The addresses to poll. A new address is asked at once; one no longer listed is dropped (an
  /// answer still on its way from it is ignored).
  void set_addresses(const std::vector<uint8_t> &addresses);
  /// The addresses a heater uses (a heater that isn't Off linked to their zone). Everything else
  /// that stops answering is asked only every POLL_UNUSED_RETRY_MS.
  /// Until it's called, every probe counts as used.
  void set_used(const std::vector<uint8_t> &used) {
    this->used_addresses_ = used;
    this->used_known_ = true;
  }
  /// The request to send now, or an empty frame if none is due (one is waiting for an answer, the
  /// bus is in its quiet time, or no probe is due).
  Frame next_request(uint32_t now);
  /// A byte from the bus. Returns true when it completed the answer being waited for, in `out`.
  bool feed(uint8_t b, uint32_t now, ProbeAnswer &out);
  /// True when the probe being waited for has run out of time, in `out` (ok = false).
  bool timed_out(uint32_t now, ProbeAnswer &out);
  /// The read request for one probe: 0x04, registers 0x0001-0x0002, with its CRC.
  static Frame request_for(uint8_t address);

 protected:
  struct Due {
    uint8_t address;
    uint32_t next;  ///< when it's next asked
    bool asked;     ///< asked at least once
  };
  int most_overdue_(uint32_t now) const;
  void finish_(uint32_t now);

  bool is_used_(uint8_t address) const;
  std::vector<Due> due_;
  std::vector<uint8_t> used_addresses_;
  bool used_known_{false};
  watch::ModbusSniffer parser_;
  uint8_t waiting_{0};  ///< address asked, 0 = none
  uint32_t asked_ms_{0};
  uint32_t quiet_until_{0};
};

}  // namespace esphome::viv_core
