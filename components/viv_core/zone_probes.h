#pragma once
// A zone's probes, as one zone: what its heating follows, what trips SCRAM, and what happens when
// one of several stops reporting (pure C++, unit-tested).
//
// By default the heating and SCRAM both follow the hottest probe. When a probe is lost (silent, or
// stuck at one value), the ones left stand in for it, with an alarm, if they can: if the lost one
// hasn't been more than `gap` hotter than a probe that's still live, at any time in the last 24 h
// of readings. Otherwise the zone itself is lost: nothing left could see the hot spot overheat.
// The day matters: at night, lamps off, a basking spot and a cool end read much the same.

#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "timing.h"

namespace esphome::viv_core {

static constexpr size_t MAX_ZONE_PROBES = 8;
static constexpr float PROBE_GAP_DEFAULT = 5.0f;
static constexpr float PROBE_GAP_MIN = 1.0f;
static constexpr float PROBE_GAP_MAX = 20.0f;

/// Probe readings outside this range are ignored (a probe that's misread, not a temperature).
static constexpr float PROBE_VALID_MIN = -20.0f;
static constexpr float PROBE_VALID_MAX = 90.0f;

/// A stuck probe: its heaters' combined output swung by more than this while it didn't change.
static constexpr float STUCK_POWER_SWING = 0.3f;

/// Which of a zone's probes something follows. Stored in flash: don't renumber.
enum class ProbePick : uint8_t { HOTTEST = 0, COOLEST = 1, AVERAGE = 2, ONE = 3 };

struct ProbeChoice {
  ProbePick pick{ProbePick::HOTTEST};
  uint8_t address{0};  ///< for ONE; while that probe is lost, the hottest of the rest is used
  bool operator==(const ProbeChoice &) const = default;
};

/// What losing one of several probes does. Stored in flash: don't renumber.
enum class LostOne : uint8_t {
  STAND_IN = 0,  ///< alarm; the others stand in for it, if they're within the gap
  STOP = 1,      ///< alarm, and the whole zone counts as lost
};

struct ProbeRules {
  ProbeChoice heat;   ///< the temperature the heating holds
  ProbeChoice scram;  ///< the temperature compared with the zone's max and SCRAM's trip point
  LostOne lost{LostOne::STAND_IN};
  float gap{PROBE_GAP_DEFAULT};  ///< °C
  bool operator==(const ProbeRules &) const = default;
};

/// A probe that reports the same value for an hour while its heaters swing can't be real.
class StuckProbe {
 public:
  enum class Change : uint8_t { NONE, STUCK, UNSTUCK };
  /// `power` = combined output of the active heaters linked to the zone.
  Change update(float temp, float power, uint32_t now, const Timing &t);
  bool stuck() const { return this->stuck_; }
  /// Its calibration changed: the same reading is now called `value`.
  void recalibrated(float value) { this->value_ = value; }

 protected:
  float value_{NAN};
  uint32_t since_{0};
  float power_min_{0.0f};
  float power_max_{0.0f};
  bool stuck_{false};
};

/// The most a value has been over the last 24 h it was ticked (time it wasn't doesn't count, so what's
/// known about a lost probe doesn't fade while it's lost).
class DayMax {
 public:
  /// Time passes: call often while it could be sampled.
  void tick(uint32_t now);
  void sample(float v);
  float max() const;  ///< NAN if never sampled
  /// Adds `v` to everything sampled.
  void shift(float v);
  void seed(float v);

 protected:
  static constexpr int HOURS = 24;
  std::array<int16_t, HOURS> hour_{};  ///< tenths, valid where the bit in used_ is set
  uint32_t used_{0};
  int at_{0};
  bool started_{false};
  uint32_t hour_since_{0};
  uint32_t last_{0};
};

/// The zone as the rest of the controller sees it.
struct ZoneNow {
  bool fresh{false};        ///< can be controlled: its probes report, or others stand in for the lost
  bool standing_in{false};  ///< fresh, with a probe lost
  float heat{NAN};          ///< the temperature the heating follows
  float scram{NAN};         ///< the one max and SCRAM follow
  float humidity{NAN};      ///< the chosen probe's, or the average
  uint32_t live{0};         ///< bit i: probe i (in address order given) is live
};

class ZoneProbes {
 public:
  /// The zone's probes, by address. One it already had keeps its readings; a new one is lost
  /// until it reports. Returns the ones added.
  std::vector<uint8_t> set(const std::vector<uint8_t> &addresses);
  size_t size() const { return this->probes_.size(); }
  uint8_t address(size_t i) const { return this->probes_[i].address; }
  /// A probe's answer. False if it isn't one of this zone's.
  bool reading(uint8_t address, float temp, float humidity, uint32_t now);
  /// Probe `address`'s calibration changed by `by` °C: its last reading, and how far it has been from
  /// the others, move with it, so nothing takes the change for the zone heating or the probe coming
  /// back to life. False if it isn't one of this zone's.
  bool recalibrate(uint8_t address, float by);
  /// Works out now() and keeps the gaps between the probes up to date. Call often.
  void refresh(const ProbeRules &rules, uint32_t now, const Timing &t);
  const ZoneNow &now() const { return this->now_; }

  bool live(size_t i) const { return i < this->probes_.size() && ((this->now_.live >> i) & 1U) != 0; }
  bool stuck(size_t i) const { return this->probes_[i].stuck.stuck(); }
  float temp(size_t i) const { return this->live(i) ? this->probes_[i].temp : NAN; }
  float humidity(size_t i) const { return this->live(i) ? this->probes_[i].humidity : NAN; }
  /// The probe that keeps the zone from being fresh ("probe", or "probe 3" if there are several).
  std::string lost_name() const;
  /// What a probe is called in messages: "probe", or "probe 3" if there are several.
  std::string name(size_t i) const;
  /// The addresses of lost probes that others stand in for.
  std::vector<uint8_t> stood_in() const;
  StuckProbe::Change check_stuck(size_t i, float power, uint32_t now, const Timing &t);

  /// How much hotter probe i has been than probe k in the last day (NAN if not known); and the
  /// same put back after a restart, in case one of them is already lost.
  float hotter_by(size_t i, size_t k) const { return this->gaps_[i][k].max(); }
  void seed_hotter_by(size_t i, size_t k, float v) { this->gaps_[i][k].seed(v); }

 protected:
  struct Probe {
    uint8_t address{0};
    float temp{NAN};
    float humidity{NAN};
    bool heard{false};
    bool changed{false};  ///< its reading has changed since the gaps were last measured
    uint32_t last_ok{0};
    StuckProbe stuck;
  };
  void expire_(uint32_t now, const Timing &t);
  bool covered_(size_t lost, float gap) const;
  float pick_(const ProbeChoice &c, float Probe::*value) const;
  float average_(float Probe::*value) const;
  float extreme_(float Probe::*value, bool hottest) const;
  void track_gaps_(uint32_t now);

  std::vector<Probe> probes_;
  std::vector<std::vector<DayMax>> gaps_;  ///< [i][k]: how much hotter i is than k
  ZoneNow now_;
  int lost_{-1};  ///< the probe that keeps the zone from being fresh
};

/// Why `r` can't be the rules of a zone with probes `addresses` ("" if it can).
std::string check_probe_rules(const ProbeRules &r, const std::vector<uint8_t> &addresses);

}  // namespace esphome::viv_core
