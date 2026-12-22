#pragma once
// Plain types shared by the controller logic. No ESPHome headers: everything in this
// component that doesn't end in "viv_control.*" or "esphome_ports.*" builds and runs on a
// PC, so the unit tests exercise exactly the code the device runs.

#include <cstdint>
#include <initializer_list>
#include <vector>

namespace esphome::viv_core {

/// A set of zones or heaters by number (0-based), of any size: which zones a heater is linked
/// to, or which heaters share a zone.
class IndexSet {
 public:
  IndexSet() = default;
  static IndexSet of(std::initializer_list<int> members) {
    IndexSet s;
    for (const int i : members)
      s.add(i);
    return s;
  }
  /// The set of bits in `mask` (bit i = member i).
  static IndexSet from_mask(uint32_t mask) {
    IndexSet s;
    for (int i = 0; i < 32; i++)
      if ((mask >> i) & 1U)
        s.add(i);
    return s;
  }
  void add(int i) {
    if (i < 0)
      return;
    if (static_cast<size_t>(i) >= this->bits_.size())
      this->bits_.resize(static_cast<size_t>(i) + 1, false);
    this->bits_[static_cast<size_t>(i)] = true;
  }
  bool has(int i) const { return i >= 0 && static_cast<size_t>(i) < this->bits_.size() && this->bits_[i]; }
  /// Members only are stored and the last stored entry is always one, so an empty vector is an
  /// empty set and equal sets compare equal.
  bool empty() const { return this->bits_.empty(); }
  bool intersects(const IndexSet &other) const {
    for (size_t i = 0; i < this->bits_.size(); i++)
      if (this->bits_[i] && other.has(static_cast<int>(i)))
        return true;
    return false;
  }
  bool operator==(const IndexSet &other) const = default;
  /// A number that's the same for the same set, for storing what a heater was tuned with.
  uint32_t fingerprint() const {
    uint32_t h = 2166136261U;  // FNV-1a over the members
    for (size_t i = 0; i < this->bits_.size(); i++) {
      if (!this->bits_[i])
        continue;
      h ^= static_cast<uint32_t>(i) + 1U;
      h *= 16777619U;
    }
    return h;
  }

 private:
  std::vector<bool> bits_;
};

enum class HeaterMode : uint8_t { OFF = 0, AUTO = 1, MANUAL = 2 };

/// What a heater regulates on when it's linked to more than one zone.
enum class Aggregate : uint8_t { AVERAGE = 0, COOLEST = 1, HOTTEST = 2 };

enum class AuxMode : uint8_t { OFF = 0, ON = 1, JOBS = 2 };

/// "Manual relay test" (Tests page): hold the SCRAM relay for checking it by hand. Heaters are
/// held at 0 and the aux relays open while it's on; ends itself after RELAY_TEST_MAX_MS.
enum class RelayTest : uint8_t {
  AUTOMATIC = 0,    ///< normal control
  HELD_OPEN = 1,    ///< relay open: the dimmer must have no mains
  HELD_CLOSED = 2,  ///< relay closed, outputs at 0: the dimmer must have mains
};

/// What a welded SCRAM relay (stuck closed) does. Order matters: it matches the "Welded SCRAM
/// relay" select in packages/controller/tests.yaml.
enum class WeldPolicy : uint8_t {
  KEEP_HEATING = 0,  ///< alarm; heating and aux carry on under normal control
  STOP = 1,          ///< alarm; heaters held at 0 and aux relays open until the relay is replaced
};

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
