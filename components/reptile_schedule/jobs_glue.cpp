// Jobs: wiring the engine (jobs.cpp) to entities, aux relays and Home Assistant: actions out,
// entity states in (job inputs, and confirming a device really switched).
#include "reptile_schedule.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "esphome/core/log.h"

#if defined(USE_API) && defined(USE_API_HOMEASSISTANT_SERVICES)
#include "esphome/components/api/api_server.h"
#include "esphome/components/api/api_connection.h"
#include "esphome/components/api/homeassistant_service.h"
#define REPTILE_HA_ACTIONS
#endif

namespace esphome {
namespace reptile_schedule {

static const char *const TAG = "reptile_jobs";
using reptile_jobs::Src;
using reptile_jobs::Target;

namespace {
bool ends_with(const std::string &s, const char *suf) {
  const size_t n = strlen(suf);
  return s.size() >= n && s.compare(s.size() - n, n, suf) == 0;
}
bool ha_connected() {
#ifdef REPTILE_HA_ACTIONS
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
}  // namespace

bool ReptileSchedule::job_aux_demand(int a) const {
  for (int i = 0; i < this->engine_.size(); i++) {
    const auto &j = this->engine_.job(i);
    if (j.valid && j.target == Target::AUX && j.aux == a && this->engine_.running(i))
      return true;
  }
  return false;
}

std::string ReptileSchedule::job_faults() const {
  std::string o;
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
    const auto &f = this->jobs_[i].fb_fault;
    if (f.empty() || !this->engine_.enabled(i))
      continue;
    if (!o.empty())
      o += "; ";
    const auto &n = this->engine_.job(i).name;
    o += "Job " + std::to_string(i + 1) + (n.empty() ? "" : " (" + n + ")") + ": " + f;
  }
  return o;
}

// Jobs that switch the same Home Assistant entity act as one: it's on while any of them runs.
// One-shot actions (no entity) are each their own.
std::string ReptileSchedule::job_key_(int i) const {
  const auto &j = this->engine_.job(i);
  if (!j.entity.empty())
    return j.entity;
  return "#" + std::to_string(i);
}

void ReptileSchedule::ha_send_(int i, bool start) {
  const auto &j = this->engine_.job(i);
  const std::string &action = start ? j.start : j.stop;
  if (action.empty())
    return;
#ifdef REPTILE_HA_ACTIONS
  auto *api = api::global_api_server;
  if (api == nullptr || !api->is_connected()) {
    this->jobs_[i].ha_result = "Home Assistant not connected: will send when it reconnects";
    return;
  }
  // Values from the job's data, with {value}, {level}, {name}, {job} and {alarms} filled in.
  // Sent as templates, so HA turns "40" into a number and can expand its own {{ }} templates too.
  char num[24], lvl[24];
  const float v = this->engine_.last_value(i);
  if (std::isnan(v))
    snprintf(num, sizeof(num), "unknown");
  else
    snprintf(num, sizeof(num), "%.1f", v);
  snprintf(lvl, sizeof(lvl), j.step >= 1.0f ? "%.0f" : "%.1f", this->engine_.level(i));
  std::vector<std::string> vals;
  vals.reserve(j.data.size());
  for (const auto &kv : j.data) {
    std::string s = kv.second;
    auto sub = [&s](const std::string &k, const std::string &r) {
      for (size_t p = s.find(k); p != std::string::npos; p = s.find(k, p + r.size()))
        s.replace(p, k.size(), r);
    };
    sub("{value}", num);
    sub("{level}", lvl);
    sub("{name}", j.name.empty() ? "Job " + std::to_string(i + 1) : j.name);
    sub("{job}", std::to_string(i + 1));
    sub("{alarms}", this->job_alarm_text_.empty() ? std::string("none") : this->job_alarm_text_);
    vals.push_back(s);
  }
  static const std::string ENTITY_ID = "entity_id";
  api::HomeassistantActionRequest req;
  req.service = ProgmemStringRef(StringRef(action));
  if (!j.entity.empty()) {
    req.data.init(1);
    auto &kv = req.data.emplace_back();
    kv.key = ProgmemStringRef(StringRef(ENTITY_ID));
    kv.value = ProgmemStringRef(StringRef(j.entity));
  }
  if (start && !j.data.empty()) {
    req.data_template.init(j.data.size());
    for (size_t k = 0; k < j.data.size(); k++) {
      auto &kv = req.data_template.emplace_back();
      kv.key = ProgmemStringRef(StringRef(j.data[k].first));
      kv.value = ProgmemStringRef(StringRef(vals[k]));
    }
  }
#ifdef USE_API_HOMEASSISTANT_ACTION_RESPONSES
  // Ask HA to confirm, so a mistyped action or entity shows up on the job. Capped: a Home
  // Assistant that never answers (too old, or actions not allowed) can't pile up callbacks.
  if (this->ha_unanswered_ < 12) {
    static uint32_t call_id = 1;
    req.call_id = call_id++;
    this->ha_unanswered_++;
    const std::string what = action;
    api->register_action_response_callback(req.call_id, [this, i, what](const api::ActionResponse &r) {
      this->ha_unanswered_ = 0;
      if (i >= (int) this->jobs_.size())
        return;
      if (r.is_success()) {
        this->jobs_[i].ha_result.clear();
      } else {
        const StringRef &e = r.get_error_message();
        this->jobs_[i].ha_result = "Home Assistant refused " + what + ": " + std::string(e.c_str(), e.size());
        this->log_event("Job " + std::to_string(i + 1) + ": " + this->jobs_[i].ha_result);
      }
    });
  }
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

// Keep each job's Home Assistant subscriptions (its input, and its target's state) in step with
// its definition. HA hears about a new or changed subscription when it next subscribes, so the
// controller drops the HA connection once (HA reconnects within seconds).
void ReptileSchedule::jobs_subscriptions_(uint32_t now) {
#if defined(REPTILE_HA_ACTIONS) && defined(USE_API_HOMEASSISTANT_STATES)
  auto *api = api::global_api_server;
  if (api == nullptr)
    return;
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
    auto &s = this->jobs_[i];
    const auto &j = this->engine_.job(i);
    std::string in_e, in_a, fb_e;
    if (j.valid) {
      in_e = j.ha_entity;
      in_a = j.ha_attr;
      // Confirm on/off actions on a single entity; anything else (a notification, a set-point) has
      // no state to check.
      if (j.target == Target::HA && !j.entity.empty() && j.entity.find(',') == std::string::npos &&
          (ends_with(j.start, ".turn_on") || ends_with(j.stop, ".turn_off")))
        fb_e = j.entity;
    }
    auto sync = [&](std::array<char, 72> &buf, const std::string &want, bool &registered, bool &used,
                    std::string &state, bool &have, std::array<char, 72> *attr, const std::string &want_attr,
                    bool is_input) {
      if (want.size() >= buf.size() || want_attr.size() >= 72)
        return;
      if (want.empty()) {  // no longer needed: keep the buffer (HA must never be sent an empty id)
        if (used) {
          used = false;
          state.clear();
          have = false;
        }
        return;
      }
      const bool same = used && want == buf.data() && (attr == nullptr || want_attr == attr->data());
      if (same)
        return;
      used = true;
      if (registered && want == buf.data() && (attr == nullptr || want_attr == attr->data()))
        return;  // re-used as it was
      memcpy(buf.data(), want.c_str(), want.size() + 1);
      if (attr != nullptr)
        memcpy(attr->data(), want_attr.c_str(), want_attr.size() + 1);
      state.clear();
      have = false;
      if (!registered) {
        registered = true;
        auto cb = [this, i, is_input](StringRef st) {
          auto &slot = this->jobs_[i];
          if (!(is_input ? slot.in_used : slot.fb_used))
            return;
          (is_input ? slot.in_state : slot.fb_state) = std::string(st.c_str(), st.size());
          (is_input ? slot.in_have : slot.fb_have) = true;
        };
        api->subscribe_home_assistant_state(buf.data(), attr != nullptr ? attr->data() : nullptr, std::move(cb));
      }
      this->resubscribe_ = true;
    };
    sync(s.in_entity, in_e, s.in_registered, s.in_used, s.in_state, s.in_have, &s.in_attr, in_a, true);
    sync(s.fb_entity, fb_e, s.fb_registered, s.fb_used, s.fb_state, s.fb_have, nullptr, "", false);
  }
  if (this->resubscribe_ && api->is_connected() && now - this->resubscribe_ms_ > 10000) {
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
void ReptileSchedule::jobs_feedback_(uint32_t now) {
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
    auto &s = this->jobs_[i];
    if (s.fb_expect == 0 || !s.fb_used) {
      s.fb_expect = 0;
      continue;
    }
    const bool ok = s.fb_have && (s.fb_expect == 1 ? state_is_on(s.fb_state) : state_is_off(s.fb_state));
    if (ok) {
      if (!s.fb_fault.empty())
        this->log_event("Job " + std::to_string(i + 1) + ": " + s.fb_entity.data() + " responding again");
      s.fb_fault.clear();
      s.fb_expect = 0;
      continue;
    }
    if (!ha_connected()) {
      s.fb_deadline = now + 20000;
      continue;
    }  // can't tell while HA is away
    if ((int32_t) (now - s.fb_deadline) < 0)
      continue;
    if (s.fb_tries == 0) {  // one more try: the first command may have crossed a reconnect
      s.fb_tries = 1;
      s.fb_deadline = now + 20000;
      this->ha_send_(i, s.fb_expect == 1);
      continue;
    }
    const std::string st = s.fb_have ? s.fb_state : std::string("no state from Home Assistant");
    s.fb_fault =
        std::string(s.fb_entity.data()) + (s.fb_expect == 1 ? " didn't turn on (" : " didn't turn off (") + st + ")";
    this->log_event("Job " + std::to_string(i + 1) + ": " + s.fb_fault);
    s.fb_expect = 0;
  }
}

void ReptileSchedule::jobs_tick_() {
  const uint32_t now = millis();
  // Definitions and enable switches (cheap: the engine only re-parses changed text).
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
#ifdef USE_TEXT
    if (this->jobs_[i].def != nullptr)
      this->engine_.set_def(i, this->jobs_[i].def->state);
#endif
    this->engine_.set_enabled(i, this->jobs_[i].enabled == nullptr || this->jobs_[i].enabled->state);
  }
  this->jobs_subscriptions_(now);

  reptile_jobs::Engine::Inputs in;
  in.now_ms = now;
  if (this->time_valid()) {
    auto t = this->time_->now();
    in.minute = t.hour * 60 + t.minute;
    in.minute_f = in.minute + t.second / 60.0f;
    in.day = t.year * 400 + t.day_of_year;
  }
  in.value = [this](const reptile_jobs::Source &s) -> float {
    const int n = (int) this->zones_.size();
    switch (s.kind) {
      case Src::TEMP:
        if (s.idx < n && this->zone_fresh_[s.idx])
          return this->zones_[s.idx].temperature->state;
        return NAN;
      case Src::HUM:
        if (s.idx < n && this->zone_fresh_[s.idx] && this->zones_[s.idx].humidity != nullptr)
          return this->zones_[s.idx].humidity->state;
        return NAN;
      case Src::DEV:
        if (s.idx < n && this->zone_fresh_[s.idx])
          return this->zones_[s.idx].temperature->state - this->zones_[s.idx].target->state;
        return NAN;
      case Src::HEAT:
        if (s.idx < (int) this->heaters_.size())
          return this->heaters_[s.idx].output->state;
        return NAN;
      case Src::ALARM:
        return this->job_alarm_ ? 1.0f : 0.0f;
      case Src::SCRAM:
        return this->job_scram_ ? 1.0f : 0.0f;
      default:
        return NAN;
    }
  };
  in.ha_state = [this](int i) -> const std::string * {
    if (i < 0 || i >= (int) this->jobs_.size() || !this->jobs_[i].in_have)
      return nullptr;
    return &this->jobs_[i].in_state;
  };
  this->engine_.tick(in);

  // Log every change, send level updates, and work out which Home Assistant entities should be on.
  bool any_ha_change = false;
  for (const auto &t : this->engine_.take_transitions()) {
    const auto &j = this->engine_.job(t.job);
    if (t.update) {  // a level job moved: send its start action again with the new {level}
      if (j.target == Target::HA && ha_connected())
        this->ha_send_(t.job, true);
      continue;
    }
    std::string msg = "Job " + std::to_string(t.job + 1);
    if (!j.name.empty())
      msg += " (" + j.name + ")";
    msg += t.on ? " on: " : " off: ";
    msg += t.why;
    this->log_event(msg);
    if (t.on && !j.sound.empty() && this->sound_handler_)
      this->sound_handler_(j.sound);
    if (j.target == Target::HA)
      any_ha_change = true;
  }

  const bool resync = this->resync_pending_ && (int32_t) (now - this->resync_at_) >= 0;
  if (any_ha_change || resync) {
    std::map<std::string, int> want;  // key -> a running job (or -1)
    std::map<std::string, int> any;   // key -> some job with a stop action, to switch it off
    for (int i = 0; i < this->engine_.size(); i++) {
      const auto &j = this->engine_.job(i);
      if (!j.valid || j.target != Target::HA)
        continue;
      const std::string k = this->job_key_(i);
      if (!want.count(k))
        want[k] = -1;
      if (this->engine_.running(i) && want[k] < 0)
        want[k] = i;
      if (!j.stop.empty() && !any.count(k))
        any[k] = i;
    }
    // Entities no job uses any more are forgotten.
    for (auto it = this->ha_on_.begin(); it != this->ha_on_.end();) {
      if (!want.count(it->first))
        it = this->ha_on_.erase(it);
      else
        ++it;
    }
    const bool connected = ha_connected();
    for (const auto &w : want) {
      const bool on = w.second >= 0;
      auto prev = this->ha_on_.find(w.first);
      const bool changed = prev == this->ha_on_.end() || prev->second != on;
      if (!changed && !resync)
        continue;
      const int ji = on ? w.second : (any.count(w.first) ? any[w.first] : -1);
      if (on) {
        // On resync, only re-send things with an off action (a switch, not a notification).
        if (changed || !this->engine_.job(ji).stop.empty())
          this->ha_send_(ji, true);
      } else if (ji >= 0) {
        this->ha_send_(ji, false);
      }
      // Confirm it switched, for every job on this entity that watches its state.
      if (connected && changed && ji >= 0) {
        for (int i = 0; i < (int) this->jobs_.size(); i++) {
          if (this->job_key_(i) != w.first || !this->jobs_[i].fb_used)
            continue;
          auto &s = this->jobs_[i];
          s.fb_expect = on ? 1 : 2;
          s.fb_deadline = now + 20000;
          s.fb_tries = 0;
        }
      }
      if (connected)
        this->ha_on_[w.first] = on;
    }
    if (resync && connected)
      this->resync_pending_ = false;
    if (!connected)
      this->resync_pending_ = true;  // send everything once HA is back
  }
  this->jobs_feedback_(now);
  this->jobs_publish_(false);
}

void ReptileSchedule::jobs_publish_(bool force) {
  const uint32_t now = millis();
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
    auto &s = this->jobs_[i];
    const bool r = this->engine_.running(i);
    if (s.running != nullptr && (force || !s.running->has_state() || s.running->state != r))
      s.running->publish_state(r);
  }
  if (!force && now - this->jobs_pub_ms_ < 5000)
    return;
  this->jobs_pub_ms_ = now;
  JsonDocument doc;
  JsonArray list = doc["jobs"].to<JsonArray>();
  for (int i = 0; i < (int) this->jobs_.size(); i++) {
    auto &s = this->jobs_[i];
    const auto &j = this->engine_.job(i);
    std::string st = this->engine_.status(i, now);
    if (j.valid && j.has_level && this->engine_.running(i)) {
      char b[32];
      snprintf(b, sizeof(b), ", level %.0f", this->engine_.level(i));
      st += b;
    }
    if (j.valid && !j.ha_entity.empty() && this->engine_.enabled(i))
      st +=
          s.in_have ? " · " + j.ha_entity + " " + s.in_state : " · waiting for " + j.ha_entity + " from Home Assistant";
    if (!s.fb_fault.empty())
      st += " (" + s.fb_fault + ")";
    if (!s.ha_result.empty())
      st += " (" + s.ha_result + ")";
    if (st.size() > 250)
      st.resize(250);
    if (s.status != nullptr && (force || st != s.last_status))
      s.status->publish_state(st);
    s.last_status = st;
    JsonObject jo = list.add<JsonObject>();
    jo["def"] = this->engine_.text(i);
    jo["en"] = this->engine_.enabled(i);
    jo["on"] = this->engine_.running(i);
    jo["status"] = st;
  }
  std::string o;
  serializeJson(doc, o);
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  this->jobs_json_cache_.swap(o);
}

std::string ReptileSchedule::jobs_json() {
  std::lock_guard<std::mutex> lk(this->jobs_json_mutex_);
  if (this->jobs_json_cache_.empty()) {
    JsonDocument doc;
    doc["jobs"].to<JsonArray>();
    std::string o;
    serializeJson(doc, o);
    return o;
  }
  return this->jobs_json_cache_;
}

std::string ReptileSchedule::queue_job(int i, bool set_def, const std::string &def, int enabled, bool run_now) {
  if (i < 0 || i >= (int) this->jobs_.size())
    return "no such job";
  if (set_def) {
    if (def.size() > 255)
      return "too long: 255 characters at most";
    const auto j = reptile_jobs::parse_job(def);
    if (!def.empty() && !j.valid)
      return j.error;
  }
  this->defer([this, i, def, enabled, run_now, set_def]() {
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
  });
  return "";
}

}  // namespace reptile_schedule
}  // namespace esphome
