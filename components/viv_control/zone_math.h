#pragma once
// How a heater sees the zones it's linked to: limits for the output stage, and the single
// temperature/target pair its PID regulates on.

#include <cstdint>
#include <vector>

#include "types.h"

namespace esphome {
namespace viv_control {

/// One zone as the heaters see it this instant.
struct ZoneReading {
  float temp;    ///< NAN if no reading
  float target;  ///< NAN if no schedule
  float min;
  float max;
  bool fresh;  ///< reporting recently and not stuck
};

/// Bit z of a link mask = linked to zone z.
inline bool linked_to(uint8_t links, int zone) { return (links >> zone) & 1U; }

struct LinkSummary {
  int linked{0};                  ///< zones linked
  bool all_fresh{true};           ///< every linked zone has a live reading
  bool any_below_min{false};      ///< a linked zone is below its min
  bool all_above_min_band{true};  ///< every linked zone is at least min + 0.5 C
  float limit{1.0f};              ///< max throttle: 1 up to max - 1 C, 0 at max
};

/// Width of the band below a zone's max over which linked heaters throttle to 0.
static constexpr float MAX_THROTTLE_BAND = 1.0f;
/// Min boost ends once every linked zone is this far above its min.
static constexpr float MIN_BOOST_HYSTERESIS = 0.5f;

LinkSummary summarise_links(uint8_t links, const std::vector<ZoneReading> &zones);

struct Regulated {
  float temp;
  float target;
};

/// The temperature and target a heater regulates on: average, coolest or hottest of its linked
/// zones that have both a live reading and a target. NAN/NAN if none.
Regulated regulated_value(uint8_t links, Aggregate how, const std::vector<ZoneReading> &zones);

/// Heaters on the same zone add their effort. Each heater's stored gains describe it heating
/// alone, so they're divided by the number of Auto heaters on its busiest zone (at least 1).
int gain_share(int heater, const std::vector<uint8_t> &links, const std::vector<HeaterMode> &modes, int zones);

/// Other Auto heaters that share at least one zone with `heater` (bit k = heater k).
uint8_t zone_peers(int heater, const std::vector<uint8_t> &links, const std::vector<HeaterMode> &modes);

/// Zone target from the schedule, kept inside min .. max - 1 C (clear of the throttle band)
/// and rounded to 0.1 C. NAN if there's no schedule.
float clamp_target(float scheduled, float min, float max);

}  // namespace viv_control
}  // namespace esphome
