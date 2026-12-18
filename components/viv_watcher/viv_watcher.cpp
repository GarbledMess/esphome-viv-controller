#include "viv_watcher.h"

#include <cmath>
#include <cstring>

#include "esphome/components/json/json_util.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_watcher {

static const char *const TAG = "viv_watcher";
static constexpr uint32_t PREF_HASH = 0x57415431;      // "WAT1": the latched cut
static constexpr uint32_t SETTINGS_HASH = 0x57435631;  // "WCV1": what it watches (watch_config.h)
static constexpr uint32_t DECIDE_EVERY_MS = 1000;
static constexpr int READ_BUDGET = 256;     // bytes per loop: never hog it
static constexpr float PROBE_MIN = -40.0f;  // outside the probe's range: not a real reading
static constexpr float PROBE_MAX = 90.0f;
static constexpr size_t MAX_BODY = 4096;  // settings for 16 probes are about 1.2 kB
static const char *const API = "/api/watch";
static const char *const API_RESET = "/api/watch/reset";

using viv_core::watch::WatchEntry;
using viv_core::watch::WatchProbe;
using viv_core::watch::WatchRecord;

/// Switches `sw` to `on` if it isn't already (and if it's configured).
static void set_switch(switch_::Switch *sw, bool on) {
  if (sw == nullptr || sw->state == on)
    return;
  if (on)
    sw->turn_on();
  else
    sw->turn_off();
}

namespace {

/// A reading for JSON: one decimal, null if there's none.
void set_reading(JsonVariant dst, float v) {
  if (std::isfinite(v))
    dst.set(std::round(v * 10.0f) / 10.0f);
  else
    dst.set(nullptr);
}

std::string serialize(const JsonDocument &doc) {
  std::string out;
  serializeJson(doc, out);
  return out;
}

void send_json(AsyncWebServerRequest *request, int code, const std::string &body) {
  request->send(request->beginResponse(code, "application/json", body));
}

void send_error(AsyncWebServerRequest *request, const char *message) {
  JsonDocument doc;
  doc["error"] = message;
  send_json(request, 400, serialize(doc));
}

/// What the firmware before this one stored for a template entity of `name` (ESPHome keys an
/// entity's stored value by a hash of its object id).
template <typename T>
bool load_old(const char *name, T &out) {
  ESPPreferenceObject p = global_preferences->make_preference<T>(fnv1_hash_object_id(name, strlen(name)));
  return p.load(&out);
}

/// The settings in a POST body: {"probes": [{"address", "zone", "cut_off"}], "box_cut_off"}.
bool parse_settings(const std::string &body, WatchConfig &c) {
  JsonDocument doc;
  if (deserializeJson(doc, body) != DeserializationError::Ok || !doc["probes"].is<JsonArrayConst>())
    return false;
  for (JsonObjectConst p : doc["probes"].as<JsonArrayConst>()) {
    if (!p["address"].is<int>() || !p["cut_off"].is<float>())
      return false;
    c.probes.push_back({static_cast<uint8_t>(p["address"].as<int>() & 0xFF), p["zone"] | "", p["cut_off"].as<float>()});
  }
  c.box_cut_off = doc["box_cut_off"] | viv_core::watch::BOX_CUT_OFF_DEFAULT;
  return true;
}

}  // namespace

void ResetButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->reset();
}

// ---------------------------------------------------------------------------
// Start-up and settings
// ---------------------------------------------------------------------------
void VivWatcher::setup() {
  this->pref_ = global_preferences->make_preference<bool>(PREF_HASH);
  bool tripped = false;
  if (this->pref_.load(&tripped))
    this->logic_.set_tripped(tripped);
  this->load_settings_();
  if (this->box_sensor_ != nullptr) {
    this->box_sensor_->add_on_state_callback([this](float t) {
      if (std::isnan(t))
        return;  // a failed read: let the last good one age
      this->box_temp_ = t;
      const uint32_t now = millis();
      this->box_last_ms_ = now == 0 ? 1 : now;
    });
  }
  web_server_base::global_web_server_base->add_handler(
      new WatchWebHandler(this));  // NOLINT(cppcoreguidelines-owning-memory)
}

/// The stored settings; on the first boot with this firmware, the old ones (or none).
void VivWatcher::load_settings_() {
  this->settings_pref_ = global_preferences->make_preference<WatchRecord>(SETTINGS_HASH);
  WatchRecord rec{};
  WatchConfig c;
  if (this->settings_pref_.load(&rec) && viv_core::watch::from_record(rec, c)) {
    this->set_.load(c);
    ESP_LOGI(TAG, "Watching %u probes (stored settings)", (unsigned) c.probes.size());
    return;
  }
  const bool old = this->import_old_settings_(c);
  this->set_.load(c);
  rec = viv_core::watch::to_record(this->set_.config());
  this->settings_pref_.save(&rec);
  global_preferences->sync();
  ESP_LOGW(TAG, "No stored settings: watching %u probes %s until the controller sends its own",
           (unsigned) c.probes.size(), old ? "from the previous firmware's settings" : "(none)");
}

/// The previous firmware's "Zone N watcher cut-off" numbers and "Zone N watched" switches (with
/// the addresses its YAML gave them), and "Controller box watcher cut-off". Returns whether any
/// were found.
bool VivWatcher::import_old_settings_(WatchConfig &c) const {
  bool found = false;
  for (size_t k = 0; k < this->old_addresses_.size(); k++) {
    const std::string zone = "Zone " + std::to_string(k + 1);
    float cut = NAN;
    bool watched = true;  // its default
    if (!load_old((zone + " watcher cut-off").c_str(), cut) || !std::isfinite(cut))
      continue;
    found = true;
    load_old((zone + " watched").c_str(), watched);
    if (watched)
      c.probes.push_back({this->old_addresses_[k], zone, cut});
  }
  float box = NAN;
  if (load_old("Controller box watcher cut-off", box) && std::isfinite(box))
    c.box_cut_off = box;
  return found;
}

/// New settings from the controller (main loop): applied, then stored.
void VivWatcher::apply_settings_(const WatchConfig &c) {
  const uint32_t before = viv_core::watch::fingerprint(this->set_.config());
  this->set_.apply(c, millis(), this->logic_.running());
  if (viv_core::watch::fingerprint(this->set_.config()) == before)
    return;
  const WatchRecord rec = viv_core::watch::to_record(this->set_.config());
  this->settings_pref_.save(&rec);
  global_preferences->sync();
  std::string list;
  for (const WatchProbe &p : this->set_.config().probes)
    list += (list.empty() ? "" : ", ") + p.zone + " (probe " + std::to_string(p.address) + ")";
  ESP_LOGI(TAG, "New settings from the controller: watching %s", list.empty() ? "no probes" : list.c_str());
}

uint32_t VivWatcher::queue_settings(const WatchConfig &c) {
  const WatchConfig safe = viv_core::watch::sanitised(c);
  this->defer([this, safe]() { this->apply_settings_(safe); });
  return viv_core::watch::fingerprint(safe);
}

void VivWatcher::queue_reset() {
  this->defer([this]() { this->reset(); });
}

void VivWatcher::save_tripped_(bool tripped) {
  this->pref_.save(&tripped);
  global_preferences->sync();  // now, not at the next flash_write_interval: a cut must survive a power cut
}

void VivWatcher::reset() {
  this->logic_.reset();
  this->save_tripped_(false);
  ESP_LOGW(TAG, "Trip reset by user");
  this->decide_(millis());
}

// ---------------------------------------------------------------------------
// Listening and deciding
// ---------------------------------------------------------------------------
void VivWatcher::loop() {
  const uint32_t now = millis();
  this->read_bus_(now);
  if (now - this->decided_ms_ >= DECIDE_EVERY_MS) {
    this->decided_ms_ = now;
    this->decide_(now);
  }
}

void VivWatcher::read_bus_(uint32_t now) {
  uint8_t b;
  ModbusSniffer::Reply r;
  int budget = READ_BUDGET;
  while (budget-- > 0 && this->available() && this->read_byte(&b)) {
    // XY-MD0x: input registers 1 and 2 = temperature x10 (signed), humidity x10
    if (!this->sniff_.feed(b, r) || r.count != 4)
      continue;
    const float t = static_cast<int16_t>((r.data[0] << 8) | r.data[1]) / 10.0f;
    const float h = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]) / 10.0f;
    if (t >= PROBE_MIN && t <= PROBE_MAX)
      this->set_.heard(r.addr, t, h, now);
  }
  if (this->sniff_.frames() != this->frames_seen_) {
    this->frames_seen_ = this->sniff_.frames();
    this->bus_last_ms_ = now == 0 ? 1 : now;
  }
}

/// The watched probes, and the box sensor if it's fitted.
std::vector<WatchedZone> VivWatcher::watched_(uint32_t now) const {
  std::vector<WatchedZone> in = this->set_.zones(now);
  if (this->box_sensor_ != nullptr) {
    WatchedZone box;
    box.name = "Controller box";
    box.probe = false;
    box.age_ms = this->box_last_ms_ == 0 ? NEVER : now - this->box_last_ms_;
    box.temp = this->box_temp_;
    box.cut_off = this->set_.config().box_cut_off;
    in.push_back(box);
  }
  return in;
}

void VivWatcher::decide_(uint32_t now) {
  this->set_.expire(now);
  const uint32_t bus_age = this->bus_last_ms_ == 0 ? NEVER : now - this->bus_last_ms_;
  const bool test = this->test_line_ != nullptr && this->test_line_->state;
  const bool was_tripped = this->logic_.tripped();
  std::string cut;
  const WatchDecision d = this->logic_.update(this->watched_(now), bus_age, test, &cut);
  if (!cut.empty())
    ESP_LOGE(TAG, "CUT: %s", cut.c_str());
  if (this->logic_.tripped() != was_tripped)
    this->save_tripped_(this->logic_.tripped());
  this->publish_(d);
  this->build_status_(d, now);
}

void VivWatcher::publish_(const WatchDecision &d) {
  set_switch(this->relay_, d.allow);
  // "Allows heating" follows the relay, once it has closed.
  const bool ok = d.allow && this->relay_ != nullptr && this->relay_->state;
  set_switch(this->ok_line_, ok);
  if (this->allowing_ != nullptr)
    this->allowing_->publish_state(ok);
  if (this->tripped_ != nullptr)
    this->tripped_->publish_state(this->logic_.tripped());
  if (this->state_ != nullptr && this->state_->state != d.status)
    this->state_->publish_state(d.status);
}

/// GET /api/watch: {"fp", "state", "allows", "tripped", "probes": [{"address", "zone", "cut_off",
/// "temp", "age", "held"}], "box": {"temp", "cut_off"} or null}. Ages in seconds, null if not
/// heard yet.
void VivWatcher::build_status_(const WatchDecision &d, uint32_t now) {
  JsonDocument doc;
  doc["fp"] = viv_core::watch::fingerprint(this->set_.config());
  doc["state"] = d.status;
  doc["allows"] = this->ok_line_ != nullptr && this->ok_line_->state;
  doc["tripped"] = this->logic_.tripped();
  JsonArray probes = doc["probes"].to<JsonArray>();
  for (const WatchEntry &e : this->set_.entries()) {
    JsonObject o = probes.add<JsonObject>();
    o["address"] = e.probe.address;
    o["zone"] = e.probe.zone;
    set_reading(o["cut_off"], e.probe.cut_off);
    set_reading(o["temp"], e.heard ? e.temp : NAN);
    if (e.heard)
      o["age"] = (now - e.last_ms) / 1000;
    else
      o["age"] = nullptr;
    o["held"] = e.held;
  }
  if (this->box_sensor_ != nullptr) {
    JsonObject box = doc["box"].to<JsonObject>();
    set_reading(box["temp"], this->box_temp_);
    set_reading(box["cut_off"], this->set_.config().box_cut_off);
  } else {
    doc["box"] = nullptr;
  }
  std::string json = serialize(doc);
  std::lock_guard<std::mutex> lock(this->status_mutex_);
  this->status_ = std::move(json);
}

std::string VivWatcher::status_json() {
  std::lock_guard<std::mutex> lock(this->status_mutex_);
  return this->status_;
}

void VivWatcher::dump_config() {
  ESP_LOGCONFIG(TAG, "RS485 watcher (receive only): %u probes watched, controller box sensor: %s",
                (unsigned) this->set_.config().probes.size(), YESNO(this->box_sensor_ != nullptr));
  for (const WatchProbe &p : this->set_.config().probes)
    ESP_LOGCONFIG(TAG, "  %s: probe %u, cut-off %.1f C", p.zone.c_str(), p.address, p.cut_off);
}

// ---------------------------------------------------------------------------
// /api/watch
// ---------------------------------------------------------------------------
bool WatchWebHandler::canHandle(AsyncWebServerRequest *request) const {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  if (request->method() == HTTP_GET)
    return url == API;
  return request->method() == HTTP_POST && (url == API || url == API_RESET);
}

void WatchWebHandler::handleBody(AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index,
                                 size_t total) {
  if (index == 0)
    this->body_.clear();
  if (total <= MAX_BODY)
    this->body_.append(reinterpret_cast<const char *>(data), len);
}

void WatchWebHandler::handleRequest(AsyncWebServerRequest *request) {
  char buf[AsyncWebServerRequest::URL_BUF_SIZE];
  StringRef url = request->url_to(buf);
  if (request->method() == HTTP_GET) {
    send_json(request, 200, this->parent_->status_json());
  } else if (url == API_RESET) {
    this->parent_->queue_reset();
    JsonDocument doc;
    doc["ok"] = true;
    send_json(request, 200, serialize(doc));
  } else {
    this->post_settings_(request);
  }
  this->body_.clear();
}

// POST /api/watch, JSON: {"probes": [{"address": 1, "zone": "Hot end", "cut_off": 57}],
// "box_cut_off": 65}. Answers {"fp": <the settings' fingerprint>}.
void WatchWebHandler::post_settings_(AsyncWebServerRequest *request) {
  WatchConfig c;
  if (!parse_settings(this->body_, c)) {
    send_error(request, "expected the settings as JSON: probes, each with an address, zone and cut-off");
    return;
  }
  JsonDocument doc;
  doc["fp"] = this->parent_->queue_settings(c);
  send_json(request, 200, serialize(doc));
}

}  // namespace viv_watcher
}  // namespace esphome
