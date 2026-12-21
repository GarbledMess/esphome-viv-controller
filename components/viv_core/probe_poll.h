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
#include "zone_list.h"  // PROBE_ADDRESS_MAX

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

/// Settling time after asking a probe to change its address, before the bus is used again.
static constexpr uint32_t READDRESS_SETTLE_MS = 300;
/// After a change, the new address is tried this many times, this far apart, before the page is
/// told to power-cycle the probe: XY-MD02s take a new address at their next power-on.
static constexpr int READDRESS_TRIES = 3;
static constexpr uint32_t READDRESS_RETRY_MS = 1000;
/// How often address 1 (PROBE_NEW_ADDRESS) is asked for a newly plugged-in probe, and how often
/// once one is there.
static constexpr uint32_t NEW_PROBE_EVERY_MS = 3000;
static constexpr uint32_t NEW_PROBE_SOON_MS = 1000;
/// Clean answers in a row at address 1 before a new probe is given an address: two probes there
/// can happen to send the same reading, and then look like one.
static constexpr int NEW_PROBE_ANSWERS = 3;
/// Misses in a row after which a probe counts as unplugged, not just a lost answer. At address 1
/// it takes more: a probe may go quiet for a moment while it stores a new address.
static constexpr uint8_t GONE_MISSES = 2;
static constexpr uint8_t NEW_GONE_MISSES = 4;
/// One of the probes on the list that no zone polls is asked this often, in turn.
static constexpr uint32_t RECHECK_EVERY_MS = 1000;

/// A scan's wait at each address. A probe slower than this is still found: during a scan a whole
/// answer counts whichever address it comes from.
static constexpr uint32_t SCAN_TIMEOUT_MS = 150;
/// Quiet time after a silent address in a scan (nothing was sent, so the bus is already quiet).
static constexpr uint32_t SCAN_GAP_MS = 5;
/// The controller gives out the lowest addresses, so up to here is where the probes are: a scan
/// asks a silent one twice, and without a scan they're all asked in turn, so a probe shows up by
/// itself wherever it was put (after a restart too).
static constexpr uint8_t LIKELY_TO = 32;
/// How often one of those is asked, once each has been asked since start-up.
static constexpr uint32_t SWEEP_EVERY_MS = 250;
/// While bytes are still coming in, a timeout waits until the line has been quiet this long.
static constexpr uint32_t RECEIVING_MS = 30;
/// Bytes heard while waiting for an answer that never came out whole, from which the address
/// counts as garbled: usually two or more probes answering at once at the same address (or a
/// wiring fault). A real answer is 9 bytes; a lone glitch is a byte or two. What an RS485 board
/// hears of its own sending isn't counted: an echo of the request, or a run of zeros.
static constexpr uint16_t GARBLED_MIN_BYTES = 4;

/// Where a change of address has got to.
enum class Readdress : uint8_t {
  IDLE,         ///< none asked for
  PENDING,      ///< to be sent
  CHECKING,     ///< sent; trying the new address
  DONE,         ///< the probe answers at its new address
  NOT_YET,      ///< the probe has stored it, and uses it from its next power-on
  UNCONFIRMED,  ///< sent, but the probe neither says it's stored it nor answers there
  UNREADABLE,   ///< a new probe won't say which address it holds, so it isn't given one by itself
};

struct ProbeAnswer {
  uint8_t address{0};
  bool ok{false};  ///< false: no (valid) answer in time
  float temperature{0.0f};
  float humidity{0.0f};
  uint8_t missed{0};  ///< on the probe list: misses in a row since this reading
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
  /// Asks the probe at `from` to take address `to` (0x06, holding register 0x0101; XY-MD02
  /// datasheet: "01 06 01 01 00 08 D8 30" changes address 1 to 8).
  static Frame readdress_for(uint8_t from, uint8_t to);
  /// Asks the probe at `address` which address it has stored (0x03, holding register 0x0101).
  static Frame stored_request_for(uint8_t address);

  // --- New probes ---
  /// Unless a zone uses it, address 1 is asked every NEW_PROBE_EVERY_MS. A probe that answers there
  /// on its own is asked which address it has stored. If that's 1 it's a new one: it's told to take
  /// the lowest address no probe has had, and uses it from its next power-on. If it's another, it
  /// has been told already and is left alone, however often it comes and goes, so a probe is only
  /// ever given one address. Several at once collide (garbled()): nothing is changed.
  /// Nothing is given out until every likely address has been asked since start-up.
  /// The lowest such address, or 0 if there's none.
  uint8_t next_free() const;
  /// Every address a probe has answered at, or has said it stored, plugged in now or not: never
  /// given to another, and never forgotten. An address only handed out isn't kept: if the probe
  /// didn't confirm it, the same one is offered next time, so numbers aren't used up. Kept over restarts by the caller,
  /// which puts them back with add_known().
  const std::vector<uint8_t> &known() const { return this->known_; }
  void add_known(uint8_t address);

  // --- Finding probes (the page's Probes tab) ---
  /// Asks every address from 1 to PROBE_ADDRESS_MAX once, between the zones' own polls, and keeps
  /// what answers (zones' probes included). About 45 seconds; the low addresses, where the
  /// controller puts probes, come first.
  void start_scan();
  bool scanning() const { return this->scanning_; }
  /// The last address asked by the scan (0 before it starts).
  uint8_t scan_position() const { return this->scan_at_; }
  /// What has answered since the last scan started, by address, with its latest reading. ok is
  /// false once it's stopped answering (it's kept, so its address isn't given to another).
  const std::vector<ProbeAnswer> &found() const { return this->found_; }
  /// Asks the probe at `from` to change to `to`. False (nothing done) if either is out of
  /// 1-PROBE_ADDRESS_MAX, `to` is PROBE_NEW_ADDRESS, they're the same, a change is still going on,
  /// or `from` is garbled (every probe sharing it would take the new address).
  bool readdress(uint8_t from, uint8_t to);
  /// Addresses that answered garbled when last asked. They're asked again until they answer
  /// cleanly or not at all.
  const std::vector<uint8_t> &garbled() const { return this->garbled_; }
  /// The start of the last garbled answer, as it came in.
  const Frame &garbled_reply() const { return this->garbled_reply_; }
  Readdress readdress_state() const { return this->re_state_; }
  uint8_t readdress_from() const { return this->re_from_; }
  uint8_t readdress_to() const { return this->re_to_; }

 protected:
  struct Due {
    uint8_t address;
    uint32_t next;  ///< when it's next asked
    bool asked;     ///< asked at least once
  };
  /// What a request is for: a miss of POLL goes to the controller; the others only to the probe
  /// list.
  enum class Ask : uint8_t { POLL, SCAN, VERIFY, NEW, STORED, RECHECK, SWEEP };
  int most_overdue_(uint32_t now) const;
  void finish_(uint32_t now, uint32_t gap);
  bool still_waiting_(uint32_t now) const;
  Frame ask_(uint8_t address, Ask why, uint32_t now);
  Frame readdress_due_(uint32_t now);
  Frame verify_due_(uint32_t now);
  Frame scan_due_(uint32_t now);
  Frame new_probe_due_(uint32_t now);
  Frame recheck_due_(uint32_t now);
  std::vector<uint8_t> to_recheck_() const;
  Frame sweep_due_(uint32_t now);
  void new_probe_answered_();
  void new_probe_missed_();
  bool stored_fed_(uint8_t b);
  void stored_answered_(uint8_t holds, uint32_t now);
  void stored_missed_();
  void give_address_(uint8_t holds);
  void scan_missed_(bool garbled);
  void answered_at_(uint8_t address);
  void forget_(uint8_t address);
  void missed_(uint8_t address);
  void verify_missed_(uint32_t now);
  void poll_missed_();
  bool polled_(uint8_t address) const;
  void remember_(const ProbeAnswer &a);
  bool is_garbled_(uint8_t address) const;
  void set_garbled_(uint8_t address, bool garbled);
  void count_heard_(uint8_t b, uint32_t now);

  bool is_used_(uint8_t address) const;
  std::vector<Due> due_;
  std::vector<uint8_t> used_addresses_;
  bool used_known_{false};
  watch::ModbusSniffer parser_;
  uint8_t waiting_{0};  ///< address asked, 0 = none
  Ask waiting_for_{Ask::POLL};
  bool scanning_{false};
  uint8_t scan_at_{0};
  bool scan_again_{false};  ///< the address being asked by the scan is on its second try
  std::vector<ProbeAnswer> found_;
  std::vector<uint8_t> garbled_;
  std::vector<uint8_t> given_;  ///< addresses given out whose probe hasn't answered there yet
  Frame garbled_reply_;
  Frame heard_;  ///< bytes heard since the last request, its echo aside (up to HEARD_MAX)
  uint32_t heard_ms_{0};
  Frame sent_;         ///< the last request, to tell its echo apart
  size_t echo_at_{0};  ///< how much of sent_ has come back as an echo
  Readdress re_state_{Readdress::IDLE};
  uint8_t re_from_{0};
  uint8_t re_to_{0};
  int re_tries_{0};
  bool re_read_{false};     ///< the probe has been asked what it stored, since the change
  bool reads_back_{false};  ///< these probes show a stored address before they use it (seen once)
  uint32_t re_next_{0};
  uint32_t new_next_{0};  ///< when address 1 is next asked for a new probe
  int new_answers_{0};    ///< clean answers in a row there
  uint8_t new_missed_{0};
  bool new_check_{false};  ///< the probe at 1 is next asked which address it has stored
  Frame stored_reply_;     ///< its answer so far
  bool new_told_{false};   ///< the probe at 1 has been given an address: it needs a power cycle
  uint32_t recheck_next_{0};
  uint8_t recheck_at_{0};  ///< the last address rechecked
  std::vector<uint8_t> known_;
  uint32_t sweep_next_{0};
  uint8_t sweep_at_{PROBE_NEW_ADDRESS};  ///< the last likely address asked
  bool swept_{false};                    ///< each has been asked since start-up
  uint32_t asked_ms_{0};
  uint32_t quiet_until_{0};
};

}  // namespace esphome::viv_core
