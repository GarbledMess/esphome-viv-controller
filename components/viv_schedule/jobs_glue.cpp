// Jobs: the list the user sets up on the page (viv_core/job_list.h), kept in flash, and wiring
// the engine (jobs.cpp) to the aux relays and Home Assistant: actions out, entity states in (job
// inputs, and confirming a device really switched).
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"
#include "esphome/core/version.h"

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
using Expect = JobRuntime::Expect;
using viv_core::JobDef;
using viv_core::MAX_JOBS;

static constexpr uint32_t FEEDBACK_WAIT_MS = 20000;      // an on/off action has this long to show in HA
static constexpr uint32_t RESUBSCRIBE_GAP_MS = 10000;    // at most one HA reconnect for new inputs this often
static constexpr uint32_t STATUS_EVERY_MS = 5000;        // job status text and the page's list
static constexpr uint32_t HA_GONE_MS = 5 * 60 * 1000;    // HA away this long: its last readings don't count
static constexpr int MAX_UNANSWERED = 12;                // HA confirmations awaited at once
static constexpr size_t MAX_STATUS = 250;                // a status line, at most
static constexpr uint32_t JOB_INDEX_MAGIC = 0x564A4931;  // "VJI1"
static constexpr uint32_t JOB_MAGIC = 0x564A5231;        // "VJR1"
static const char *const JOB_INDEX_KEY = "viv_jobs_v1";
static const char *const JOB_KEY = "viv_job_v1_";  // + job id

/// Which jobs there are, in order, and the next id to give.
struct __attribute__((packed)) JobIndexRecord {
  uint32_t magic;
  uint16_t next_id;
  uint8_t count;
  uint16_t ids[MAX_JOBS];
};

/// One job, under its own key.
struct __attribute__((packed)) JobRecord {
  uint32_t magic;
  uint8_t enabled;
  uint8_t len;
  char text[viv_core::jobs::MAX_TEXT];
};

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
  for (int i = 0; i < static_cast<int>(this->jrt_.size()); i++) {
    const auto &f = this->jrt_[i].fault;
    if (f.empty() || !this->engine_.enabled(i))
      continue;
    if (!o.empty())
      o += "; ";
    o += this->job_label_(i) + ": " + f;
  }
  return o;
}

/// The job's name, or "Job <id>" if its text has none.
std::string VivSchedule::job_label_(int i) const {
  const std::string &name = this->engine_.job(i).name;
  return name.empty() ? "Job " + std::to_string(this->engine_.ids()[i]) : name;
}

// ---------------------------------------------------------------------------
// The list in flash
// ---------------------------------------------------------------------------
void VivSchedule::load_jobs_() {
  JobIndexRecord index{};
  if (this->pref_(JOB_INDEX_KEY, sizeof(index)).load(&index) && index.magic == JOB_INDEX_MAGIC) {
    for (int k = 0; k < index.count && k < MAX_JOBS; k++) {
      JobRecord rec{};
      if (!this->pref_(JOB_KEY + std::to_string(index.ids[k]), sizeof(rec)).load(&rec) || rec.magic != JOB_MAGIC)
        continue;
      JobDef j;
      j.id = index.ids[k];
      j.text.assign(rec.text, std::min<size_t>(rec.len, viv_core::jobs::MAX_TEXT));
      j.enabled = rec.enabled != 0;
      this->jobs_list_.add(j);
    }
    this->jobs_list_.set_next_id(std::max(this->jobs_list_.next_id(), index.next_id));
  } else {
    this->first_boot_jobs_();
  }
  this->sync_job_runtime_();
  this->jobs_limits_changed_();
}

/// No list stored: the first boot with this firmware. The old "Job N" slots' stored text and
/// "Job N enabled" states become the list, each job keeping its number as its id (so "job3" in
/// another job still means it); slots never stored take the YAML's starting jobs, off, as the
/// old slots started.
void VivSchedule::first_boot_jobs_() {
  const int slots = std::max(this->old_job_slots_, static_cast<int>(this->starting_jobs_.size()));
  std::vector<viv_core::JobSlot> old(static_cast<size_t>(slots));
  int carried = 0;
  for (int n = 0; n < slots; n++) {
    const std::string label = "Job " + std::to_string(n + 1);
    if (n < this->old_job_slots_ && old_text(label, old[n].text))
      carried++;
    else if (n < static_cast<int>(this->starting_jobs_.size()))
      old[n].text = this->starting_jobs_[n];
    if (n < this->old_job_slots_ && old_switch(label + " enabled", old[n].enabled))
      carried++;
  }
  const int added = viv_core::import_job_slots(this->jobs_list_, old);
  for (const JobDef &j : this->jobs_list_.jobs())
    this->save_job_(j.id);
  this->save_job_index_();
  if (carried > 0)
    this->log_event("Jobs carried over from the previous firmware: " + std::to_string(added));
  else
    this->log_event(added > 0 ? "Starting jobs set up" : "No jobs yet: add them on the page");
}

void VivSchedule::save_job_(uint16_t id) {
  const JobDef *j = this->jobs_list_.find(id);
  if (j == nullptr)
    return;
  JobRecord rec{};
  rec.magic = JOB_MAGIC;
  rec.enabled = j->enabled ? 1 : 0;
  rec.len = static_cast<uint8_t>(std::min<size_t>(j->text.size(), viv_core::jobs::MAX_TEXT));
  memcpy(rec.text, j->text.data(), rec.len);
  this->pref_(JOB_KEY + std::to_string(id), sizeof(rec)).save(&rec);
  global_preferences->sync();
}

void VivSchedule::save_job_index_() {
  JobIndexRecord index{};
  index.magic = JOB_INDEX_MAGIC;
  index.next_id = this->jobs_list_.next_id();
  index.count = static_cast<uint8_t>(this->jobs_list_.size());
  for (int k = 0; k < this->jobs_list_.size(); k++)
    index.ids[k] = this->jobs_list_.jobs()[k].id;
  this->pref_(JOB_INDEX_KEY, sizeof(index)).save(&index);
  global_preferences->sync();
}

HaSubscription *VivSchedule::take_subscription_() {
  if (!this->free_subs_.empty()) {
    HaSubscription *s = this->free_subs_.back();
    this->free_subs_.pop_back();
    return s;
  }
  this->subs_.emplace_back();
  return &this->subs_.back();
}

/// The runtime entries and the engine follow the list: kept by id, a new job gets its two
/// subscriptions, a removed job's go back for reuse.
void VivSchedule::sync_job_runtime_() {
  std::vector<JobRuntime> next;
  for (const JobDef &j : this->jobs_list_.jobs()) {
    JobRuntime *had = this->job_runtime_(j.id);
    if (had != nullptr) {
      next.push_back(std::move(*had));
      had->id = 0;  // moved
      continue;
    }
    JobRuntime rt;
    rt.id = j.id;
    rt.input = this->take_subscription_();
    rt.feedback = this->take_subscription_();
    next.push_back(std::move(rt));
  }
  for (JobRuntime &gone : this->jrt_) {
    if (gone.id == 0)
      continue;
    for (HaSubscription *sub : {gone.input, gone.feedback}) {
      sub->used = false;
      sub->state.clear();
      sub->have = false;
      this->free_subs_.push_back(sub);
    }
  }
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    this->jrt_ = std::move(next);
  }
  this->engine_.set_ids(this->jobs_list_.ids());
}

JobRuntime *VivSchedule::job_runtime_(uint16_t id) {
  for (JobRuntime &r : this->jrt_)
    if (r.id == id)
      return &r;
  return nullptr;
}

viv_core::jobs::Limits VivSchedule::job_limits() const {
  viv_core::jobs::Limits lim;
  lim.zones.clear();
  for (const viv_core::ZoneDef &z : this->zones_.zones())
    lim.zones.push_back({z.id, z.name});
  lim.heaters = this->heater_count_;
  for (const HeaterConfig &h : this->heaters_)
    lim.heater_names.push_back(h.label);
  lim.aux = this->aux_count_;
  lim.jobs = this->jobs_list_.named();
  return lim;
}

/// Zones or jobs were added, removed or renamed: what job text may name has changed.
void VivSchedule::jobs_limits_changed_() {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  this->engine_.set_limits(this->job_limits());
}

void VivSchedule::set_hardware(int heaters, int aux) {
  this->heater_count_ = heaters;
  this->aux_count_ = aux;
  this->jobs_limits_changed_();
}

// Jobs that switch the same Home Assistant entity act as one: it's on while any of them runs.
// One-shot actions (no entity) are each their own.
std::string VivSchedule::job_key_(int i) const {
  const auto &j = this->engine_.job(i);
  return j.entity.empty() ? "#" + std::to_string(this->engine_.ids()[i]) : j.entity;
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
  replace_all(s, "{name}", this->job_label_(i));
  replace_all(s, "{job}", std::to_string(this->engine_.ids()[i]));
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
/// A call id for a request HA should confirm, so a mistyped action or entity shows up on the job,
/// or 0 (no reply wanted). Capped: a Home Assistant that never answers (too old, or actions not
/// allowed) can't pile up callbacks.
uint32_t VivSchedule::next_confirm_id_() {
  if (this->ha_unanswered_ >= MAX_UNANSWERED)
    return 0;
  static uint32_t next_id = 1;
  this->ha_unanswered_++;
  return next_id++;
}

/// Watches for HA's answer to request `call_id` (job `i`'s `action`); `sent`: whether it went out.
void VivSchedule::ask_ha_to_confirm_(uint32_t call_id, int i, const std::string &action, bool sent) {
  const uint16_t job = this->engine_.ids()[i];  // by id: the list may change before the answer
  api::ActionResponseCallback on_answer = [this, job, action](const api::ActionResponse &r) {
    this->ha_unanswered_ = 0;
    JobRuntime *rt = this->job_runtime_(job);
    if (rt == nullptr)
      return;
    if (r.is_success()) {
      rt->ha_result.clear();
      return;
    }
    const StringRef &e = r.get_error_message();
    rt->ha_result = "Home Assistant refused " + action + ": " + std::string(e.c_str(), e.size());
    this->log_event(this->jobs_list_.name(job) + ": " + rt->ha_result);
  };
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
  api::global_api_server->register_action_response_callback(call_id, sent, std::move(on_answer));
#else
  (void) sent;  // before 2026.12 a failed send isn't reported
  api::global_api_server->register_action_response_callback(call_id, std::move(on_answer));
#endif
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
    this->jrt_[i].ha_result = "Home Assistant not connected: will send when it reconnects";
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
  req.call_id = this->next_confirm_id_();
#endif
#if ESPHOME_VERSION_CODE >= VERSION_CODE(2026, 12, 0)
  const bool sent = api->send_homeassistant_action(req);
#else
  api->send_homeassistant_action(req);
  const bool sent = true;
#endif
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  if (req.call_id != 0)
    this->ask_ha_to_confirm_(req.call_id, i, action, sent);
#else
  (void) sent;
#endif
  this->jrt_[i].ha_result.clear();
  if (start)
    this->engine_.level_sent(i, millis());
  ESP_LOGD(TAG, "%s: %s %s", this->job_label_(i).c_str(), action.c_str(), j.entity.c_str());
#else
  this->jrt_[i].ha_result = "Home Assistant actions not built in";
#endif
}

/// Switches off what a job that's gone had on.
void VivSchedule::ha_stop_(const HaSent &sent) {
#ifdef VIV_HA_ACTIONS
  viv_core::jobs::Job job;
  job.entity = sent.entity;
  api::HomeassistantActionRequest req;
  req.service = ProgmemStringRef(StringRef(sent.stop));
  fill_ha_data(req, job, {}, false);
  api::global_api_server->send_homeassistant_action(req);
#endif
}

// ---------------------------------------------------------------------------
// Home Assistant states the jobs read
// ---------------------------------------------------------------------------
#if defined(VIV_HA_ACTIONS) && defined(USE_API_HOMEASSISTANT_STATES)
/// Points one of a job's subscriptions at `entity` (and `attribute`), or stops using it ("").
void VivSchedule::sync_subscription_(HaSubscription &sub, const std::string &entity, const std::string &attribute,
                                     bool is_input) {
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
    this->register_subscription_(sub, is_input);
  this->resubscribe_ = true;
}

/// Registers the subscription with the API once; later changes only rewrite its buffers. It's
/// told the subscription itself, which never moves (subs_ is a deque, and nothing is freed).
void VivSchedule::register_subscription_(HaSubscription &sub, bool is_input) {
  sub.registered = true;
  HaSubscription *s = &sub;
  api::global_api_server->subscribe_home_assistant_state(sub.entity.data(), is_input ? sub.attribute.data() : nullptr,
                                                         [s](StringRef st) {
                                                           if (!s->used)
                                                             return;
                                                           s->state = std::string(st.c_str(), st.size());
                                                           s->have = true;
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
  for (int i = 0; i < static_cast<int>(this->jrt_.size()); i++) {
    const auto &j = this->engine_.job(i);
    // Confirm on/off actions on a single entity; anything else (a notification, a set-point) has
    // no state to check.
    const bool confirm = j.valid && j.target == Target::HA && !j.entity.empty() &&
                         j.entity.find(',') == std::string::npos &&
                         (ends_with(j.start, ".turn_on") || ends_with(j.stop, ".turn_off"));
    this->sync_subscription_(*this->jrt_[i].input, j.valid ? j.ha_entity : "", j.valid ? j.ha_attr : "", true);
    this->sync_subscription_(*this->jrt_[i].feedback, confirm ? j.entity : "", "", false);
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
  for (int i = 0; i < static_cast<int>(this->jrt_.size()); i++)
    this->check_feedback_(i, now);
}

void VivSchedule::check_feedback_(int i, uint32_t now) {
  auto &s = this->jrt_[i];
  const HaSubscription &fb = *s.feedback;
  if (s.expect == Expect::NONE || !fb.used) {
    s.expect = Expect::NONE;
    return;
  }
  const std::string &st = fb.state;
  const bool on = s.expect == Expect::ON;
  if (fb.have && (on ? state_is_on(st) : state_is_off(st))) {
    if (!s.fault.empty())
      this->log_event(this->job_label_(i) + ": " + fb.entity.data() + " responding again");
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
    const std::string seen = fb.have ? st : std::string("no state from Home Assistant");
    s.fault = std::string(fb.entity.data()) + (on ? " didn't turn on (" : " didn't turn off (") + seen + ")";
    this->log_event(this->job_label_(i) + ": " + s.fault);
    s.expect = Expect::NONE;
  }
}

// ---------------------------------------------------------------------------
// The jobs, every second
// ---------------------------------------------------------------------------
/// A controller reading for the jobs; NaN when there's none (a stale probe, or a zone that's gone,
/// reads as none). Zones by id.
float VivSchedule::job_value_(const viv_core::jobs::Source &s) const {
  const ZoneRuntime *zone =
      s.idx > 0 && s.idx <= UINT16_MAX ? this->fresh_zone_(static_cast<uint16_t>(s.idx)) : nullptr;
  switch (s.kind) {
    case Src::TEMP:
      return zone != nullptr ? zone->temp : NAN;
    case Src::HUM:
      return zone != nullptr ? zone->humidity : NAN;
    case Src::DEV:
      return zone != nullptr ? zone->temp - zone->target : NAN;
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
  // Definitions and on/off (cheap: the engine only re-parses changed text).
  const auto &list = this->jobs_list_.jobs();
  for (int i = 0; i < static_cast<int>(list.size()); i++) {
    this->engine_.set_def(i, list[i].text);
    this->engine_.set_enabled(i, list[i].enabled);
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
  if (ha_connected())
    this->ha_seen_ms_ = now;
  const bool ha_gone = now - this->ha_seen_ms_ > HA_GONE_MS;
  in.ha_state = [this, ha_gone](int i) -> const std::string * {
    if (ha_gone || i < 0 || i >= static_cast<int>(this->jrt_.size()) || !this->jrt_[i].input->have)
      return nullptr;
    return &this->jrt_[i].input->state;
  };
  this->engine_.tick(in);

  this->log_transitions_();
  this->ha_sync_(now);
  this->jobs_feedback_(now);
  this->jobs_publish_(false);
}

/// Logs every start and stop, plays start sounds, and sends level updates.
void VivSchedule::log_transitions_() {
  for (const auto &t : this->engine_.take_transitions()) {
    const auto &j = this->engine_.job(t.job);
    if (t.update) {  // a level job moved: send its start action again with the new {level}
      if (j.target == Target::HA && ha_connected())
        this->ha_send_(t.job, true);
      continue;
    }
    this->log_event(this->job_label_(t.job) + (t.on ? " on: " : " off: ") + t.why);
    if (t.on && !j.sound.empty() && this->sound_handler_)
      this->sound_handler_(j.sound);
  }
}

/// Works out which Home Assistant entities should be on and sends what changed (everything with
/// an off action on a resync), then watches that each on/off really happened.
void VivSchedule::ha_sync_(uint32_t now) {
  const bool connected = ha_connected();
  const bool resync = this->resync_pending_ && static_cast<int32_t>(now - this->resync_at_) >= 0;
  if (connected && this->resync_pending_ && !resync)
    return;                            // only just connected: it isn't listening for actions yet
  std::map<std::string, int> want;     // key -> a running job (or -1)
  std::map<std::string, int> stopper;  // key -> some job with a stop action, to switch it off
  this->ha_wanted_(want, stopper);
  // An entity no job uses any more (its job was removed or changed): switched off, then forgotten.
  for (auto it = this->ha_sent_.begin(); it != this->ha_sent_.end();) {
    const bool left_on = it->second.on && !it->second.stop.empty();
    if (want.count(it->first) || (left_on && !connected)) {
      ++it;
      continue;
    }
    if (left_on)
      this->ha_stop_(it->second);
    it = this->ha_sent_.erase(it);
  }

  for (const auto &[key, running] : want) {
    const auto stop_it = stopper.find(key);
    this->ha_sync_key_(key, running, stop_it == stopper.end() ? -1 : stop_it->second, now, resync, connected);
  }
  if (resync && connected)
    this->resync_pending_ = false;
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
  const auto prev = this->ha_sent_.find(key);
  const bool changed = on != (prev != this->ha_sent_.end() && prev->second.on);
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
  if (ji >= 0)
    this->ha_sent_[key] = {on, this->engine_.job(ji).entity,
                           stopper >= 0 ? this->engine_.job(stopper).stop : std::string()};
  else
    this->ha_sent_.erase(key);
}

/// Every job on `key` that watches its entity's state expects it to turn on or off shortly.
void VivSchedule::expect_feedback_(const std::string &key, bool on, uint32_t now) {
  for (int i = 0; i < static_cast<int>(this->jrt_.size()); i++) {
    auto &s = this->jrt_[i];
    if (this->job_key_(i) != key || !s.feedback->used)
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
  const auto &s = this->jrt_[i];
  const auto &j = this->engine_.job(i);
  std::string st = this->engine_.status(i, now);
  if (j.valid && j.has_level && this->engine_.running(i)) {
    char b[32];
    snprintf(b, sizeof(b), ", level %.0f", this->engine_.level(i));
    st += b;
  }
  if (j.valid && !j.ha_entity.empty() && this->engine_.enabled(i))
    st += s.input->have ? " · " + j.ha_entity + " " + s.input->state
                        : " · waiting for " + j.ha_entity + " from Home Assistant";
  if (!s.fault.empty())
    st += " (" + s.fault + ")";
  if (!s.ha_result.empty())
    st += " (" + s.ha_result + ")";
  if (st.size() > MAX_STATUS)
    st.resize(MAX_STATUS);
  return st;
}

/// The jobs list for the page, every STATUS_EVERY_MS (or now, after a change): each job's id,
/// name, text, on/off, running and status, and what job text may name.
void VivSchedule::jobs_publish_(bool force) {
  const uint32_t now = millis();
  if (!force && now - this->jobs_pub_ms_ < STATUS_EVERY_MS)
    return;
  this->jobs_pub_ms_ = now;
  JsonDocument doc;
  JsonArray list = doc["jobs"].to<JsonArray>();
  for (int i = 0; i < static_cast<int>(this->jrt_.size()); i++) {
    this->jrt_[i].status = this->job_status_(i, now);
    JsonObject jo = list.add<JsonObject>();
    jo["id"] = this->engine_.ids()[i];
    jo["name"] = this->job_label_(i);
    jo["def"] = this->engine_.text(i);
    jo["en"] = this->engine_.enabled(i);
    jo["on"] = this->engine_.running(i);
    jo["status"] = this->jrt_[i].status;
  }
  // What the job editor may offer: the zones by id and name, h1..hN, aux1..auxN.
  const auto &lim = this->engine_.limits();
  JsonObject limits = doc["limits"].to<JsonObject>();
  JsonArray zones = limits["zones"].to<JsonArray>();
  for (const auto &z : lim.zones) {
    JsonObject zo = zones.add<JsonObject>();
    zo["id"] = z.id;
    zo["name"] = z.name;
  }
  limits["heaters"] = lim.heaters;
  limits["aux"] = lim.aux;
  limits["max_jobs"] = MAX_JOBS;
  this->publish_ha_items_();
  std::string o = serialize(doc);
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  this->jobs_json_cache_.swap(o);
}

std::string VivSchedule::jobs_json() {
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  if (!this->jobs_json_cache_.empty())
    return this->jobs_json_cache_;
  JsonDocument doc;  // before the first publish: no jobs yet
  doc["jobs"].to<JsonArray>();
  return serialize(doc);
}

// ---------------------------------------------------------------------------
// Changes from the page and Home Assistant
// ---------------------------------------------------------------------------
std::string VivSchedule::queue_job_change(const JobChange &c) {
  std::string err;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    const viv_core::jobs::Limits lim = this->engine_.limits();
    if (c.op == "add")
      err = this->jobs_list_.check_add();
    else if (c.op == "edit" || c.op == "remove")
      err = this->jobs_list_.find(c.id) == nullptr ? "there's no such job" : "";
    else
      err = "op must be add, edit or remove";
    if (err.empty() && c.op == "remove")
      err = this->jobs_list_.check_remove(c.id, lim);
    if (err.empty() && (c.op == "add" || c.set_text))
      err = viv_core::JobList::check_text(c.text, lim);
  }
  if (err.empty())
    this->defer([this, c]() { this->apply_job_change(c); });
  return err;
}

/// A change to the jobs, on the main loop. It saves what changed and applies it at once.
std::string VivSchedule::apply_job_change(const JobChange &c, uint16_t *id) {
  std::string err;
  if (c.op == "add") {
    JobDef j;
    j.text = c.text;
    j.enabled = c.enabled != 0;
    uint16_t made = 0;
    {
      std::lock_guard<std::mutex> lock(this->lists_mutex_);
      err = this->jobs_list_.add(j, &made);
    }
    if (err.empty()) {
      this->save_job_(made);
      this->save_job_index_();
      this->log_event("Job added: " + this->jobs_list_.name(made));
    }
    if (id != nullptr)
      *id = made;
  } else if (c.op == "remove") {
    err = this->apply_job_remove_(c.id);
  } else {
    err = this->apply_job_edit_(c);
  }
  if (!err.empty()) {
    this->log_event("Job change refused: " + err);
    return err;
  }
  this->sync_job_runtime_();
  this->jobs_limits_changed_();
  this->jobs_tick_();  // apply at once
  if (c.op == "edit" && c.run_now)
    this->engine_.run_now(this->engine_.index_of(c.id), millis());
  this->jobs_publish_(true);
  return "";
}

std::string VivSchedule::apply_job_edit_(const JobChange &c) {
  std::string err;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (c.set_text)
      err = this->jobs_list_.set_text(c.id, c.text);
    if (err.empty() && c.enabled >= 0)
      err = this->jobs_list_.set_enabled(c.id, c.enabled != 0);
    if (err.empty() && this->jobs_list_.find(c.id) == nullptr)
      err = "there's no such job";
  }
  if (err.empty() && (c.set_text || c.enabled >= 0))
    this->save_job_(c.id);
  return err;
}

/// Removes a job. Whatever it has on is switched off at the next tick, unless another job wants it.
std::string VivSchedule::apply_job_remove_(uint16_t id) {
  if (this->jobs_list_.find(id) == nullptr)
    return "there's no such job";
  const std::string name = this->jobs_list_.name(id);
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    this->jobs_list_.remove(id);
  }
  this->save_job_index_();
  this->forget_record_(JOB_KEY + std::to_string(id));
  this->log_event("Job removed: " + name);
  return "";
}

/// The job whose name is `name` (its text's name=, or "Job <id>"), or -1.
int VivSchedule::find_job_by_name_(const std::string &name) const {
  for (int i = 0; i < this->jobs_list_.size(); i++)
    if (this->jobs_list_.name(this->jobs_list_.jobs()[i].id) == name)
      return i;
  return -1;
}

// Home Assistant: set_job(name, definition, enabled) adds the job, or changes the one with that
// name; remove_job(name); run_job(name).
void VivSchedule::api_set_job(std::string name, std::string definition,  // NOLINT(performance-unnecessary-value-param)
                              bool enabled) {
  JobChange c;
  c.text = definition.find("name=") == std::string::npos ? "name=" + name + ";" + definition : definition;
  c.set_text = true;
  c.enabled = enabled ? 1 : 0;
  const int i = this->find_job_by_name_(name);
  c.op = i < 0 ? "add" : "edit";
  c.id = i < 0 ? 0 : this->jobs_list_.jobs()[i].id;
  std::string err = i < 0 ? this->jobs_list_.check_add() : "";
  if (err.empty())
    err = viv_core::JobList::check_text(c.text, this->engine_.limits());
  if (err.empty())
    err = this->apply_job_change(c);
  if (!err.empty())
    ESP_LOGW(TAG, "set_job %s: %s", name.c_str(), err.c_str());
}

void VivSchedule::api_remove_job(std::string name) {  // NOLINT(performance-unnecessary-value-param)
  const int i = this->find_job_by_name_(name);
  std::string err = i < 0 ? "there's no job called " + name : "";
  if (err.empty())
    err = this->jobs_list_.check_remove(this->jobs_list_.jobs()[i].id, this->engine_.limits());
  if (err.empty()) {
    JobChange c;
    c.op = "remove";
    c.id = this->jobs_list_.jobs()[i].id;
    err = this->apply_job_change(c);
  }
  if (!err.empty())
    ESP_LOGW(TAG, "remove_job %s: %s", name.c_str(), err.c_str());
}

void VivSchedule::api_run_job(std::string name) {  // NOLINT(performance-unnecessary-value-param)
  const int i = this->find_job_by_name_(name);
  if (i < 0) {
    ESP_LOGW(TAG, "run_job: there's no job called %s", name.c_str());
    return;
  }
  this->engine_.run_now(this->engine_.index_of(this->jobs_list_.jobs()[i].id), millis());
}

}  // namespace viv_schedule
}  // namespace esphome
