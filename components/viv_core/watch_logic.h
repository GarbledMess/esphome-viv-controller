#pragma once
// The independent watcher's decisions (pure C++, unit-tested on the PC).
//
// It cuts heater power if a watched zone reaches its cut-off, a watched probe hasn't answered
// for a while, or the bus goes quiet (the main controller has stopped polling). The controller
// box's own sensor is optional: it cuts at its cut-off, but one that isn't fitted or stops answering
// never holds heating up or cuts it; the controller's stands in for it (box_reading.h). A cut latches (and survives
// restarts) until reset.
//
// What it watches (WatchSet) comes from the controller (watch_config.h) and is stored on the
// watcher, so it applies after a restart with the wire unplugged. A probe the controller stops listing
// while the watcher can hear it is kept watched for a hold-off (15 min): a bad or mistaken
// update can't blind the watcher at once.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "watch_config.h"

namespace esphome::viv_core::watch {

static constexpr uint32_t NEVER = UINT32_MAX;

struct WatchTiming {
  uint32_t probe_silent = 10 * 60 * 1000;  ///< a watched probe silent this long: cut
  uint32_t bus_quiet = 2 * 60 * 1000;      ///< no valid frame this long: cut
  uint32_t hold_off = 15 * 60 * 1000;      ///< a probe dropped from the settings is still watched this long
};

/// One thing watched, as the decision sees it.
struct WatchedZone {
  std::string name;        ///< the zone's name, or "Controller box"
  bool probe{true};        ///< an RS485 probe (false: the watcher's own box sensor)
  bool borrowed{false};    ///< (the box) by the controller's sensor: this board has none reading
  bool held{false};        ///< watched for its cut-off only: its silence cuts nothing
  uint32_t age_ms{NEVER};  ///< since it last answered, NEVER if it hasn't yet
  float temp{NAN};         ///< NAN if unknown
  float cut_off{CUT_OFF_MAX};
};

struct WatchDecision {
  bool allow;          ///< close the watcher's relay
  std::string status;  ///< for the "Watcher state" entity
};

class WatchLogic {
 public:
  explicit WatchLogic(const WatchTiming &t = WatchTiming()) : t_(t) {}
  /// `test`: the main controller asks for the relay to open (scheduled proof test).
  /// Returns the decision; `cut` receives the reason when a new cut happens.
  WatchDecision update(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, bool test, std::string *cut);

  bool tripped() const { return this->tripped_; }
  void set_tripped(bool t) { this->tripped_ = t; }
  void reset() {
    this->tripped_ = false;
    this->reason_.clear();
  }
  /// It has heard everything it waits for at least once since start-up.
  bool running() const { return this->running_; }

 protected:
  void trip_(const std::string &why, std::string &first_cut);
  std::string check_zones_(const std::vector<WatchedZone> &zones, std::string &first_cut);
  void check_zone_(const WatchedZone &z, std::string &waiting, std::string &first_cut);
  std::string box_note_(const std::vector<WatchedZone> &zones) const;
  bool check_bus_(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, std::string &waiting,
                  std::string &first_cut);
  WatchTiming t_;
  bool tripped_{false};
  bool running_{false};
  std::string reason_;
};

/// One watched probe on the watcher: its settings and what it last said.
struct WatchEntry {
  WatchProbe probe;
  bool heard{false};     ///< it has answered
  uint32_t last_ms{0};   ///< when (if heard), or when it joined the settings while running
  bool counting{false};  ///< joined while running: its silence counts from last_ms
  float temp{NAN};
  float humidity{NAN};
  bool held{false};  ///< no longer in the settings; watched until held_until
  uint32_t held_until{0};
};

/// The probes the watcher watches: the stored settings, plus any being held after removal.
class WatchSet {
 public:
  explicit WatchSet(const WatchTiming &t = WatchTiming()) : t_(t) {}
  void set_timing(const WatchTiming &t) { this->t_ = t; }
  /// The stored settings, at start-up: every probe must be heard before heating is allowed.
  void load(const WatchConfig &c);
  /// New settings from the controller. `running`: the watcher is past start-up, so a probe that
  /// joins now gets the silence allowance (cut if still silent after 10 min) rather than holding
  /// heating up at once.
  void apply(const WatchConfig &c, uint32_t now, bool running);
  /// A probe's reply on the bus. Returns false if it isn't watched.
  bool heard(uint8_t address, float temp, float humidity, uint32_t now);
  /// Drops held probes whose hold-off is over.
  void expire(uint32_t now);
  /// The settings as stored (no held probes).
  const WatchConfig &config() const { return this->config_; }
  const std::vector<WatchEntry> &entries() const { return this->entries_; }
  /// For WatchLogic::update.
  std::vector<WatchedZone> zones(uint32_t now) const;

 protected:
  WatchEntry *find_(uint8_t address);
  bool recently_heard_(const WatchEntry &e, uint32_t now) const;
  bool silent_unminded_(const WatchEntry &e, uint32_t now) const;
  WatchTiming t_;
  WatchConfig config_;
  std::vector<WatchEntry> entries_;
};

}  // namespace esphome::viv_core::watch
