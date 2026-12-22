#include "controller.h"

#include <algorithm>

#include "power_curve.h"
#include "text.h"

namespace esphome::viv_core {

namespace {
constexpr float TUNE_NOISE_BAND = 0.25f;
constexpr float TARGET_RESEND = 0.05f;  // PID target updated when it moves this much

/// What a lamp fault alarm says after "Heater N", or nullptr if none.
const char *lamp_fault_text(LampFault f) {
  switch (f) {
    case LampFault::NO_HEAT:
      return "gives no heat";
    case LampFault::CANT_REACH:
      return "can't reach target";
    case LampFault::STUCK_ON:
      return "stuck on";
    case LampFault::NONE:
      break;
  }
  return nullptr;
}

/// Alarm text for a SCRAM relay fault, or nullptr if none.
const char *relay_fault_text(RelayFault f) {
  switch (f) {
    case RelayFault::STUCK_CLOSED:
      return "SCRAM relay stuck closed";
    case RelayFault::NO_MAINS:
      return "No mains at dimmer";
    case RelayFault::WATCHER_STUCK:
      return "Watcher relay stuck closed";
    case RelayFault::NONE:
      break;
  }
  return nullptr;
}
}  // namespace

Controller::Controller(int zones, int heaters, int aux, ControllerIo &io, const Timing &timing)
    : nh_(heaters), naux_(aux), io_(io), base_(timing), t_(timing) {
  for (int z = 0; z < zones; z++) {
    Zone zone;
    zone.id = static_cast<uint16_t>(z + 1);
    zone.name = zone_label_(zone.id, "");
    zone.guard = ZoneGuard(z);
    this->zs_.push_back(zone);
  }

  for (int h = 0; h < this->nh_; h++)
    this->hs_.emplace_back(h);
  this->aux_state_.assign(this->naux_, -1);
}

void Controller::begin(uint32_t now, const Persistent &stored) {
  this->persist_ = stored;
  this->persist_.tuned.resize(this->nh_);  // one record per heater, however many there are
  this->boot_ms_ = now;
  this->started_ = true;
  if (this->persist_.scram_latched)
    this->scram_reason_ = "Tripped before restart";
}

void Controller::probe_reading(uint8_t address, float temp, float humidity, uint32_t now) {
  const auto it = this->offsets_.find(address);
  const ProbeOffset offset = it == this->offsets_.end() ? ProbeOffset{} : it->second;
  const float t = corrected_temp(temp, offset.temp);
  const float rh = corrected_humidity(humidity, offset.humidity);
  for (Zone &z : this->zs_)
    if (z.probes.reading(address, t, rh, now))
      return;  // a probe is in one zone only
}

/// The reading jumps, but the zone's temperature doesn't: whatever compares it with an earlier one
/// (the runaway rule, the lamp checks, a self-tune) starts again.
void Controller::set_probe_offset(uint8_t address, const ProbeOffset &offset) {
  const float by = offset.temp - this->offsets_[address].temp;
  this->offsets_[address] = offset;
  if (by == 0.0f)
    return;
  for (int z = 0; z < this->zones(); z++) {
    if (!this->zs_[z].probes.recalibrate(address, by))
      continue;
    this->zs_[z].guard.recalibrated();
    for (int h = 0; h < this->nh_; h++) {
      if (!this->hs_[h].last_links.has(z))
        continue;
      this->hs_[h].lamp.disable();
      this->hs_[h].tune_hold_since = 0;
      if (this->hs_[h].tuning)
        this->stop_tune_(h, "a probe it follows was recalibrated");
    }
  }
}

bool Controller::zone_stuck(int zone) const {
  const ZoneProbes &p = this->zs_[zone].probes;
  for (size_t i = 0; i < p.size(); i++)
    if (p.stuck(i))
      return true;
  return false;
}

ZoneProbes *Controller::zone_probes_by_id(uint16_t id) {
  const int z = this->zone_index(id);
  return z < 0 ? nullptr : &this->zs_[z].probes;
}

int Controller::zone_index(uint16_t id) const {
  for (size_t z = 0; z < this->zs_.size(); z++)
    if (this->zs_[z].id == id)
      return static_cast<int>(z);
  return -1;
}

void Controller::removing_zone(uint16_t id) {
  const int z = this->zone_index(id);
  if (z < 0)
    return;
  for (int h = 0; h < this->nh_; h++) {
    if (!this->hs_[h].last_links.has(z))
      continue;
    this->hs_[h].out.cut();
    this->io_.set_dimmer(h, 0.0f);
    this->log_(
        format("%s set to 0: %s, a zone it heats, removed", this->heater_name(h).c_str(), this->zs_[z].name.c_str()));
  }
}

// ---------------------------------------------------------------------------
// The zone list: zones added, removed, moved or given a new probe since the last loop
// ---------------------------------------------------------------------------
uint16_t Controller::input_id_(const Inputs &in, int z) {
  const uint16_t id = in.zones[z].id;
  return id != 0 ? id : static_cast<uint16_t>(z + 1);
}

std::string Controller::zone_label_(uint16_t id, const std::string &name) {
  return name.empty() ? format("Zone %u", static_cast<unsigned>(id)) : name;
}

/// A probe added to a zone (or a new address) is a new probe: lost, with the zone's heaters at 0 and
/// the lost-probe rule running, until it reports.
void Controller::follow_probes_(Zone &z, const ZoneInput &zi) {
  if (zi.name != z.name)
    z.name = zone_label_(z.id, zi.name);
  const bool had = z.probes.size() > 0;
  for (const uint8_t a : z.probes.set(zi.probes))
    if (had)
      this->log_(format("%s now reads probe %u: lost until it reports", z.name.c_str(), static_cast<unsigned>(a)));
}

/// Every zone's probes made into its one state, each loop, before any control step.
void Controller::refresh_zones_(const Inputs &in) {
  for (int z = 0; z < this->zones(); z++)
    this->zs_[z].probes.refresh(in.zones[z].rules, in.now, this->t_);
}

bool Controller::zones_match_(const Inputs &in) const {
  if (in.zones.size() != this->zs_.size())
    return false;
  for (int z = 0; z < this->zones(); z++)
    if (this->zs_[z].id != input_id_(in, z))
      return false;
  return true;
}

/// Makes the zones match Inputs: each zone's state kept by id, a new zone starting with no
/// reading. (A removed zone's heaters were cut by removing_zone.) Runs before any control step,
/// so every step sees one list.
void Controller::sync_zones_(const Inputs &in) {
  if (!this->zones_match_(in)) {
    std::vector<Zone> next(in.zones.size());
    for (int z = 0; z < static_cast<int>(next.size()); z++) {
      const uint16_t id = input_id_(in, z);
      const int was = this->zone_index(id);
      if (was >= 0) {
        next[z] = std::move(this->zs_[was]);
        continue;
      }
      next[z].id = id;
      next[z].probes.set(in.zones[z].probes);
      next[z].name = zone_label_(id, in.zones[z].name);
      next[z].guard = ZoneGuard(z);
    }
    this->zs_ = std::move(next);
  }
  for (int z = 0; z < this->zones(); z++)
    this->follow_probes_(this->zs_[z], in.zones[z]);
  for (int h = 0; h < this->nh_; h++) {
    this->hs_[h].last_mode = in.heaters[h].mode;
    this->hs_[h].last_links = in.heaters[h].links;
  }
}

uint32_t Controller::links_key_(const Inputs &in, int h) const {
  IndexSet ids;
  for (int z = 0; z < this->zones(); z++)
    if (in.heaters[h].links.has(z))
      ids.add(static_cast<int>(this->zs_[z].id) - 1);
  return ids.fingerprint();
}

void Controller::set_demand(int heater, float demand) {
  if (heater >= 0 && heater < this->nh_)
    this->hs_[heater].demand = demand;
}

void Controller::loop(const Inputs &in) {
  if (!this->started_)
    return;
  this->sync_zones_(in);
  this->refresh_zones_(in);
  const uint32_t now = in.now;
  if (this->targets_every_.due(now))
    this->step_targets(in);
  if (this->tune_every_.due(now))
    this->step_self_tune(in);
  if (this->regulate_every_.due(now))
    this->step_regulation(in);
  if (this->outputs_every_.due(now))
    this->step_outputs(in);
  if (this->supervise_every_.due(now)) {
    this->step_supervisor(in);
    this->step_aux(in);
  }
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
bool Controller::zone_below_min(int zone) const {
  const float temp = this->zs_[zone].probes.now().heat;
  return !std::isnan(temp) && temp < this->zs_[zone].last_in.min;
}

bool Controller::zone_at_max(int zone) const {
  const float temp = this->zs_[zone].probes.now().scram;
  return !std::isnan(temp) && temp >= this->zs_[zone].last_in.max;
}

bool Controller::any_tuning_() const {
  return std::any_of(this->hs_.begin(), this->hs_.end(), [](const Heater &h) { return h.tuning; });
}

bool Controller::no_zone_linked(int heater) const {
  return this->hs_[heater].last_mode != HeaterMode::OFF && this->hs_[heater].last_links.empty();
}

std::vector<ZoneReading> Controller::readings_(const Inputs &in) const {
  std::vector<ZoneReading> r(this->zs_.size());
  for (int z = 0; z < this->zones(); z++) {
    const ZoneInput &zi = in.zones[z];
    const ZoneNow &now = this->zs_[z].probes.now();
    r[z] = {now.heat, this->zs_[z].target, zi.min, zi.max, now.fresh, now.scram};
  }
  return r;
}

std::vector<IndexSet> Controller::links_(const Inputs &in) const {
  std::vector<IndexSet> l(this->nh_);
  for (int h = 0; h < this->nh_; h++)
    l[h] = in.heaters[h].links;
  return l;
}

std::vector<HeaterMode> Controller::modes_(const Inputs &in) const {
  std::vector<HeaterMode> m(this->nh_);
  for (int h = 0; h < this->nh_; h++)
    m[h] = in.heaters[h].mode;
  return m;
}

bool Controller::heater_power_ok_(uint32_t now) const {
  if (this->weld_ == WeldPolicy::STOP && this->relay_.fault() == RelayFault::STUCK_CLOSED)
    return false;  // "Welded SCRAM relay: stop heating": nothing on until it's replaced
  return this->scram_closed_ && !this->proof_.running() && elapsed(now, this->scram_close_ms_, this->t_.relay_settle);
}

namespace {
/// `minutes` (or hours, with `unit`) as milliseconds, clamped to lo..hi; `fallback` if NAN.
uint32_t setting_ms(float value, float lo, float hi, uint32_t unit, uint32_t fallback) {
  if (std::isnan(value))
    return fallback;
  return static_cast<uint32_t>(std::clamp(value, lo, hi) * static_cast<float>(unit));
}
float setting(float value, float lo, float hi, float fallback) {
  return std::isnan(value) ? fallback : std::clamp(value, lo, hi);
}
}  // namespace

void Controller::apply_test_settings_(const TestSettings &s) {
  this->weld_ = s.weld;
  this->t_.lamp_watch = setting_ms(s.lamp_watch_min, 5, 120, MINUTE_MS, this->base_.lamp_watch);
  this->t_.lamp_off = setting_ms(s.lamp_off_min, 2, 15, MINUTE_MS, this->base_.lamp_off);
  this->t_.lamp_retry = setting_ms(s.lamp_retry_h, 1, 24, HOUR_MS, this->base_.lamp_retry);
  this->t_.lamp_shortfall = setting(s.lamp_shortfall, 0.5f, 3.0f, this->base_.lamp_shortfall);
  this->t_.runaway = setting_ms(s.runaway_min, 2, 30, MINUTE_MS, this->base_.runaway);
  this->t_.runaway_rise = setting(s.runaway_rise, 1.0f, 5.0f, this->base_.runaway_rise);
  this->t_.probe_stuck = setting_ms(s.probe_stuck_min, 15, 240, MINUTE_MS, this->base_.probe_stuck);
  this->t_.probe_lost_trip = setting_ms(s.probe_lost_min, 1, 30, MINUTE_MS, this->base_.probe_lost_trip);
}

void Controller::set_relay_(bool on) {
  this->relay_on_ = on;
  this->io_.set_scram_relay(on);
}

// ---------------------------------------------------------------------------
// Zone targets from the schedule, clamped inside min .. max - 1 C
// ---------------------------------------------------------------------------
void Controller::step_targets(const Inputs &in) {
  for (int z = 0; z < this->zones(); z++) {
    const ZoneInput &zi = in.zones[z];
    this->zs_[z].target = clamp_target(zi.scheduled, zi.min, zi.max);
  }
}

// ---------------------------------------------------------------------------
// Regulation: each heater's regulated temperature and target, gains and anti-windup
// ---------------------------------------------------------------------------
void Controller::step_regulation(const Inputs &in) {
  const auto zones = this->readings_(in);
  const auto links = this->links_(in);
  const auto modes = this->modes_(in);

  for (int h = 0; h < this->nh_; h++) {
    const HeaterInput &hi = in.heaters[h];
    PidPort &pid = this->io_.pid(h);
    const bool is_auto = hi.mode == HeaterMode::AUTO;
    this->apply_gains_(h, hi, links, modes);

    const Regulated r = regulated_value(hi.links, hi.regulate, zones);
    this->hs_[h].reg_target = r.target;
    this->hs_[h].reg_temp = r.temp;

    // The target is held steady while a self-tune runs.
    if (is_auto && !std::isnan(r.target) && !this->hs_[h].tuning &&
        (std::isnan(pid.target()) || fabsf(pid.target() - r.target) >= TARGET_RESEND))
      pid.set_target(r.target);

    this->track_integral_(h, is_auto, r);
    // Feeding the PID its input runs it.
    pid.feed(r.temp);
  }
}

/// Stored gains, divided between the Auto heaters that share its busiest zone (without this, two
/// self-tuned heaters on one zone oscillated in simulation). Not while it self-tunes.
void Controller::apply_gains_(int h, const HeaterInput &hi, const std::vector<IndexSet> &links,
                              const std::vector<HeaterMode> &modes) {
  if (this->hs_[h].tuning || std::isnan(hi.kp) || std::isnan(hi.ki))
    return;
  PidPort &pid = this->io_.pid(h);
  const float share = static_cast<float>(gain_share(h, links, modes, this->zones()));
  const float kp = hi.kp / share;
  const float ki = hi.ki / share;
  if (kp != this->hs_[h].applied_kp || ki != this->hs_[h].applied_ki || fabsf(pid.kp() - kp) > 1e-7f) {
    pid.set_gains(kp, ki);
    this->hs_[h].applied_kp = kp;
    this->hs_[h].applied_ki = ki;
  }
}

/// Anti-windup by integrator tracking: while something overrides the PID (min boost, max
/// throttle, SCRAM or probe gates), its integral is set so its output equals the power the lamp
/// is actually getting. When the override ends, it carries on from there with no jump.
void Controller::track_integral_(int h, bool is_auto, const Regulated &r) {
  PidPort &pid = this->io_.pid(h);
  if (!is_auto) {
    pid.reset_integral();
    return;
  }
  const float overridden = this->hs_[h].out.override_level();
  if (this->hs_[h].tuning || this->proof_.running() || this->hs_[h].lamp.forcing_off() || overridden < 0.0f)
    return;
  const float e = (std::isnan(r.temp) || std::isnan(r.target)) ? 0.0f : r.target - r.temp;
  pid.set_integral(std::clamp(overridden - pid.kp() * e, 0.0f, 1.0f));
}

// ---------------------------------------------------------------------------
// Output stage
// ---------------------------------------------------------------------------
void Controller::step_outputs(const Inputs &in) {
  const auto zones = this->readings_(in);
  const bool power_ok = this->heater_power_ok_(in.now) && !this->manual_relay_(in);
  for (int h = 0; h < this->nh_; h++) {
    const HeaterInput &hi = in.heaters[h];
    OutputRequest req{};
    req.mode = hi.mode;
    req.power_ok = power_ok;
    req.zones = summarise_links(hi.links, zones);
    req.pid_demand = this->hs_[h].demand;
    req.freeze = this->hs_[h].freeze;
    req.manual = hi.manual;
    req.lamp_check_off = this->hs_[h].lamp.forcing_off();
    const float power = this->hs_[h].out.step(req);
    this->io_.set_dimmer(h, setting_for_power(power));
  }
}

// ---------------------------------------------------------------------------
// Safety supervisor
// ---------------------------------------------------------------------------
void Controller::step_supervisor(const Inputs &in) {
  for (int z = 0; z < this->zones(); z++)
    this->zs_[z].last_in = in.zones[z];
  bool any_active = false;
  for (int h = 0; h < this->nh_; h++) {
    any_active |= in.heaters[h].mode != HeaterMode::OFF && !in.heaters[h].links.empty();
  }

  this->apply_test_settings_(in.tests);
  this->track_relay_test_(in);
  const bool manual = this->manual_relay_(in);
  this->guard_zones_(in);
  this->check_lamps_(in);
  if (manual) {
    this->hold_relay_for_test_(in);
  } else {
    this->close_scram_if_safe_(in);
    // No heater active and no aux relay wanted or still closed: open SCRAM (not a trip, not
    // latched). The aux relays are fed through SCRAM too, so it waits for the last one to drop
    // rather than breaking its load itself.
    if (this->scram_closed_ && !any_active && !aux_wanted(in) && !this->any_aux_closed_()) {
      this->set_relay_(false);
      this->scram_closed_ = false;
    }
  }
  this->check_stuck_probes_(in);

  // SCRAM relay check, all the time.
  const bool watcher_open = in.watcher_fitted && !in.watcher_ok;
  this->relay_.update(this->relay_on_, watcher_open, in.mains_hz, in.now, this->boot_ms_, this->t_,
                      [this](const std::string &m) { this->log_(m); });
  if (!in.watcher_fitted)
    this->relay_.forget_watcher();
  if (manual)
    this->proof_.cancel();  // the relay is held by hand: no scheduled test meanwhile
  else
    this->run_proof_test_(in);
  if (this->watcher_test_ && !this->proof_.running()) {  // stopped while the watcher was open
    this->watcher_test_ = false;
    this->io_.set_watcher_test(false);
  }

  this->follow_watcher_(in, manual);

  this->update_alarms_(in);
  const std::string tune =
      this->buzzer_.update(in.buzzer, this->persist_.scram_latched, this->alarms_, in.now, this->t_);
  if (!tune.empty())
    this->io_.play(tune);
}

ZoneState Controller::zone_state_(const Inputs &in, int z) const {
  ZoneState s{};
  s.name = this->zs_[z].name.empty() ? nullptr : this->zs_[z].name.c_str();
  const ZoneProbes &probes = this->zs_[z].probes;
  s.temp = probes.now().scram;
  s.fresh = probes.now().fresh;
  s.live = probes.now().live;
  s.lost = probes.lost_name();
  s.max = in.zones[z].max;
  s.target = this->zs_[z].target;
  s.scram_margin = in.scram_margin;
  s.only_heater = -1;
  s.linked_all_off = true;
  s.scram_closed = this->scram_closed_;
  switch (in.lost_probe) {
    case LostProbeAction::LINKED_HEATERS:
      s.lost_trips = false;
      break;
    case LostProbeAction::STEPPED:
      s.lost_trips = !this->lost_zone_witnessed_(in, z);
      break;
    case LostProbeAction::SCRAM:
      s.lost_trips = true;
      break;
  }
  for (int h = 0; h < this->nh_; h++) {
    if (!linked_to(in.heaters[h].links, z))
      continue;
    s.linked++;
    s.only_heater = h;
    s.linked_active |= in.heaters[h].mode != HeaterMode::OFF;
    s.linked_all_off &= this->hs_[h].out.applied() <= 0.0f;
  }
  if (s.linked != 1)
    s.only_heater = -1;
  s.only_heater_name = s.only_heater >= 0 ? this->hs_[s.only_heater].name.c_str() : nullptr;
  return s;
}

/// Over-temperature, lost probe and runaway, per zone.
void Controller::guard_zones_(const Inputs &in) {
  for (int z = 0; z < this->zones(); z++) {
    const ZoneState state = this->zone_state_(in, z);
    this->zs_[z].in_use = state.linked_active;
    const Trip trip = this->zs_[z].guard.update(state, in.now, this->t_);
    if (!trip.notice.empty())
      this->log_(trip.notice);
    if (!trip.trip)
      continue;
    if (trip.stuck_heater >= 0)
      this->hs_[trip.stuck_heater].lamp.set_stuck_on();
    this->trip(trip.reason);
  }
}

/// A different set of probes is live on a zone heater `h` heats since its lamp was last checked: the
/// temperature it follows may have jumped, which isn't its lamp's doing.
bool Controller::probes_changed_(const Inputs &in, int h) const {
  for (int z = 0; z < this->zones(); z++)
    if (linked_to(in.heaters[h].links, z) && this->zs_[z].live_checked != this->zs_[z].probes.now().live)
      return true;
  return false;
}

/// Lamp and dimmer checks, from the heat.
/// Another heater on one of its zones is switched off to check its lamp: one at a time, or neither
/// could be told from the other.
bool Controller::peer_lamp_check_(const Inputs &in, int h) const {
  for (int k = 0; k < this->nh_; k++)
    if (k != h && this->hs_[k].lamp.forcing_off() && in.heaters[k].links.intersects(in.heaters[h].links))
      return true;
  return false;
}

void Controller::check_lamps_(const Inputs &in) {
  if (!in.tests.lamp_check) {
    for (Heater &heater : this->hs_)
      heater.lamp.disable();
    return;
  }
  const bool heat_settled =
      this->scram_closed_ && !this->proof_.running() && elapsed(in.now, this->scram_close_ms_, this->t_.lamp_settle);
  for (int h = 0; h < this->nh_; h++) {
    if (in.heaters[h].mode == HeaterMode::OFF || in.heaters[h].links.empty()) {
      this->hs_[h].lamp.disable();
      continue;
    }
    LampCheck::Input li{};
    li.usable = heat_settled && !this->peer_lamp_check_(in, h) && in.heaters[h].mode == HeaterMode::AUTO &&
                !this->hs_[h].tuning && this->hs_[h].freeze < 0.0f && !this->probes_changed_(in, h);
    li.temp = this->hs_[h].reg_temp;
    li.target = this->hs_[h].reg_target;
    li.applied = this->hs_[h].out.applied();
    this->hs_[h].lamp.update(li, in.now, this->t_, [this](const std::string &m) { this->log_(m); });
  }
  for (Zone &z : this->zs_)
    z.live_checked = z.probes.now().live;
}

void Controller::check_stuck_probes_(const Inputs &in) {
  for (int z = 0; z < this->zones(); z++) {
    float power = 0.0f;
    for (int h = 0; h < this->nh_; h++) {
      if (linked_to(in.heaters[h].links, z) && in.heaters[h].mode != HeaterMode::OFF)
        power += this->hs_[h].out.applied();
    }
    ZoneProbes &probes = this->zs_[z].probes;
    for (size_t i = 0; i < probes.size(); i++) {
      const float t = probes.temp(i);
      const StuckProbe::Change change = probes.check_stuck(i, power, in.now, this->t_);
      const std::string name = this->zs_[z].name + " " + probes.name(i);
      if (change == StuckProbe::Change::STUCK) {
        this->log_(format("%s stuck at %.1f C for %s: treated as failed", name.c_str(), t,
                          duration(this->t_.probe_stuck).c_str()));
      } else if (change == StuckProbe::Change::UNSTUCK) {
        this->log_(name + " no longer stuck");
      }
    }
  }
}

// Stepped lost-probe handling: with zone `zone`'s probe gone, its heaters are held at 0 by the
// dimmer, but nothing on that zone can show the dimmer obeyed. They're "witnessed" when every
// active heater linked to it is also linked to another live zone whose heaters are all at 0: the
// runaway and over-temperature rules on that zone then catch a channel that's still heating.
bool Controller::lost_zone_witnessed_(const Inputs &in, int zone) const {
  for (int h = 0; h < this->nh_; h++) {
    if (in.heaters[h].mode == HeaterMode::OFF || !linked_to(in.heaters[h].links, zone))
      continue;
    bool witnessed = false;
    for (int w = 0; w < this->zones() && !witnessed; w++)
      witnessed =
          w != zone && linked_to(in.heaters[h].links, w) && this->zone_fresh(w) && this->zone_heaters_off_(in, w);
    if (!witnessed)
      return false;
  }
  return true;
}

/// Every heater linked to zone `z` is at 0.
bool Controller::zone_heaters_off_(const Inputs &in, int z) const {
  for (int k = 0; k < this->nh_; k++)
    if (linked_to(in.heaters[k].links, z) && this->hs_[k].out.applied() > 0.0f)
      return false;
  return true;
}

/// Every zone heater `h` is linked to is reporting.
bool Controller::links_reporting_(const Inputs &in, int h) const {
  for (int z = 0; z < this->zones(); z++)
    if (linked_to(in.heaters[h].links, z) && !this->zone_fresh(z))
      return false;
  return true;
}

/// The watcher opened its relay on its own (not in the proof test): power goes off here too, at once.
/// If it was only restarting, it's back within a minute and heating resumes. Otherwise it has cut, or
/// it has done this twice in an hour: SCRAM latches.
void Controller::follow_watcher_(const Inputs &in, bool manual) {
  const bool open = in.watcher_fitted && !in.watcher_ok && !manual && !this->watcher_test_ && !this->proof_.running();
  if (!open || this->persist_.scram_latched) {
    this->watcher_opened_ = false;
    return;
  }
  const uint32_t since = in.now - this->watcher_open_ms_;
  if (this->scram_closed_ && elapsed(in.now, this->scram_close_ms_, this->t_.watcher_grace)) {
    const bool again = this->watcher_opens_ && since < HOUR_MS;
    this->watcher_opens_ = this->watcher_opened_ = true;
    this->watcher_open_ms_ = in.now;
    this->cut_power_();
    this->log_("The watcher opened its relay: power off");
    if (again)
      this->trip("Independent watcher cut the power");
  } else if (this->watcher_opened_ && since >= this->t_.watcher_back) {
    this->trip("Independent watcher cut the power");
  }
}

void Controller::close_scram_if_safe_(const Inputs &in) {
  // Close when safe, for an active heater or a wanted aux relay (both are fed through SCRAM):
  // not latched, booted a while, outputs at 0, aux relays open, and the watcher (if fitted)
  // allowing it. A heater whose zones aren't all reporting holds it open if a lost probe is set to
  // trip SCRAM; otherwise only that heater stays off, as after a probe is lost while running. One
  // with no zone never runs, so it doesn't count.
  if (this->persist_.scram_latched || this->scram_closed_ || this->any_aux_closed_() ||
      !elapsed(in.now, this->boot_ms_, this->t_.boot_close_delay))
    return;
  bool any_active = aux_wanted(in);
  for (int h = 0; h < this->nh_; h++) {
    if (this->hs_[h].out.applied() > 0.0f)
      return;
    if (in.heaters[h].mode == HeaterMode::OFF || in.heaters[h].links.empty())
      continue;
    if (this->links_reporting_(in, h))
      any_active = true;
    else if (in.lost_probe == LostProbeAction::SCRAM)
      return;
  }
  if (!any_active || (in.watcher_fitted && !in.watcher_ok))
    return;
  this->set_relay_(true);
  this->scram_closed_ = true;
  this->scram_close_ms_ = in.now;
  this->set_reason_("Normal");
}

// ---------------------------------------------------------------------------
// Manual relay test: hold the SCRAM relay open or closed by hand, outputs at 0
// ---------------------------------------------------------------------------
bool Controller::manual_relay_(const Inputs &in) const {
  return in.tests.relay_test != RelayTest::AUTOMATIC && !this->relay_test_timed_out_;
}

void Controller::track_relay_test_(const Inputs &in) {
  if (in.tests.relay_test == RelayTest::AUTOMATIC) {
    if (this->relay_test_since_ != 0) {
      this->log_("Manual relay test ended");
      if (!this->persist_.scram_latched)
        this->set_reason_("Normal");
    }
    this->relay_test_since_ = 0;
    this->relay_test_timed_out_ = false;
    return;
  }
  if (this->relay_test_since_ == 0) {
    this->relay_test_since_ = in.now != 0 ? in.now : 1;
    this->log_(in.tests.relay_test == RelayTest::HELD_OPEN
                   ? "Manual relay test: SCRAM relay held open"
                   : "Manual relay test: SCRAM relay held closed, outputs at 0");
  }
  if (!this->relay_test_timed_out_ && elapsed(in.now, this->relay_test_since_, RELAY_TEST_MAX_MS)) {
    this->relay_test_timed_out_ = true;
    this->log_("Manual relay test ended after 30 min: back to normal control");
  }
}

void Controller::hold_relay_for_test_(const Inputs &in) {
  if (this->scram_closed_ && this->any_aux_closed_())
    return;  // the aux relays open first, or SCRAM would break their load
  // A latched trip always wins. Close only once every output is at 0 and every aux relay has
  // dropped, so the contacts never make onto a load.
  bool want =
      in.tests.relay_test == RelayTest::HELD_CLOSED && !this->persist_.scram_latched && !this->any_aux_closed_();
  for (int h = 0; h < this->nh_ && want; h++)
    want = this->hs_[h].out.applied() <= 0.0f;
  if (want == this->relay_on_ && want == this->scram_closed_)
    return;
  this->set_relay_(want);
  this->scram_closed_ = want;
  if (want)
    this->scram_close_ms_ = in.now;
  this->set_reason_("Manual relay test");
}

void Controller::run_proof_test_(const Inputs &in) {
  ProofTest::Input pi{};
  pi.scram_closed = this->scram_closed_;
  pi.scram_latched = this->persist_.scram_latched;
  pi.tuning = this->any_tuning_();
  pi.clock_valid = in.time_valid;
  pi.when = in.when;
  pi.schedule = &this->test_schedule_;
  pi.relay_fault = this->relay_.fault();
  pi.watcher_fitted = in.watcher_fitted;
  pi.watcher_ok = in.watcher_ok;
  pi.mains_hz = in.mains_hz;
  switch (this->proof_.update(pi, in.now, this->t_, [this](const std::string &m) { this->log_(m); })) {
    case ProofTest::Command::OPEN_RELAY:
      this->set_relay_(false);
      break;
    case ProofTest::Command::CLOSE_RELAY:
      this->set_relay_(true);
      this->scram_close_ms_ = in.now;
      break;
    case ProofTest::Command::WATCHER_OPEN:
      this->watcher_test_ = true;
      this->io_.set_watcher_test(true);
      break;
    case ProofTest::Command::WATCHER_CLOSE:
      this->watcher_test_ = false;
      this->io_.set_watcher_test(false);
      break;
    case ProofTest::Command::RESETTLE:
      this->scram_close_ms_ = in.now;
      break;
    case ProofTest::Command::NONE:
      break;
  }
}

void Controller::update_alarms_(const Inputs &in) {
  std::vector<std::string> items;
  if (this->persist_.scram_latched)
    items.push_back("SCRAM tripped: " + this->scram_reason_);
  for (int z = 0; z < this->zones(); z++)
    this->zone_alarms_(in, z, items);
  for (int h = 0; h < this->nh_; h++) {
    const char *lamp = lamp_fault_text(this->hs_[h].lamp.fault());
    if (lamp != nullptr)
      items.push_back(format("%s %s", this->heater_name(h).c_str(), lamp));
    if (this->no_zone_linked(h))
      items.push_back(this->heater_name(h) + " has no zone linked");
  }
  this->device_alarms_(in, items);

  this->alarms_ = join(items);
  // Each alarm once, until they've all cleared (one hovering at a limit would fill the log).
  const std::string raised = items_in(this->alarms_, this->alarms_logged_, false);
  if (!raised.empty())
    this->log_("Alarm raised: " + raised);
  else if (this->alarms_.empty() && !this->alarms_logged_.empty())
    this->log_("All alarms cleared");
  if (this->alarms_.empty())
    this->alarms_logged_.clear();
  else if (!raised.empty())
    this->alarms_logged_ = join({this->alarms_logged_, raised});
}

/// The alarms that aren't about a zone or heater: relays, watcher, jobs, clock, schedule.
void Controller::device_alarms_(const Inputs &in, std::vector<std::string> &items) const {
  const char *relay = relay_fault_text(this->relay_.fault());
  if (relay != nullptr) {
    const bool stopped = this->weld_ == WeldPolicy::STOP && this->relay_.fault() == RelayFault::STUCK_CLOSED;
    items.push_back(std::string(relay) + (stopped ? ": dimmers and relays stopped until it's replaced" : ""));
  }
  if (in.watcher_fitted)
    this->watcher_alarms_(in, items);
  if (this->manual_relay_(in))
    items.emplace_back("Manual relay test on: dimmers at 0, relays off");
  if (!in.job_faults.empty())
    items.push_back(in.job_faults);
  if (this->clock_battery_fault_)
    items.emplace_back("Clock battery");
  if (!this->test_schedule_.error().empty())
    items.push_back("Self-test schedule not understood (" + this->test_schedule_.error() + "), still using \"" +
                    this->test_schedule_.text() + "\"");
}

/// The fitted watcher's alarms.
void Controller::watcher_alarms_(const Inputs &in, std::vector<std::string> &items) const {
  if (!in.watcher_ok && !this->watcher_test_)
    items.emplace_back("Watcher not allowing heating");
  if (in.watcher_lost)
    items.emplace_back("No contact with the watcher, by wire or Wi-Fi");
  else if (in.watcher_wire_down)
    items.emplace_back("Watcher's wire is failing: using Wi-Fi instead");
  if (in.watcher_behind)
    items.emplace_back("Watcher hasn't taken the latest settings");
}

/// Zone `z`'s alarms: each probe that's lost, and its temperature.
void Controller::zone_alarms_(const Inputs &in, int z, std::vector<std::string> &items) const {
  const std::string &name = this->zs_[z].name;
  const ZoneProbes &probes = this->zs_[z].probes;
  const bool settled = elapsed(in.now, this->boot_ms_, this->t_.alarm_boot_grace);
  for (size_t i = 0; i < probes.size() && settled; i++) {
    if (!probes.live(i))
      items.push_back(name + " " + probes.name(i) + (probes.stuck(i) ? " stuck" : " not reporting") +
                      (probes.now().standing_in ? " (heating on the rest)" : ""));
  }
  if (!probes.now().fresh && settled)
    return;
  if (this->zone_below_min(z))
    items.push_back(name + " below min");
  else if (this->zone_at_max(z))
    items.push_back(name + " at max");
}

namespace {
void add_stuck_probes(const std::string &zone, const ZoneProbes &probes, std::vector<std::string> &items) {
  for (size_t i = 0; i < probes.size(); i++) {
    if (probes.stuck(i))
      items.push_back(zone + " " + probes.name(i) + " stuck");
  }
}
}  // namespace

std::string Controller::self_test_summary() const {
  std::vector<std::string> items;
  if (this->relay_.fault() == RelayFault::STUCK_CLOSED)
    items.emplace_back("SCRAM relay stuck closed");
  if (this->relay_.fault() == RelayFault::NO_MAINS)
    items.emplace_back("No mains at dimmer with SCRAM on");
  for (const Zone &z : this->zs_)
    add_stuck_probes(z.name, z.probes, items);
  if (this->clock_battery_fault_)
    items.emplace_back("Clock lost time: check DS3231 battery");
  if (this->relay_.fault() == RelayFault::WATCHER_STUCK)
    items.emplace_back("Watcher relay stuck closed");
  for (int h = 0; h < this->nh_; h++) {
    if (this->hs_[h].lamp.fault() == LampFault::NO_HEAT)
      items.push_back(
          format("%s gives no heat (lamp blown or unplugged, or dimmer channel dead)", this->heater_name(h).c_str()));
    if (this->hs_[h].lamp.fault() == LampFault::STUCK_ON)
      items.push_back(format("%s stuck on", this->heater_name(h).c_str()));
  }
  return items.empty() ? std::string("All OK") : join(items);
}

// ---------------------------------------------------------------------------
// Auxiliary relays: Off, On, or switched by jobs
// ---------------------------------------------------------------------------
bool Controller::aux_wanted(const Inputs &in, int a) {
  const AuxMode mode = a < static_cast<int>(in.aux_modes.size()) ? in.aux_modes[a] : AuxMode::JOBS;
  const bool demand = a < static_cast<int>(in.aux_job_demand.size()) && in.aux_job_demand[a];
  return mode == AuxMode::ON || (mode == AuxMode::JOBS && demand);
}

bool Controller::aux_wanted(const Inputs &in) {
  const int n = static_cast<int>(in.aux_modes.size());
  for (int a = 0; a < n; a++) {
    if (aux_wanted(in, a))
      return true;
  }
  return false;
}

bool Controller::any_aux_closed_() const {
  return std::any_of(this->aux_state_.begin(), this->aux_state_.end(), [](int8_t s) { return s == 1; });
}

void Controller::set_aux_(int a, bool on) {
  if (this->aux_state_[a] != static_cast<int8_t>(on)) {
    this->aux_state_[a] = static_cast<int8_t>(on);
    this->io_.set_aux(a, on);
  }
}

// The aux relays are fed through SCRAM (and the watcher), so they can switch any load, heat
// included. Each one closes only once SCRAM has closed and settled, so SCRAM never makes onto an
// aux load, and opens before SCRAM does: on a trip, for the proof test, and when it isn't wanted.
void Controller::step_aux(const Inputs &in) {
  const bool powered = this->heater_power_ok_(in.now) && !this->manual_relay_(in);
  for (int a = 0; a < this->naux_; a++)
    this->set_aux_(a, powered && aux_wanted(in, a));
}

// ---------------------------------------------------------------------------
// PID self-tuning: start automatically, capture the result, store PI gains
// ---------------------------------------------------------------------------
void Controller::step_self_tune(const Inputs &in) {
  this->finish_tunes_(in);
  if (this->any_tuning_() || !this->heater_power_ok_(in.now)) {
    for (Heater &heater : this->hs_)
      heater.tune_hold_since = 0;
    return;
  }
  this->start_tune_if_due_(in);
}

void Controller::finish_tunes_(const Inputs &in) {
  // ESPHome's autotuner writes its gains to the PID when it finishes, so they differ from
  // what was last written.
  for (int h = 0; h < this->nh_; h++) {
    if (!this->hs_[h].tuning)
      continue;
    PidPort &pid = this->io_.pid(h);
    if (fabsf(pid.kp() - this->hs_[h].applied_kp) < 1e-7f && fabsf(pid.ki() - this->hs_[h].applied_ki) < 1e-9f) {
      this->stop_tune_if_overtaken_(in, h);
      continue;
    }
    const Gains g = zn_pid_to_pi(pid.kp(), pid.ki());
    this->io_.store_gains(h, g.kp, g.ki);
    this->hs_[h].applied_kp = -1.0f;  // the regulation step writes the (shared) gains next time
    this->hs_[h].applied_ki = -1.0f;
    this->record_tune_(in, h);
    this->end_tune_(h);
    this->log_(format("%s self-tune done after %.1f h: kp %.4f, ki %.6f", this->heater_name(h).c_str(),
                      static_cast<float>(in.now - this->hs_[h].tune_start_ms) / HOUR_MS, g.kp, g.ki));
  }
}

/// What heater `h` was tuned for, so it isn't tuned again until that changes.
void Controller::record_tune_(const Inputs &in, int h) {
  TuneRecord &rec = this->persist_.tuned[h];
  rec.tuned = true;
  rec.links = this->links_key_(in, h);
  rec.peers = this->hs_[h].tune_peers.fingerprint();
  rec.hold = this->hs_[h].tune_start_power;
  rec.target = this->io_.pid(h).target();
  rec.day = static_cast<uint32_t>(std::max(0L, in.utc_day));
  this->io_.save();
}

/// Heater `h`'s test is over: the heaters held for it regulate again.
void Controller::end_tune_(int h) {
  this->hs_[h].tuning = false;
  for (Heater &heater : this->hs_)
    heater.freeze = -1.0f;
}

/// A heater held for another's test has a new target of its own.
bool Controller::held_target_moved_() const {
  return std::any_of(this->hs_.begin(), this->hs_.end(), [](const Heater &k) {
    return k.freeze >= 0.0f && fabsf(k.freeze_target - k.reg_target) >= TUNE_SAME_TARGET;
  });
}

/// A test holds the target still and puts off the relay self-test, so it mustn't outlast its
/// conditions: it's dropped, and the old gains kept, if the heater leaves Auto or loses power or its
/// reading, its target moves on, or it takes too long (then it isn't tried again until something changes).
void Controller::stop_tune_if_overtaken_(const Inputs &in, int h) {
  const PidPort &pid = this->io_.pid(h);
  const bool too_long = elapsed(in.now, this->hs_[h].tune_start_ms, this->t_.tune_max);
  const bool as_started =
      in.heaters[h].mode == HeaterMode::AUTO && this->heater_power_ok_(in.now) && !this->manual_relay_(in) &&
      fabsf(pid.target() - this->hs_[h].reg_target) < TUNE_SAME_TARGET && !this->held_target_moved_();
  if (as_started && !too_long)
    return;
  if (as_started)
    this->record_tune_(in, h);
  this->stop_tune_(h, as_started ? "it took too long" : "its mode, power, reading or target changed");
}

/// Drops heater `h`'s test, keeping the gains it had.
void Controller::stop_tune_(int h, const char *why) {
  this->io_.pid(h).stop_autotune();
  this->end_tune_(h);
  this->log_(this->heater_name(h) + " self-tune stopped: " + why);
}

void Controller::start_tune_if_due_(const Inputs &in) {
  // A test starts when a heater needs one: "retune now" was pressed; never tuned or its zone
  // links changed; conditions changed (same zone-sharing heaters and target, but clearly
  // different power to hold it: season, room, lamp swapped); or the periodic backstop.
  // Automatic starts wait until it has held its target for a while with its schedule flat
  // for 4 h ahead. One heater at a time.
  const auto links = this->links_(in);
  const auto modes = this->modes_(in);
  for (int h = 0; h < this->nh_; h++) {
    const bool live = this->track_hold_(in, h);
    if (this->hs_[h].applied_kp < 0.0f)
      continue;  // gains not written yet (just booted or just tuned)
    const char *why = nullptr;
    if (this->hs_[h].tune_request && live) {
      why = "requested";
    } else if (in.auto_tune && in.time_valid && this->hs_[h].tune_hold_since != 0 &&
               elapsed(in.now, this->hs_[h].tune_hold_since, this->t_.tune_hold)) {
      const TuneSituation now{this->links_key_(in, h), zone_peers(h, links, modes).fingerprint(),
                              this->hs_[h].hold_power, this->hs_[h].reg_target, in.utc_day};
      why = tune_reason(this->persist_.tuned[h], now, this->t_.retune_days);
      if (why != nullptr &&
          (!in.scheduled_at || !schedule_flat(links[h], this->zones(), in.minute_of_day, in.scheduled_at)))
        why = nullptr;
    }
    if (why != nullptr) {
      this->start_tune_(in, h, zone_peers(h, links, modes), why);
      return;
    }
  }
}

/// Follows how long, and on how much power, an Auto heater has held its target. Returns
/// whether it could be tuned now (Auto, linked, live, not boosting).
bool Controller::track_hold_(const Inputs &in, int h) {
  const bool is_auto = in.heaters[h].mode == HeaterMode::AUTO;
  const float t = this->hs_[h].reg_temp;
  const float g = this->hs_[h].reg_target;
  const bool live =
      is_auto && !in.heaters[h].links.empty() && !this->hs_[h].out.min_boost() && !std::isnan(t) && !std::isnan(g);
  if (this->hs_[h].tune_request && !is_auto) {
    this->hs_[h].tune_request = false;
    this->log_("Retune request dropped: dimmer not in Auto");
  }
  if (live && fabsf(t - g) < TUNE_HOLD_BAND) {
    this->hs_[h].hold_power = smooth_hold(this->hs_[h].hold_power, this->hs_[h].demand);
    if (this->hs_[h].tune_hold_since == 0)
      this->hs_[h].tune_hold_since = in.now;
  } else {
    this->hs_[h].tune_hold_since = 0;
    this->hs_[h].hold_power = -1.0f;
  }
  return live;
}

/// Starts heater h's relay test. Auto heaters sharing its zones (`peers`) hold their output
/// during it, so it measures this heater alone.
void Controller::start_tune_(const Inputs &in, int h, const IndexSet &peers, const char *why) {
  const float hold = this->hs_[h].hold_power >= 0.0f ? this->hs_[h].hold_power : 0.5f;  // not known: the whole range
  const RelayBand band = relay_band(hold);
  for (int k = 0; k < this->nh_; k++) {
    if (!peers.has(k))
      continue;
    this->hs_[k].freeze = this->hs_[k].demand;
    this->hs_[k].freeze_target = this->hs_[k].reg_target;
  }
  PidPort &pid = this->io_.pid(h);
  pid.start_autotune(TUNE_NOISE_BAND, band.positive, band.negative);
  this->hs_[h].tuning = true;
  this->hs_[h].tune_request = false;
  this->hs_[h].tune_start_ms = in.now;
  this->hs_[h].tune_start_power = hold;
  this->hs_[h].tune_peers = peers;
  this->hs_[h].tune_hold_since = 0;
  this->log_(format("%s self-tune started (%s) at %.1f C: relay %.0f-%.0f %% power%s", this->heater_name(h).c_str(),
                    why, pid.target(), band.negative * 100.0f, band.positive * 100.0f,
                    !peers.empty() ? ", dimmers sharing its zones held" : ""));
}

// ---------------------------------------------------------------------------
// Commands
// ---------------------------------------------------------------------------
void Controller::set_reason_(const std::string &reason) {
  this->scram_reason_ = reason;
  this->io_.scram_reason(reason);
}

/// Outputs and aux relays off first, then open the relay.
void Controller::cut_power_() {
  for (int h = 0; h < this->nh_; h++) {
    this->hs_[h].out.cut();
    this->io_.set_dimmer(h, 0.0f);
  }
  for (int a = 0; a < this->naux_; a++)
    this->set_aux_(a, false);
  this->set_relay_(false);
  this->scram_closed_ = false;
}

void Controller::trip(const std::string &reason) {
  this->cut_power_();
  const bool first = !this->persist_.scram_latched;
  this->persist_.scram_latched = true;
  if (first) {
    this->io_.save();
    this->set_reason_(reason);
    this->log_("SCRAM TRIP: " + reason);
  }
}

void Controller::reset_scram() {
  this->persist_.scram_latched = false;
  this->io_.save();
  for (Heater &heater : this->hs_)
    heater.lamp.clear_stuck_on();
  this->set_reason_("Reset by user");
  this->log_("SCRAM reset by user");
  this->io_.stop_sound();
}

void Controller::request_retune(int heater) {
  if (heater < 0 || heater >= this->nh_)
    return;
  // Queued: started as soon as the heater is in Auto with power and a live probe (it doesn't
  // wait for a flat schedule).
  this->hs_[heater].tune_request = true;
  this->log_(format("%s retune requested", this->heater_name(heater).c_str()));
}

void Controller::silence_buzzer() {
  this->buzzer_.silence(this->persist_.scram_latched, this->alarms_);
  this->io_.stop_sound();
  this->log_("Buzzer silenced");
}

bool Controller::play_if_allowed(const std::string &tune, BuzzerMode mode) {
  if (!BuzzerPolicy::may_play(mode, this->persist_.scram_latched, this->io_.sound_playing()))
    return false;
  this->io_.play(tune);
  return true;
}

void Controller::network_time_synced() {
  // If the clock has been set before but came up without valid time this boot, its battery is
  // flat or missing.
  if (this->persist_.rtc_ever_set && !this->clock_ok_at_boot_ && !this->clock_battery_fault_) {
    this->clock_battery_fault_ = true;
    this->log_("SELF-TEST FAULT: clock lost time while powered off: check the DS3231 battery");
  }
  if (!this->persist_.rtc_ever_set) {
    this->persist_.rtc_ever_set = true;
    this->io_.save();
  }
}

void Controller::set_heater_name(int h, const std::string &name) {
  if (h < 0 || h >= this->nh_)
    return;
  this->hs_[h].name = name.empty() ? "Dimmer " + std::to_string(h + 1) : name;
  this->hs_[h].lamp.set_name(this->hs_[h].name);
}

}  // namespace esphome::viv_core
