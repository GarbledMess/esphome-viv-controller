#pragma once
// Keeps how far apart each zone's probes have been in flash, so that after a restart with one of
// them already dead the controller still knows whether the others can stand in for it
// (viv_core/zone_probes.h).

#include "esphome/core/defines.h"

#include <cstdint>
#include <map>

#include "esphome/components/viv_core/zone_probes.h"
#include "esphome/core/preferences.h"

namespace esphome {
namespace viv_control {

class ProbeGaps {
 public:
  /// Call every second or so for each zone: puts back what's stored the first time, then stores
  /// what has changed, hourly, and at once when a probe is lost.
  void follow(uint16_t zone_id, viv_core::ZoneProbes &probes, uint32_t now);
  /// Stores every zone's at the next follow(): a probe was recalibrated, so what's stored is out.
  void save_soon() {
    for (auto &z : this->zones_)
      z.second.saved_ms = 0;
  }
  /// Forgets zones that are gone (their records are reused if the id ever is, which it isn't).
  void forget(uint16_t zone_id) { this->zones_.erase(zone_id); }

 protected:
  struct Record {
    uint32_t magic;
    uint8_t count;
    uint8_t addresses[viv_core::MAX_ZONE_PROBES];
    int16_t gap[viv_core::MAX_ZONE_PROBES][viv_core::MAX_ZONE_PROBES];  ///< tenths of a °C
  };
  struct Zone {
    ESPPreferenceObject pref;
    Record stored;
    uint32_t live{0};
    uint32_t saved_ms{0};
  };
  Zone &load_(uint16_t zone_id);
  static Record record_of(const viv_core::ZoneProbes &probes);
  static void seed(const Record &rec, viv_core::ZoneProbes &probes);
  static bool worth_saving(const Record &a, const Record &b);
  std::map<uint16_t, Zone> zones_;
};

}  // namespace viv_control
}  // namespace esphome
