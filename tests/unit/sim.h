#pragma once
// A simulated vivarium for the controller tests: lamps heat zones (each zone settles at
// room + 25 C x lamp power, with a 60 s time constant), a simple PI loop stands in for ESPHome's
// PID climate, and the relays, watcher and zero-cross detector behave like the real ones.

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "controller.h"
#include "power_curve.h"

namespace sim {

using namespace esphome::viv_core;

/// Stands in for ESPHome's PID climate (heat only, PI, with a relay autotuner).
class FakePid : public PidPort {
 public:
  FakePid(Controller *&ctl, int heater) : ctl_(ctl), heater_(heater) {}
  float kp() const override { return this->kp_; }
  float ki() const override { return this->ki_; }
  float target() const override { return this->target_; }
  void set_gains(float kp, float ki) override {
    this->kp_ = kp;
    this->ki_ = ki;
  }
  void set_target(float target) override { this->target_ = target; }
  void reset_integral() override { this->integral_ = 0.0f; }
  void set_integral(float value) override { this->integral_ = value; }
  void start_autotune(float, float positive, float negative) override {
    this->tuning_ = true;
    this->positive_ = positive;
    this->negative_ = negative;
    this->crossings_ = 0;
    this->autotunes++;
  }
  void stop_autotune() override { this->tuning_ = false; }
  void feed(float t) override {
    float out = 0.0f;
    if (!std::isnan(t) && !std::isnan(this->target_)) {
      const float e = this->target_ - t;
      if (this->tuning_) {
        const bool above = t > this->target_;
        if (above != this->was_above_)
          this->crossings_++;
        this->was_above_ = above;
        out = above ? this->negative_ : this->positive_;
        if (this->crossings_ >= 8) {  // done: leaves Ziegler-Nichols PID gains on the PID
          this->tuning_ = false;
          this->kp_ = 0.2f;
          this->ki_ = 0.002f;
        }
      } else {
        this->integral_ = std::clamp(this->integral_ + this->ki_ * e * 2.0f, 0.0f, 1.0f);
        out = std::clamp(this->kp_ * e + this->integral_, 0.0f, 1.0f);
      }
    }
    this->ctl_->set_demand(this->heater_, out);
  }

  int autotunes{0};

 protected:
  Controller *&ctl_;
  int heater_;
  float kp_{0.07f};
  float ki_{0.0001f};
  float target_{NAN};
  float integral_{0.0f};
  bool tuning_{false};
  bool was_above_{false};
  int crossings_{0};
  float positive_{1.0f};
  float negative_{0.0f};
};

class Vivarium : public ControllerIo {
 public:
  // The standard controller; any other size can be built with the second constructor.
  static constexpr int ZONES = 3;
  static constexpr int HEATERS = 4;
  static constexpr int AUX = 4;
  static constexpr float ROOM = 20.0f;
  static constexpr float LAMP_RISE = 25.0f;
  static constexpr float TAU_S = 60.0f;

  explicit Vivarium(const Timing &t = Timing()) : Vivarium(ZONES, HEATERS, AUX, t) {}

  /// Heater z heats zone z, for every zone that has a heater of the same number.
  Vivarium(int zones, int heaters, int aux_relays, const Timing &t = Timing())
      : nz_(zones), nh_(heaters), naux_(aux_relays) {
    for (int h = 0; h < heaters; h++)
      this->pids.emplace_back(this->ctl_ptr_, h);
    this->ctl = new Controller(zones, heaters, aux_relays, *this, t);
    this->ctl_ptr_ = this->ctl;
    this->temp.assign(zones, 22.0f);
    this->probe_ok.assign(zones, true);
    this->stuck_probe.assign(zones, false);
    this->setting.assign(heaters, 0.0f);
    this->blown.assign(heaters, false);
    this->shorted.assign(heaters, false);
    this->aux.assign(aux_relays, false);
    this->in.zones.resize(zones);
    this->in.heaters.resize(heaters);
    this->in.aux_modes.assign(aux_relays, AuxMode::JOBS);
    this->in.aux_job_demand.assign(aux_relays, false);
    for (int z = 0; z < zones; z++) {
      this->in.zones[z].id = static_cast<uint16_t>(z + 1);
      this->in.zones[z].probes = {static_cast<uint8_t>(z + 1)};
      this->in.zones[z].name = "Zone " + std::to_string(z + 1);
      this->in.zones[z].min = 18.0f;
      this->in.zones[z].max = 45.0f;
      this->in.zones[z].scheduled = 30.0f;
    }
    for (int z = 0; z < std::min(zones, heaters); z++) {
      this->in.heaters[z].mode = HeaterMode::AUTO;
      this->in.heaters[z].links = IndexSet::of({z});  // heater z heats zone z
      this->in.heaters[z].kp = 0.07f;
      this->in.heaters[z].ki = 0.0001f;
    }
    this->in.time_valid = true;
    this->in.utc_day = 20000;
    this->in.minute_of_day = 600.0f;
    this->in.scheduled_at = [this](int z, float) { return this->in.zones[z].scheduled; };
    this->ctl->begin(0, this->stored);
  }
  ~Vivarium() override { delete this->ctl; }
  Vivarium(const Vivarium &) = delete;
  Vivarium &operator=(const Vivarium &) = delete;

  /// Runs the controller for `seconds` of simulated time (100 ms loop, 1 s plant steps).
  void run(float seconds) {
    const uint32_t end = this->now + static_cast<uint32_t>(seconds * 1000.0f);
    while (this->now < end) {
      this->now += 100;
      if (this->now % 1000 == 0)
        this->step_plant_();
      this->in.now = this->now;
      this->in.mains_hz = this->mains_hz_();
      this->in.watcher_ok = this->watcher_closed_();
      for (int z = 0; z < this->nz_; z++) {
        if (this->probe_ok[z] && this->now % 5000 == 0)
          this->report_(this->in.zones[z].probes[0], this->stuck_probe[z] ? 30.0f : this->temp[z]);
      }
      for (const ExtraProbe &p : this->extra)
        if (p.ok && this->now % 5000 == 0)
          this->report_(p.address, this->temp[p.zone] + p.offset);
      this->ctl->loop(this->in);
    }
  }

  /// Adds a zone at the end of the list, as the page does: no heater linked, its probe reporting.
  void add_zone(uint16_t id, const std::string &name, uint8_t probe) {
    ZoneInput z;
    z.id = id;
    z.probes = {probe};
    z.name = name;
    z.min = 18.0f;
    z.max = 45.0f;
    z.scheduled = 30.0f;
    this->in.zones.push_back(z);
    this->temp.push_back(22.0f);
    this->probe_ok.push_back(true);
    this->stuck_probe.push_back(false);
    this->nz_++;
  }

  /// Another probe in zone `z`, always `offset` °C away from the first one's spot.
  struct ExtraProbe {
    int zone;
    uint8_t address;
    float offset;
    bool ok{true};
  };
  void add_probe(int z, uint8_t address, float offset) {
    this->in.zones[z].probes.push_back(address);
    this->extra.push_back({z, address, offset});
  }

  /// Removes the zone at position `z`, as the page does: the controller is told first, then the
  /// zone and every heater's link to it go, and the links to later zones move up one.
  void remove_zone(int z) {
    this->ctl->removing_zone(this->in.zones[z].id);
    for (auto &h : this->in.heaters) {
      IndexSet links;
      for (int k = 0; k < this->nz_; k++)
        if (k != z && h.links.has(k))
          links.add(k < z ? k : k - 1);
      h.links = links;
    }
    this->in.zones.erase(this->in.zones.begin() + z);
    this->temp.erase(this->temp.begin() + z);
    this->probe_ok.erase(this->probe_ok.begin() + z);
    this->stuck_probe.erase(this->stuck_probe.begin() + z);
    this->nz_--;
  }

  /// Runs until `done()` or the limit; returns whether it happened.
  template <typename F>
  bool run_until(F done, float limit_s) {
    for (float t = 0; t < limit_s; t += 1.0f) {
      this->run(1.0f);
      if (done())
        return true;
    }
    return false;
  }

  bool logged(const std::string &part) const {
    return std::any_of(this->events.begin(), this->events.end(),
                       [&](const std::string &e) { return e.find(part) != std::string::npos; });
  }

  // ControllerIo
  void set_dimmer(int h, float value) override { this->setting[h] = value; }
  void set_scram_relay(bool on) override { this->relay = on; }
  void set_watcher_test(bool on) override { this->watcher_test = on; }
  void set_aux(int a, bool on) override { this->aux[a] = on; }
  void play(const std::string &tune) override {
    this->tunes.push_back(tune);
    this->playing = true;
  }
  void stop_sound() override { this->playing = false; }
  bool sound_playing() const override { return this->playing; }
  void event(const std::string &text) override { this->events.push_back(text); }
  void scram_reason(const std::string &text) override { this->reason = text; }
  void store_gains(int h, float kp, float ki) override {
    this->in.heaters[h].kp = kp;
    this->in.heaters[h].ki = ki;
  }
  void save() override {
    this->stored = this->ctl->persistent();
    this->saves++;
  }
  PidPort &pid(int h) override { return this->pids[h]; }

  // What the test can see and change
  Controller *ctl{nullptr};
  Inputs in;
  Persistent stored;
  uint32_t now{0};
  std::vector<float> temp;
  std::vector<ExtraProbe> extra;
  std::vector<bool> probe_ok;
  std::vector<bool> stuck_probe;
  std::vector<float> setting;
  std::vector<bool> blown;
  std::vector<bool> shorted;
  std::vector<bool> aux;
  std::vector<FakePid> pids;
  std::vector<std::string> events;
  std::vector<std::string> tunes;
  std::string reason;
  bool relay{false};
  bool watcher_test{false};
  bool watcher_fitted_hw{false};  ///< a watcher is wired in series
  bool watcher_cut{false};        ///< the watcher has cut power on its own
  bool watcher_welded{false};     ///< its relay is stuck closed
  bool relay_welded{false};
  bool playing{false};
  int saves{0};

 protected:
  void report_(uint8_t address, float t) {
    this->ctl->probe_reading(address, roundf(t * 10.0f) / 10.0f, 60.0f, this->now);
  }
  bool watcher_closed_() const {
    if (!this->watcher_fitted_hw)
      return false;
    return !this->watcher_cut && !this->watcher_test;
  }
  bool mains_at_dimmer_() const {
    const bool scram = this->relay || this->relay_welded;
    const bool watcher = !this->watcher_fitted_hw || this->watcher_closed_() || this->watcher_welded;
    return scram && watcher;
  }
  float mains_hz_() const { return this->mains_at_dimmer_() ? 100.0f : 0.0f; }
  void step_plant_() {
    std::vector<float> power(this->nz_, 0.0f);
    for (int h = 0; h < this->nh_; h++) {
      float p = power_at_setting(this->setting[h]);
      if (this->blown[h])
        p = 0.0f;
      if (this->shorted[h])
        p = 1.0f;
      if (!this->mains_at_dimmer_())
        p = 0.0f;
      for (int z = 0; z < this->nz_; z++)
        if (linked_to(this->in.heaters[h].links, z))
          power[z] += p;
    }
    for (int z = 0; z < this->nz_; z++)
      this->temp[z] += (ROOM + LAMP_RISE * std::min(power[z], 1.5f) - this->temp[z]) / TAU_S;
  }

  int nz_;
  int nh_;
  int naux_;
  Controller *ctl_ptr_{nullptr};
};

}  // namespace sim
