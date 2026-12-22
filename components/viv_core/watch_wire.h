#pragma once
// The wired link between the controller and the independent watcher (pure C++, unit-tested).
//
//   LOLIN pin 42 -> C3 pin 7:   controller to watcher
//   C3 pin 10    -> LOLIN pin 18: watcher to controller
//
// Plain UART, 9600 baud 8N1. Every message is one frame:
//
//   0xA5, type, length (2 bytes, low first), payload (length bytes), CRC16 (2 bytes, low first)
//
// The CRC is the Modbus one (modbus_sniff.h), over type, length and payload. A frame with a bad
// CRC, or a length over WIRE_MAX_PAYLOAD, is dropped and the reader looks for the next 0xA5, so
// noise or a half-plugged wire can only lose messages, never invent one.
//
// The controller sends CONFIG (what to watch, as the watcher stores it), POLL, PROOF_OPEN /
// PROOF_CLOSE (the scheduled proof test) and RESET; the watcher answers every one with STATUS.
// Hearing nothing, it sends STATUS by itself, marked unasked, so the controller can tell which
// of the two wires is dead.
// The link carries no safety decision: the watcher decides everything itself from what it hears
// on the probe bus, and a dead link only means it keeps its stored settings and the proof test
// can't open it.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "watch_config.h"

namespace esphome::viv_core::watch {

static constexpr uint8_t WIRE_START = 0xA5;
static constexpr size_t WIRE_MAX_PAYLOAD = 1024;
static constexpr size_t WIRE_OVERHEAD = 6;    ///< a frame's bytes besides its payload
static constexpr size_t WIRE_STATE_MAX = 80;  ///< the watcher's state text is cut to this

enum class WireType : uint8_t {
  NONE = 0,
  CONFIG = 1,       ///< payload: a WatchRecord
  POLL = 2,         ///< no payload, or the controller box's temperature (box_payload) if STATUS wants it
  PROOF_OPEN = 3,   ///< no payload; repeated while the proof test wants it open
  PROOF_CLOSE = 4,  ///< no payload
  RESET = 5,        ///< no payload: "Reset watcher"
  STATUS = 0x81,    ///< payload: a WireStatus
};

/// A whole frame for `type` with `payload`.
std::vector<uint8_t> wire_frame(WireType type, const std::vector<uint8_t> &payload = {});

/// Finds frames in a byte stream.
class WireReader {
 public:
  /// Takes the next byte; true when it completes a good frame (then type() and payload()).
  bool feed(uint8_t b);
  /// Call before feeding what has just arrived: after a second of silence it starts a new frame, so one
  /// with a corrupted length can't swallow the messages after it.
  void arrived(uint32_t now);
  WireType type() const { return this->type_; }
  const std::vector<uint8_t> &payload() const { return this->payload_; }
  /// Frames dropped for a bad CRC or length.
  uint32_t dropped() const { return this->dropped_; }

 protected:
  enum class Step : uint8_t { START, TYPE, LEN_LO, LEN_HI, PAYLOAD, CRC_LO, CRC_HI };
  bool finish_(uint8_t crc_hi);
  void drop_();
  Step step_{Step::START};
  WireType type_{WireType::NONE};
  uint8_t type_byte_{0};
  uint16_t len_{0};
  uint8_t crc_lo_{0};
  std::vector<uint8_t> payload_;
  uint32_t dropped_{0};
  uint32_t last_ms_{0};
};

/// CONFIG's payload.
std::vector<uint8_t> config_payload(const WatchConfig &c);
/// False (and `c` untouched) if `p` isn't a CONFIG payload.
bool read_config(const std::vector<uint8_t> &p, WatchConfig &c);

/// POLL's payload: the controller box's temperature by the controller's own sensor.
std::vector<uint8_t> box_payload(float temp);
/// NAN if `p` doesn't hold one.
float read_box(const std::vector<uint8_t> &p);

/// One watched probe, as the watcher reports it.
struct WireProbe {
  uint8_t address{0};
  std::string zone;
  float cut_off{NAN};
  float temp{NAN};    ///< NAN until heard
  int32_t age_s{-1};  ///< since it was last heard; -1 if not yet
  bool held{false};   ///< dropped from the settings, still watched for its hold-off
};

/// How the watcher is: STATUS's payload.
struct WireStatus {
  uint32_t fingerprint{0};  ///< of the settings it holds (watch_config.h fingerprint())
  bool allows{false};       ///< its "allows heating" line is high
  bool tripped{false};
  bool proof_open{false};  ///< open for the proof test
  bool has_box{false};     ///< it has a box sensor of its own set up
  bool wants_box{false};   ///< it isn't reading one of its own: the controller's will do
  bool unasked{false};     ///< not an answer: the watcher hears nothing from the controller
  float box_temp{NAN};     ///< by its own sensor; NAN if that isn't reading
  float box_cut_off{NAN};
  std::string state;
  std::vector<WireProbe> probes;
};

/// Probes that would take it past `max` bytes are left out.
std::vector<uint8_t> status_payload(const WireStatus &s, size_t max = WIRE_MAX_PAYLOAD);
/// False if `p` isn't a STATUS payload (`s` may be part filled).
bool read_status(const std::vector<uint8_t> &p, WireStatus &s);

}  // namespace esphome::viv_core::watch
