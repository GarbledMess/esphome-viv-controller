#include "viv_control.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/components/viv_core/text.h"

namespace esphome {
namespace viv_control {

static const char *const TAG = "viv_control";
// Saved state: the flags under one key, and one tune record per heater under its own key, so it
// fits any number of heaters. "v2": the flags and records were one block (8 heaters at most).
static const char *const FLAGS_KEY = "viv_flags_v2";
static const char *const TUNE_KEY = "viv_tune_v2_h";  // + heater number

/// What firmware before unlimited zones saved, all in one record: read once on the first boot
/// after updating, so a latched SCRAM stays latched and tuned heaters don't retune.
static constexpr uint32_t V1_KEY = 0x56495631;  // "VIV1"
static constexpr int V1_HEATERS = 8;
struct StoredV1 {
  bool scram_latched;
  bool rtc_ever_set;
  std::array<TuneRecordV1, V1_HEATERS> tuned;
};
// The old record's exact size: ESPHome only loads a record whose size matches.
static_assert(sizeof(StoredV1) == 132, "must match the previous firmware's saved record");

struct StoredFlags {
  bool scram_latched;
  bool rtc_ever_set;
};
static constexpr uint32_t INPUT_PERIOD_MS = 100;
static constexpr uint32_t PUBLISH_PERIOD_MS = 1000;
static constexpr uint32_t SLOW_PUBLISH_PERIOD_MS = 10000;
static constexpr uint32_t ZERO_CROSS_PUBLISH_MS = 30000;
static constexpr float DEFAULT_SCRAM_MARGIN = 10.0f;  // before the number entity has a value

namespace {

template <typename E>
E selected(select::Select *s, E fallback) {
  if (s == nullptr)
    return fallback;
  const auto idx = s->active_index();
  return idx.has_value() ? static_cast<E>(*idx) : fallback;
}

float state_or_nan(number::Number *n) { return n != nullptr ? n->state : NAN; }

bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

/// A heater's settings; `links` are the zones it heats, as positions in the zone list.
HeaterInput read_heater(const HeaterEntities &e, const IndexSet &links) {
  HeaterInput hi;
  hi.mode = selected(e.mode, HeaterMode::OFF);
  hi.regulate = selected(e.regulate, Aggregate::HOTTEST);
  hi.links = links;
  hi.manual = e.manual != nullptr && !std::isnan(e.manual->state) ? e.manual->state / 100.0f : 0.0f;
  hi.kp = state_or_nan(e.kp);
  hi.ki = state_or_nan(e.ki);
  return hi;
}

}  // namespace

// ---------------------------------------------------------------------------
// Small entity classes
// ---------------------------------------------------------------------------
void DemandOutput::write_state(float state) {
  if (this->parent_ != nullptr)
    this->parent_->controller().set_demand(this->heater_, state);
}

void VivButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->press(this->kind_, this->index_);
}

void PidAdapter::set_gains(float kp, float ki) {
  this->pid_->set_kp(kp);
  this->pid_->set_ki(ki);
  this->pid_->set_kd(0.0f);
}

void PidAdapter::set_target(float target) {
  auto call = this->pid_->make_call();
  call.set_target_temperature(target);
  call.set_mode(climate::CLIMATE_MODE_HEAT);
  call.perform();
}

// ---------------------------------------------------------------------------
// Setup and loop
// ---------------------------------------------------------------------------
/// The settings whose entities are named after a dimmer or relay, or were by earlier firmware
/// ("Heater 1", "Aux 1").
void VivControl::restore_settings_() {
  for (size_t h = 0; h < this->heaters_.size(); h++) {
    const HeaterEntities &e = this->heaters_[h];
    const std::string key = "dimmer" + std::to_string(h + 1) + ".";
    const std::string before = "Heater " + std::to_string(h + 1) + " ";
    this->kept_.add(key + "mode", before + "mode", e.mode);
    this->kept_.add(key + "regulate", before + "regulates on", e.regulate);
    this->kept_.add(key + "manual", before + "manual output", e.manual);
    this->kept_.add(key + "kp", before + "PID Kp", e.kp);
    this->kept_.add(key + "ki", before + "PID Ki", e.ki);
  }
  for (size_t a = 0; a < this->aux_.size(); a++)
    this->kept_.add("relay" + std::to_string(a + 1) + ".mode", "Aux " + std::to_string(a + 1) + " mode",
                    this->aux_[a].mode);
  this->kept_.add("stuck_on.off_for", "Stuck-on check: heaters off for", this->tests_.runaway_time);
  this->kept_.restore();
}

void VivControl::setup() {
  this->restore_settings_();
  // The zones are the user's list (viv_schedule, set up before this): the controller follows it.
  this->ctl_ = make_unique<Controller>(0, static_cast<int>(this->heaters_.size()), static_cast<int>(this->aux_.size()),
                                       *this, this->timing_);
  for (auto &h : this->heaters_)
    this->pids_.push_back(make_unique<PidAdapter>(h.pid, h.regulated));

  const Persistent stored = this->load_();
  this->ctl_->begin(millis(), stored);
  if (this->migrated_)
    this->save();  // in the new format, so the old record is never needed again
  if (this->ts_scram_reason_ != nullptr)
    this->ts_scram_reason_->publish_state(stored.scram_latched ? this->ctl_->scram_reason() : "Normal");

#ifdef VIV_PROBE_BUS
  if (this->probe_bus_ != nullptr && this->sched_ != nullptr)
    this->sched_->set_probe_poller(this->probe_bus_->poller());  // the page's Probes tab
#endif
  // The battery-backed clock was read at boot: did it keep time while powered off?
  if (this->clock_ != nullptr)
    this->ctl_->set_clock_ok_at_boot(this->clock_->now().is_valid());
  if (this->network_time_ != nullptr)
    this->network_time_->add_on_time_sync_callback([this]() { this->ctl_->network_time_synced(); });
  if (this->test_schedule_ != nullptr) {
    this->test_schedule_->add_on_state_callback(
        [this](const std::string &cron) { this->ctl_->set_test_schedule(cron); });
    if (this->test_schedule_->has_state())
      this->ctl_->set_test_schedule(this->test_schedule_->state);
  }

  if (this->rtttl_ != nullptr && this->buzzer_volume_ != nullptr) {
    this->buzzer_volume_->add_on_state_callback([this](float v) { this->rtttl_->set_gain(v / 100.0f); });
    if (this->buzzer_volume_->has_state())
      this->rtttl_->set_gain(this->buzzer_volume_->state / 100.0f);
  }
  // What job text may refer to: the zones (the list), h1..hN, aux1..auxN.
  this->sched_->set_hardware(static_cast<int>(this->heaters_.size()), static_cast<int>(this->aux_.size()));
  this->sched_->set_sound_handler(
      [this](const std::string &tune) { this->ctl_->play_if_allowed(tune, this->buzzer_mode_now_()); });
  // A zone being removed: its heaters to 0 before their links go.
  this->sched_->set_zone_removing_handler([this](uint16_t id) {
    this->ctl_->removing_zone(id);
    this->gaps_.forget(id);
  });
  // The names given to the heaters on the page, for the controller's messages and alarms.
  this->sched_->set_heater_name_handler(
      [this](int h, const std::string &name) { this->ctl_->set_heater_name(h, name); });

  this->zc_.setup();

#ifdef USE_API_CUSTOM_SERVICES
  this->register_service(&VivControl::api_play_tune, "play_tune", {"tune"});
  this->register_service(&VivControl::api_set_dimmer_links, "set_dimmer_links", {"dimmer", "zones"});
#endif
}

void VivControl::loop() {
  const uint32_t now = millis();
  this->zc_.poll(now);
  if (this->zc_sensor_ != nullptr && now - this->zc_published_ms_ >= ZERO_CROSS_PUBLISH_MS &&
      !std::isnan(this->zc_.hz())) {
    this->zc_published_ms_ = now;
    this->zc_sensor_->publish_state(roundf(this->zc_.hz()));
  }
  if (now - this->in_.now < INPUT_PERIOD_MS && this->in_.now != 0)
    return;
  this->read_inputs_(now);
  this->ctl_->loop(this->in_);
  this->end_relay_test_if_timed_out_();
  if (now - this->published_ms_ >= PUBLISH_PERIOD_MS) {
    this->published_ms_ = now;
    this->publish_(now);
  }
}

/// The controller stopped the manual relay test (30 min): show it as automatic again.
void VivControl::end_relay_test_if_timed_out_() {
  select::Select *s = this->tests_.relay_test;
  if (s == nullptr || !this->ctl_->relay_test_timed_out())
    return;
  const auto idx = s->active_index();
  if (idx.has_value() && *idx != 0)
    s->make_call().set_index(0).perform();
}

void VivControl::read_inputs_(uint32_t now) {
  Inputs &in = this->in_;
  in.now = now;
  this->read_zones_(in);
  const viv_core::ZoneList &zones = this->sched_->zone_list();
  in.heaters.resize(this->heaters_.size());
  for (size_t h = 0; h < this->heaters_.size(); h++)
    in.heaters[h] = read_heater(this->heaters_[h], zones.link_indices(static_cast<int>(h)));
  this->update_probe_use_(in);
  in.aux_modes.resize(this->aux_.size());
  in.aux_job_demand.resize(this->aux_.size());
  for (size_t a = 0; a < this->aux_.size(); a++) {
    in.aux_modes[a] = selected(this->aux_[a].mode, AuxMode::JOBS);
    in.aux_job_demand[a] = this->sched_ != nullptr && this->sched_->job_aux_demand(static_cast<int>(a));
  }
  in.scram_margin = this->scram_margin_ != nullptr && !std::isnan(this->scram_margin_->state)
                        ? this->scram_margin_->state
                        : DEFAULT_SCRAM_MARGIN;
  in.lost_probe = selected(this->lost_probe_, LostProbeAction::SCRAM);
  in.auto_tune = this->auto_tune_ == nullptr || this->auto_tune_->state;
  this->read_tests_(in.tests);
  this->read_time_(in);
  in.watcher_fitted = this->watcher_fitted_ != nullptr && this->watcher_fitted_->state;
  in.watcher_ok = this->watcher_ok_ != nullptr && this->watcher_ok_->state;
  in.watcher_behind = this->sched_ != nullptr && this->sched_->watcher_behind();
  in.watcher_wire_down = this->sched_ != nullptr && this->sched_->watcher_wire_warning();
  in.watcher_lost = this->sched_ != nullptr && this->sched_->watcher_lost();
  in.mains_hz = this->mains_source_ ? this->mains_source_() : this->zc_.hz();
  in.buzzer = this->buzzer_mode_now_();
}

/// Which probes a heater uses (one that isn't Off, linked to their zone): a silent probe nothing
/// uses is only asked about once a minute (viv_core/probe_poll.h).
void VivControl::update_probe_use_(const Inputs &in) {
  std::vector<uint8_t> used;
  for (size_t z = 0; z < in.zones.size(); z++) {
    const bool heated = std::any_of(in.heaters.begin(), in.heaters.end(), [z](const viv_core::HeaterInput &h) {
      return h.mode != viv_core::HeaterMode::OFF && h.links.has(static_cast<int>(z));
    });
    if (heated)
      used.insert(used.end(), in.zones[z].probes.begin(), in.zones[z].probes.end());
  }
  if (used == this->probe_used_)
    return;
  this->probe_used_ = used;
#ifdef VIV_PROBE_BUS
  if (this->probe_bus_ != nullptr)
    this->probe_bus_->set_used(used);
#endif
}

/// The zones, from the list the user keeps on the page, and their probes' latest readings. A
/// changed list also changes which probes are polled.
void VivControl::read_zones_(Inputs &in) {
  const viv_core::ZoneList &zones = this->sched_->zone_list();
  const int n = zones.size();
  in.zones.resize(n);
  std::vector<uint8_t> addresses;
  for (int z = 0; z < n; z++) {
    const viv_core::ZoneDef &d = zones.zones()[z];
    ZoneInput &zi = in.zones[z];
    zi.id = d.id;
    if (zi.probes != d.probes)
      zi.probes = d.probes;
    zi.rules = d.rules;
    if (zi.name != d.name)
      zi.name = d.name;
    zi.min = d.min;
    zi.max = d.max;
    zi.scheduled = this->sched_->current_target(z);
    addresses.insert(addresses.end(), d.probes.begin(), d.probes.end());
  }
  if (addresses == this->probe_addresses_)
    return;
  this->probe_addresses_ = addresses;
#ifdef VIV_PROBE_BUS
  if (this->probe_bus_ != nullptr)
    this->probe_bus_->set_addresses(addresses);
#endif
}

void VivControl::probe_answer(const viv_core::ProbeAnswer &a, uint32_t now) {
  if (a.ok) {
    this->ctl_->probe_reading(a.address, a.temperature, a.humidity, now);
  } else {
    ESP_LOGV(TAG, "Probe %u didn't answer", a.address);
  }
}

/// The Tests settings; a missing entity keeps the built-in value.
void VivControl::read_tests_(TestSettings &t) const {
  const TestEntities &e = this->tests_;
  t.lamp_check = e.lamp_check == nullptr || e.lamp_check->state;
  t.weld = selected(e.weld, WeldPolicy::KEEP_HEATING);
  t.relay_test = selected(e.relay_test, RelayTest::AUTOMATIC);
  t.lamp_watch_min = state_or_nan(e.lamp_watch);
  t.lamp_off_min = state_or_nan(e.lamp_off);
  t.lamp_retry_h = state_or_nan(e.lamp_retry);
  t.lamp_shortfall = state_or_nan(e.lamp_shortfall);
  t.runaway_min = state_or_nan(e.runaway_time);
  t.runaway_rise = state_or_nan(e.runaway_rise);
  t.probe_stuck_min = state_or_nan(e.probe_stuck);
  t.probe_lost_min = state_or_nan(e.probe_lost);
}

/// The clock and schedule inputs: time, day, the schedule lookup and the jobs' faults.
void VivControl::read_time_(Inputs &in) {
  if (this->sched_ != nullptr) {
    in.time_valid = this->sched_->time_valid();
    in.utc_day = this->sched_->utc_day();
    in.minute_of_day = this->sched_->minute_of_day();
    if (!in.scheduled_at) {
      auto *sched = this->sched_;
      in.scheduled_at = [sched](int zone, float minute) { return sched->scheduled_target(zone, minute); };
    }
    in.job_faults = this->sched_->job_faults();
  }
  in.hour = -1;
  in.day_of_year = -1;
  in.when = CalendarTime{};
  if (this->clock_ != nullptr) {
    const ESPTime t = this->clock_->now();
    if (t.is_valid()) {
      in.hour = t.hour;
      in.day_of_year = t.day_of_year;
      in.when.minute = t.minute;
      in.when.hour = t.hour;
      in.when.day_of_month = t.day_of_month;
      in.when.month = t.month;
      in.when.day_of_week = t.day_of_week - 1;  // ESPTime: 1 = Sunday
      in.when.day_of_year = t.day_of_year;
    }
  }
}

BuzzerMode VivControl::buzzer_mode_now_() const {
  return this->rtttl_ != nullptr ? selected(this->buzzer_mode_, BuzzerMode::OFF) : BuzzerMode::OFF;
}

void VivControl::publish_change_(binary_sensor::BinarySensor *b, bool v, const std::string &what) {
  if (b == nullptr)
    return;
  if (b->has_state() && b->state != v)
    this->event(what + (v ? " raised" : " cleared"));
  b->publish_state(v);
}

void VivControl::publish_(uint32_t now) {
  Controller &c = *this->ctl_;
  this->publish_zones_heaters_(now);
  for (const auto &a : this->aux_)
    publish_bs_(a.state, a.relay->state);
  publish_bs_(this->bs_scram_tripped_, c.scram_latched());
  publish_bs_(this->bs_heater_power_, c.scram_closed());
  publish_bs_(this->bs_relay_fault_, c.relay_fault() != RelayFault::NONE);
  publish_bs_(this->bs_clock_battery_, c.clock_battery_fault());
  publish_bs_(this->bs_clock_not_set_, this->sched_ != nullptr && !this->sched_->time_valid());
  publish_bs_(this->bs_any_alarm_, c.any_alarm());

  const std::string alarms = c.alarms().empty() ? std::string("None") : c.alarms();
  if (this->ts_alarms_ != nullptr && this->ts_alarms_->state != alarms)
    this->ts_alarms_->publish_state(alarms);
  if (this->sched_ != nullptr)
    this->sched_->set_job_inputs(c.any_alarm(), c.scram_latched(), c.alarms());

  if (now - this->slow_published_ms_ < SLOW_PUBLISH_PERIOD_MS && this->slow_published_ms_ != 0)
    return;
  this->slow_published_ms_ = now;
  this->publish_slow_();
}

/// Each zone's state (to the zone list, for the page, history and jobs) and probe-fault changes
/// (to the event log); each heater's fault and state lines.
void VivControl::publish_zones_heaters_(uint32_t now) {
  Controller &c = *this->ctl_;
  const int n = std::min(c.zones(), this->sched_->zone_count());
  for (int z = 0; z < n; z++) {
    const bool fresh = c.zone_fresh(z);
    this->sched_->set_zone_state(z, c.zone_probes(z), c.zone_target(z));
    this->gaps_.follow(c.zone_id(z), *c.zone_probes_by_id(c.zone_id(z)), now);
    const auto was = this->zone_fault_.find(c.zone_id(z));
    if (was != this->zone_fault_.end() && was->second != !fresh)
      this->event(this->sched_->zone_list().zones()[z].name + " probe fault" + (fresh ? " cleared" : " raised"));
    this->zone_fault_[c.zone_id(z)] = !fresh;
  }
  for (int h = 0; h < c.heaters(); h++) {
    const HeaterEntities &e = this->heaters_[h];
    const LampFault f = c.lamp_fault(h);
    this->publish_change_(e.lamp_fault, f == LampFault::NO_HEAT || f == LampFault::STUCK_ON,
                          c.heater_name(h) + " lamp or channel fault");
    publish_bs_(e.cant_reach, f == LampFault::CANT_REACH);
    publish_bs_(e.tuning, c.tuning(h));
    publish_bs_(e.no_zone, c.no_zone_linked(h));
  }
}

/// Targets, outputs and the self-test summary, every SLOW_PUBLISH_PERIOD_MS.
void VivControl::publish_slow_() {
  Controller &c = *this->ctl_;
  for (int h = 0; h < c.heaters(); h++)
    if (this->heaters_[h].output != nullptr)
      this->heaters_[h].output->publish_state(c.applied(h) * 100.0f);
  const std::string self_test = c.self_test_summary();
  if (this->ts_self_test_ != nullptr && this->ts_self_test_->state != self_test)
    this->ts_self_test_->publish_state(self_test);
}

void VivControl::dump_config() {
  ESP_LOGCONFIG(TAG, "Vivarium controller: %d zones (set up on the page), %u dimmers, %u relays",
                this->sched_->zone_count(), (unsigned) this->heaters_.size(), (unsigned) this->aux_.size());
  ESP_LOGCONFIG(TAG, "  Watcher input: %s, buzzer: %s, zero-cross: %s", YESNO(this->watcher_ok_ != nullptr),
                YESNO(this->rtttl_ != nullptr), YESNO(this->zc_.configured() || this->mains_source_));
}

// ---------------------------------------------------------------------------
// Buttons and Home Assistant actions
// ---------------------------------------------------------------------------
void VivControl::press(VivButton::Kind kind, int index) {
  switch (kind) {
    case VivButton::SCRAM_RESET:
      this->ctl_->reset_scram();
      break;
    case VivButton::SCRAM_TEST:
      this->ctl_->trip("Manual test trip");
      break;
    case VivButton::SELF_TEST:
      this->ctl_->request_self_test();
      break;
    case VivButton::SILENCE_BUZZER:
      this->ctl_->silence_buzzer();
      break;
    case VivButton::TEST_BUZZER:
      this->play("chime");
      break;
    case VivButton::RETUNE:
      this->ctl_->request_retune(index);
      break;
  }
}

void VivControl::api_play_tune(std::string tune) {  // NOLINT(performance-unnecessary-value-param)
  if (this->buzzer_mode_now_() == BuzzerMode::OFF) {
    ESP_LOGW(TAG, "play_tune: the buzzer is set to Off");
    return;
  }
  this->play(tune);
}

// heater: 1-based; zones: zone ids (as the page shows them; zones from the fixed-zone firmware
// keep their old numbers).
void VivControl::api_set_dimmer_links(int32_t heater,
                                      std::vector<int32_t> zones) {  // NOLINT(performance-unnecessary-value-param)
  std::vector<uint16_t> ids;
  for (const int32_t v : zones)
    if (v > 0 && v <= UINT16_MAX)
      ids.push_back(static_cast<uint16_t>(v));
  const std::string err = this->sched_->apply_links(heater - 1, ids);
  if (!err.empty())
    ESP_LOGW(TAG, "set_dimmer_links: %s", err.c_str());
}

// ---------------------------------------------------------------------------
// ControllerIo
// ---------------------------------------------------------------------------
void VivControl::set_dimmer(int heater, float setting) { this->heaters_[heater].dimmer->set_level(setting); }

void VivControl::set_scram_relay(bool on) {
  if (on) {
    this->scram_relay_->turn_on();
  } else {
    this->scram_relay_->turn_off();
  }
}

void VivControl::set_watcher_test(bool on) {
  if (this->watcher_test_ == nullptr)
    return;
  if (on) {
    this->watcher_test_->turn_on();
  } else {
    this->watcher_test_->turn_off();
  }
}

void VivControl::set_aux(int aux, bool on) {
  switch_::Switch *relay = this->aux_[aux].relay;
  if (relay->state == on)
    return;
  if (on) {
    relay->turn_on();
  } else {
    relay->turn_off();
  }
}

void VivControl::play(const std::string &tune) {
  if (this->rtttl_ != nullptr)
    this->rtttl_->play(viv_core::jobs::buzzer_tune(tune));
}

void VivControl::stop_sound() {
  if (this->rtttl_ != nullptr)
    this->rtttl_->stop();
}

bool VivControl::sound_playing() const { return this->rtttl_ != nullptr && this->rtttl_->is_playing(); }

void VivControl::event(const std::string &text) {
  if (starts_with(text, "SCRAM TRIP") || starts_with(text, "SELF-TEST FAULT")) {
    ESP_LOGE(TAG, "%s", text.c_str());
  } else {
    ESP_LOGD(TAG, "%s", text.c_str());
  }
  if (this->sched_ != nullptr)
    this->sched_->log_event(text);  // the event log (RAM ring, SD card), which also logs it at INFO
}

void VivControl::scram_reason(const std::string &text) {
  if (this->ts_scram_reason_ != nullptr)
    this->ts_scram_reason_->publish_state(text);
}

void VivControl::store_gains(int heater, float kp, float ki) {
  const HeaterEntities &e = this->heaters_[heater];
  if (e.kp != nullptr)
    e.kp->make_call().set_value(kp).perform();
  if (e.ki != nullptr)
    e.ki->make_call().set_value(ki).perform();
}

Persistent VivControl::load_() {
  Persistent p;
  p.tuned.resize(this->heaters_.size());
  StoredFlags flags{false, false};
  this->pref_ = global_preferences->make_preference<StoredFlags>(fnv1_hash(FLAGS_KEY));
  for (size_t h = 0; h < this->heaters_.size(); h++)
    this->tune_prefs_.push_back(
        global_preferences->make_preference<TuneRecord>(fnv1_hash(TUNE_KEY + std::to_string(h + 1))));
  if (!this->pref_.load(&flags)) {
    this->migrate_v1_(p);
    return p;
  }
  p.scram_latched = flags.scram_latched;
  p.rtc_ever_set = flags.rtc_ever_set;
  for (size_t h = 0; h < this->heaters_.size(); h++)
    if (!this->tune_prefs_[h].load(&p.tuned[h]))
      p.tuned[h] = TuneRecord();
  return p;
}

/// No saved state in this firmware's format yet: take it from the old single record, if there is
/// one, and save it in the new format at once.
void VivControl::migrate_v1_(Persistent &p) {
  StoredV1 old{};
  auto pref = global_preferences->make_preference<StoredV1>(V1_KEY);
  if (!pref.load(&old))
    return;
  p.scram_latched = old.scram_latched;
  p.rtc_ever_set = old.rtc_ever_set;
  for (size_t h = 0; h < p.tuned.size() && h < V1_HEATERS; h++)
    p.tuned[h] = upgrade(old.tuned[h]);
  this->migrated_ = true;
  ESP_LOGI(TAG, "Saved state carried over from the previous firmware%s", p.scram_latched ? " (SCRAM latched)" : "");
}

void VivControl::save() {
  const Persistent &p = this->ctl_->persistent();
  StoredFlags flags{p.scram_latched, p.rtc_ever_set};
  this->pref_.save(&flags);
  for (size_t h = 0; h < this->tune_prefs_.size() && h < p.tuned.size(); h++) {
    TuneRecord rec = p.tuned[h];
    this->tune_prefs_[h].save(&rec);
  }
  // Written to flash now rather than at the next flash_write_interval (60 s by default): a SCRAM
  // latch must survive a power cut straight after the trip. Saves are rare (trip, reset, a
  // finished self-tune, the clock's first sync), so this costs no flash wear to speak of.
  global_preferences->sync();
}

}  // namespace viv_control
}  // namespace esphome
