#pragma once
// ESPHome side of the vivarium controller: reads the entities into Controller::Inputs, applies
// what the controller decides to the hardware, and publishes its state. All the decisions live
// in controller.cpp and the modules it uses.

#include "esphome/core/defines.h"

#include <array>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/number/number.h"
#include "esphome/components/output/float_output.h"
#include "esphome/components/pid/pid_climate.h"
#include "esphome/components/viv_schedule/viv_schedule.h"
#include "esphome/components/rtttl/rtttl.h"
#include "esphome/components/select/select.h"
#include "esphome/components/text/text.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#ifdef USE_API
#include "esphome/components/api/custom_api_device.h"
#endif

#include "esphome/components/viv_core/controller.h"
#include "esphome/components/viv_core/probe_poll.h"
#include "probe_bus.h"
#include "kept_settings.h"
#include "probe_gaps.h"
#include "zero_cross.h"

namespace esphome {
namespace viv_control {

// The controller logic this component wires up (components/viv_core).
using namespace viv_core;  // NOLINT(google-build-using-namespace)

class VivControl;

/// Receives a heater's PID output: what the PID asks for, before the output stage.
class DemandOutput : public output::FloatOutput {
 public:
  void set_parent(VivControl *parent, int heater) {
    this->parent_ = parent;
    this->heater_ = heater;
  }

 protected:
  void write_state(float state) override;
  VivControl *parent_{nullptr};
  int heater_{0};
};

/// Buttons the controller provides.
class VivButton : public button::Button {
 public:
  enum Kind : uint8_t { SCRAM_RESET, SCRAM_TEST, SELF_TEST, SILENCE_BUZZER, TEST_BUZZER, RETUNE };
  void set_parent(VivControl *parent, Kind kind, int index = 0) {
    this->parent_ = parent;
    this->kind_ = kind;
    this->index_ = index;
  }

 protected:
  void press_action() override;
  VivControl *parent_{nullptr};
  Kind kind_{SCRAM_RESET};
  int index_{0};
};

/// One heater's ESPHome PID climate, as the controller sees it.
class PidAdapter : public PidPort {
 public:
  PidAdapter(pid::PIDClimate *pid, sensor::Sensor *input) : pid_(pid), input_(input) {}
  float kp() const override { return this->pid_->get_kp(); }
  float ki() const override { return this->pid_->get_ki(); }
  /// The climate entity can be turned off in Home Assistant: then it has no target, so the
  /// controller sets one, which turns it on again (a dimmer is switched off by its mode).
  float target() const override {
    return this->pid_->mode == climate::CLIMATE_MODE_HEAT ? this->pid_->target_temperature : NAN;
  }
  void set_gains(float kp, float ki) override;
  void set_target(float target) override;
  void reset_integral() override { this->pid_->reset_integral_term(); }
  void set_integral(float value) override { this->pid_->set_starting_integral_term(value); }
  void start_autotune(float noise_band, float positive, float negative) override {
    this->pid_->start_autotune(noise_band, positive, negative);
  }
  void stop_autotune() override { Tuner::stop(this->pid_); }
  void feed(float regulated) override { this->input_->publish_state(regulated); }

 protected:
  /// ESPHome can start an autotune but not stop one, so this drops its tuner.
  struct Tuner : pid::PIDClimate {
    static void stop(pid::PIDClimate *p) { (p->*(&Tuner::autotuner_)).reset(); }
  };
  pid::PIDClimate *pid_;
  sensor::Sensor *input_;
};

struct HeaterEntities {
  pid::PIDClimate *pid{nullptr};
  output::FloatOutput *dimmer{nullptr};
  select::Select *mode{nullptr};
  select::Select *regulate{nullptr};
  number::Number *manual{nullptr};
  number::Number *kp{nullptr};
  number::Number *ki{nullptr};
  sensor::Sensor *regulated{nullptr};
  sensor::Sensor *output{nullptr};
  binary_sensor::BinarySensor *tuning{nullptr};
  binary_sensor::BinarySensor *lamp_fault{nullptr};
  binary_sensor::BinarySensor *cant_reach{nullptr};
  binary_sensor::BinarySensor *no_zone{nullptr};
};

struct AuxEntities {
  switch_::Switch *relay{nullptr};
  select::Select *mode{nullptr};
  binary_sensor::BinarySensor *state{nullptr};
};

class VivControl : public Component,
                   public ControllerIo
#ifdef USE_API
    ,
                   public api::CustomAPIDevice
#endif
{
 public:
  float get_setup_priority() const override { return setup_priority::LATE; }
  void setup() override;
  void loop() override;
  void dump_config() override;

  // --- Configuration (from __init__.py) ---
  void set_schedule(viv_schedule::VivSchedule *s) { this->sched_ = s; }
  void set_clock(time::RealTimeClock *c) { this->clock_ = c; }
  void set_network_time(time::RealTimeClock *c) { this->network_time_ = c; }
  void set_timing(const Timing &t) { this->timing_ = t; }
#ifdef VIV_PROBE_BUS
  void set_probe_bus(ProbeBus *bus) { this->probe_bus_ = bus; }
#endif
  /// A probe answered (or didn't, `a.ok` false): from the probe bus, or a simulation.
  void probe_answer(const viv_core::ProbeAnswer &a, uint32_t now);
  void add_heater(const HeaterEntities &h) { this->heaters_.push_back(h); }
  void add_aux(const AuxEntities &a) { this->aux_.push_back(a); }
  void set_scram_relay(switch_::Switch *s) { this->scram_relay_ = s; }
  void set_scram_margin(number::Number *n) { this->scram_margin_ = n; }
  void set_lost_probe(select::Select *s) { this->lost_probe_ = s; }
  /// "Self-test schedule" (cron text).
  void set_test_schedule(text::Text *t) { this->test_schedule_ = t; }
  /// The Tests settings (packages/controller/tests.yaml); any may be nullptr.
  struct TestEntities {
    switch_::Switch *lamp_check{nullptr};
    select::Select *weld{nullptr};
    select::Select *relay_test{nullptr};
    number::Number *lamp_watch{nullptr};
    number::Number *lamp_off{nullptr};
    number::Number *lamp_retry{nullptr};
    number::Number *lamp_shortfall{nullptr};
    number::Number *runaway_time{nullptr};
    number::Number *runaway_rise{nullptr};
    number::Number *probe_stuck{nullptr};
    number::Number *probe_lost{nullptr};
  };
  void set_test_entities(const TestEntities &e) { this->tests_ = e; }
  void set_auto_tune(switch_::Switch *s) { this->auto_tune_ = s; }
  void set_watcher(switch_::Switch *fitted, binary_sensor::BinarySensor *ok, switch_::Switch *test) {
    this->watcher_fitted_ = fitted;
    this->watcher_ok_ = ok;
    this->watcher_test_ = test;
  }
  void set_buzzer(rtttl::Rtttl *r, select::Select *mode, number::Number *volume) {
    this->rtttl_ = r;
    this->buzzer_mode_ = mode;
    this->buzzer_volume_ = volume;
  }
  void set_zero_cross_pin(int pin) { this->zc_.set_pin(pin); }
  void set_zero_cross_sensor(sensor::Sensor *s) { this->zc_sensor_ = s; }
  /// Tests: mains detection from a simulation instead of the zero-cross pin.
  void set_mains_source(std::function<float()> &&f) { this->mains_source_ = std::move(f); }
  void set_status_sensors(binary_sensor::BinarySensor *scram_tripped, binary_sensor::BinarySensor *heater_power,
                          binary_sensor::BinarySensor *relay_fault, binary_sensor::BinarySensor *clock_battery,
                          binary_sensor::BinarySensor *clock_not_set, binary_sensor::BinarySensor *any_alarm) {
    this->bs_scram_tripped_ = scram_tripped;
    this->bs_heater_power_ = heater_power;
    this->bs_relay_fault_ = relay_fault;
    this->bs_clock_battery_ = clock_battery;
    this->bs_clock_not_set_ = clock_not_set;
    this->bs_any_alarm_ = any_alarm;
  }
  void set_status_texts(text_sensor::TextSensor *self_test, text_sensor::TextSensor *alarms,
                        text_sensor::TextSensor *scram_reason) {
    this->ts_self_test_ = self_test;
    this->ts_alarms_ = alarms;
    this->ts_scram_reason_ = scram_reason;
  }

  Controller &controller() { return *this->ctl_; }
  /// SCRAM from another component (e.g. the controller box over-temperature in viv_box).
  void trip(const std::string &reason) {
    if (this->ctl_ != nullptr)
      this->ctl_->trip(reason);
  }
  void press(VivButton::Kind kind, int index);

  // --- ControllerIo ---
  void set_dimmer(int heater, float setting) override;
  void set_scram_relay(bool on) override;
  void set_watcher_test(bool on) override;
  void set_aux(int aux, bool on) override;
  void play(const std::string &tune) override;
  void stop_sound() override;
  bool sound_playing() const override;
  void event(const std::string &text) override;
  void scram_reason(const std::string &text) override;
  void store_gains(int heater, float kp, float ki) override;
  void save() override;
  PidPort &pid(int heater) override { return *this->pids_[heater]; }

 protected:
  // Home Assistant actions
  void api_play_tune(std::string tune);
  void api_set_dimmer_links(int32_t heater, std::vector<int32_t> zones);

  void restore_settings_();
  void read_inputs_(uint32_t now);
  void update_probe_use_(const Inputs &in);
  void read_zones_(Inputs &in);
  void publish_(uint32_t now);
  void read_time_(Inputs &in);
  void read_tests_(TestSettings &t) const;
  void end_relay_test_if_timed_out_();
  void publish_zones_heaters_(uint32_t now);
  void publish_slow_();
  BuzzerMode buzzer_mode_now_() const;
  static void publish_bs_(binary_sensor::BinarySensor *b, bool v) {
    if (b != nullptr)
      b->publish_state(v);
  }
  void publish_change_(binary_sensor::BinarySensor *b, bool v, const std::string &what);

  std::unique_ptr<Controller> ctl_;
  std::vector<std::unique_ptr<PidAdapter>> pids_;
  Inputs in_;
  Timing timing_;
  Persistent load_();
  void migrate_v1_(Persistent &p);
  bool migrated_{false};
  ESPPreferenceObject pref_;                     // StoredFlags
  std::vector<ESPPreferenceObject> tune_prefs_;  // one TuneRecord per heater

  KeptSettings kept_;
  ProbeGaps gaps_;

  viv_schedule::VivSchedule *sched_{nullptr};
  time::RealTimeClock *clock_{nullptr};
  time::RealTimeClock *network_time_{nullptr};
  std::vector<HeaterEntities> heaters_;
  std::vector<uint8_t> probe_addresses_;  // polled now: every zone's
  std::vector<uint8_t> probe_used_;       // of those, the ones a heater uses
  std::map<uint16_t, bool> zone_fault_;   // by zone id: its probe fault, as last logged
#ifdef VIV_PROBE_BUS
  ProbeBus *probe_bus_{nullptr};
#endif
  std::vector<AuxEntities> aux_;
  switch_::Switch *scram_relay_{nullptr};
  number::Number *scram_margin_{nullptr};
  select::Select *lost_probe_{nullptr};
  text::Text *test_schedule_{nullptr};
  TestEntities tests_;
  switch_::Switch *auto_tune_{nullptr};
  switch_::Switch *watcher_fitted_{nullptr};
  binary_sensor::BinarySensor *watcher_ok_{nullptr};
  switch_::Switch *watcher_test_{nullptr};
  rtttl::Rtttl *rtttl_{nullptr};
  select::Select *buzzer_mode_{nullptr};
  number::Number *buzzer_volume_{nullptr};
  ZeroCrossMonitor zc_;
  sensor::Sensor *zc_sensor_{nullptr};
  std::function<float()> mains_source_;

  binary_sensor::BinarySensor *bs_scram_tripped_{nullptr};
  binary_sensor::BinarySensor *bs_heater_power_{nullptr};
  binary_sensor::BinarySensor *bs_relay_fault_{nullptr};
  binary_sensor::BinarySensor *bs_clock_battery_{nullptr};
  binary_sensor::BinarySensor *bs_clock_not_set_{nullptr};
  binary_sensor::BinarySensor *bs_any_alarm_{nullptr};
  text_sensor::TextSensor *ts_self_test_{nullptr};
  text_sensor::TextSensor *ts_alarms_{nullptr};
  text_sensor::TextSensor *ts_scram_reason_{nullptr};

  uint32_t published_ms_{0};
  uint32_t slow_published_ms_{0};
  uint32_t zc_published_ms_{0};
};

}  // namespace viv_control
}  // namespace esphome
