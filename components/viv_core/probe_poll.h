#pragma once
// Decides what to ask the XY-MD0x temperature/humidity probes on the RS485 bus, and keeps track of
// what they answer. It never touches the bus: ESPHome's modbus component does all of that (framing,
// CRC, timing, timeouts, stray bytes), through viv_control's ProbeBus. Each request is one of two:
//   - read input registers 0x0001-0x0002 (temperature x10 signed, humidity x10), function 0x04
//   - write holding register 0x0101 (the probe's address), function 0x06
// (XY-MD02 manual; the same registers packages/hardware/xymd-probe.yaml and
// packages/probe-readdress.yaml use through ESPHome's modbus_controller.)
//
// One request at a time: the caller asks next() only when the last one has had its answer
// (answered(), missed() or written()). Pure C++, so it's unit-tested on a PC.

#include <cstdint>
#include <vector>

#include "zone_list.h"  // PROBE_ADDRESS_MAX, PROBE_NEW_ADDRESS

namespace esphome::viv_core {

/// The probe's registers.
static constexpr uint16_t PROBE_FIRST_REGISTER = 0x0001;  // temperature, then humidity
static constexpr uint16_t PROBE_REGISTERS = 2;
static constexpr uint16_t PROBE_ADDRESS_REGISTER = 0x0101;

/// How often each zone's probe is asked (the old modbus_controller update_interval).
static constexpr uint32_t POLL_PERIOD_MS = 5000;
/// A zone's probe that isn't answering and that no heater uses is only asked this often.
static constexpr uint32_t POLL_UNUSED_RETRY_MS = 60 * 1000;
/// How often address 1 (PROBE_NEW_ADDRESS) is asked for a newly plugged-in probe, and how often
/// while one is there.
static constexpr uint32_t NEW_PROBE_EVERY_MS = 3000;
static constexpr uint32_t NEW_PROBE_SOON_MS = 1000;
/// Answers in a row at address 1 before a new probe is given an address.
static constexpr int NEW_PROBE_ANSWERS = 3;
/// Misses in a row after which a probe counts as not answering. At address 1, after
/// NEW_GONE_MISSES the probe there counts as unplugged: whatever answers there next is new.
static constexpr uint8_t GONE_MISSES = 2;
static constexpr uint8_t NEW_GONE_MISSES = 4;
/// The controller gives out the lowest free addresses, so up to here is where the probes are: after
/// start-up they're all asked once, as fast as the bus allows, so the probes plugged in show up by
/// themselves. From then on only the addresses a probe has had are asked, one every SWEEP_EVERY_MS
/// in turn, so the list shows which are plugged in. (Each silent address costs a warning in
/// ESPHome's modbus log, so silent ones aren't asked for ever.) Find probes asks the rest.
static constexpr uint8_t LIKELY_TO = 32;
static constexpr uint32_t SWEEP_EVERY_MS = 2000;

/// Where a change of address has got to.
enum class Readdress : uint8_t {
  IDLE,         ///< none asked for
  PENDING,      ///< to be sent
  SENT,         ///< sent, waiting for the probe to confirm it
  NOT_YET,      ///< the probe confirmed it, and uses it from its next power-up
  UNCONFIRMED,  ///< sent, but the probe didn't confirm it (it may still have taken it)
  DONE,         ///< a probe answers at the new address
};

struct ProbeAnswer {
  uint8_t address{0};
  bool ok{false};  ///< false: no answer
  float temperature{0.0f};
  float humidity{0.0f};
  uint8_t missed{0};  ///< on the probe list: misses in a row since this reading
};

/// What to ask the bus. address 0: nothing to ask now.
struct ProbeRequest {
  uint8_t address{0};
  bool write{false};       ///< false: read the readings; true: write new_address to the address register
  uint8_t new_address{0};  ///< for a write
};

class ProbePoller {
 public:
  /// The zones' probes, polled every POLL_PERIOD_MS. A new address is asked at once.
  void set_addresses(const std::vector<uint8_t> &addresses);
  /// The addresses a heater uses. Until it's called, every zone's probe counts as used.
  void set_used(const std::vector<uint8_t> &used) {
    this->used_addresses_ = used;
    this->used_known_ = true;
  }

  // --- The bus ---
  /// What to ask now (address 0 if nothing is due). Only called once the last request has had its
  /// answer. Zones' probes first, then a change of address, then address 1, then Find probes, then
  /// the likely addresses in turn.
  ProbeRequest next(uint32_t now);
  /// The answer to a read: the two registers as they came. True when `out` is for the controller
  /// (a zone's probe).
  bool answered(uint32_t now, uint16_t temp_raw, uint16_t rh_raw, ProbeAnswer &out);
  /// No answer to a read (or an error reply). True when `out` is for the controller.
  bool missed(uint32_t now, ProbeAnswer &out);
  /// The answer to a write: whether the probe confirmed it.
  void written(bool ok);
  /// A reading from the two registers.
  static ProbeAnswer reading(uint8_t address, uint16_t temp_raw, uint16_t rh_raw);

  // --- Addresses ---
  /// A probe on its own at address 1, answering NEW_PROBE_ANSWERS times in a row once every likely
  /// address has been asked since start-up, is told to take next_free(). It's told once: not again
  /// until it has been unplugged (NEW_GONE_MISSES misses there). The address it was told is kept
  /// for it (given()), so the next new probe gets the next one.
  /// The lowest address no zone uses and that isn't kept for a probe; 0 if there's none.
  uint8_t next_free() const;
  /// Addresses a probe has answered at. Never given to another unless freed.
  const std::vector<uint8_t> &known() const { return this->known_; }
  void add_known(uint8_t address);
  /// Addresses given to a probe that hasn't answered at them yet (it uses them from its next
  /// power-up). Never given to another unless freed; once a probe answers there, they're known().
  const std::vector<uint8_t> &given() const { return this->given_; }
  void add_given(uint8_t address);
  /// Lets another probe have `address`. False (nothing done) for address 1, a zone's address, or a
  /// probe answering there now.
  bool free_address(uint8_t address);
  /// known() or given().
  bool kept(uint8_t address) const;
  /// Bumped whenever known() or given() changes, so the caller knows to store them.
  uint32_t kept_version() const { return this->kept_version_; }

  // --- Finding probes (the page's Probes tab) ---
  /// Asks every address from 1 to PROBE_ADDRESS_MAX once, between the zones' own polls.
  void start_scan();
  bool scanning() const { return this->scanning_; }
  uint8_t scan_position() const { return this->scan_at_; }
  /// Every probe heard since start-up, by address, with its latest reading. ok is false once it
  /// stops answering; it stays listed (except at address 1) until its address is freed.
  const std::vector<ProbeAnswer> &found() const { return this->found_; }
  /// Asks the probe at `from` to take address `to`. False (nothing done) if either is out of
  /// 1-PROBE_ADDRESS_MAX, `to` is 1, they're the same, `to` is kept for another probe, or a change
  /// is still going on.
  bool readdress(uint8_t from, uint8_t to);
  Readdress readdress_state() const { return this->re_state_; }
  uint8_t readdress_from() const { return this->re_from_; }
  uint8_t readdress_to() const { return this->re_to_; }

 protected:
  struct Due {
    uint8_t address;
    uint32_t next;  ///< when it's next asked
  };
  /// What the request in flight is for.
  enum class Ask : uint8_t { POLL, NEW, SCAN, SWEEP, WRITE };
  int most_overdue_(uint32_t now) const;
  ProbeRequest ask_(uint8_t address, Ask why);
  bool polled_(uint8_t address) const;
  bool is_used_(uint8_t address) const;
  bool sweeps_(uint8_t address) const;
  ProbeRequest new_due_(uint32_t now);
  ProbeRequest scan_due_();
  ProbeRequest sweep_due_(uint32_t now);
  void heard_at_(uint8_t address);
  void new_answered_();
  void new_missed_();
  void list_missed_(uint8_t address);
  void remember_(const ProbeAnswer &a);
  void forget_(uint8_t address);
  void poll_done_(uint32_t now, bool ok);

  uint32_t now_{0};  ///< when next() was last called
  std::vector<Due> due_;
  std::vector<uint8_t> used_addresses_;
  bool used_known_{false};
  bool waiting_{false};
  uint8_t asked_{0};  ///< the address in flight
  Ask why_{Ask::POLL};
  std::vector<ProbeAnswer> found_;
  std::vector<uint8_t> known_;
  std::vector<uint8_t> given_;
  uint32_t kept_version_{0};
  Readdress re_state_{Readdress::IDLE};
  uint8_t re_from_{0};
  uint8_t re_to_{0};
  uint32_t new_next_{0};  ///< when address 1 is next asked
  int new_answers_{0};    ///< answers in a row there
  uint8_t new_misses_{0};
  bool new_told_{false};  ///< the probe at 1 has been told an address: not again until it's unplugged
  bool scanning_{false};
  uint8_t scan_at_{0};
  uint32_t sweep_next_{0};
  uint8_t sweep_at_{PROBE_NEW_ADDRESS};  ///< the last address the sweep asked
  bool swept_{false};                    ///< every likely address has been asked since start-up
};

}  // namespace esphome::viv_core
