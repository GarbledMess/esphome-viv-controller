// Jobs: wiring the engine (jobs.cpp) to entities, aux relays and Home Assistant: actions out,
// entity states in (job inputs, and confirming a device really switched).
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/api_server.h"
#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/homeassistant_service.h"
#define VIV_HA_ACTIONS
#endif

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.jobs";
using viv_core::jobs::Src;
using viv_core::jobs::Target;
using Expect = JobSlot::Expect;

static constexpr uint32_t FEEDBACK_WAIT_MS = 20000;    // an on/off action has this long to show in HA
static constexpr uint32_t RESUBSCRIBE_GAP_MS = 10000;  // at most one HA reconnect for new inputs this often
static constexpr uint32_t STATUS_EVERY_MS = 5000;      // job status text and the page's list
static constexpr int MAX_UNANSWERED = 12;              // HA confirmations awaited at once
static constexpr size_t MAX_STATUS = 250;              // a text sensor holds 255 characters

namespace {

bool ends_with(const std::string &s, const char *suf) {
  const size_t n = strlen(suf);
  return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}

bool ha_connected() {
#ifdef VIV_HA_ACTIONS
  return api::global_api_server != nullptr && api::global_api_server->is_connected();
#else
  return false;
#endif
}

// The target entity's state, as the device reported it to HA: is it on, off, or can't tell?
bool state_is_on(const std::string &s) {
  return !s.empty() && s != "off" && s != "closed" && s != "unavailable" && s != "unknown" && s != "idle";
}
bool state_is_off(const std::string &s) { return s == "off" || s == "closed" || s == "idle"; }

std::string job_label(int i, const std::string &name) {
  return "Job " + std::to_string(i + 1) + (name.empty() ? "" : " (" + name + ")");
}

void replace_all(std::string &s, const std::string &key, const std::string &with) {
  for (size_t p = s.find(key); p != std::string::npos; p = s.find(key, p + with.size()))
    s.replace(p, key.size(), with);
}

}  // namespace

bool VivSchedule::job_aux_demand(int a) const {
  for (int i = 0; i < this->engine_.size(); i++) {
    const auto &j = this->engine_.job(i);
    if (j.valid && j.target == Target::AUX && j.aux == a && this->engine_.running(i))
      return true;
  }
  return false;
}

std::string VivSchedule::job_faults() const {
  std::string o;
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
    const auto &f = this->jobs_[i].fault;
    if (f.empty() || !this->engine_.enabled(i))
      continue;
    if (!o.empty())
      o += "; ";
    o += job_label(i, this->engine_.job(i).name) + ": " + f;
  }
  return o;
}

// Jobs that switch the same Home Assistant entity act as one: it's on while any of them runs.
// One-shot actions (no entity) are each their own.
std::string VivSchedule::job_key_(int i) const {
  const auto &j = this->engine_.job(i);
  return j.entity.empty() ? "#" + std::to_string(i) : j.entity;
}

// ---------------------------------------------------------------------------
// Home Assistant actions
// ---------------------------------------------------------------------------
/// A data value with {value}, {level}, {name}, {job} and {alarms} filled in.
std::string VivSchedule::ha_data_value_(int i, const std::string &text) const {
  const auto &j = this->engine_.job(i);
  char num[24];
  char lvl[24];
  const float v = this->engine_.last_value(i);
  if (std::isnan(v))
    snprintf(num, sizeof(num), "unknown");
  else
    snprintf(num, sizeof(num), "%.1f", v);
  snprintf(lvl, sizeof(lvl), j.step >= 1.0f ? "%.0f" : "%.1f", this->engine_.level(i));
  std::string s = text;
  replace_all(s, "{value}", num);
  replace_all(s, "{level}", lvl);
  replace_all(s, "{name}", j.name.empty() ? "Job " + std::to_string(i + 1) : j.name);
  replace_all(s, "{job}", std::to_string(i + 1));
  replace_all(s, "{alarms}", this->job_alarm_text_.empty() ? std::string("none") : this->job_alarm_text_);
  return s;
}

#ifdef VIV_HA_ACTIONS
namespace {
/// The action's entity_id, and (when starting) the job's data= values. The request points into
/// `j` and `values`, so both must outlive sending it.
void fill_ha_data(api::HomeassistantActionRequest &req, const viv_core::jobs::Job &j,
                  const std::vector<std::string> &values, bool with_data) {
  static const std::string ENTITY_ID = "entity_id";
  if (!j.entity.empty()) {
    req.data.init(1);
    auto &kv = req.data.emplace_back();
    kv.key = ProgmemStringRef(StringRef(ENTITY_ID));
    kv.value = ProgmemStringRef(StringRef(j.entity));
  }
  if (!with_data || values.empty())
    return;
  req.data_template.init(values.size());
  for (size_t k = 0; k < values.size(); k++) {
    auto &kv = req.data_template.emplace_back();
    kv.key = ProgmemStringRef(StringRef(j.data[k].first));
    kv.value = ProgmemStringRef(StringRef(values[k]));
  }
}
}  // namespace
#endif

#if defined(VIV_HA_ACTIONS) && defined(USE_API_HOMEASSISTANT_ACTION_RESPONSES)
/// Asks HA to confirm, so a mistyped action or entity shows up on the job: the request's call id,
/// or 0 (no reply wanted). Capped: a Home Assistant that never answers (too old, or actions not
/// allowed) can't pile up callbacks.
uint32_t VivSchedule::ask_ha_to_confirm_(int i, const std::string &action) {
  if (this->ha_unanswered_ >= MAX_UNANSWERED)
    return 0;
  static uint32_t next_id = 1;
  const uint32_t call_id = next_id++;
  this->ha_unanswered_++;
  api::global_api_server->register_action_response_callback(call_id, [this, i, action](const api::ActionResponse &r) {
    this->ha_unanswered_ = 0;
    if (i >= static_cast<int>(this->jobs_.size()))
      return;
    if (r.is_success()) {
      this->jobs_[i].ha_result.clear();
      return;
    }
    const StringRef &e = r.get_error_message();
    this->jobs_[i].ha_result = "Home Assistant refused " + action + ": " + std::string(e.c_str(), e.size());
    this->log_event("Job " + std::to_string(i + 1) + ": " + this->jobs_[i].ha_result);
  });
  return call_id;
}
#endif

void VivSchedule::ha_send_(int i, bool start) {
  const auto &j = this->engine_.job(i);
  const std::string &action = start ? j.start : j.stop;
  if (action.empty())
    return;
#ifdef VIV_HA_ACTIONS
  auto *api = api::global_api_server;
  if (api == nullptr || !api->is_connected()) {
    this->jobs_[i].ha_result = "Home Assistant not connected: will send when it reconnects";
    return;
  }
  // Sent as templates, so HA turns "40" into a number and can expand its own {{ }} templates too.
  std::vector<std::string> values;
  values.reserve(j.data.size());
  for (const auto &kv : j.data)
    values.push_back(this->ha_data_value_(i, kv.second));
  api::HomeassistantActionRequest req;
  req.service = ProgmemStringRef(StringRef(action));
  fill_ha_data(req, j, values, start);
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  req.call_id = this->ask_ha_to_confirm_(i, action);
#endif
  api->send_homeassistant_action(req);
  this->jobs_[i].ha_result.clear();
  if (start)
    this->engine_.level_sent(i, millis());
  ESP_LOGD(TAG, "Job %d: %s %s", i + 1, action.c_str(), j.entity.c_str());
#else
  this->jobs_[i].ha_result = "Home Assistant actions not built in";
#endif
}

// ---------------------------------------------------------------------------
// Home Assistant states the jobs read
// ---------------------------------------------------------------------------
#if defined(VIV_HA_ACTIONS) && defined(USE_API_HOMEASSISTANT_STATES)
/// Points one of a job's subscriptions at `entity` (and `attribute`), or stops using it ("").
void VivSchedule::sync_subscription_(int i, HaSubscription &sub, const std::string &entity,
                                     const std::string &attribute, bool is_input) {
  if (entity.size() >= sub.entity.size() || attribute.size() >= sub.attribute.size())
    return;
  if (entity.empty()) {  // no longer needed: keep the buffer (HA must never be sent an empty id)
    sub.used = false;
    sub.state.clear();
    sub.have = false;
    return;
  }
  const bool same = entity == sub.entity.data() && attribute == sub.attribute.data();
  if (sub.used && same)
    return;
  sub.used = true;
  if (sub.registered && same)
    return;  // re-used as it was
  memcpy(sub.entity.data(), entity.c_str(), entity.size() + 1);
  memcpy(sub.attribute.data(), attribute.c_str(), attribute.size() + 1);
  sub.state.clear();
  sub.have = false;
  if (!sub.registered)
    this->register_subscription_(i, sub, is_input);
  this->resubscribe_ = true;
}

/// Registers the subscription with the API once; later changes only rewrite its buffers.
void VivSchedule::register_subscription_(int i, HaSubscription &sub, bool is_input) {
  sub.registered = true;
  api::global_api_server->subscribe_home_assistant_state(
      sub.entity.data(), is_input ? sub.attribute.data() : nullptr, [this, i, is_input](StringRef st) {
        HaSubscription &s = is_input ? this->jobs_[i].input : this->jobs_[i].feedback;
        if (!s.used)
          return;
        s.state = std::string(st.c_str(), st.size());
        s.have = true;
      });
}
#endif

// Keep each job's Home Assistant subscriptions (its input, and its target's state) in step with
// its definition. HA hears about a new or changed subscription when it next subscribes, so the
// controller drops the HA connection once (HA reconnects within seconds).
void VivSchedule::jobs_subscriptions_(uint32_t now) {
#if defined(VIV_HA_ACTIONS) && defined(USE_API_HOMEASSISTANT_STATES)
  auto *api = api::global_api_server;
  if (api == nullptr)
    return;
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
    const auto &j = this->engine_.job(i);
    // Confirm on/off actions on a single entity; anything else (a notification, a set-point) has
    // no state to check.
    const bool confirm = j.valid && j.target == Target::HA && !j.entity.empty() &&
                         j.entity.find(',') == std::string::npos &&
                         (ends_with(j.start, ".turn_on") || ends_with(j.stop, ".turn_off"));
    this->sync_subscription_(i, this->jobs_[i].input, j.valid ? j.ha_entity : "", j.valid ? j.ha_attr : "", true);
    this->sync_subscription_(i, this->jobs_[i].feedback, confirm ? j.entity : "", "", false);
  }
  if (this->resubscribe_ && api->is_connected() && now - this->resubscribe_ms_ > RESUBSCRIBE_GAP_MS) {
    this->resubscribe_ = false;
    this->resubscribe_ms_ = now;
    this->log_event("Job inputs changed: reconnecting Home Assistant so it sends their states");
    for (const auto &c : api->active_clients())
      c->on_fatal_error();
  }
  if (!api->is_connected())
    this->resubscribe_ = false;  // HA subscribes afresh when it connects
#endif
}

// After an on/off action, check the device really changed: once more if not, then report it.
void VivSchedule::jobs_feedback_(uint32_t now) {
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++)
    this->check_feedback_(i, now);
}

void VivSchedule::check_feedback_(int i, uint32_t now) {
  auto &s = this->jobs_[i];
  if (s.expect == Expect::NONE || !s.feedback.used) {
    s.expect = Expect::NONE;
    return;
  }
  const std::string &st = s.feedback.state;
  const bool on = s.expect == Expect::ON;
  if (s.feedback.have && (on ? state_is_on(st) : state_is_off(st))) {
    if (!s.fault.empty())
      this->log_event("Job " + std::to_string(i + 1) + ": " + s.feedback.entity.data() + " responding again");
    s.fault.clear();
    s.expect = Expect::NONE;
  } else if (!ha_connected()) {
    s.expect_by = now + FEEDBACK_WAIT_MS;  // can't tell while HA is away
  } else if (static_cast<int32_t>(now - s.expect_by) < 0) {
    return;
  } else if (s.tries == 0) {  // one more try: the first command may have crossed a reconnect
    s.tries = 1;
    s.expect_by = now + FEEDBACK_WAIT_MS;
    this->ha_send_(i, on);
  } else {
    const std::string seen = s.feedback.have ? st : std::string("no state from Home Assistant");
    s.fault = std::string(s.feedback.entity.data()) + (on ? " didn't turn on (" : " didn't turn off (") + seen + ")";
    this->log_event("Job " + std::to_string(i + 1) + ": " + s.fault);
    s.expect = Expect::NONE;
  }
}

// ---------------------------------------------------------------------------
// The jobs, every second
// ---------------------------------------------------------------------------
/// A controller reading for the jobs; NaN when there's none (a stale probe reads as none).
float VivSchedule::job_value_(const viv_core::jobs::Source &s) const {
  const bool zone = s.idx < this->zone_count() && this->zone_fresh_[s.idx];
  switch (s.kind) {
    case Src::TEMP:
      return zone ? this->zones_[s.idx].temperature->state : NAN;
    case Src::HUM:
      return zone && this->zones_[s.idx].humidity != nullptr ? this->zones_[s.idx].humidity->state : NAN;
    case Src::DEV:
      return zone ? this->zones_[s.idx].temperature->state - this->zones_[s.idx].target->state : NAN;
    case Src::HEAT:
      return s.idx < static_cast<int>(this->heaters_.size()) ? this->heaters_[s.idx].output->state : NAN;
    case Src::ALARM:
      return this->job_alarm_ ? 1.0f : 0.0f;
    case Src::SCRAM:
      return this->job_scram_ ? 1.0f : 0.0f;
    default:
      return NAN;
  }
}

void VivSchedule::jobs_tick_() {
  const uint32_t now = millis();
  // Definitions and enable switches (cheap: the engine only re-parses changed text).
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
#ifdef USE_TEXT
    if (this->jobs_[i].def != nullptr)
      this->engine_.set_def(i, this->jobs_[i].def->state);
#endif
    this->engine_.set_enabled(i, this->jobs_[i].enabled == nullptr || this->jobs_[i].enabled->state);
  }
  this->jobs_subscriptions_(now);

  viv_core::jobs::Engine::Inputs in;
  in.now_ms = now;
  if (this->time_valid()) {
    auto t = this->time_->now();
    in.minute = t.hour * 60 + t.minute;
    in.minute_f = static_cast<float>(in.minute) + static_cast<float>(t.second) / 60.0f;
    in.day = t.year * 400 + t.day_of_year;
  }
  in.value = [this](const viv_core::jobs::Source &s) { return this->job_value_(s); };
  in.ha_state = [this](int i) -> const std::string * {
    if (i < 0 || i >= static_cast<int>(this->jobs_.size()) || !this->jobs_[i].input.have)
      return nullptr;
    return &this->jobs_[i].input.state;
  };
  this->engine_.tick(in);

  bool any_ha_change = false;
  this->log_transitions_(any_ha_change);
  const bool resync = this->resync_pending_ && static_cast<int32_t>(now - this->resync_at_) >= 0;
  if (any_ha_change || resync)
    this->ha_sync_(now, resync);
  this->jobs_feedback_(now);
  this->jobs_publish_(false);
}

/// Logs every start and stop, plays start sounds, and sends level updates.
void VivSchedule::log_transitions_(bool &any_ha_change) {
  for (const auto &t : this->engine_.take_transitions()) {
    const auto &j = this->engine_.job(t.job);
    if (t.update) {  // a level job moved: send its start action again with the new {level}
      if (j.target == Target::HA && ha_connected())
        this->ha_send_(t.job, true);
      continue;
    }
    this->log_event(job_label(t.job, j.name) + (t.on ? " on: " : " off: ") + t.why);
    if (t.on && !j.sound.empty() && this->sound_handler_)
      this->sound_handler_(j.sound);
    any_ha_change |= j.target == Target::HA;
  }
}

/// Works out which Home Assistant entities should be on and sends what changed (everything with
/// an off action on a resync), then watches that each on/off really happened.
void VivSchedule::ha_sync_(uint32_t now, bool resync) {
  std::map<std::string, int> want;     // key -> a running job (or -1)
  std::map<std::string, int> stopper;  // key -> some job with a stop action, to switch it off
  this->ha_wanted_(want, stopper);
  // Entities no job uses any more are forgotten.
  for (auto it = this->ha_on_.begin(); it != this->ha_on_.end();)
    it = want.count(it->first) ? std::next(it) : this->ha_on_.erase(it);

  const bool connected = ha_connected();
  for (const auto &[key, running] : want) {
    const auto stop_it = stopper.find(key);
    this->ha_sync_key_(key, running, stop_it == stopper.end() ? -1 : stop_it->second, now, resync, connected);
  }
  if (resync && connected)
    this->resync_pending_ = false;
  if (!connected)
    this->resync_pending_ = true;  // send everything once HA is back
}

/// Per Home Assistant entity (or one-shot key): a job that's running on it, and a job that can
/// switch it off.
void VivSchedule::ha_wanted_(std::map<std::string, int> &want, std::map<std::string, int> &stopper) const {
  for (int i = 0; i < this->engine_.size(); i++) {
    const auto &j = this->engine_.job(i);
    if (!j.valid || j.target != Target::HA)
      continue;
    const std::string k = this->job_key_(i);
    auto w = want.emplace(k, -1).first;
    if (this->engine_.running(i) && w->second < 0)
      w->second = i;
    if (!j.stop.empty())
      stopper.emplace(k, i);
  }
}

/// One entity: sends its start (a running job's) or stop (`stopper`'s) action if it changed, or
/// on a resync if it has an off action.
void VivSchedule::ha_sync_key_(const std::string &key, int running, int stopper, uint32_t now, bool resync,
                               bool connected) {
  const bool on = running >= 0;
  const auto prev = this->ha_on_.find(key);
  const bool changed = prev == this->ha_on_.end() || prev->second != on;
  if (!changed && !resync)
    return;
  const int ji = on ? running : stopper;
  // On resync, only re-send things with an off action (a switch, not a notification).
  if (on && (changed || !this->engine_.job(ji).stop.empty()))
    this->ha_send_(ji, true);
  else if (!on && ji >= 0)
    this->ha_send_(ji, false);
  if (!connected)
    return;
  if (changed && ji >= 0)
    this->expect_feedback_(key, on, now);
  this->ha_on_[key] = on;
}

/// Every job on `key` that watches its entity's state expects it to turn on or off shortly.
void VivSchedule::expect_feedback_(const std::string &key, bool on, uint32_t now) {
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
    auto &s = this->jobs_[i];
    if (this->job_key_(i) != key || !s.feedback.used)
      continue;
    s.expect = on ? Expect::ON : Expect::OFF;
    s.expect_by = now + FEEDBACK_WAIT_MS;
    s.tries = 0;
  }
}

// ---------------------------------------------------------------------------
// Status, for Home Assistant and the page
// ---------------------------------------------------------------------------
std::string VivSchedule::job_status_(int i, uint32_t now) const {
  const auto &s = this->jobs_[i];
  const auto &j = this->engine_.job(i);
  std::string st = this->engine_.status(i, now);
  if (j.valid && j.has_level && this->engine_.running(i)) {
    char b[32];
    snprintf(b, sizeof(b), ", level %.0f", this->engine_.level(i));
    st += b;
  }
  if (j.valid && !j.ha_entity.empty() && this->engine_.enabled(i))
    st += s.input.have ? " · " + j.ha_entity + " " + s.input.state
                       : " · waiting for " + j.ha_entity + " from Home Assistant";
  if (!s.fault.empty())
    st += " (" + s.fault + ")";
  if (!s.ha_result.empty())
    st += " (" + s.ha_result + ")";
  if (st.size() > MAX_STATUS)
    st.resize(MAX_STATUS);
  return st;
}

void VivSchedule::jobs_publish_(bool force) {
  const uint32_t now = millis();
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
    auto *b = this->jobs_[i].running;
    const bool r = this->engine_.running(i);
    if (b != nullptr && (force || !b->has_state() || b->state != r))
      b->publish_state(r);
  }
  if (!force && now - this->jobs_pub_ms_ < STATUS_EVERY_MS)
    return;
  this->jobs_pub_ms_ = now;
  JsonDocument doc;
  JsonArray list = doc["jobs"].to<JsonArray>();
  for (int i = 0; i < static_cast<int>(this->jobs_.size()); i++) {
    auto &s = this->jobs_[i];
    const std::string st = this->job_status_(i, now);
    if (s.status != nullptr && (force || st != s.last_status))
      s.status->publish_state(st);
    s.last_status = st;
    JsonObject jo = list.add<JsonObject>();
    jo["def"] = this->engine_.text(i);
    jo["en"] = this->engine_.enabled(i);
    jo["on"] = this->engine_.running(i);
    jo["status"] = st;
  }
  // What the job editor may offer: z1..zN, h1..hN, aux1..auxN.
  JsonObject limits = doc["limits"].to<JsonObject>();
  limits["zones"] = this->engine_.limits().zones;
  limits["heaters"] = this->engine_.limits().heaters;
  limits["aux"] = this->engine_.limits().aux;
  std::string o;
  serializeJson(doc, o);
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  this->jobs_json_cache_.swap(o);
}

std::string VivSchedule::jobs_json() {
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  if (!this->jobs_json_cache_.empty())
    return this->jobs_json_cache_;
  JsonDocument doc;  // before the first publish: no jobs yet
  doc["jobs"].to<JsonArray>();
  std::string o;
  serializeJson(doc, o);
  return o;
}

std::string VivSchedule::queue_job(int i, bool set_def, const std::string &def, int enabled, bool run_now) {
  if (i < 0 || i >= static_cast<int>(this->jobs_.size()))
    return "no such job";
  if (set_def && def.size() > viv_core::jobs::MAX_TEXT)
    return "too long: " + std::to_string(viv_core::jobs::MAX_TEXT) + " characters at most";
  if (set_def && !def.empty()) {
    const auto j = viv_core::jobs::parse_job(def, this->engine_.limits());
    if (!j.valid)
      return j.error;
  }
  this->defer(
      [this, i, def, enabled, run_now, set_def]() { this->apply_job_change_(i, set_def, def, enabled, run_now); });
  return "";
}

/// queue_job's change, in the main loop: through the entities, so HA and the page see it too.
void VivSchedule::apply_job_change_(int i, bool set_def, const std::string &def, int enabled, bool run_now) {
#ifdef USE_TEXT
  if (set_def && this->jobs_[i].def != nullptr && this->jobs_[i].def->state != def) {
    auto call = this->jobs_[i].def->make_call();
    call.set_value(def);
    call.perform();
  }
#endif
  if (enabled >= 0 && this->jobs_[i].enabled != nullptr) {
    if (enabled)
      this->jobs_[i].enabled->turn_on();
    else
      this->jobs_[i].enabled->turn_off();
  }
  this->jobs_tick_();  // apply at once
  if (run_now)
    this->engine_.run_now(i, millis());
  this->jobs_publish_(true);
}

}  // namespace viv_schedule
}  // namespace esphome
