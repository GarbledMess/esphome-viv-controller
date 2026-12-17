#pragma once
// How often to try a probe that isn't answering. A probe a heater uses is tried on every poll, so
// a glitched reply heals long before the probe counts as lost (Timing::probe_fresh). An empty or
// unused slot is tried only about once per `unused_retry_ms`, which keeps the bus and the log
// quiet. Pure C++ so it can be tested on a PC.

#include <algorithm>
#include <cstdint>
#include <vector>

#include "controller.h"

namespace esphome::viv_core {

/// A zone is in use while a heater that isn't Off is linked to it.
inline bool zone_in_use(const std::vector<HeaterInput> &heaters, int zone) {
  return std::any_of(heaters.begin(), heaters.end(),
                     [zone](const HeaterInput &h) { return h.mode != HeaterMode::OFF && h.links.has(zone); });
}

/// Polls to skip between tries at an unanswering probe (ESPHome modbus_controller's
/// offline_skip_updates). `poll_interval_ms` is the probe's update interval (0 or a huge value
/// when it never polls by itself: then nothing is skipped).
inline uint16_t offline_skip_updates(bool used, uint32_t poll_interval_ms, uint32_t unused_retry_ms) {
  if (used || poll_interval_ms == 0)
    return 0;
  const uint32_t polls = unused_retry_ms / poll_interval_ms;
  return polls == 0 ? 0 : static_cast<uint16_t>(std::min<uint32_t>(polls - 1, UINT16_MAX));
}

}  // namespace esphome::viv_core
