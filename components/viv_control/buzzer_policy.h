#pragma once
// When the optional piezo sounds. SCRAM: urgent beeps every 30 s; an alarm: a short alert at
// once, again every 5 minutes. "Silence buzzer" quietens what's showing now; anything new
// sounds again. Jobs play their own sounds when they start.

#include <cstdint>
#include <string>

#include "timing.h"
#include "types.h"

namespace esphome {
namespace viv_control {

class BuzzerPolicy {
 public:
  /// Called every second. Returns the tune to play now ("scram" or "alert"), or "" for none.
  std::string update(BuzzerMode mode, bool scram, const std::string &alarms, uint32_t now, const Timing &t);
  /// "Silence buzzer": quieten everything showing now.
  void silence(bool scram, const std::string &alarms);
  /// A job or Home Assistant may play `tune` now (the SCRAM beeps come first).
  static bool may_play(BuzzerMode mode, bool scram, bool playing) {
    return mode != BuzzerMode::OFF && !(playing && scram);
  }

 protected:
  static std::string showing(bool scram, const std::string &alarms);
  uint32_t next_{0};      ///< when to sound again (0 = not due)
  std::string silenced_;  ///< what was showing when silenced
  std::string heard_;     ///< what's already been sounded, so a new item sounds at once
};

}  // namespace viv_control
}  // namespace esphome
