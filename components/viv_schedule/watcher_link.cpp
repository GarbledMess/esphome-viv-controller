#include "watcher_link.h"
#include "esphome/core/defines.h"

#include <cmath>

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#ifdef USE_ESP_IDF
#include <esp_http_client.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#endif

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.watcher";

using viv_core::watch::SyncAction;
using viv_core::watch::SyncState;
using viv_core::watch::WatchConfig;
using viv_core::watch::WatchProbe;

namespace {

/// The settings as the watcher takes them (POST /api/watch).
std::string settings_json(const WatchConfig &c) {
  JsonDocument doc;
  JsonArray probes = doc["probes"].to<JsonArray>();
  for (const WatchProbe &p : c.probes) {
    JsonObject o = probes.add<JsonObject>();
    o["address"] = p.address;
    o["zone"] = p.zone;
    o["cut_off"] = std::round(p.cut_off * 10.0f) / 10.0f;
  }
  doc["box_cut_off"] = std::round(c.box_cut_off * 10.0f) / 10.0f;
  std::string out;
  serializeJson(doc, out);
  return out;
}

float number_or_nan(JsonVariantConst v) { return v.is<float>() ? v.as<float>() : NAN; }

WatcherProbe read_probe(JsonObjectConst o) {
  WatcherProbe p;
  p.address = static_cast<uint8_t>(o["address"] | 0);
  p.zone = o["zone"] | "";
  p.cut_off = number_or_nan(o["cut_off"]);
  p.temp = number_or_nan(o["temp"]);
  p.age_s = o["age"].is<int>() ? o["age"].as<int32_t>() : -1;
  p.held = o["held"] | false;
  return p;
}

/// GET /api/watch's answer (viv_watcher.cpp build_status_).
bool read_status(const std::string &json, WatcherStatus &s, uint32_t &fp) {
  JsonDocument doc;
  if (deserializeJson(doc, json) != DeserializationError::Ok || !doc["fp"].is<uint32_t>())
    return false;
  fp = doc["fp"].as<uint32_t>();
  s.known = true;
  s.state = doc["state"] | "";
  s.allows = doc["allows"] | false;
  s.tripped = doc["tripped"] | false;
  s.probes.clear();
  for (JsonObjectConst o : doc["probes"].as<JsonArrayConst>())
    s.probes.push_back(read_probe(o));
  s.box = doc["box"].is<JsonObjectConst>();
  s.box_temp = s.box ? number_or_nan(doc["box"]["temp"]) : NAN;
  s.box_cut_off = s.box ? number_or_nan(doc["box"]["cut_off"]) : NAN;
  return true;
}

}  // namespace

void WatcherLink::update(bool fitted, const WatchConfig &c, uint32_t now) {
  const uint32_t fp = viv_core::watch::fingerprint(c);
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (fitted && !this->fitted_)
    this->sync_.begin(now);  // the 10 min allowance starts again
  this->fitted_ = fitted;
  if (this->body_.empty() || fp != this->sync_.wanted()) {
    this->body_ = settings_json(c);
    this->sync_.want(fp, now);
  }
}

bool WatcherLink::request_reset() {
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (!this->started_ || !this->fitted_)
    return false;
  this->reset_wanted_ = true;
  return true;
}

bool WatcherLink::behind(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->started_ && this->fitted_ && this->sync_.behind(now);
}

std::string WatcherLink::sync_state(uint32_t now) {
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (!this->started_)
    return "none";
  if (!this->fitted_)
    return "off";
  switch (this->sync_.state(now)) {
    case SyncState::IN_STEP:
      return "in_step";
    case SyncState::UNREACHABLE:
      return "unreachable";
    default:
      return "waiting";
  }
}

WatcherStatus WatcherLink::status() {
  std::lock_guard<std::mutex> lock(this->mutex_);
  return this->status_;
}

// ---------------------------------------------------------------------------
// The link's task
// ---------------------------------------------------------------------------
#ifdef USE_ESP_IDF
static constexpr uint32_t TICK_MS = 500;
static constexpr int TIMEOUT_MS = 5000;
static constexpr size_t MAX_REPLY = 4096;
static const char *const JSON_TYPE = "application/json";
static const char *const FORM_TYPE = "application/x-www-form-urlencoded";

void WatcherLink::start() {
  this->started_ = true;
  // Low priority: below the main loop (1) is not possible, so the same; it sleeps between ticks.
  xTaskCreate([](void *arg) { static_cast<WatcherLink *>(arg)->run_(); }, "viv_watcher_link", 6144, this, 1, nullptr);
}

void WatcherLink::run_() {
  for (;;) {
    vTaskDelay(pdMS_TO_TICKS(TICK_MS));
    this->step_();
  }
}

/// One tick: a reset if one is wanted, then whatever WatchSync says is due.
void WatcherLink::step_() {
  SyncAction action;
  std::string body;
  bool reset;
  {
    std::lock_guard<std::mutex> lock(this->mutex_);
    if (!this->fitted_)
      return;
    const uint32_t now = millis();
    reset = this->reset_wanted_;
    this->reset_wanted_ = false;
    action = reset ? SyncAction::ASK : this->sync_.next(now);
    if (action != SyncAction::NONE)
      this->sync_.started(action, now);
    body = this->body_;
  }
  if (reset && !this->reset_())
    ESP_LOGW(TAG, "Couldn't pass Reset watcher on to %s", this->host_.c_str());
  // After new settings, ask at once, so the page shows what it watches now.
  if (action == SyncAction::SEND && this->send_(body))
    action = SyncAction::ASK;
  if (action == SyncAction::ASK)
    this->ask_();
}

bool WatcherLink::send_(const std::string &body) {
  std::string reply;
  JsonDocument doc;
  const bool ok = this->exchange_("/api/watch", JSON_TYPE, body, reply) &&
                  deserializeJson(doc, reply) == DeserializationError::Ok && doc["fp"].is<uint32_t>();
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (ok)
    this->sync_.answered(doc["fp"].as<uint32_t>(), millis());
  else
    this->sync_.failed(millis());
  ESP_LOGD(TAG, "Settings sent to %s: %s", this->host_.c_str(), ok ? "taken" : "no answer");
  return ok;
}

bool WatcherLink::ask_() {
  std::string reply;
  WatcherStatus s;
  uint32_t fp = 0;
  const bool ok = this->exchange_("/api/watch", nullptr, "", reply) && read_status(reply, s, fp);
  std::lock_guard<std::mutex> lock(this->mutex_);
  if (ok) {
    this->status_ = s;
    this->sync_.answered(fp, millis());
  } else {
    this->status_.known = false;
    this->sync_.failed(millis());
  }
  return ok;
}

bool WatcherLink::reset_() {
  std::string reply;
  return this->exchange_("/api/watch/reset", FORM_TYPE, "now=1", reply);  // the watcher reads no body for it
}

namespace {
/// Collects a 200 answer's body (the first, refused, round of digest authentication is skipped).
esp_err_t on_http_event(esp_http_client_event_t *evt) {
  auto *reply = static_cast<std::string *>(evt->user_data);
  if (evt->event_id == HTTP_EVENT_ON_DATA && esp_http_client_get_status_code(evt->client) == 200 &&
      reply->size() + evt->data_len <= MAX_REPLY)
    reply->append(static_cast<const char *>(evt->data), evt->data_len);
  return ESP_OK;
}
}  // namespace

/// POST if `content_type` is set (with `body`), else GET.
bool WatcherLink::exchange_(const char *path, const char *content_type, const std::string &body, std::string &reply) {
  const bool post = content_type != nullptr;
  const std::string url = "http://" + this->host_ + path;
  reply.clear();
  esp_http_client_config_t cfg = {};
  cfg.url = url.c_str();
  cfg.method = post ? HTTP_METHOD_POST : HTTP_METHOD_GET;
  cfg.username = this->username_.c_str();
  cfg.password = this->password_.c_str();
  cfg.auth_type = HTTP_AUTH_TYPE_DIGEST;
  cfg.max_authorization_retries = 1;
  cfg.timeout_ms = TIMEOUT_MS;
  cfg.event_handler = on_http_event;
  cfg.user_data = &reply;
  esp_http_client_handle_t client = esp_http_client_init(&cfg);
  if (client == nullptr)
    return false;
  if (post) {
    esp_http_client_set_header(client, "Content-Type", content_type);
    esp_http_client_set_post_field(client, body.data(), static_cast<int>(body.size()));
  }
  const esp_err_t err = esp_http_client_perform(client);
  const int status = esp_http_client_get_status_code(client);
  esp_http_client_cleanup(client);
  if (err != ESP_OK || status != 200) {
    ESP_LOGD(TAG, "%s %s: %s, HTTP %d", post ? "POST" : "GET", url.c_str(), esp_err_to_name(err), status);
    return false;
  }
  return true;
}
#else
void WatcherLink::start() {}
#endif

}  // namespace viv_schedule
}  // namespace esphome
