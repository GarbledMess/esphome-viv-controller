#pragma once
// Plain types shared by the controller logic. No ESPHome headers: everything in this
// component that doesn't end in "viv_control.*" or "esphome_ports.*" builds and runs on a
// PC, so the unit tests exercise exactly the code the device runs.

#include <cstdint>

namespace esphome::viv_core {

enum class HeaterMode : uint8_t { OFF = 0, AUTO = 1, MANUAL = 2 };

/// What a heater regulates on when it's linked to more than one zone.
enum class Aggregate : uint8_t { AVERAGE = 0, COOLEST = 1, HOTTEST = 2 };

enum class AuxMode : uint8_t { OFF = 0, ON = 1, JOBS = 2 };

/// What a probe that stays lost does, once its zone's heaters have been held at 0 for
/// `probe_lost_trip`. Either way, those heaters go to 0 the moment the probe stops reporting.
enum class LostProbeAction : uint8_t {
  SCRAM = 0,  ///< trip SCRAM: every heater off, latched until reset
  /// Keep only that zone's heaters at 0, as long as another live probe can show they really are
  /// off (see Controller::lost_zone_witnessed_); trip SCRAM as soon as nothing can.
  STEPPED = 1,
  LINKED_HEATERS = 2,  ///< keep only that zone's heaters at 0 and trust the dimmer, until it reports
};

/// What the optional piezo is allowed to sound for. Each level includes the ones before it.
enum class BuzzerMode : uint8_t { OFF = 0, JOBS = 1, JOBS_SCRAM = 2, ALL = 3 };

/// Result of the heat-based lamp and dimmer checks.
enum class LampFault : uint8_t {
  NONE = 0,
  NO_HEAT = 1,     ///< switching it off changed nothing: lamp blown or unplugged, or channel dead
  CANT_REACH = 2,  ///< it heats, but not enough to reach the target
  STUCK_ON = 3,    ///< its zone kept rising with it commanded off
};

/// Result of the SCRAM relay check (zero-cross pulses at the dimmer).
enum class RelayFault : uint8_t {
  NONE = 0,
  STUCK_CLOSED = 1,   ///< mains at the dimmer with the SCRAM relay off
  NO_MAINS = 2,       ///< no mains at the dimmer with the relay on
  WATCHER_STUCK = 3,  ///< mains at the dimmer with the watcher's relay open
};

}  // namespace esphome::viv_core
