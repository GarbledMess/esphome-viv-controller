#include "probe_gaps.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>

#include "esphome/core/helpers.h"

namespace esphome {
namespace viv_control {

static constexpr uint32_t GAPS_MAGIC = 0x47415031;    // "GAP1"
static const char *const GAPS_KEY = "viv_gaps_v1_";  // + zone id
static constexpr uint32_t SAVE_EVERY_MS = 60 * 60 * 1000;
static constexpr int16_t UNKNOWN = INT16_MIN;
static constexpr int WORTH_SAVING = 5;  // tenths of a °C

using viv_core::MAX_ZONE_PROBES;
using viv_core::ZoneProbes;

ProbeGaps::Zone &ProbeGaps::load_(uint16_t zone_id) {
  Zone &z = this->zones_[zone_id];
  z.pref = global_preferences->make_preference<Record>(fnv1_hash(GAPS_KEY + std::to_string(zone_id)));
  if (!z.pref.load(&z.stored) || z.stored.magic != GAPS_MAGIC || z.stored.count > MAX_ZONE_PROBES)
    z.stored = Record{};
  return z;
}

/// By address: the zone's probes may have been put in another order, or changed.
void ProbeGaps::seed(const Record &rec, ZoneProbes &probes) {
  const auto at = [&rec](uint8_t address) {
    return static_cast<int>(std::find(rec.addresses, rec.addresses + rec.count, address) - rec.addresses);
  };
  for (size_t i = 0; i < probes.size(); i++) {
    for (size_t k = 0; k < probes.size(); k++) {
      const int from = at(probes.address(i));
      const int to = at(probes.address(k));
      if (i != k && from < rec.count && to < rec.count && rec.gap[from][to] != UNKNOWN)
        probes.seed_hotter_by(i, k, static_cast<float>(rec.gap[from][to]) / 10.0f);
    }
  }
}

ProbeGaps::Record ProbeGaps::record_of(const ZoneProbes &probes) {
  Record rec{};
  rec.magic = GAPS_MAGIC;
  rec.count = static_cast<uint8_t>(probes.size());
  for (size_t i = 0; i < probes.size(); i++) {
    rec.addresses[i] = probes.address(i);
    for (size_t k = 0; k < probes.size(); k++) {
      const float gap = probes.hotter_by(i, k);
      rec.gap[i][k] = std::isnan(gap) ? UNKNOWN : static_cast<int16_t>(std::lround(gap * 10.0f));
    }
  }
  return rec;
}

bool ProbeGaps::worth_saving(const Record &a, const Record &b) {
  if (a.magic != b.magic || a.count != b.count || memcmp(a.addresses, b.addresses, sizeof(a.addresses)) != 0)
    return true;
  for (int i = 0; i < a.count; i++)
    for (int k = 0; k < a.count; k++)
      if (std::abs(a.gap[i][k] - b.gap[i][k]) >= WORTH_SAVING)
        return true;
  return false;
}

void ProbeGaps::follow(uint16_t zone_id, ZoneProbes &probes, uint32_t now) {
  if (probes.size() < 2)
    return;
  const auto it = this->zones_.find(zone_id);
  Zone &z = it != this->zones_.end() ? it->second : this->load_(zone_id);
  seed(z.stored, probes);  // only fills in what isn't known yet
  const bool lost = (z.live & ~probes.now().live) != 0;
  z.live = probes.now().live;
  if (!lost && z.saved_ms != 0 && now - z.saved_ms < SAVE_EVERY_MS)
    return;
  z.saved_ms = now;
  const Record rec = record_of(probes);
  if (!worth_saving(rec, z.stored))
    return;
  z.stored = rec;
  z.pref.save(&z.stored);
}

}  // namespace viv_control
}  // namespace esphome
