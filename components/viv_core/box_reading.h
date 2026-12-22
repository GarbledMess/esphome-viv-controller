#pragma once
// The controller box's temperature, on a board that may have no sensor of its own (pure C++,
// unit-tested). The controller and the watcher each use their own box sensor while it reads, and the
// other's when they have none or theirs has gone quiet. Each passes on only what its own sensor
// says, never a borrowed reading, so an old one can't go back and forth between them.

#include <cmath>
#include <cstdint>

namespace esphome::viv_core::box {

static constexpr uint32_t NEVER = UINT32_MAX;
static constexpr uint32_t STALE_MS = 2 * 60 * 1000;  ///< no reading this long: that sensor isn't reading
/// Only a reading this recent is passed on, so the other board's STALE_MS starts nearly on time.
static constexpr uint32_t SHARE_MS = 30 * 1000;

struct BoxReading {
  float temp{NAN};
  uint32_t age_ms{NEVER};  ///< since it arrived, NEVER if none has
  bool borrowed{false};    ///< from the other board's sensor
};

class BoxReadings {
 public:
  /// A reading from this board's sensor, or from the other board's. NAN (a failed read) is ignored:
  /// the last good one ages.
  void own(float temp, uint32_t now) { take_(this->own_, temp, now); }
  void other(float temp, uint32_t now) { take_(this->other_, temp, now); }

  /// The one to go by. With neither sensor reading, this board's own last one, with its age.
  BoxReading current(uint32_t now) const {
    if (this->needs_other(now) && this->other_.age(now) <= STALE_MS)
      return {this->other_.temp, this->other_.age(now), true};
    return {this->own_.temp, this->own_.age(now), false};
  }
  /// This board has no working sensor of its own.
  bool needs_other(uint32_t now) const { return this->own_.age(now) > STALE_MS; }
  /// What to tell the other board: NAN if this board's own sensor isn't reading.
  float to_share(uint32_t now) const { return this->own_.age(now) <= SHARE_MS ? this->own_.temp : NAN; }

 protected:
  struct Last {
    float temp{NAN};
    uint32_t ms{0};
    uint32_t age(uint32_t now) const { return std::isnan(this->temp) ? NEVER : now - this->ms; }
  };
  static void take_(Last &last, float temp, uint32_t now) {
    if (!std::isnan(temp))
      last = {temp, now};
  }
  Last own_;
  Last other_;
};

}  // namespace esphome::viv_core::box
