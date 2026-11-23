#pragma once
// PID self-tuning decisions: when a heater needs a (re)tune, the relay band for the test, and
// turning the result into the gains that are stored.

#include <cstdint>
#include <functional>

namespace esphome {
namespace viv_control {

/// Holding counts from within this far of the target.
static constexpr float TUNE_HOLD_BAND = 0.5f;
/// A retune for "conditions changed" needs the holding power to differ by more than this...
static constexpr float TUNE_POWER_CHANGE = 0.15f;
/// ...at a target within this of the one it was tuned at.
static constexpr float TUNE_SAME_TARGET = 1.0f;
/// Never tuned (stored link mask).
static constexpr uint8_t NEVER_TUNED = 0xFF;

/// What a heater was last tuned with (stored on the device).
struct TuneRecord {
  uint8_t links{NEVER_TUNED};  ///< zone links when tuned
  uint8_t peers{0};            ///< other Auto heaters that shared its zones
  float hold{0.0f};            ///< power that held the target
  float target{0.0f};
  uint32_t day{0};  ///< UTC day number, 0 = unknown
};

struct TuneSituation {
  uint8_t links;  ///< its zone links now
  uint8_t peers;  ///< Auto heaters sharing its zones now
  float hold;     ///< smoothed power holding the target now
  float target;
  long day;  ///< UTC day number now
};

/// Why an automatic tune is due, or nullptr if it isn't.
const char *tune_reason(const TuneRecord &rec, const TuneSituation &now, uint32_t retune_days);

/// ESPHome's autotuner leaves Ziegler-Nichols PID gains on the PID; this gives the
/// Ziegler-Nichols PI gains from the same test (Ku = kp/0.6, Pu = 1.2 Ku/ki; kp = 0.45 Ku,
/// ki = 0.54 Ku/Pu, no derivative).
struct Gains {
  float kp;
  float ki;
};
Gains zn_pid_to_pi(float kp, float ki);

/// Relay test centred on the power holding the target now, so the heating and cooling
/// half-cycles match and the zone swings evenly either side: in winter, say 46-100 % around a
/// 73 % hold, never 0-100 %.
struct RelayBand {
  float positive;
  float negative;
};
RelayBand relay_band(float hold);

/// Smoothed lamp power needed to hold the target (time constant about 3 min at 10 s steps).
float smooth_hold(float previous, float demand);

/// The schedule of every linked zone stays within 0.05 C for the next 4 hours.
bool schedule_flat(uint8_t links, int zones, float minute, const std::function<float(int, float)> &target_at);

}  // namespace viv_control
}  // namespace esphome
