// Home Assistant entities for each zone and job. ESPHome makes every entity when the firmware is
// built, so these come from the device's lists as they were then (ha_entities_from in YAML, read
// by __init__.py). The lists themselves stay the page's: a zone or job added since has no
// entities until the next build, and one removed since stops reporting.
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <cmath>

#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.ha";
static constexpr uint16_t RELAY_FINGERPRINT_IDS = 1000;  // relays after the heaters
static constexpr uint16_t PROBE_FINGERPRINT_IDS = 2000;  // then probes
static const char *const REMOVED = "Removed on the page: rebuild to drop it from Home Assistant";

void JobEnableSwitch::write_state(bool state) {
  if (this->parent_ != nullptr)
    this->parent_->ha_job_enabled(this->job_, state);
}

void JobRunButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->ha_job_run(this->job_);
}

uint32_t VivSchedule::lists_fingerprint() const {
  std::vector<viv_core::jobs::Named> zones;
  for (const viv_core::ZoneDef &z : this->zones_.zones())
    zones.push_back({z.id, z.name});
  // The heaters and relays given names: their entities are named after them at build.
  std::vector<viv_core::jobs::Named> named;
  for (size_t h = 0; h < this->heaters_.size(); h++)
    if (this->heaters_[h].label != this->heaters_[h].name)
      named.push_back({static_cast<uint16_t>(h + 1), this->heaters_[h].label});
  for (size_t i = 0; i < this->relays_.size(); i++)
    if (this->relays_[i].label != this->relays_[i].name)
      named.push_back({static_cast<uint16_t>(RELAY_FINGERPRINT_IDS + i + 1), this->relays_[i].label});
  for (const uint8_t a : this->zones_.probes_apart())
    named.push_back({static_cast<uint16_t>(PROBE_FINGERPRINT_IDS + a), this->probe_name(a)});
  return viv_core::lists_fingerprint(zones, this->jobs_list_.named(), named);
}

std::string VivSchedule::lists_json() {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  JsonDocument doc;
  doc["fingerprint"] = this->lists_fingerprint();
  JsonArray zones = doc["zones"].to<JsonArray>();
  for (const viv_core::ZoneDef &z : this->zones_.zones()) {
    JsonObject o = zones.add<JsonObject>();
    o["id"] = z.id;
    o["name"] = z.name;
  }
  JsonArray jobs = doc["jobs"].to<JsonArray>();
  for (const auto &j : this->jobs_list_.named()) {
    JsonObject o = jobs.add<JsonObject>();
    o["id"] = j.id;
    o["name"] = j.name;
  }
  JsonArray probes = doc["probes"].to<JsonArray>();
  for (const uint8_t a : this->zones_.probes_apart()) {
    JsonObject o = probes.add<JsonObject>();
    o["id"] = a;
    o["name"] = this->probe_name(a).empty() ? "Probe " + std::to_string(a) : this->probe_name(a);
  }
  // What the heaters and relays are called: the build names their entities after it.
  JsonArray heaters = doc["heaters"].to<JsonArray>();
  for (const HeaterConfig &h : this->heaters_) {
    JsonObject o = heaters.add<JsonObject>();
    o["name"] = h.name;
    o["label"] = h.label;
  }
  JsonArray relays = doc["relays"].to<JsonArray>();
  for (const RelayConfig &r : this->relays_) {
    JsonObject o = relays.add<JsonObject>();
    o["name"] = r.name;
    o["label"] = r.label;
  }
  return serialize(doc);
}

void VivSchedule::ha_job_enabled(uint16_t id, bool on) {
  JobChange c;
  c.op = "edit";
  c.id = id;
  c.enabled = on ? 1 : 0;
  if (!this->apply_job_change(c).empty())
    ESP_LOGW(TAG, "Job %u isn't there any more (removed on the page)", id);
  this->publish_ha_items_();
}

void VivSchedule::ha_job_run(uint16_t id) {
  const int i = this->engine_.index_of(id);
  if (i < 0) {
    ESP_LOGW(TAG, "Job %u isn't there any more (removed on the page)", id);
    return;
  }
  this->engine_.run_now(i, millis());
}

namespace {
void publish_if_changed(sensor::Sensor *s, float v) {
  if (s == nullptr)
    return;
  const bool same = s->has_state() && (s->state == v || (std::isnan(s->state) && std::isnan(v)));
  if (!same)
    s->publish_state(v);
}

void publish_if_changed(text_sensor::TextSensor *s, const std::string &v) {
  if (s != nullptr && (!s->has_state() || s->state != v))
    s->publish_state(v);
}
}  // namespace

/// Every zone and job entity, with what it shows now (every few seconds, with the jobs list).
void VivSchedule::publish_ha_items_() {
  for (const HaZoneEntities &e : this->ha_zones_)
    this->publish_ha_zone_(e);
  for (const HaProbeEntities &e : this->ha_probes_) {
    const ZoneRuntime::Probe p = this->probe_now_(e.address);
    publish_if_changed(e.temperature, p.temp);
    publish_if_changed(e.humidity, p.humidity);
  }
  for (const HaJobEntities &e : this->ha_jobs_)
    this->publish_ha_job_(e);
}

/// A zone that's gone reads as no reading (Home Assistant shows "unknown").
void VivSchedule::publish_ha_zone_(const HaZoneEntities &e) {
  const ZoneRuntime *rt = this->zone_rt_(e.id);
  const ZoneRuntime *live = this->fresh_zone_(e.id);
  publish_if_changed(e.temperature, live != nullptr ? live->temp : NAN);
  publish_if_changed(e.humidity, live != nullptr ? live->humidity : NAN);
  publish_if_changed(e.target, rt != nullptr ? rt->target : NAN);
  if (e.probe_fault != nullptr && rt != nullptr)
    e.probe_fault->publish_state(!rt->fresh);
  else if (e.probe_fault != nullptr)
    e.probe_fault->set_has_state(false);  // unknown when Home Assistant next reads it
}

/// A job that's gone says so in its status, and is shown off and not running.
void VivSchedule::publish_ha_job_(const HaJobEntities &e) {
  const int i = this->engine_.index_of(e.id);
  const bool there = i >= 0;
  if (e.running != nullptr)
    e.running->publish_state(there && this->engine_.running(i));
  publish_if_changed(e.status, there ? this->jrt_[i].status : std::string(REMOVED));
  if (e.enabled != nullptr && (!e.enabled->has_state() || e.enabled->state != (there && this->engine_.enabled(i))))
    e.enabled->publish_state(there && this->engine_.enabled(i));
}

}  // namespace viv_schedule
}  // namespace esphome
