#pragma once
// PID self-tuning decisions: when a heater needs a (re)tune, the relay band for the test, and
// turning the result into the gains that are stored.

#include <cstdint>
#include <functional>

#include "types.h"

namespace esphome::viv_core {

/// Holding counts from within this far of the target.
static constexpr float TUNE_HOLD_BAND = 0.5f;
/// A retune for "conditions changed" needs the holding power to differ by more than this...
static constexpr float TUNE_POWER_CHANGE = 0.15f;
/// ...at a target within this of the one it was tuned at.
static constexpr float TUNE_SAME_TARGET = 1.0f;
/// What a heater was last tuned with (stored on the device, one record per heater). The zone
/// links and peers are kept as IndexSet fingerprints, so a record has the same size whatever
/// the number of zones and heaters.
struct TuneRecord {
  bool tuned{false};
  uint32_t links{0};  ///< fingerprint of its zone links when tuned
  uint32_t peers{0};  ///< fingerprint of the other Auto heaters that shared its zones
  float hold{0.0f};   ///< power that held the target
  float target{0.0f};
  uint32_t day{0};  ///< UTC day number, 0 = unknown
};

/// A tune record as firmware before unlimited zones stored it: zone and peer heaters as 8-bit
/// masks, links 0xFF = never tuned. Read once so an update doesn't make every heater retune.
struct TuneRecordV1 {
  uint8_t links{0xFF};
  uint8_t peers{0};
  float hold{0.0f};
  float target{0.0f};
  uint32_t day{0};
};
TuneRecord upgrade(const TuneRecordV1 &old);

struct TuneSituation {
  uint32_t links;  ///< fingerprint of its zone links now
  uint32_t peers;  ///< fingerprint of the Auto heaters sharing its zones now
  float hold;      ///< smoothed power holding the target now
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
bool schedule_flat(const IndexSet &links, int zones, float minute, const std::function<float(int, float)> &target_at);

}  // namespace esphome::viv_core
