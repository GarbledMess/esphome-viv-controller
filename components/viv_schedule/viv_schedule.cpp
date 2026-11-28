#include "viv_schedule.h"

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
static constexpr uint32_t STORE_MAGIC = 0x52535631;                                    // "RSV1"
static constexpr uint32_t RELAY_MAGIC = 0x52524C31;                                    // "RRL1"
static const char *const FALLBACK_SCHEDULE = "08:00=30/smooth/60;20:00=24/smooth/60";  // a zone with no default
static constexpr uint32_t RELAY_SAVE_MINUTES = 30;  // relay statistics are written this often (flash wear)

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------
namespace {

/// A reading for JSON: rounded to `decimals`, null if there's none.
void set_number(JsonVariant dst, float v, int decimals) {
  if (!std::isfinite(v)) {
    dst.set(nullptr);
    return;
  }
  const double scale = std::pow(10.0, decimals);
  dst.set(std::round(static_cast<double>(v) * scale) / scale);
}

std::string serialize(const JsonDocument &doc) {
  std::string out;
  serializeJson(doc, out);
  return out;
}

}  // namespace

void RunJobButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->job_run_now(this->job_);
}

// ---------------------------------------------------------------------------
// Setup / persistence
// ---------------------------------------------------------------------------
void VivSchedule::loop() {
  const uint32_t now = millis();
#ifdef USE_API
  // Home Assistant (re)connected: re-send what every job has switched, so nothing is missed while it
  // was away (and anything a job left on before a restart is switched off).
  const bool connected = this->is_connected();
  if (connected && !this->api_connected_)
    this->jobs_resync();
  this->api_connected_ = connected;
#endif
  if (!this->jobs_.empty() && now - this->jobs_tick_ms_ >= 1000) {
    this->jobs_tick_ms_ = now;
    this->jobs_tick_();
  }
}

void VivSchedule::setup() {
  this->engine_.resize((int) this->jobs_.size());
  this->jobs_resync();  // switch off anything a job left on in HA before a restart, once HA connects
  // v2: room for 8 zones (v1 had 4, so v1 schedules are not read back: the defaults apply once).
  this->pref_ = global_preferences->make_preference<ScheduleStore>(fnv1_hash("viv_schedule_v2"));
  if (!this->pref_.load(&this->store_) || this->store_.magic != STORE_MAGIC) {
    ESP_LOGI(TAG, "No stored schedules, applying defaults");
    this->apply_defaults_();
  } else {
    // Sanity-check what came back from flash
    for (int z = 0; z < MAX_ZONES; z++)
      if (this->store_.count[z] > MAX_POINTS)
        this->store_.count[z] = 0;
  }

  this->hist_series_ = std::min<int>(MAX_SERIES, this->zones_.size() * 2 + this->heaters_.size());
  RAMAllocator<float> falloc;
  RAMAllocator<uint32_t> ualloc;
  this->hist_ = falloc.allocate(HISTORY_SLOTS * this->hist_series_);
  this->hist_time_ = ualloc.allocate(HISTORY_SLOTS);
  if (this->hist_ == nullptr || this->hist_time_ == nullptr) {
    ESP_LOGW(TAG, "Could not allocate history buffer; graphs will be empty");
  }

  this->publish_texts_();

  this->setup_relay_stats_();
#ifdef VIV_SD
  this->setup_sd_();
#endif
  this->log_event("Controller started");
#ifdef USE_API_CUSTOM_SERVICES
  this->register_service(&VivSchedule::api_set_zone_schedule, "set_zone_schedule", {"zone", "schedule"});
#endif

#ifdef VIV_SCHEDULE_WEB
  this->handler_ = new ScheduleWebHandler(this);  // NOLINT(cppcoreguidelines-owning-memory)
  web_server_base::global_web_server_base->add_handler(this->handler_);
#endif
}

/// Relay statistics: restore, then count every switch-on and the time on.
void VivSchedule::setup_relay_stats_() {
  this->relay_pref_ = global_preferences->make_preference<RelayStore>(fnv1_hash("viv_relays_v1"));
  if (!this->relay_pref_.load(&this->relay_store_) || this->relay_store_.magic != RELAY_MAGIC) {
    this->relay_store_ = RelayStore{};
    this->relay_store_.magic = RELAY_MAGIC;
  }
  for (size_t i = 0; i < this->relays_.size(); i++) {
    auto &r = this->relays_[i];
    r.last = r.sw->state;
    if (r.last)
      r.on_since_ms = millis();
    r.sw->add_on_state_callback([this, i](bool state) {
      auto &rr = this->relays_[i];
      if (state == rr.last)
        return;
      if (state) {
        this->relay_store_.count[i]++;
        rr.on_since_ms = millis();
      } else {
        this->relay_store_.on_s[i] += (millis() - rr.on_since_ms) / 1000;
      }
      rr.last = state;
      this->log_event(rr.name + (state ? " ON" : " OFF"));
    });
  }
}

#ifdef VIV_SD
/// The binary log's layout (values x10 first, then relay bits: must match update()), then start it.
void VivSchedule::setup_sd_() {
  rlog::Layout l;
  for (auto &z : this->zones_) {
    l.names.push_back(z.name + " temperature");
    if (z.humidity != nullptr)
      l.names.push_back(z.name + " humidity");
    l.names.push_back(z.name + " target");
  }
  for (auto &h : this->heaters_)
    l.names.push_back(h.name + " output");
  if (static_cast<int>(l.names.size()) > rlog::MAX_VALUES) {
    ESP_LOGW(TAG, "Too many logged values; keeping the first %d", rlog::MAX_VALUES);
    l.names.resize(rlog::MAX_VALUES);
  }
  l.n_values = static_cast<uint8_t>(l.names.size());
  for (auto &r : this->relays_)
    l.names.push_back(r.name);
  l.n_relays = static_cast<uint8_t>(this->relays_.size());
  l.record_size = rlog::record_size_for(l.n_values);
  this->sd_.set_layout(l);
  this->sd_.start();
  ESP_LOGI(TAG, "SD log: %d values, %d relays, %d-byte records", l.n_values, l.n_relays, l.record_size);
}
#endif

void VivSchedule::apply_defaults_() {
  this->store_ = ScheduleStore{};
  this->store_.magic = STORE_MAGIC;
  for (int z = 0; z < this->zone_count(); z++) {
    const std::string d = this->defaults_[z].empty() ? std::string(FALLBACK_SCHEDULE) : this->defaults_[z];
    if (!this->set_schedule_string(z, d)) {
      ESP_LOGW(TAG, "Default schedule for zone %d is invalid", z + 1);
    }
  }
  this->save_();
}

void VivSchedule::save_() {
  this->store_.magic = STORE_MAGIC;
  this->pref_.save(&this->store_);
  global_preferences->sync();
}

void VivSchedule::publish_texts_() {
  for (int z = 0; z < (int) this->zones_.size(); z++)
    if (this->zones_[z].schedule_text != nullptr)
      this->zones_[z].schedule_text->publish_state(this->get_schedule_string(z));
}

void VivSchedule::dump_config() {
  ESP_LOGCONFIG(TAG, "Vivarium schedule: %d zones, %d heaters", (int) this->zones_.size(), (int) this->heaters_.size());
  for (int z = 0; z < (int) this->zones_.size(); z++)
    ESP_LOGCONFIG(TAG, "  %s: %s", this->zones_[z].name.c_str(), this->get_schedule_string(z).c_str());
#ifdef VIV_SCHEDULE_WEB
  ESP_LOGCONFIG(TAG, "  Web UI: /schedule");
#endif
}

bool VivSchedule::set_schedule_string(int zone, const std::string &text) {
  if (zone < 0 || zone >= this->zone_count())
    return false;
  std::vector<SchedulePoint> pts;
  if (!parse_schedule(text, pts)) {
    ESP_LOGW(TAG, "Rejected invalid schedule for zone %d: %s", zone + 1, text.c_str());
    return false;
  }
  this->store_.count[zone] = (uint8_t) pts.size();
  for (size_t i = 0; i < pts.size(); i++)
    this->store_.points[zone][i] = pts[i];
  this->save_();
  this->publish_texts_();
  this->log_event(this->zones_[zone].name + " schedule set: " + this->get_schedule_string(zone));
  return true;
}

std::string VivSchedule::get_schedule_string(int zone) const {
  if (zone < 0 || zone >= MAX_ZONES)
    return "";
  return format_schedule(this->store_.points[zone], this->store_.count[zone]);
}

float VivSchedule::scheduled_target(int zone, float minute) const {
  if (zone < 0 || zone >= MAX_ZONES)
    return NAN;
  return target_at(this->store_.points[zone], this->store_.count[zone], minute);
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
  return (long) (::time(nullptr) / 86400);
}

float VivSchedule::minute_of_day() const {
  auto t = this->time_->now();
  return t.hour * 60.0f + t.minute + t.second / 60.0f;
}

float VivSchedule::coolest_temp(int zone) const {
  if (zone < 0 || zone >= MAX_ZONES)
    return NAN;
  return coolest(this->store_.points[zone], this->store_.count[zone]);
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
  // One fixed-size binary record per minute into its slot in the UTC day file.
  // Non-blocking: dropped if no card.
  {
    const auto &l = this->sd_.layout();
    uint8_t rec[rlog::RECORD_MAX] = {0};
    uint32_t day = UNDATED;
    uint16_t slot = rlog::NO_SLOT;
    if (this->time_valid()) {
      const uint32_t now = (uint32_t) ::time(nullptr);
      rlog::put_u32(rec, now);
      day = now / 86400;
      slot = (uint16_t) ((now % 86400) / 60);
    } else {
      rlog::put_u32(rec, rlog::UPTIME_FLAG | (millis() / 1000));
    }
    int i = 0;
    auto add = [&](float v) {
      if (i < l.n_values)
        rlog::put_u16(rec + 4 + 2 * i++, (uint16_t) rlog::to_value(v));
    };
    for (auto &z : this->zones_) {
      add(z.temperature ? z.temperature->state : NAN);
      if (z.humidity != nullptr)
        add(z.humidity->state);
      add(z.target ? z.target->state : NAN);
    }
    for (auto &h : this->heaters_)
      add(h.output ? h.output->state : NAN);
    uint8_t bits = 0;
    for (int k = 0; k < (int) this->relays_.size(); k++)
      if (this->relays_[k].sw->state)
        bits |= 1 << k;
    rec[4 + 2 * l.n_values] = bits;
    this->sd_.enqueue_record(day, slot, rec);
  }
  if (this->sd_present_sensor_ != nullptr)
    this->sd_present_sensor_->publish_state(this->sd_.present());
  if (this->sd_free_sensor_ != nullptr)
    this->sd_free_sensor_->publish_state(this->sd_.free_mb());
#else
  if (this->sd_present_sensor_ != nullptr)
    this->sd_present_sensor_->publish_state(false);
#endif

  if (this->hist_ == nullptr || this->hist_time_ == nullptr)
    return;
  float *row = this->hist_ + this->hist_head_ * this->hist_series_;
  int c = 0;
  for (auto &z : this->zones_) {
    if (c < this->hist_series_)
      row[c++] = z.temperature ? z.temperature->state : NAN;
    if (c < this->hist_series_)
      row[c++] = z.target ? z.target->state : NAN;
  }
  for (auto &h : this->heaters_)
    if (c < this->hist_series_)
      row[c++] = h.output ? h.output->state : NAN;
  uint32_t ts = 0;
  if (this->time_valid())
    ts = (uint32_t) this->time_->now().timestamp;
  this->hist_time_[this->hist_head_] = ts;
  this->hist_head_ = (this->hist_head_ + 1) % HISTORY_SLOTS;
  if (this->hist_count_ < HISTORY_SLOTS)
    this->hist_count_++;
}

void VivSchedule::save_relays_() {
  this->relay_store_.magic = RELAY_MAGIC;
  this->relay_pref_.save(&this->relay_store_);
}

uint32_t VivSchedule::relay_count(int i) const {
  return (i >= 0 && i < (int) this->relays_.size()) ? this->relay_store_.count[i] : 0;
}

float VivSchedule::relay_on_hours(int i) const {
  if (i < 0 || i >= (int) this->relays_.size())
    return NAN;
  uint32_t s = this->relay_store_.on_s[i];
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
  snprintf(buf, sizeof(buf), "uptime %us", (unsigned) (millis() / 1000));
  return buf;
}

void VivSchedule::log_event(const std::string &text) {
  std::string clean = text;
  for (auto &ch : clean)
    if (ch == ',' || ch == '\n' || ch == '\r')
      ch = ' ';
  const std::string line = this->timestamp_str_() + "," + clean;
  this->events_[this->event_head_] = line;
  this->event_head_ = (this->event_head_ + 1) % EVENT_RING;
  if (this->event_count_ < EVENT_RING)
    this->event_count_++;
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
std::string VivSchedule::state_json() const {
  JsonDocument doc;
  const bool valid = this->time_valid();
  doc["valid"] = valid;
  set_number(doc["now"], valid ? this->minute_of_day() : NAN, 2);
  JsonArray styles = doc["styles"].to<JsonArray>();
  for (uint8_t s = 0; s < RAMP_STYLE_COUNT; s++)
    styles.add(style_name(s));

  JsonArray zones = doc["zones"].to<JsonArray>();
  for (int z = 0; z < static_cast<int>(this->zones_.size()); z++) {
    const ZoneConfig &zc = this->zones_[z];
    JsonObject o = zones.add<JsonObject>();
    o["name"] = zc.name;
    set_number(o["temp"], zc.temperature ? zc.temperature->state : NAN, 1);
    set_number(o["target"], zc.target ? zc.target->state : NAN, 1);
    set_number(o["min"], zc.min ? zc.min->state : NAN, 1);
    set_number(o["max"], zc.max ? zc.max->state : NAN, 1);
    o["schedule"] = this->get_schedule_string(z);
    JsonArray points = o["points"].to<JsonArray>();
    for (int i = 0; i < this->store_.count[z]; i++) {
      const SchedulePoint &p = this->store_.points[z][i];
      JsonObject po = points.add<JsonObject>();
      po["m"] = p.minute;
      set_number(po["t"], p.temp10 / 10.0f, 1);
      po["s"] = style_name(p.style);
      po["r"] = p.ramp;
    }
  }

  JsonArray heaters = doc["heaters"].to<JsonArray>();
  for (const HeaterConfig &h : this->heaters_) {
    JsonObject o = heaters.add<JsonObject>();
    o["name"] = h.name;
    set_number(o["output"], h.output ? h.output->state : NAN, 0);
  }

  JsonArray relays = doc["relays"].to<JsonArray>();
  for (int i = 0; i < static_cast<int>(this->relays_.size()); i++) {
    JsonObject o = relays.add<JsonObject>();
    o["name"] = this->relays_[i].name;
    o["on"] = this->relays_[i].sw->state;
    o["count"] = this->relay_count(i);
    set_number(o["hours"], this->relay_on_hours(i), 1);
  }

  JsonObject sd = doc["sd"].to<JsonObject>();
#ifdef VIV_SD
  sd["present"] = this->sd_.present();
  set_number(sd["free_mb"], this->sd_.free_mb(), 0);
  set_number(sd["total_mb"], this->sd_.total_mb(), 0);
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
  JsonDocument doc;
  JsonArray files = doc["files"].to<JsonArray>();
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

std::string VivSchedule::history_json(int step) const {
  step = std::max(step, 1);
  JsonDocument doc;
  JsonArray names = doc["names"].to<JsonArray>();
  for (const ZoneConfig &z : this->zones_) {
    names.add(z.name + " temperature");
    names.add(z.name + " target");
  }
  for (const HeaterConfig &h : this->heaters_)
    names.add(h.name + " output");
  JsonArray rows = doc["rows"].to<JsonArray>();
  if (this->hist_ != nullptr && this->hist_count_ > 0) {
    // Oldest -> newest, always including the newest sample
    const int oldest = (this->hist_head_ - this->hist_count_ + HISTORY_SLOTS) % HISTORY_SLOTS;
    for (int i = (this->hist_count_ - 1) % step; i < this->hist_count_; i += step) {
      const int slot = (oldest + i) % HISTORY_SLOTS;
      JsonArray row = rows.add<JsonArray>();
      row.add(this->hist_time_[slot]);
      const float *values = this->hist_ + slot * this->hist_series_;
      for (int s = 0; s < this->hist_series_; s++)
        set_number(row.add<JsonVariant>(), values[s], 1);
    }
  }
  return serialize(doc);
}

const WebAsset *VivSchedule::find_web_asset(const char *path, size_t len) const {
  for (const WebAsset &a : this->web_assets_)
    if (strlen(a.path) == len && memcmp(a.path, path, len) == 0)
      return &a;
  return nullptr;
}

void VivSchedule::api_set_zone_schedule(int32_t zone, std::string schedule) {
  if (zone < 1 || zone > this->zone_count()) {
    ESP_LOGW(TAG, "set_zone_schedule: there's no zone %d", static_cast<int>(zone));
    return;
  }
  if (!this->set_schedule_string(zone - 1, schedule)) {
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
         u == "/api/logsummary" || u == "/api/jobs";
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

}  // namespace

bool ScheduleWebHandler::canHandle(AsyncWebServerRequest *request) const {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  const std::string u(url.c_str(), url.size());
  if (request->method() == HTTP_GET)
    return this->parent_->find_web_asset(url.c_str(), url.size()) != nullptr || is_api_get(u);
  if (request->method() == HTTP_POST)
    return u == "/api/schedule" || u == "/api/jobs";
  return false;
}

void ScheduleWebHandler::handleRequest(AsyncWebServerRequest *request) {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  const std::string u(url.c_str(), url.size());
  if (request->method() == HTTP_POST) {
    if (u == "/api/jobs")
      this->post_job_(request);
    else
      this->post_schedule_(request);
    return;
  }
  if (const WebAsset *asset = this->parent_->find_web_asset(url.c_str(), url.size())) {
    AsyncWebServerResponse *response = request->beginResponse(200, asset->content_type, asset->data, asset->size);
    response->addHeader("Content-Encoding", "gzip");
    request->send(response);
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

// POST /api/jobs: i=N (1-based) [&def=...] [&en=0|1] [&run=1]
void ScheduleWebHandler::post_job_(AsyncWebServerRequest *request) {
  const int i = request->hasArg("i") ? atoi(request->arg("i").c_str()) - 1 : -1;
  const bool has_def = request->hasArg("def");
  const std::string def = has_def ? std::string(request->arg("def")) : std::string();
  int en = -1;
  if (request->hasArg("en"))
    en = request->arg("en") == "1" ? 1 : 0;
  const bool run = request->hasArg("run") && request->arg("run") == "1";
  const std::string err = this->parent_->queue_job(i, has_def, def, en, run);
  if (err.empty())
    send_ok(request);
  else
    send_error(request, err);
}

// POST /api/schedule: zone=N (1-based) & s=schedule text
void ScheduleWebHandler::post_schedule_(AsyncWebServerRequest *request) {
  const int zone = request->hasArg("zone") ? atoi(request->arg("zone").c_str()) - 1 : -1;
  const std::string s = request->hasArg("s") ? request->arg("s") : "";
  std::vector<SchedulePoint> pts;
  if (zone < 0 || zone >= this->parent_->zone_count() || !parse_schedule(s, pts)) {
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
    if (!(isalnum((unsigned char) ch) || ch == '.' || ch == '_' || ch == '-'))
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

/// A logged value (tenths) for JSON; null if missing.
void set_logged(JsonVariant dst, int16_t v) {
  if (v == rlog::NO_VALUE) {
    dst.set(nullptr);
  } else {
    dst.set(v / 10.0);
  }
}

/// Read `len` bytes at `off` from `path` under the card lock. Returns bytes read, -1 on error.
long locked_read(SdLogger &sd, const std::string &path, long off, uint8_t *buf, size_t len) {
  if (!sd.present() || !sd.lock())
    return -1;
  long n = -1;
  FILE *f = fopen(path.c_str(), "rb");
  if (f != nullptr) {
    n = (fseek(f, off, SEEK_SET) == 0) ? (long) fread(buf, 1, len, f) : -1;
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
  from = (uint32_t) std::max(0L, today - days + 1);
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
    line += "," + fmt_value(rlog::get_i16(r + 4 + 2 * i));
  const uint8_t bits = r[4 + 2 * info.n_values];
  for (int i = 0; i < info.n_relays; i++)
    line += (bits & (1U << i)) ? ",1" : ",0";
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
    int got = 0;
    if (!sd.present() || !sd.lock())
      return;
    FILE *f = fopen(path.c_str(), "rb");
    for (; f != nullptr && got < count; got++) {
      if (fseek(f, info.header_size + static_cast<long>(s0 + got * step) * rs, SEEK_SET) != 0 ||
          fread(buf.data() + got * rs, 1, rs, f) != static_cast<size_t>(rs))
        break;
    }
    if (f != nullptr)
      fclose(f);
    sd.unlock();
    for (int k = 0; k < got; k++)
      row(buf.data() + k * rs);
    if (got < count)
      return;
    s0 += count * step;
  }
}

}  // namespace

// GET /api/logdata?from=YYYYMMDD&days=N&step=M
// {"step":M,"days":[{"date":"YYYYMMDD","names":[...],"nv":n,"rows":[[t,v1..vn,relaybits],...]},...]}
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
  step = std::max({1, step, min_step});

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
    each_sampled(sd, path, info, step, [&rows, &info](const uint8_t *r) {
      const uint32_t t = rlog::get_u32(r);
      if (t == 0 || (t & rlog::UPTIME_FLAG))
        return;
      JsonArray row = rows.add<JsonArray>();
      row.add(t);
      for (int i = 0; i < info.n_values; i++)
        set_logged(row.add<JsonVariant>(), rlog::get_i16(r + 4 + 2 * i));
      row.add(r[4 + 2 * info.n_values]);
    });
  }
  send_streamed(request, doc);
}

// GET /api/logsummary?from=YYYYMMDD&days=N  (two sector reads per day)
// {"days":[{"date":"YYYYMMDD","names":[...],"nv":n,"filled":f,"min":[..],"max":[..],"on":[minutes..]},...]}
void ScheduleWebHandler::serve_summary_(AsyncWebServerRequest *request) {
  SdLogger &sd = this->parent_->sd();
  uint32_t from;
  int days;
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
      set_logged(mn.add<JsonVariant>(), info.mn[i]);
      set_logged(mx.add<JsonVariant>(), info.mx[i]);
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
