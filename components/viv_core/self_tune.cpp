#include "self_tune.h"

#include <algorithm>
#include <cmath>

namespace esphome::viv_core {

namespace {
constexpr float PI_KP_FROM_PID = 0.75f;  // (0.45 Ku) / (0.6 Ku)
constexpr float PI_KI_FROM_PID = 0.45f;  // (0.54 Ku / Pu) / (1.2 Ku / Pu)
constexpr float MIN_RELAY_HALF_BAND = 0.1f;
constexpr float HOLD_SMOOTHING = 0.05f;
constexpr int FLAT_AHEAD_MIN = 240;
constexpr int FLAT_STEP_MIN = 10;
constexpr float FLAT_TOLERANCE = 0.05f;
}  // namespace

TuneRecord upgrade(const TuneRecordV1 &old) {
  TuneRecord r;
  if (old.links == 0xFF)
    return r;  // never tuned
  r.tuned = true;
  r.links = IndexSet::from_mask(old.links).fingerprint();
  r.peers = IndexSet::from_mask(old.peers).fingerprint();
  r.hold = old.hold;
  r.target = old.target;
  r.day = old.day;
  return r;
}

const char *tune_reason(const TuneRecord &rec, const TuneSituation &now, uint32_t retune_days) {
  if (!rec.tuned)
    return "first tune";
  if (now.links != rec.links)
    return "zone links changed";
  if (rec.day == 0 || now.day - static_cast<long>(rec.day) >= static_cast<long>(retune_days))
    return "due for its periodic retune";
  if (now.peers == rec.peers && fabsf(now.target - rec.target) < TUNE_SAME_TARGET &&
      fabsf(now.hold - rec.hold) > TUNE_POWER_CHANGE)
    return "holding power changed";
  return nullptr;
}

Gains zn_pid_to_pi(float kp, float ki) { return {PI_KP_FROM_PID * kp, PI_KI_FROM_PID * ki}; }

RelayBand relay_band(float hold) {
  const float half = std::max(MIN_RELAY_HALF_BAND, std::min(hold, 1.0f - hold));
  return {std::min(1.0f, hold + half), std::max(0.0f, hold - half)};
}

float smooth_hold(float previous, float demand) {
  return previous < 0.0f ? demand : (1.0f - HOLD_SMOOTHING) * previous + HOLD_SMOOTHING * demand;
}

bool schedule_flat(const IndexSet &links, int zones, float minute, const std::function<float(int, float)> &target_at) {
  for (int z = 0; z < zones; z++) {
    if (!links.has(z))
      continue;
    const float start = target_at(z, minute);
    for (int k = FLAT_STEP_MIN; k <= FLAT_AHEAD_MIN; k += FLAT_STEP_MIN)
      if (fabsf(target_at(z, minute + static_cast<float>(k)) - start) > FLAT_TOLERANCE)
        return false;
  }
  return true;
}

}  // namespace esphome::viv_core
