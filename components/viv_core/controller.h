#pragma once
// The vivarium controller: zones (probes) and heaters (dimmer channels), linked any-to-any.
//
//   Zone     = one or more probes (temperature/humidity), with a scheduled target, min and max.
//              zone_probes.h makes one zone of them. Zones are the user's list: added and removed
//              at run time, each with a stable id (Inputs).
//   Heater M = dimmer channel M. Each heater can be linked to any set of zones.
//   A heater in Auto regulates on the average / coolest / hottest of its linked zones.
//   Max limit: linked heaters throttle to 0 over the last 1 C below max.
//   Min limit: linked heaters in Auto go to full output until min + 0.5 C.
//   Aux relays are fed through SCRAM too, so they can switch heat: each closes only once SCRAM
//   has closed and settled, and opens before it does.
//   SCRAM: any zone reaching max + margin, a runaway or the watcher cuts all heater power and
//   latches until reset. So does a probe lost (or stuck) for 5 min on a zone an active heater
//   uses, unless "lost probe" is set to hold only that zone's heaters off (Stepped: only while
//   another live probe can show they really are off).
//
// Pure logic: the outside world comes in through Inputs and goes out through ControllerIo.

#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "buzzer_policy.h"
#include "calibration.h"
#include "cron.h"
#include "lamp_check.h"
#include "output_stage.h"
#include "ports.h"
#include "relay_check.h"
#include "self_tune.h"
#include "timing.h"
#include "types.h"
#include "zone_guard.h"
#include "zone_math.h"
#include "zone_probes.h"

namespace esphome::viv_core {

/// Kept across reboots.
struct Persistent {
  bool scram_latched{false};
  bool rtc_ever_set{false};       ///< the battery-backed clock has been set from network time
  std::vector<TuneRecord> tuned;  ///< one per heater (sized at begin())
};

struct ZoneInput {
  uint16_t id{0};               ///< stable id; 0 = position + 1 (a fixed list)
  std::vector<uint8_t> probes;  ///< its probes' Modbus addresses: one added is lost until it reports
  ProbeRules rules;             ///< what the heating and SCRAM follow, and what losing one does
  std::string name;             ///< for messages; "" = "Zone <id>"
  float min{NAN};
  float max{NAN};
  float scheduled{NAN};  ///< target from the schedule now, NAN if none
};

struct HeaterInput {
  HeaterMode mode{HeaterMode::OFF};
  Aggregate regulate{Aggregate::HOTTEST};
  IndexSet links;
  float manual{0.0f};  ///< 0..1
  float kp{NAN};       ///< stored PI gains (settings)
  float ki{NAN};
};

/// The Tests settings. A NAN number keeps the built-in (or YAML timing:) value; values outside
/// the ranges below are clamped to them.
struct TestSettings {
  bool lamp_check{true};
  WeldPolicy weld{WeldPolicy::KEEP_HEATING};
  RelayTest relay_test{RelayTest::AUTOMATIC};
  float lamp_watch_min{NAN};   ///< 5–120
  float lamp_off_min{NAN};     ///< 2–15
  float lamp_retry_h{NAN};     ///< 1–24
  float lamp_shortfall{NAN};   ///< 0.5–3 °C
  float runaway_min{NAN};      ///< 2–30
  float runaway_rise{NAN};     ///< 1–5 °C
  float probe_stuck_min{NAN};  ///< 15–240
  float probe_lost_min{NAN};   ///< 1–30
};

struct Inputs {
  uint32_t now{0};
  /// The zones, in list order. When the list changes (a zone added, removed or moved), the
  /// controller follows it on its next loop, keeping each zone's state by id (see loop()).
  std::vector<ZoneInput> zones;
  std::vector<HeaterInput> heaters;
  std::vector<AuxMode> aux_modes;
  std::vector<bool> aux_job_demand;
  float scram_margin{10.0f};
  LostProbeAction lost_probe{LostProbeAction::SCRAM};
  bool auto_tune{true};
  // Clock
  bool time_valid{false};
  long utc_day{-1};
  float minute_of_day{NAN};
  CalendarTime when;  ///< local time, for the self-test schedule
  TestSettings tests;
  /// Scheduled target of zone z at a (fractional) minute of the day.
  std::function<float(int, float)> scheduled_at;
  // Hardware feedback
  bool watcher_fitted{false};
  bool watcher_ok{false};
  bool watcher_behind{false};     ///< the watcher hasn't taken the latest settings (watch_sync.h)
  bool watcher_wire_down{false};  ///< its wire is failing: Wi-Fi stands in (link_health.h)
  bool watcher_lost{false};       ///< neither gets through
  float mains_hz{NAN};            ///< zero-cross pulse rate at the dimmer, NAN if unknown
  BuzzerMode buzzer{BuzzerMode::OFF};
  std::string job_faults;  ///< jobs whose Home Assistant device didn't respond, "" if none
};

class Controller {
 public:
  /// `zones` zones numbered 1..zones to start with; the zones in Inputs replace them.
  Controller(int zones, int heaters, int aux, ControllerIo &io, const Timing &timing = Timing());

  /// Call once at boot with the stored state.
  void begin(uint32_t now, const Persistent &stored);
  const Persistent &persistent() const { return this->persist_; }

  /// The probe at `address` answered (what it read, before its correction). Ignored if it's no zone's.
  void probe_reading(uint8_t address, float temp, float humidity, uint32_t now);
  /// What's added to every reading of the probe at `address` from now on.
  void set_probe_offset(uint8_t address, const ProbeOffset &offset);
  /// Zone `id` is about to be removed: every heater linked to it goes to 0 now, before its links
  /// are dropped. (The next loop forgets the zone once Inputs no longer has it.)
  void removing_zone(uint16_t id);
  /// A PID reported a new demand (0..1).
  void set_demand(int heater, float demand);
  /// Runs whichever control steps are due. Call from every main-loop iteration. First it follows
  /// any change to the zone list (sync_zones_).
  void loop(const Inputs &in);

  // --- Control steps (public so tests can drive them directly) ---
  void step_targets(const Inputs &in);     ///< every 30 s
  void step_self_tune(const Inputs &in);   ///< every 10 s
  void step_regulation(const Inputs &in);  ///< every 2 s
  void step_outputs(const Inputs &in);     ///< every 500 ms
  void step_supervisor(const Inputs &in);  ///< every 1 s
  void step_aux(const Inputs &in);         ///< every 1 s
  /// Aux relay `a` is wanted on (mode On, or Jobs with a job asking for it).
  static bool aux_wanted(const Inputs &in, int a);
  /// Any aux relay is wanted on.
  static bool aux_wanted(const Inputs &in);

  // --- Commands ---
  /// Cut all heater power at once and latch until reset.
  void trip(const std::string &reason);
  void reset_scram();
  void request_self_test() { this->proof_.request(); }
  /// "Self-test schedule" (cron, e.g. "0 12 * * *"). If it can't be parsed the last good one stays
  /// in use and an alarm says why. Returns whether it was accepted.
  bool set_test_schedule(const std::string &cron) { return this->test_schedule_.parse(cron); }
  const Cron &test_schedule() const { return this->test_schedule_; }
  void request_retune(int heater);
  void silence_buzzer();
  /// Plays a tune if the buzzer's fitted and SCRAM isn't sounding. Returns false if not.
  bool play_if_allowed(const std::string &tune, BuzzerMode mode);
  /// Network time arrived: checks whether the battery-backed clock kept time while off.
  void network_time_synced();
  void set_clock_ok_at_boot(bool ok) { this->clock_ok_at_boot_ = ok; }

  // --- State, for entities and jobs ---
  int zones() const { return static_cast<int>(this->zs_.size()); }
  int heaters() const { return this->nh_; }
  uint16_t zone_id(int zone) const { return this->zs_[zone].id; }
  /// Position of zone `id`, or -1.
  int zone_index(uint16_t id) const;
  /// Zone `zone` can be controlled: its probes report, or others stand in for a lost one.
  bool zone_fresh(int zone) const { return this->zs_[zone].probes.now().fresh; }
  /// Any of its probes is stuck at one value.
  bool zone_stuck(int zone) const;
  /// The zone's probes: each one's reading, and what they add up to.
  const ZoneProbes &zone_probes(int zone) const { return this->zs_[zone].probes; }
  /// How far apart zone `id`'s probes have been, from before a restart.
  ZoneProbes *zone_probes_by_id(uint16_t id);
  bool zone_below_min(int zone) const;
  bool zone_at_max(int zone) const;
  bool zone_in_use(int zone) const { return this->zs_[zone].in_use; }
  float zone_target(int zone) const { return this->zs_[zone].target; }
  float applied(int heater) const { return this->hs_[heater].out.applied(); }
  bool tuning(int heater) const { return this->hs_[heater].tuning; }
  LampFault lamp_fault(int heater) const { return this->hs_[heater].lamp.fault(); }
  /// The name heater `h` goes by in messages and alarms ("Heater <h + 1>" until it's given one).
  void set_heater_name(int h, const std::string &name);
  const std::string &heater_name(int h) const { return this->hs_[h].name; }
  bool no_zone_linked(int heater) const;
  RelayFault relay_fault() const { return this->relay_.fault(); }
  /// The manual relay test ran its maximum time and has stopped: set "Manual relay test" back
  /// to automatic.
  bool relay_test_timed_out() const { return this->relay_test_timed_out_; }
  bool scram_closed() const { return this->scram_closed_; }
  bool scram_latched() const { return this->persist_.scram_latched; }
  const std::string &scram_reason() const { return this->scram_reason_; }
  bool clock_battery_fault() const { return this->clock_battery_fault_; }
  bool any_alarm() const { return !this->alarms_.empty(); }
  /// What's wrong, "; "-separated ("" if nothing).
  const std::string &alarms() const { return this->alarms_; }
  /// Results of the self-tests, "All OK" if none failed.
  std::string self_test_summary() const;
  const Timing &timing() const { return this->t_; }

 protected:
  void log_(const std::string &text) { this->io_.event(text); }
  /// One zone's state, kept by id while the list changes.
  struct Zone {
    uint16_t id{0};
    std::string name;
    ZoneProbes probes;
    uint32_t live_checked{0};  ///< its live probes when the lamps were last checked
    ZoneGuard guard;
    float target{NAN};
    ZoneInput last_in;
    bool in_use{true};  ///< a heater that isn't Off heats it
  };
  /// One heater's state.
  struct Heater {
    explicit Heater(int h) : lamp(h), name("Dimmer " + std::to_string(h + 1)) {}
    OutputStage out;
    LampCheck lamp;
    std::string name;
    float demand{0.0f};
    float reg_target{NAN};  ///< what it regulates to
    float reg_temp{NAN};
    float applied_kp{-1.0f};  ///< gains last written to its PID, < 0 = not yet
    float applied_ki{-1.0f};
    float freeze{-1.0f};  ///< held output while a zone-sharing heater self-tunes, < 0 = no
    float freeze_target{NAN};
    bool tuning{false};
    bool tune_request{false};
    uint32_t tune_start_ms{0};
    uint32_t tune_hold_since{0};
    float tune_start_power{0.0f};
    IndexSet tune_peers;  ///< held for its test
    float hold_power{-1.0f};
    HeaterMode last_mode{HeaterMode::OFF};
    IndexSet last_links;
  };
  void sync_zones_(const Inputs &in);
  bool any_tuning_() const;
  bool zones_match_(const Inputs &in) const;
  static std::string zone_label_(uint16_t id, const std::string &name);
  void follow_probes_(Zone &z, const ZoneInput &zi);
  void refresh_zones_(const Inputs &in);
  bool probes_changed_(const Inputs &in, int h) const;
  static uint16_t input_id_(const Inputs &in, int z);
  /// Heater h's links as a fingerprint of zone ids (TuneRecord::links): it changes only when the
  /// zones it heats do. For zones 1..N it's the number firmware with fixed zones stored.
  uint32_t links_key_(const Inputs &in, int h) const;
  bool heater_power_ok_(uint32_t now) const;
  std::vector<ZoneReading> readings_(const Inputs &in) const;
  std::vector<IndexSet> links_(const Inputs &in) const;
  std::vector<HeaterMode> modes_(const Inputs &in) const;
  void apply_gains_(int h, const HeaterInput &hi, const std::vector<IndexSet> &links,
                    const std::vector<HeaterMode> &modes);
  void track_integral_(int h, bool is_auto, const Regulated &r);
  void finish_tunes_(const Inputs &in);
  void start_tune_if_due_(const Inputs &in);
  bool track_hold_(const Inputs &in, int h);
  void start_tune_(const Inputs &in, int h, const IndexSet &peers, const char *why);
  ZoneState zone_state_(const Inputs &in, int z) const;
  void guard_zones_(const Inputs &in);
  void check_lamps_(const Inputs &in);
  bool peer_lamp_check_(const Inputs &in, int h) const;
  void check_stuck_probes_(const Inputs &in);
  void record_tune_(const Inputs &in, int h);
  void end_tune_(int h);
  bool held_target_moved_() const;
  void stop_tune_if_overtaken_(const Inputs &in, int h);
  void stop_tune_(int h, const char *why);
  void cut_power_();
  void set_reason_(const std::string &reason);
  void follow_watcher_(const Inputs &in, bool manual);
  void set_relay_(bool on);
  void set_aux_(int a, bool on);
  bool any_aux_closed_() const;
  void close_scram_if_safe_(const Inputs &in);
  /// The manual relay test is holding the relay (it's set, and hasn't timed out).
  bool manual_relay_(const Inputs &in) const;
  void track_relay_test_(const Inputs &in);
  void hold_relay_for_test_(const Inputs &in);
  void run_proof_test_(const Inputs &in);
  void update_alarms_(const Inputs &in);
  void device_alarms_(const Inputs &in, std::vector<std::string> &items) const;
  void watcher_alarms_(const Inputs &in, std::vector<std::string> &items) const;
  void zone_alarms_(const Inputs &in, int z, std::vector<std::string> &items) const;
  bool lost_zone_witnessed_(const Inputs &in, int zone) const;
  bool zone_heaters_off_(const Inputs &in, int z) const;
  bool links_reporting_(const Inputs &in, int h) const;

  const int nh_;
  const int naux_;
  ControllerIo &io_;
  const Timing base_;  ///< built-in or YAML timing:
  Timing t_;           ///< base_ with the Tests settings applied (each supervisor step)
  WeldPolicy weld_{WeldPolicy::KEEP_HEATING};
  void apply_test_settings_(const TestSettings &s);
  Persistent persist_;

  uint32_t boot_ms_{0};
  bool started_{false};
  struct Cadence {
    uint32_t period;
    uint32_t last{0};
    bool ran{false};
    bool due(uint32_t now) {
      if (this->ran && now - this->last < this->period)
        return false;
      this->ran = true;
      this->last = now;
      return true;
    }
  };
  Cadence targets_every_{30 * SECOND_MS};
  Cadence tune_every_{10 * SECOND_MS};
  Cadence regulate_every_{2 * SECOND_MS};
  Cadence outputs_every_{500};
  Cadence supervise_every_{SECOND_MS};

  // Zones, in the order of Inputs::zones
  std::vector<Zone> zs_;
  std::map<uint8_t, ProbeOffset> offsets_;  ///< by probe address; none: 0

  // Heaters
  std::vector<Heater> hs_;

  // SCRAM and the relays
  bool scram_closed_{false};
  bool relay_on_{false};
  bool watcher_test_{false};
  bool watcher_opened_{false};   ///< power is off because the watcher opened: it may only be restarting
  bool watcher_opens_{false};    ///< watcher_open_ms_ is set
  uint32_t watcher_open_ms_{0};  ///< when it last did
  uint32_t scram_close_ms_{0};
  uint32_t relay_test_since_{0};  ///< when the manual relay test started; 0 when not running
  bool relay_test_timed_out_{false};
  std::string scram_reason_;
  RelayMonitor relay_;
  ProofTest proof_;
  std::vector<int8_t> aux_state_;  ///< -1 unknown

  // Clock, alarms, buzzer
  bool clock_ok_at_boot_{true};
  bool clock_battery_fault_{false};
  Cron test_schedule_;
  std::string alarms_;
  std::string alarms_logged_;  ///< since they were last all clear
  BuzzerPolicy buzzer_;
};

}  // namespace esphome::viv_core
