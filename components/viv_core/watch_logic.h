#pragma once
// The independent watcher's decisions (pure C++, unit-tested on the PC).
//
// It cuts heater power if a watched zone reaches its cut-off, a watched probe hasn't answered
// for a while, or the bus goes quiet (the main controller has stopped polling). The controller
// box's own sensor, when fitted, is watched the same way as a named zone. A cut latches (and
// survives restarts) until reset.

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome::viv_core::watch {

static constexpr uint32_t NEVER = UINT32_MAX;

struct WatchTiming {
  uint32_t probe_silent = 10 * 60 * 1000;  ///< a watched probe silent this long: cut
  uint32_t bus_quiet = 2 * 60 * 1000;      ///< no valid frame this long: cut
};

struct WatchedZone {
  bool watched;
  uint32_t age_ms;  ///< since its probe last answered, NEVER if not yet
  float temp;       ///< NAN if unknown
  float cut_off;
  const char *name = nullptr;  ///< e.g. "Controller box"; nullptr: "Zone <n>" with its probe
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

 protected:
  void trip_(const std::string &why, std::string &first_cut);
  std::string check_zones_(const std::vector<WatchedZone> &zones, std::string &first_cut);
  WatchTiming t_;
  bool tripped_{false};
  std::string reason_;
};

}  // namespace esphome::viv_core::watch
