#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#ifdef VIV_SD
#include <dirent.h>
#include <sys/stat.h>
#include "esp_http_server.h"
#endif

#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule";
static constexpr uint32_t RELAY_MAGIC = 0x52524C31;           // "RRL1"
static const char *const SCHEDULE_KEY = "viv_schedule_v3_z";  // + zone id
static const char *const WARNING_KEY = "viv_warning_read_v1";
static constexpr uint32_t WARNING_READ = 0x57524431;  // "WRD1"
static constexpr uint32_t RELAY_SAVE_MINUTES = 30;    // relay statistics are written this often (flash wear)

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
namespace {

/// A heater's or relay's entities, for the page to find them by name: "entity" (what their names
/// start with) and "entities" (their names), as the firmware was built.
void add_entities(JsonObject o, const std::string &prefix, const std::vector<std::string> &names) {
  o["entity"] = prefix;
  JsonArray list = o["entities"].to<JsonArray>();
  for (const std::string &n : names)
    list.add(n);
}

/// An entity's state, NaN if it isn't configured.
template <typename T>
float state_of(const T *entity) {
  return entity != nullptr ? entity->state : NAN;
}

}  // namespace

// ---------------------------------------------------------------------------
// Setup / persistence
// ---------------------------------------------------------------------------
void VivSchedule::loop() {
  const uint32_t now = millis();
#ifdef USE_API
  // Home Assistant (re)connected: re-send what every job has switched, so nothing is missed while it
  // was away (and anything a job left on before a restart is switched off). Any new client counts:
  // a log viewer may have been connected first.
  int clients = 0;
  for ([[maybe_unused]] const auto &c : api::global_api_server->active_clients())
    clients++;
  if (clients > this->api_clients_)
    this->jobs_resync();
  this->api_clients_ = clients;
#endif
  if (now - this->jobs_tick_ms_ >= 1000) {
    this->jobs_tick_ms_ = now;
    this->jobs_tick_();
    this->probes_tick_();
  }
  this->watcher_tick_(now);
  if (this->watcher_ != nullptr)
    this->watcher_->loop(now);
}

void VivSchedule::setup() {
  this->heater_count_ = static_cast<int>(this->heaters_.size());
  this->zones_.set_heaters(this->heater_count_);
  // Two columns (temperature, target) for every zone there could be, one per heater, one per probe.
  this->hist_series_ = 2 * viv_core::MAX_ZONES + this->heater_count_ + static_cast<int>(this->hist_probes_.size());
  RAMAllocator<float> falloc;
  RAMAllocator<uint32_t> ualloc;
  this->hist_ = falloc.allocate(static_cast<size_t>(HISTORY_SLOTS) * this->hist_series_);
  this->hist_time_ = ualloc.allocate(HISTORY_SLOTS);
  if (this->hist_ == nullptr || this->hist_time_ == nullptr) {
    ESP_LOGW(TAG, "Could not allocate history buffer; graphs will be empty");
  }

  this->load_zones_();
  this->load_probe_offsets_();
  this->load_warning_read_();
  this->load_names_();  // before the jobs: their labels use the heaters' names
  this->load_jobs_();
  this->jobs_resync();  // switch off anything a job left on in HA before a restart, once HA connects

  if (this->test_schedule_ != nullptr) {
    this->test_schedule_text_ = this->test_schedule_->state;
    this->test_schedule_->add_on_state_callback([this](const std::string &cron) {
      std::lock_guard<std::mutex> lock(this->lists_mutex_);
      this->test_schedule_text_ = cron;
    });
  }
  this->setup_relay_stats_();
#ifdef VIV_SD
  this->setup_sd_();
#endif
  this->log_event("Controller started");
#ifdef USE_API_CUSTOM_SERVICES
  this->register_service(&VivSchedule::api_set_zone_schedule, "set_zone_schedule", {"zone", "schedule"});
  this->register_service(&VivSchedule::api_set_job, "set_job", {"name", "definition", "enabled"});
  this->register_service(&VivSchedule::api_remove_job, "remove_job", {"name"});
  this->register_service(&VivSchedule::api_run_job, "run_job", {"name"});
#endif

#ifdef VIV_SCHEDULE_WEB
  this->handler_ = new ScheduleWebHandler(this);  // NOLINT(cppcoreguidelines-owning-memory)
  web_server_base::global_web_server_base->add_handler(this->handler_);
#endif
}

void VivSchedule::load_warning_read_() {
  uint32_t stored = 0;
  this->warning_read_ = this->pref_(WARNING_KEY, sizeof(stored)).load(&stored) && stored == WARNING_READ;
}

void VivSchedule::queue_warning_read() {
  this->defer([this]() {
    {
      std::lock_guard<std::mutex> lock(this->lists_mutex_);
      this->warning_read_ = true;
    }
    this->pref_(WARNING_KEY, sizeof(WARNING_READ)).save(&WARNING_READ);
    global_preferences->sync();
  });
}

/// The name relay `own`'s statistics are stored under: "Aux 1" for "Relay 1", as they always were.
static std::string stats_name(const std::string &own) {
  static const std::string RELAY = "Relay ";
  return own.rfind(RELAY, 0) == 0 ? "Aux " + own.substr(RELAY.size()) : own;
}

/// Relay statistics: restore, then count every switch-on and the time on.
void VivSchedule::setup_relay_stats_() {
  this->relay_stats_.assign(this->relays_.size(), RelayStats{RELAY_MAGIC, 0, 0});
  for (size_t i = 0; i < this->relays_.size(); i++) {
    auto &r = this->relays_[i];
    // Keyed by name, so a relay keeps its statistics if others are added or reordered.
    this->relay_prefs_.push_back(
        global_preferences->make_preference<RelayStats>(fnv1_hash("viv_relay_v2_" + stats_name(r.name))));
    if (!this->relay_prefs_[i].load(&this->relay_stats_[i]) || this->relay_stats_[i].magic != RELAY_MAGIC)
      this->relay_stats_[i] = RelayStats{RELAY_MAGIC, 0, 0};
    r.last = r.sw->state;
    if (r.last)
      r.on_since_ms = millis();
    r.sw->add_on_state_callback([this, i](bool state) { this->relay_switched_(i, state); });
  }
}

void VivSchedule::relay_switched_(size_t i, bool state) {
  auto &r = this->relays_[i];
  if (state == r.last)
    return;
  if (state) {
    this->relay_stats_[i].count++;
    r.on_since_ms = millis();
  } else {
    this->relay_stats_[i].on_s += (millis() - r.on_since_ms) / 1000;
  }
  r.last = state;
  this->log_event(r.label + (state ? " ON" : " OFF"));
}

#ifdef VIV_SD
/// The binary log's layout (values x10 first, then relay bits: must match log_minute_()), then
/// start it. Its zone columns are the zones there are now: a zone added later is in the log from
/// the next restart, a zone removed logs as blank until then.
void VivSchedule::setup_sd_() {
  rlog::Layout l;
  for (const auto &z : this->zones_.zones()) {
    this->sd_zone_ids_.push_back(z.id);
    l.names.push_back(z.name + " temperature");
    l.names.push_back(z.name + " humidity");
    l.names.push_back(z.name + " target");
  }
  for (auto &h : this->heaters_)
    l.names.push_back(h.label + " output");
  this->sd_probes_ = this->zones_.probes_apart();
  for (const uint8_t a : this->sd_probes_) {  // by address, so a new name doesn't split its history
    l.names.push_back("Probe " + std::to_string(a) + " temperature");
    l.names.push_back("Probe " + std::to_string(a) + " humidity");
  }
  l.n_values = static_cast<uint16_t>(l.names.size());
  for (auto &r : this->relays_)
    l.names.push_back(r.label);
  l.n_relays = static_cast<uint16_t>(this->relays_.size());
  if (!rlog::fits(l)) {
    ESP_LOGE(TAG, "SD log: %d values and %d relays are too many for the log format, not logging", l.n_values,
             l.n_relays);
    return;
  }
  l.record_size = rlog::record_size_for(l.n_values, l.n_relays);
  this->sd_.set_layout(l);
  this->sd_.start();
  this->sd_logging_ = true;
  ESP_LOGI(TAG, "SD log: %d values, %d relays, %d-byte records", l.n_values, l.n_relays, l.record_size);
}
#endif

void VivSchedule::save_(int zone) {
  ZoneRuntime &rt = this->zrt_[zone];
  rt.sched.magic = STORE_MAGIC;
  this->pref_(SCHEDULE_KEY + std::to_string(rt.id), sizeof(ZoneScheduleStore)).save(&rt.sched);
  global_preferences->sync();
}

void VivSchedule::dump_config() {
  ESP_LOGCONFIG(TAG, "Vivarium schedule: %d zones, %d dimmers, %d jobs", this->zones_.size(),
                (int) this->heaters_.size(), this->jobs_list_.size());
  for (int z = 0; z < this->zone_count(); z++) {
    const viv_core::ZoneDef &d = this->zones_.zones()[z];
    ESP_LOGCONFIG(TAG, "  Zone %u %s: %s, min %.1f, max %.1f, schedule %s", d.id, d.name.c_str(),
                  viv_core::probes_text(d.probes).c_str(), d.min, d.max, this->get_schedule_string(z).c_str());
  }
  for (int h = 0; h < this->zones_.heaters(); h++) {
    std::string ids;
    for (const uint16_t id : this->zones_.links(h))
      ids += " " + std::to_string(id);
    ESP_LOGCONFIG(TAG, "  %s heats zones:%s", this->heaters_[h].name.c_str(), ids.empty() ? " none" : ids.c_str());
  }
  for (const viv_core::JobDef &j : this->jobs_list_.jobs())
    ESP_LOGCONFIG(TAG, "  Job %u (%s): %s", j.id, j.enabled ? "on" : "off", j.text.c_str());
#ifdef VIV_SCHEDULE_WEB
  ESP_LOGCONFIG(TAG, "  Web UI: / (ESPHome's page at /?entities=1)");
#endif
}

bool VivSchedule::set_schedule_string(int zone, const std::string &text) {
  if (zone < 0 || zone >= this->zone_count())
    return false;
  std::vector<SchedulePoint> pts;
  if (!parse_schedule(text, pts)) {
    ESP_LOGW(TAG, "Rejected invalid schedule for %s: %s", this->zones_.zones()[zone].name.c_str(), text.c_str());
    return false;
  }
  ZoneScheduleStore &st = this->zrt_[zone].sched;
  st.count = static_cast<uint8_t>(pts.size());
  for (size_t i = 0; i < pts.size(); i++)
    st.points[i] = pts[i];
  this->save_(zone);
  this->log_event(this->zones_.zones()[zone].name + " schedule set: " + this->get_schedule_string(zone));
  return true;
}

std::string VivSchedule::get_schedule_string(int zone) const {
  if (zone < 0 || zone >= static_cast<int>(this->zrt_.size()))
    return "";
  return format_schedule(this->zrt_[zone].sched.points, this->zrt_[zone].sched.count);
}

float VivSchedule::scheduled_target(int zone, float minute) const {
  if (zone < 0 || zone >= static_cast<int>(this->zrt_.size()))
    return NAN;
  return target_at(this->zrt_[zone].sched.points, this->zrt_[zone].sched.count, minute);
}

bool VivSchedule::time_valid() const {
  if (this->time_ == nullptr)
    return false;
  auto t = this->time_->now();
  return t.is_valid() && t.year >= 2025;
}

long VivSchedule::utc_day() const {
  if (!this->time_valid())
    return -1;
  return static_cast<long>(::time(nullptr) / 86400);
}

float VivSchedule::minute_of_day() const {
  auto t = this->time_->now();
  return t.hour * 60.0f + t.minute + t.second / 60.0f;
}

float VivSchedule::coolest_temp(int zone) const {
  if (zone < 0 || zone >= static_cast<int>(this->zrt_.size()))
    return NAN;
  return coolest(this->zrt_[zone].sched.points, this->zrt_[zone].sched.count);
}

float VivSchedule::current_target(int zone) const {
  if (!this->time_valid())
    return this->coolest_temp(zone);  // no clock: coolest scheduled value is the safe choice
  return this->scheduled_target(zone, this->minute_of_day());
}

// ---------------------------------------------------------------------------
// History: one sample per update() (60 s): zone temps, zone targets, heater outputs
// ---------------------------------------------------------------------------
void VivSchedule::update() {
  // Persist relay statistics every 30 minutes (limits flash wear).
  if (++this->minutes_since_relay_save_ >= RELAY_SAVE_MINUTES && !this->relays_.empty()) {
    this->minutes_since_relay_save_ = 0;
    this->save_relays_();
  }

#ifdef VIV_SD
  this->log_minute_();
  if (this->sd_present_sensor_ != nullptr)
    this->sd_present_sensor_->publish_state(this->sd_.present());
  if (this->sd_free_sensor_ != nullptr)
    this->sd_free_sensor_->publish_state(this->sd_.free_mb());
#else
  if (this->sd_present_sensor_ != nullptr)
    this->sd_present_sensor_->publish_state(false);
#endif

  this->record_history_();
}

/// One sample into the RAM history ring: each zone's temperature and target in its slot's two
/// columns, then every heater's output, then the probes of zones with several.
void VivSchedule::record_history_() {
  if (this->hist_ == nullptr || this->hist_time_ == nullptr)
    return;
  std::lock_guard<std::mutex> lock(this->lists_mutex_);  // the web server's task reads whose columns they are
  this->claim_probe_columns_();
  float *row = this->hist_ + static_cast<ptrdiff_t>(this->hist_head_) * this->hist_series_;
  std::fill(row, row + this->hist_series_, NAN);
  for (const uint8_t a : this->hist_probes_)
    if (a != 0)
      row[this->probe_column_(a)] = this->probe_now_(a).temp;
  for (const ZoneRuntime &z : this->zrt_) {
    if (z.slot < 0)
      continue;
    const auto col = static_cast<size_t>(z.slot) * 2;
    row[col] = z.fresh ? z.temp : NAN;
    row[col + 1] = z.target;
  }
  row += static_cast<ptrdiff_t>(2 * viv_core::MAX_ZONES);
  for (const auto &h : this->heaters_)
    *row++ = state_of(h.output);
  const uint32_t ts = this->time_valid() ? static_cast<uint32_t>(this->time_->now().timestamp) : 0;
  this->hist_time_[this->hist_head_] = ts;
  this->hist_head_ = (this->hist_head_ + 1) % HISTORY_SLOTS;
  if (this->hist_count_ < HISTORY_SLOTS)
    this->hist_count_++;
}

#ifdef VIV_SD
/// One binary record per minute into its slot in the UTC day file (values in setup_sd_()'s
/// order, then the relay bits). Non-blocking: dropped if there's no card.
void VivSchedule::log_minute_() {
  const auto &l = this->sd_.layout();
  std::vector<uint8_t> rec(l.record_size, 0);
  uint32_t day = UNDATED;
  uint16_t slot = rlog::NO_SLOT;
  if (this->time_valid()) {
    const auto now = static_cast<uint32_t>(::time(nullptr));
    rlog::put_u32(rec.data(), now);
    day = now / 86400;
    slot = static_cast<uint16_t>((now % 86400) / 60);
  } else {
    rlog::put_u32(rec.data(), rlog::UPTIME_FLAG | (millis() / 1000));
  }
  int i = 0;
  auto add = [&rec, &i, &l](float v) {
    if (i < l.n_values)
      rlog::put_u16(rec.data() + rlog::value_at(i++), static_cast<uint16_t>(rlog::to_value(v)));
  };
  for (const uint16_t id : this->sd_zone_ids_) {
    const ZoneRuntime *zone = this->zone_rt_(id);
    const ZoneRuntime *live = this->fresh_zone_(id);
    add(live != nullptr ? live->temp : NAN);
    add(live != nullptr ? live->humidity : NAN);
    add(zone != nullptr ? zone->target : NAN);
  }
  for (const auto &h : this->heaters_)
    add(state_of(h.output));
  for (const uint8_t a : this->sd_probes_) {
    const ZoneRuntime::Probe p = this->probe_now_(a);
    add(p.temp);
    add(p.humidity);
  }
  for (int k = 0; k < static_cast<int>(this->relays_.size()); k++)
    if (this->relays_[k].sw->state)
      rlog::set_relay(rec.data(), l.n_values, k);
  this->sd_.enqueue_record(day, slot, rec.data());
}
#endif

void VivSchedule::save_relays_() {
  for (size_t i = 0; i < this->relay_prefs_.size(); i++) {
    auto &r = this->relays_[i];
    if (r.last) {  // the time so far, or a restart would lose it
      const uint32_t secs = (millis() - r.on_since_ms) / 1000;
      this->relay_stats_[i].on_s += secs;
      r.on_since_ms += secs * 1000;
    }
    this->relay_prefs_[i].save(&this->relay_stats_[i]);
  }
}

uint32_t VivSchedule::relay_count(int i) const {
  return (i >= 0 && i < static_cast<int>(this->relay_stats_.size())) ? this->relay_stats_[i].count : 0;
}

float VivSchedule::relay_on_hours(int i) const {
  if (i < 0 || i >= static_cast<int>(this->relays_.size()))
    return NAN;
  uint32_t s = this->relay_stats_[i].on_s;
  if (this->relays_[i].last)
    s += (millis() - this->relays_[i].on_since_ms) / 1000;
  return s / 3600.0f;
}

std::string VivSchedule::timestamp_str_() const {
  if (this->time_valid()) {
    auto t = this->time_->now();
    char buf[40];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d", t.year, t.month, t.day_of_month, t.hour, t.minute,
             t.second);
    return buf;
  }
  char buf[24];
  snprintf(buf, sizeof(buf), "uptime %us", static_cast<unsigned>(millis() / 1000));
  return buf;
}

void VivSchedule::log_event(const std::string &text) {
  std::string clean = text;
  for (auto &ch : clean)
    if (ch == ',' || ch == '\n' || ch == '\r')
      ch = ' ';
  const std::string line = this->timestamp_str_() + "," + clean;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);  // the web server's task reads them
    this->events_[this->event_head_] = line;
    this->event_head_ = (this->event_head_ + 1) % EVENT_RING;
    if (this->event_count_ < EVENT_RING)
      this->event_count_++;
  }
  ESP_LOGI(TAG, "Event: %s", clean.c_str());
#ifdef VIV_SD
  char file[32];
  if (this->time_valid()) {
    auto t = this->time_->now();
    snprintf(file, sizeof(file), "events-%04d%02d.txt", t.year, t.month);
  } else {
    snprintf(file, sizeof(file), "events.txt");
  }
  this->sd_.enqueue_event(file, line);
#endif
}

// ---------------------------------------------------------------------------
// JSON for the web page
// ---------------------------------------------------------------------------
/// "hottest", "coolest", "average", or a probe's address.
static std::string choice_text(const viv_core::ProbeChoice &c) {
  switch (c.pick) {
    case viv_core::ProbePick::COOLEST:
      return "coolest";
    case viv_core::ProbePick::AVERAGE:
      return "average";
    case viv_core::ProbePick::ONE:
      return std::to_string(c.address);
    case viv_core::ProbePick::HOTTEST:
    default:
      return "hottest";
  }
}

/// A zone's probes, each with its reading, and how it uses them.
void VivSchedule::add_zone_probes_json_(JsonObject o, const viv_core::ZoneDef &d, const ZoneRuntime &rt) const {
  JsonArray probes = o["probes"].to<JsonArray>();
  for (const uint8_t a : d.probes) {
    const auto it =
        std::find_if(rt.probes.begin(), rt.probes.end(), [a](const ZoneRuntime::Probe &p) { return p.address == a; });
    JsonObject po = probes.add<JsonObject>();
    po["address"] = a;
    po["name"] = this->probe_name(a);
    set_number(po, "temp", it != rt.probes.end() ? it->temp : NAN, 1);
    set_number(po, "humidity", it != rt.probes.end() ? it->humidity : NAN, 1);
  }
  o["heat_on"] = choice_text(d.rules.heat);
  o["scram_on"] = choice_text(d.rules.scram);
  o["lost"] = d.rules.lost == viv_core::LostOne::STOP ? "stop" : "stand_in";
  set_number(o, "gap", d.rules.gap, 1);
}

/// A zone for /api/state: its id, name and probes, readings, limits and schedule (as text and as
/// points). A probe that isn't reporting shows no reading, and nor does a zone that's lost.
void VivSchedule::add_zone_json_(JsonObject o, int z) const {
  const viv_core::ZoneDef &d = this->zones_.zones()[z];
  const ZoneRuntime &rt = this->zrt_[z];
  o["id"] = d.id;
  o["name"] = d.name;
  o["fresh"] = rt.fresh;
  o["standing_in"] = rt.standing_in;
  this->add_zone_probes_json_(o, d, rt);
  set_number(o, "temp", rt.fresh ? rt.temp : NAN, 1);
  set_number(o, "humidity", rt.fresh ? rt.humidity : NAN, 1);
  set_number(o, "target", rt.target, 1);
  set_number(o, "min", d.min, 1);
  set_number(o, "max", d.max, 1);
  o["schedule"] = this->get_schedule_string(z);
  JsonArray points = o["points"].to<JsonArray>();
  for (int i = 0; i < rt.sched.count; i++) {
    const SchedulePoint &p = rt.sched.points[i];
    JsonObject po = points.add<JsonObject>();
    po["m"] = p.minute;
    set_number(po, "t", p.temp10 / 10.0f, 1);
    po["s"] = style_name(p.style);
    po["r"] = p.ramp;
  }
}

/// The heaters for /api/state: name, output and the zones each heats (ids).
void VivSchedule::add_heaters_json_(JsonArray heaters) const {
  for (int h = 0; h < static_cast<int>(this->heaters_.size()); h++) {
    JsonObject o = heaters.add<JsonObject>();
    o["name"] = this->heaters_[h].name;
    o["label"] = this->heaters_[h].label;
    add_entities(o, this->heaters_[h].entity_prefix, this->heaters_[h].entities);
    set_number(o, "output", state_of(this->heaters_[h].output), 0);
    JsonArray links = o["links"].to<JsonArray>();
    for (const uint16_t id : this->zones_.links(h))
      links.add(id);
  }
}

std::string VivSchedule::state_json() {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  JsonDocument doc(json::heap_json_allocator());  // PSRAM: it can be big
  const bool valid = this->time_valid();
  doc["valid"] = valid;
  set_number(doc.as<JsonObject>(), "now", valid ? this->minute_of_day() : NAN, 2);
  JsonArray styles = doc["styles"].to<JsonArray>();
  for (uint8_t s = 0; s < RAMP_STYLE_COUNT; s++)
    styles.add(style_name(s));

  JsonArray zones = doc["zones"].to<JsonArray>();
  for (int z = 0; z < this->zones_.size(); z++)
    this->add_zone_json_(zones.add<JsonObject>(), z);
  doc["max_zones"] = viv_core::MAX_ZONES;
  doc["warning_read"] = this->warning_read_;
  // Home Assistant's per-zone and per-job entities are made at build time: are they behind?
  JsonObject ha = doc["ha"].to<JsonObject>();
  ha["items"] = this->ha_items_;
  ha["behind"] = this->ha_items_ && this->lists_fingerprint() != this->built_lists_;
  this->add_heaters_json_(doc["heaters"].to<JsonArray>());
  this->add_watcher_json_(doc["watcher"].to<JsonObject>());

  JsonArray relays = doc["relays"].to<JsonArray>();
  for (int i = 0; i < static_cast<int>(this->relays_.size()); i++) {
    JsonObject o = relays.add<JsonObject>();
    o["name"] = this->relays_[i].name;
    o["label"] = this->relays_[i].label;
    add_entities(o, this->relays_[i].entity_prefix, this->relays_[i].entities);
    o["on"] = this->relays_[i].sw->state;
    o["count"] = this->relay_count(i);
    set_number(o, "hours", this->relay_on_hours(i), 1);
  }

  if (this->test_schedule_ != nullptr)
    doc["self_test"] = this->test_schedule_text_;
  else
    doc["self_test"] = nullptr;

  JsonObject sd = doc["sd"].to<JsonObject>();
#ifdef VIV_SD
  sd["present"] = this->sd_.present();
  set_number(sd, "free_mb", this->sd_.free_mb(), 0);
  set_number(sd, "total_mb", this->sd_.total_mb(), 0);
  sd["dropped"] = this->sd_.dropped();
#else
  sd["present"] = false;
  sd["free_mb"] = nullptr;
  sd["total_mb"] = nullptr;
  sd["dropped"] = 0;
#endif

  JsonArray events = doc["events"].to<JsonArray>();
  for (int i = 0; i < this->event_count_; i++)
    events.add(this->events_[(this->event_head_ - 1 - i + EVENT_RING) % EVENT_RING]);  // newest first
  return serialize(doc);
}

std::string VivSchedule::logs_json() {
  JsonDocument doc(json::heap_json_allocator());                    // PSRAM: it can be big
  [[maybe_unused]] JsonArray files = doc["files"].to<JsonArray>();  // stays empty without an SD card
#ifdef VIV_SD
  if (this->sd_.present() && this->sd_.lock()) {
    DIR *d = opendir(SD_LOG_DIR);
    if (d != nullptr) {
      struct dirent *e;
      while ((e = readdir(d)) != nullptr) {
        if (e->d_type == DT_DIR)
          continue;
        const std::string path = std::string(SD_LOG_DIR) + "/" + e->d_name;
        struct stat st{};
        JsonObject f = files.add<JsonObject>();
        f["name"] = e->d_name;
        f["size"] = (stat(path.c_str(), &st) == 0) ? static_cast<long>(st.st_size) : -1L;
      }
      closedir(d);
    }
    this->sd_.unlock();
  }
#endif
  return serialize(doc);
}

std::string VivSchedule::history_json(int step) {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  step = std::clamp(step, 1, HISTORY_SLOTS);
  JsonDocument doc(json::heap_json_allocator());  // PSRAM: it can be big
  JsonArray names = doc["names"].to<JsonArray>();
  for (const viv_core::ZoneDef &z : this->zones_.zones()) {
    names.add(z.name + " temperature");
    names.add(z.name + " target");
  }
  for (const HeaterConfig &h : this->heaters_)
    names.add(h.label + " output");
  JsonArray probes = doc["probes"].to<JsonArray>();  // the addresses of the columns after those
  for (const uint8_t a : this->hist_probes_)
    if (a != 0)
      probes.add(a);
  JsonArray rows = doc["rows"].to<JsonArray>();
  if (this->hist_ != nullptr && this->hist_count_ > 0) {
    // Oldest -> newest, always including the newest sample
    const int oldest = (this->hist_head_ - this->hist_count_ + HISTORY_SLOTS) % HISTORY_SLOTS;
    for (int i = (this->hist_count_ - 1) % step; i < this->hist_count_; i += step) {
      const int slot = (oldest + i) % HISTORY_SLOTS;
      JsonArray row = rows.add<JsonArray>();
      row.add(this->hist_time_[slot]);
      const float *values = this->hist_ + static_cast<ptrdiff_t>(slot) * this->hist_series_;
      this->add_history_row_(row, values);
    }
  }
  return serialize(doc);
}

/// One history row for the page: the zones' columns in list order, the heaters, then the probes.
void VivSchedule::add_history_row_(JsonArray row, const float *values) const {
  for (const ZoneRuntime &z : this->zrt_) {
    const auto col = static_cast<size_t>(z.slot) * 2;
    add_number(row, z.slot >= 0 ? values[col] : NAN, 1);
    add_number(row, z.slot >= 0 ? values[col + 1] : NAN, 1);
  }
  for (int h = 0; h < this->heater_count_; h++)
    add_number(row, values[2 * viv_core::MAX_ZONES + h], 1);
  for (const uint8_t a : this->hist_probes_)
    if (a != 0)
      add_number(row, values[this->probe_column_(a)], 1);
}

const WebAsset *VivSchedule::find_web_asset(const char *path, size_t len) const {
  for (const WebAsset &a : this->web_assets_)
    if (strlen(a.path) == len && memcmp(a.path, path, len) == 0)
      return &a;
  return nullptr;
}

// zone: the zone's id (shown on the page; the zones that came from the fixed-zone firmware keep
// their old numbers).
void VivSchedule::api_set_zone_schedule(int32_t zone,
                                        std::string schedule) {  // NOLINT(performance-unnecessary-value-param)
  const int z = zone > 0 && zone <= UINT16_MAX ? this->zones_.index_of(static_cast<uint16_t>(zone)) : -1;
  if (z < 0) {
    ESP_LOGW(TAG, "set_zone_schedule: there's no zone %d", static_cast<int>(zone));
    return;
  }
  if (!this->set_schedule_string(z, schedule)) {
    ESP_LOGW(TAG, "set_zone_schedule: invalid schedule for zone %d", static_cast<int>(zone));
  }
}

// ---------------------------------------------------------------------------
// Web handler: the /schedule page and its JSON API
// ---------------------------------------------------------------------------
#ifdef VIV_SCHEDULE_WEB
namespace {

bool is_api_get(const std::string &u) {
  return u == "/api/state" || u == "/api/history" || u == "/api/logs" || u == "/logs" || u == "/api/logdata" ||
         u == "/api/logsummary" || u == "/api/jobs" || u == "/api/lists" || u == "/api/probes" || u == "/api/sections";
}

void send_json(AsyncWebServerRequest *request, int code, const JsonDocument &doc) {
  request->send(request->beginResponse(code, "application/json", serialize(doc)));
}

void send_error(AsyncWebServerRequest *request, const std::string &message) {
  JsonDocument doc;
  doc["error"] = message;
  send_json(request, 400, doc);
}

void send_ok(AsyncWebServerRequest *request) {
  JsonDocument doc;
  doc["ok"] = true;
  send_json(request, 200, doc);
}

constexpr const char *OLD_PAGE = "/schedule";  // the page's address before it moved to /

}  // namespace

bool PageHandler::canHandle(AsyncWebServerRequest *request) const {
  if (request->method() != HTTP_GET)
    return false;
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  if (url == OLD_PAGE)
    return true;
  if (url == "/" && request->hasArg("entities"))
    return false;  // ESPHome's own page
  return this->parent_->find_web_asset(url.c_str(), url.size()) != nullptr;
}

void PageHandler::handleRequest(AsyncWebServerRequest *request) {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  const WebAsset *asset = this->parent_->find_web_asset(url.c_str(), url.size());
  if (asset == nullptr) {
    request->redirect("/");
    return;
  }
  AsyncWebServerResponse *response = request->beginResponse(200, asset->content_type, asset->data, asset->size);
  response->addHeader("Content-Encoding", "gzip");
  request->send(response);
}

void WebEntry::setup() {
  auto *handler = new PageHandler(this->parent_);  // NOLINT(cppcoreguidelines-owning-memory)
  web_server_base::global_web_server_base->add_handler(handler);
}

/// The handler for a POST to `u` (other than /api/schedule), or nullptr.
ScheduleWebHandler::PostHandler ScheduleWebHandler::post_handler(const std::string &u) {
  static const std::pair<const char *, PostHandler> HANDLERS[] = {
      {"/api/jobs", &ScheduleWebHandler::post_job_},        {"/api/zones", &ScheduleWebHandler::post_zone_},
      {"/api/links", &ScheduleWebHandler::post_links_},     {"/api/selftest", &ScheduleWebHandler::post_self_test_},
      {"/api/watcher", &ScheduleWebHandler::post_watcher_}, {"/api/probes", &ScheduleWebHandler::post_probes_},
      {"/api/names", &ScheduleWebHandler::post_names_},     {"/api/warning", &ScheduleWebHandler::post_warning_},
  };
  for (const auto &h : HANDLERS)
    if (u == h.first)
      return h.second;
  return nullptr;
}

bool ScheduleWebHandler::canHandle(AsyncWebServerRequest *request) const {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  const std::string u(url.c_str(), url.size());
  if (request->method() == HTTP_GET)
    return is_api_get(u);
  if (request->method() == HTTP_POST)
    return u == "/api/schedule" || post_handler(u) != nullptr;
  return false;
}

void ScheduleWebHandler::handleRequest(AsyncWebServerRequest *request) {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  const std::string u(url.c_str(), url.size());
  if (request->method() == HTTP_POST) {
    const auto handler = post_handler(u);
    if (handler != nullptr)
      (this->*handler)(request);
    else
      this->post_schedule_(request);
    return;
  }
  this->get_api_(request, u);
}

void ScheduleWebHandler::get_api_(AsyncWebServerRequest *request, const std::string &u) {
  auto json = [request](const std::string &body) {
    request->send(request->beginResponse(200, "application/json", body));
  };
  if (u == "/api/state") {
    json(this->parent_->state_json());
  } else if (u == "/api/history") {
    json(this->parent_->history_json(request->hasArg("step") ? atoi(request->arg("step").c_str()) : 5));
  } else if (u == "/api/logs") {
    json(this->parent_->logs_json());
  } else if (u == "/api/jobs") {
    json(this->parent_->jobs_json());
  } else if (u == "/api/lists") {
    json(this->parent_->lists_json());
  } else if (u == "/api/sections") {
    json(this->parent_->sections_json());
  } else if (u == "/api/probes") {
    json(this->parent_->probes_json());
#ifdef VIV_SD
  } else if (u == "/logs") {
    const std::string name = request->hasArg("f") ? request->arg("f") : "";
    this->serve_file_(request, name, request->hasArg("fmt") && request->arg("fmt") == "csv");
  } else if (u == "/api/logdata") {
    this->serve_logdata_(request);
  } else if (u == "/api/logsummary") {
    this->serve_summary_(request);
#else
  } else if (u == "/logs") {
    request->send(404, "text/plain", "No SD card support in this build");
  } else if (u == "/api/logdata" || u == "/api/logsummary") {
    JsonDocument doc;
    doc["days"].to<JsonArray>();
    send_json(request, 200, doc);
#endif
  } else {
    request->send(404);
  }
}

namespace {

std::string arg(AsyncWebServerRequest *request, const char *name) {
  return request->hasArg(name) ? std::string(request->arg(name)) : std::string();
}

/// A zone or job id from the request: 1..65535, or 0 if it's missing or not a number.
uint16_t id_arg(AsyncWebServerRequest *request, const char *name) {
  const long v = atol(arg(request, name).c_str());
  return v > 0 && v <= UINT16_MAX ? static_cast<uint16_t>(v) : 0;
}

/// A number from the request, NAN if it's missing.
float number_arg(AsyncWebServerRequest *request, const char *name) {
  const std::string v = arg(request, name);
  return v.empty() ? NAN : strtof(v.c_str(), nullptr);
}

/// "1,4,7" -> {1, 4, 7}.
std::vector<uint16_t> id_list(const std::string &text) {
  std::vector<uint16_t> ids;
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t comma = text.find(',', pos);
    const long v = atol(text.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos).c_str());
    if (v > 0 && v <= UINT16_MAX)
      ids.push_back(static_cast<uint16_t>(v));
    pos = comma == std::string::npos ? text.size() : comma + 1;
  }
  return ids;
}

/// heat_on= or scram_on=.
viv_core::ProbeChoice choice_arg(AsyncWebServerRequest *request, const char *name) {
  const std::string text = arg(request, name);
  if (text == "coolest")
    return {viv_core::ProbePick::COOLEST, 0};
  if (text == "average")
    return {viv_core::ProbePick::AVERAGE, 0};
  const long address = atol(text.c_str());
  if (address > 0 && address <= viv_core::PROBE_ADDRESS_MAX)
    return {viv_core::ProbePick::ONE, static_cast<uint8_t>(address)};
  return {};
}

void reply(AsyncWebServerRequest *request, const std::string &err) {
  if (err.empty())
    send_ok(request);
  else
    send_error(request, err);
}

}  // namespace

// POST /api/jobs: op=add & def=... [& en=0|1]
//                 op=edit & id=N [& def=...] [& en=0|1] [& run=1]
//                 op=remove & id=N
void ScheduleWebHandler::post_job_(AsyncWebServerRequest *request) {
  VivSchedule::JobChange c;
  c.op = arg(request, "op");
  c.id = id_arg(request, "id");
  c.set_text = request->hasArg("def");
  c.text = arg(request, "def");
  if (request->hasArg("en"))
    c.enabled = arg(request, "en") == "1" ? 1 : 0;
  c.run_now = arg(request, "run") == "1";
  reply(request, this->parent_->queue_job_change(c));
}

// POST /api/zones: op=add & name=... & probes=N,N & min=x & max=y [& heat_on & scram_on & lost & gap]
//                  op=edit & id=N & the same
//                  heat_on, scram_on: hottest (the default), coolest, average, or one of its probes
//                  lost: stand_in (the default) or stop; gap: °C (5)
//                  op=remove & id=N
void ScheduleWebHandler::post_zone_(AsyncWebServerRequest *request) {
  viv_core::ZoneDef z;
  z.id = id_arg(request, "id");
  z.name = arg(request, "name");
  for (const uint16_t a : id_list(arg(request, "probes")))
    z.probes.push_back(a <= viv_core::PROBE_ADDRESS_MAX ? static_cast<uint8_t>(a) : 0);
  z.rules.heat = choice_arg(request, "heat_on");
  z.rules.scram = choice_arg(request, "scram_on");
  z.rules.lost = arg(request, "lost") == "stop" ? viv_core::LostOne::STOP : viv_core::LostOne::STAND_IN;
  if (request->hasArg("gap"))
    z.rules.gap = strtof(arg(request, "gap").c_str(), nullptr);
  z.min = number_arg(request, "min");
  z.max = number_arg(request, "max");
  reply(request, this->parent_->queue_zone_change(arg(request, "op"), z));
}

// POST /api/links: heater=N (1-based) & zones=id,id,...
void ScheduleWebHandler::post_links_(AsyncWebServerRequest *request) {
  const int heater = atoi(arg(request, "heater").c_str()) - 1;
  reply(request, this->parent_->queue_links(heater, id_list(arg(request, "zones"))));
}

// POST /api/watcher: op=cut & zone=<zone id> & cut=°C ("" for the default)
//                   op=reset (passes "Reset watcher" on to the watcher)
void ScheduleWebHandler::post_watcher_(AsyncWebServerRequest *request) {
  const std::string op = arg(request, "op");
  if (op == "reset") {
    reply(request, this->parent_->watcher_reset());
    return;
  }
  if (op != "cut") {
    send_error(request, "op must be cut or reset");
    return;
  }
  reply(request, this->parent_->queue_watch_cut(id_arg(request, "zone"), number_arg(request, "cut")));
}

// POST /api/names: kind=heater|relay (n=1-based) or kind=probe (n=its address) & name=... ("" for
// a heater's or relay's own name again, or no name for a probe)
void ScheduleWebHandler::post_names_(AsyncWebServerRequest *request) {
  reply(request,
        this->parent_->queue_name(arg(request, "kind"), atol(arg(request, "n").c_str()), arg(request, "name")));
}

// POST /api/warning: read=1 (the danger warning has been read)
void ScheduleWebHandler::post_warning_(AsyncWebServerRequest *request) {
  if (arg(request, "read") != "1") {
    send_error(request, "read must be 1");
    return;
  }
  this->parent_->queue_warning_read();
  send_ok(request);
}

// POST /api/probes: op=scan (find every probe on the bus)
//                  op=readdress & from=N & to=M (the probe at N takes address M)
//                  op=move & from=N & to=M (the same, and the zone using N follows it to M)
//                  op=free & from=N (address N, kept for a probe that isn't plugged in, is free again)
//                  op=calibrate & from=N & temp=T & rh=H (added to what the probe at N reads; 0: nothing)
void ScheduleWebHandler::post_probes_(AsyncWebServerRequest *request) {
  const std::string op = arg(request, "op");
  const long from = atol(arg(request, "from").c_str());
  const long to = atol(arg(request, "to").c_str());
  if (op == "scan")
    reply(request, this->parent_->queue_probe_scan());
  else if (op == "readdress")
    reply(request, this->parent_->queue_readdress(from, to));
  else if (op == "move")
    reply(request, this->parent_->queue_probe_move(from, to));
  else if (op == "free")
    reply(request, this->parent_->queue_probe_free(from));
  else if (op == "calibrate")
    reply(request, this->parent_->queue_probe_offset(from, {number_arg(request, "temp"), number_arg(request, "rh")}));
  else
    send_error(request, "op must be scan, readdress, move, free or calibrate");
}

// POST /api/selftest: s=cron text for "Self-test schedule"
void ScheduleWebHandler::post_self_test_(AsyncWebServerRequest *request) {
  reply(request, this->parent_->queue_test_schedule(arg(request, "s")));
}

std::string VivSchedule::queue_test_schedule(const std::string &cron) {
  if (this->test_schedule_ == nullptr)
    return "no self-test schedule in this build";
  viv_core::Cron check;
  if (!check.parse(cron))
    return check.error();
  this->defer([this, cron]() { this->test_schedule_->make_call().set_value(cron).perform(); });
  return "";
}

// POST /api/schedule: zone=<zone id> & s=schedule text
void ScheduleWebHandler::post_schedule_(AsyncWebServerRequest *request) {
  const uint16_t zone = id_arg(request, "zone");
  const std::string s = arg(request, "s");
  std::vector<SchedulePoint> pts;
  if (zone == 0 || !this->parent_->has_zone(zone) || !parse_schedule(s, pts)) {
    send_error(request, "invalid schedule");
    return;
  }
  // Requests run on the HTTP server task: apply (flash write, publish) on the main loop.
  this->parent_->queue_schedule(zone, s);
  send_ok(request);
}

#ifdef VIV_SD
// ---------------------------------------------------------------------------
// SD log readers. The card lock is held only for short open/read/close bursts
// (never while sending to the network), so logging is never held up.
// ---------------------------------------------------------------------------
namespace {

constexpr size_t CHUNK = 4096;              // bytes read from the card at a time
constexpr int SPARSE_READS = 32;            // single-record reads per file open
constexpr int MAX_DATA_DAYS = 400;          // /api/logdata
constexpr int MAX_SUMMARY_DAYS = 3660;      // /api/logsummary
constexpr int MAX_POINTS_PER_REPLY = 2000;  // /api/logdata thins its rows to about this many

/// Sends a response in HTTP chunks; also an ArduinoJson output, so a document can be
/// serialised straight to the network.
struct ChunkWriter {
  httpd_req_t *req;
  std::string buf;
  bool ok{true};
  explicit ChunkWriter(httpd_req_t *r) : req(r) { buf.reserve(2048); }
  void add(const std::string &s) {
    buf += s;
    if (buf.size() >= 1536)
      flush();
  }
  size_t write(uint8_t c) {
    buf.push_back(static_cast<char>(c));
    if (buf.size() >= 1536)
      flush();
    return 1;
  }
  size_t write(const uint8_t *data, size_t n) {
    buf.append(reinterpret_cast<const char *>(data), n);
    if (buf.size() >= 1536)
      flush();
    return n;
  }
  void flush() {
    if (ok && !buf.empty())
      ok = httpd_resp_send_chunk(req, buf.data(), buf.size()) == ESP_OK;
    buf.clear();
  }
  void end() {
    flush();
    httpd_resp_send_chunk(req, nullptr, 0);
  }
};

bool safe_name(const std::string &n) {
  if (n.empty() || n.size() > 24)
    return false;
  for (char ch : n)
    if (!isalnum(static_cast<unsigned char>(ch)) && ch != '.' && ch != '_' && ch != '-')
      return false;
  return n[0] != '.';
}

std::string fmt_value(int16_t v) {
  if (v == rlog::NO_VALUE)
    return "";
  char b[12];
  snprintf(b, sizeof(b), "%d.%d", v / 10, abs(v % 10));
  if (v < 0 && v > -10)
    return std::string("-") + b;
  return b;
}

/// A logged value (tenths), added to the end of an array; null if missing.
void add_logged(JsonArray a, int16_t v) {
  if (v == rlog::NO_VALUE)
    a.add(nullptr);
  else
    a.add(v / 10.0);
}

/// Read `len` bytes at `off` from `path` under the card lock. Returns bytes read, -1 on error.
long locked_read(SdLogger &sd, const std::string &path, long off, uint8_t *buf, size_t len) {
  if (!sd.present() || !sd.lock())
    return -1;
  long n = -1;
  FILE *f = fopen(path.c_str(), "rb");
  if (f != nullptr) {
    n = (fseek(f, off, SEEK_SET) == 0) ? static_cast<long>(fread(buf, 1, len, f)) : -1;
    fclose(f);
  }
  sd.unlock();
  return n;
}

bool locked_info(SdLogger &sd, const std::string &path, rlog::Info &info, bool names, long *size = nullptr) {
  if (!sd.present() || !sd.lock())
    return false;
  bool ok = false;
  FILE *f = fopen(path.c_str(), "rb");
  if (f != nullptr) {
    ok = rlog::read_info(f, info, names);
    if (ok && size != nullptr) {
      fseek(f, 0, SEEK_END);
      *size = ftell(f);
    }
    fclose(f);
  }
  sd.unlock();
  return ok;
}

/// A day's entry, with "names"/"nv" only when they differ from the previous day's.
JsonObject add_day(JsonArray days, const std::string &file, const rlog::Info &info, std::vector<std::string> &prev) {
  JsonObject day = days.add<JsonObject>();
  day["date"] = file.substr(0, 8);
  if (info.names != prev) {
    JsonArray names = day["names"].to<JsonArray>();
    for (const auto &n : info.names)
      names.add(n);
    day["nv"] = info.n_values;
    prev = info.names;
  }
  return day;
}

/// Day range from ?from=YYYYMMDD&days=N (default: the last N days up to today).
bool day_range(AsyncWebServerRequest *request, long today, int def_days, int max_days, uint32_t &from, int &days) {
  days = request->hasArg("days") ? atoi(request->arg("days").c_str()) : def_days;
  days = std::max(1, std::min(days, max_days));
  if (request->hasArg("from"))
    return rlog::parse_day(request->arg("from"), from);
  if (today < 0)
    return false;
  from = static_cast<uint32_t>(std::max(0L, today - days + 1));
  return true;
}

void send_streamed(AsyncWebServerRequest *request, const JsonDocument &doc) {
  httpd_req_t *req = *request;
  httpd_resp_set_type(req, "application/json");
  ChunkWriter out(req);
  serializeJson(doc, out);
  out.end();
}

/// One record as a CSV line (no newline); "" for an empty slot.
std::string csv_line(const rlog::Info &info, const uint8_t *r) {
  const uint32_t t = rlog::get_u32(r);
  if (t == 0)
    return "";
  char tb[64];
  if (t & rlog::UPTIME_FLAG) {
    // Clock not set: empty unix_time, time since boot instead of a date.
    snprintf(tb, sizeof(tb), ",+%us since boot", static_cast<unsigned>(t & ~rlog::UPTIME_FLAG));
  } else {
    const time_t tt = t;
    struct tm lt{};
    localtime_r(&tt, &lt);
    snprintf(tb, sizeof(tb), "%u,%04d-%02d-%02d %02d:%02d:%02d", static_cast<unsigned>(t), lt.tm_year + 1900,
             lt.tm_mon + 1, lt.tm_mday, lt.tm_hour, lt.tm_min, lt.tm_sec);
  }
  std::string line = tb;
  for (int i = 0; i < info.n_values; i++)
    line += "," + fmt_value(rlog::get_i16(r + rlog::value_at(i)));
  for (int i = 0; i < info.n_relays; i++)
    line += rlog::relay_on(r, info.n_values, i) ? ",1" : ",0";
  return line;
}

std::string csv_header(const rlog::Info &info) {
  std::string line = "unix_time,local_time";
  for (const auto &n : info.names) {
    std::string c = n;
    std::replace_if(c.begin(), c.end(), [](char ch) { return ch == ',' || ch == '"'; }, ' ');
    line += "," + c;
  }
  return line;
}

void attachment(httpd_req_t *req, const char *type, const std::string &filename) {
  char disp[80];
  snprintf(disp, sizeof(disp), "attachment; filename=\"%s\"", filename.c_str());
  httpd_resp_set_type(req, type);
  httpd_resp_set_hdr(req, "Content-Disposition", disp);
}

}  // namespace

void ScheduleWebHandler::serve_file_(AsyncWebServerRequest *request, const std::string &name, bool csv) {
  SdLogger &sd = this->parent_->sd();
  if (!safe_name(name) || !sd.present()) {
    request->send(404, "text/plain", "Not found");
    return;
  }
  const std::string path = std::string(SD_LOG_DIR) + "/" + name;
  const bool is_rlog = name.size() > 4 && name.compare(name.size() - 4, 4, ".rlg") == 0;
  if (csv && is_rlog)
    this->serve_csv_(request, path, name.substr(0, name.size() - 4) + ".csv");
  else
    this->serve_raw_(request, path, name, is_rlog ? "application/octet-stream" : "text/plain");
}

/// A file as it is, streamed in 4 kB pieces.
void ScheduleWebHandler::serve_raw_(AsyncWebServerRequest *request, const std::string &path, const std::string &name,
                                    const char *type) {
  SdLogger &sd = this->parent_->sd();
  std::vector<uint8_t> buf(CHUNK);
  long off = 0;
  long n = locked_read(sd, path, off, buf.data(), buf.size());
  if (n < 0) {
    request->send(404, "text/plain", "Not found");
    return;
  }
  httpd_req_t *req = *request;
  attachment(req, type, name);
  while (n > 0) {
    if (httpd_resp_send_chunk(req, reinterpret_cast<const char *>(buf.data()), n) != ESP_OK)
      return;
    off += n;
    if (n < static_cast<long>(buf.size()))
      break;
    n = locked_read(sd, path, off, buf.data(), buf.size());
  }
  httpd_resp_send_chunk(req, nullptr, 0);
}

/// An RLOG file converted to CSV on the fly.
void ScheduleWebHandler::serve_csv_(AsyncWebServerRequest *request, const std::string &path,
                                    const std::string &filename) {
  SdLogger &sd = this->parent_->sd();
  rlog::Info info;
  long size = 0;
  if (!locked_info(sd, path, info, true, &size)) {
    request->send(404, "text/plain", "Not an RLOG file");
    return;
  }
  httpd_req_t *req = *request;
  attachment(req, "text/csv", filename);
  ChunkWriter out(req);
  out.add(csv_header(info) + "\n");
  const long rs = info.record_size;
  const long total = info.slots ? info.slots : std::max(0L, (size - info.header_size) / rs);
  std::vector<uint8_t> buf(CHUNK);
  const long per = static_cast<long>(buf.size()) / rs;
  for (long first = 0; first < total && out.ok; first += per) {
    const long want = std::min(per, total - first);
    const long n = locked_read(sd, path, info.header_size + first * rs, buf.data(), want * rs);
    for (long k = 0; k < n / rs; k++) {
      const std::string line = csv_line(info, buf.data() + k * rs);
      if (!line.empty())
        out.add(line + "\n");
    }
    if (n < want * rs)
      break;
  }
  out.end();
}

namespace {

/// Reads `count` records, `step` slots apart from slot `s0`, into `buf` in one open of the file.
/// Returns how many it read (fewer at the end of the file or on a read error).
int read_sparse(SdLogger &sd, const std::string &path, const rlog::Info &info, int s0, int step, int count,
                uint8_t *buf) {
  if (!sd.present() || !sd.lock())
    return 0;
  const long rs = info.record_size;
  int got = 0;
  FILE *f = fopen(path.c_str(), "rb");
  for (; f != nullptr && got < count; got++) {
    if (fseek(f, info.header_size + static_cast<long>(s0 + got * step) * rs, SEEK_SET) != 0 ||
        fread(buf + got * rs, 1, rs, f) != static_cast<size_t>(rs))
      break;
  }
  if (f != nullptr)
    fclose(f);
  sd.unlock();
  return got;
}

/// One /api/logdata row: [time, values..., [relays on 0/1...]]. Undated and empty slots are skipped.
void add_log_row(JsonArray &rows, const rlog::Info &info, const uint8_t *r) {
  const uint32_t t = rlog::get_u32(r);
  if (t == 0 || (t & rlog::UPTIME_FLAG))
    return;
  JsonArray row = rows.add<JsonArray>();
  row.add(t);
  for (int i = 0; i < info.n_values; i++)
    add_logged(row, rlog::get_i16(r + rlog::value_at(i)));
  JsonArray relays = row.add<JsonArray>();
  for (int i = 0; i < info.n_relays; i++)
    relays.add(rlog::relay_on(r, info.n_values, i) ? 1 : 0);
}

/// The records of one day file at every `step`th slot from slot 0. Dense spans are read in one
/// go, sparse ones slot by slot (up to 32 seeks per open). Each record is passed to `row`.
template <typename F>
void each_sampled(SdLogger &sd, const std::string &path, const rlog::Info &info, int step, F row) {
  const long rs = info.record_size;
  std::vector<uint8_t> buf(CHUNK);
  for (int s0 = 0; s0 < info.slots;) {
    const int span = std::min<int>(static_cast<int>(buf.size() / rs), info.slots - s0);
    if (step * 2 <= span) {  // dense: one read, every step-th record of it
      const long n = locked_read(sd, path, info.header_size + s0 * rs, buf.data(), span * rs);
      if (n <= 0)
        return;
      for (long k = 0; k < n / rs; k += step)
        row(buf.data() + k * rs);
      s0 += ((span + step - 1) / step) * step;
      continue;
    }
    const int count = std::min(SPARSE_READS, (info.slots - s0 + step - 1) / step);
    const int got = read_sparse(sd, path, info, s0, step, count, buf.data());
    for (int k = 0; k < got; k++)
      row(buf.data() + k * rs);
    if (got < count)
      return;
    s0 += count * step;
  }
}

}  // namespace

// GET /api/logdata?from=YYYYMMDD&days=N&step=M
// {"step":M,"days":[{"date":"YYYYMMDD","names":[...],"nv":n,"rows":[[t,v1..vn,[relay on 0/1...]],...]},...]}
// "names"/"nv" are only sent when they differ from the previous day.
// Only the sampled slots are read: one seek each, or one read for a dense span.
void ScheduleWebHandler::serve_logdata_(AsyncWebServerRequest *request) {
  SdLogger &sd = this->parent_->sd();
  uint32_t from = 0;
  int days = 0;
  if (!day_range(request, this->parent_->utc_day(), 1, MAX_DATA_DAYS, from, days)) {
    send_error(request, "from=YYYYMMDD needed");
    return;
  }
  int step = request->hasArg("step") ? atoi(request->arg("step").c_str()) : 1;
  const int min_step = (days * rlog::SLOTS + MAX_POINTS_PER_REPLY - 1) / MAX_POINTS_PER_REPLY;
  step = std::clamp(step, std::max(1, min_step), static_cast<int>(rlog::SLOTS));

  JsonDocument doc(json::heap_json_allocator());
  doc["step"] = step;
  JsonArray out_days = doc["days"].to<JsonArray>();
  std::vector<std::string> prev_names;
  for (int d = 0; d < days; d++) {
    const std::string name = rlog::day_file(from + d);
    const std::string path = std::string(SD_LOG_DIR) + "/" + name;
    rlog::Info info;
    if (!locked_info(sd, path, info, true) || info.slots == 0)
      continue;
    JsonArray rows = add_day(out_days, name, info, prev_names)["rows"].to<JsonArray>();
    each_sampled(sd, path, info, step, [&rows, &info](const uint8_t *r) { add_log_row(rows, info, r); });
  }
  send_streamed(request, doc);
}

// GET /api/logsummary?from=YYYYMMDD&days=N  (two sector reads per day)
// {"days":[{"date":"YYYYMMDD","names":[...],"nv":n,"filled":f,"min":[..],"max":[..],"on":[minutes..]},...]}
void ScheduleWebHandler::serve_summary_(AsyncWebServerRequest *request) {
  SdLogger &sd = this->parent_->sd();
  uint32_t from = 0;
  int days = 0;
  if (!day_range(request, this->parent_->utc_day(), 30, MAX_SUMMARY_DAYS, from, days)) {
    send_error(request, "from=YYYYMMDD needed");
    return;
  }
  JsonDocument doc(json::heap_json_allocator());
  JsonArray out_days = doc["days"].to<JsonArray>();
  std::vector<std::string> prev_names;
  for (int d = 0; d < days; d++) {
    const std::string name = rlog::day_file(from + d);
    rlog::Info info;
    if (!locked_info(sd, std::string(SD_LOG_DIR) + "/" + name, info, true) || info.slots == 0)
      continue;
    JsonObject day = add_day(out_days, name, info, prev_names);
    day["filled"] = info.filled;
    JsonArray mn = day["min"].to<JsonArray>();
    JsonArray mx = day["max"].to<JsonArray>();
    for (int i = 0; i < info.n_values; i++) {
      add_logged(mn, info.mn[i]);
      add_logged(mx, info.mx[i]);
    }
    JsonArray on = day["on"].to<JsonArray>();
    for (int i = 0; i < info.n_relays; i++)
      on.add(info.on_min[i]);
  }
  send_streamed(request, doc);
}
#endif  // VIV_SD
#endif  // VIV_SCHEDULE_WEB

}  // namespace viv_schedule
}  // namespace esphome
