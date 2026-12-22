// The independent watcher: what it should watch (the probe of every zone a heater heats, with
// each one's cut-off), kept up to date over the wire between them by watcher_link.cpp, and what the page shows
// of it (/api/state "watcher", POST /api/watcher).
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <cmath>

namespace esphome {
namespace viv_schedule {

static constexpr uint32_t WATCHER_TICK_MS = 1000;
static constexpr float DEFAULT_SCRAM_MARGIN = 10.0f;  // as viv_control, before the entity has a value

using viv_core::ZoneDef;
namespace watch = viv_core::watch;

namespace {

const watch::WireProbe *reported(const watch::WireStatus &s, uint8_t address) {
  const auto it = std::find_if(s.probes.begin(), s.probes.end(),
                               [address](const watch::WireProbe &p) { return p.address == address && !p.held; });
  return it == s.probes.end() ? nullptr : &*it;
}

}  // namespace

float VivSchedule::scram_margin_now_() const {
  const float m = this->scram_margin_ != nullptr ? this->scram_margin_->state : NAN;
  return std::isnan(m) ? DEFAULT_SCRAM_MARGIN : m;
}

/// Every second: the settings the watcher should have, from the zones and links now.
void VivSchedule::watcher_tick_(uint32_t now) {
  if (this->watcher_ == nullptr || now - this->watcher_tick_ms_ < WATCHER_TICK_MS)
    return;
  this->watcher_tick_ms_ = now;
  const float box = this->watcher_box_cut_ != nullptr ? this->watcher_box_cut_->state : NAN;
  const bool fitted = this->watcher_fitted_ != nullptr && this->watcher_fitted_->state;
  std::vector<uint8_t> may_be_silent;
  for (const ZoneRuntime &rt : this->zrt_) {
    may_be_silent.insert(may_be_silent.end(), rt.stood_in.begin(), rt.stood_in.end());
    for (const ZoneRuntime::Probe &p : rt.probes)
      if (!rt.in_use)
        may_be_silent.push_back(p.address);
  }
  this->watcher_->update(
      fitted,
      watch::config_from_zones(this->zones_, this->scram_margin_now_(), box, may_be_silent, this->probe_offsets_), now);
}

bool VivSchedule::watcher_behind() { return this->watcher_ != nullptr && this->watcher_->behind(millis()); }

bool VivSchedule::watcher_wire_warning() { return this->watcher_ != nullptr && this->watcher_->wire_warning(); }

bool VivSchedule::watcher_lost() { return this->watcher_ != nullptr && this->watcher_->lost(millis()); }

void VivSchedule::share_box_temperature(float temp) {
  if (this->watcher_ != nullptr)
    this->watcher_->share_box_temperature(temp);
}

float VivSchedule::watcher_box_temperature() {
  return this->watcher_ != nullptr ? this->watcher_->box_temperature() : NAN;
}

std::string VivSchedule::queue_watch_cut(uint16_t id, float cut) {
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    const ZoneDef *z = this->zones_.find(id);
    if (z == nullptr)
      return "there's no such zone";
    const std::string err = viv_core::check_watch_cut(cut, z->max);
    if (!err.empty())
      return err;
  }
  this->defer([this, id, cut]() {
    std::string err;
    {
      std::lock_guard<std::mutex> lock(this->lists_mutex_);
      err = this->zones_.set_watch_cut(id, cut);
    }
    if (!err.empty())
      return;
    this->save_zone_(id);
    const ZoneDef *z = this->zones_.find(id);
    char what[48];
    if (std::isnan(cut))
      snprintf(what, sizeof(what), "the default (%.1f C)", watch::zone_cut_off(*z, this->scram_margin_now_()));
    else
      snprintf(what, sizeof(what), "%.1f C", cut);
    this->log_event("Watcher cut-off for " + z->name + " set to " + what);
  });
  return "";
}

std::string VivSchedule::watcher_reset() {
  if (this->watcher_ == nullptr)
    return "this controller has no link to the watcher";
  if (!this->watcher_->request_reset())
    return "the watcher isn't fitted (or there's no link to it in this build)";
  this->defer([this]() { this->log_event("Reset watcher sent to the watcher"); });
  return "";
}

/// One watched zone for the page: its cut-off (its own or the default), and what the watcher last
/// read from each of its probes.
void VivSchedule::add_watcher_zone_json_(JsonObject o, const ZoneDef &z, const watch::WireStatus &s) const {
  o["id"] = z.id;
  o["name"] = z.name;
  set_number(o, "cut_off", watch::zone_cut_off(z, this->scram_margin_now_()));
  set_number(o, "default", watch::default_cut_off(z.max, this->scram_margin_now_()));
  o["own"] = !std::isnan(z.watch_cut);
  set_number(o, "max", z.max);
  JsonArray probes = o["probes"].to<JsonArray>();
  for (const uint8_t a : z.probes) {
    const watch::WireProbe *p = reported(s, a);
    JsonObject po = probes.add<JsonObject>();
    po["address"] = a;
    // The watcher works in what the probe itself reads: shown corrected, like everything else.
    const float offset = this->probe_offset_(a).temp;
    set_number(po, "temp", p != nullptr ? viv_core::corrected_temp(p->temp, offset) : NAN);
    set_number(po, "applied", p != nullptr ? p->cut_off + offset : NAN);
    if (p != nullptr && p->age_s >= 0)
      po["age"] = p->age_s;
    else
      po["age"] = nullptr;
  }
}

/// /api/state "watcher": {"fitted", "sync", "state", "allows", "tripped", "wire", "wifi", "zones": [...],
/// "held": [...], "box": {...} or null, "cut_off_min", "cut_off_max"}.
void VivSchedule::add_watcher_json_(JsonObject o) {
  if (this->watcher_ == nullptr) {
    o["sync"] = "none";
    return;
  }
  const uint32_t now = millis();
  const auto last = this->watcher_->status();
  const watch::WireStatus s = last.value_or(watch::WireStatus{});
  o["fitted"] = this->watcher_fitted_ != nullptr && this->watcher_fitted_->state;
  o["sync"] = this->watcher_->sync_state(now);
  o["wire"] = this->watcher_->wire_state(now);
  o["wifi"] = this->watcher_->wifi(now);
  o["behind"] = this->watcher_->behind(now);
  o["cut_off_min"] = watch::CUT_OFF_MIN;
  o["cut_off_max"] = watch::CUT_OFF_MAX;
  if (last) {
    o["state"] = s.state;
    o["tripped"] = s.tripped;
  } else {
    o["state"] = nullptr;
    o["tripped"] = nullptr;
  }
  JsonArray zones = o["zones"].to<JsonArray>();
  for (const ZoneDef &z : this->zones_.zones())
    if (this->zones_.heated(z.id))
      this->add_watcher_zone_json_(zones.add<JsonObject>(), z, s);
  JsonArray held = o["held"].to<JsonArray>();
  for (const watch::WireProbe &p : s.probes) {
    if (!p.held)
      continue;
    JsonObject h = held.add<JsonObject>();
    h["address"] = p.address;
    h["name"] = p.zone;
    set_number(h, "temp", p.temp);
  }
  if (s.has_box) {
    JsonObject box = o["box"].to<JsonObject>();
    set_number(box, "temp", s.box_temp);
    set_number(box, "cut_off", s.box_cut_off);
  } else {
    o["box"] = nullptr;
  }
}

}  // namespace viv_schedule
}  // namespace esphome
