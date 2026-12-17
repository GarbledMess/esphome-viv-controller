#pragma once
// Viv Climate Controller: per-zone time-of-day temperature schedules with ramp styles, stored on
// the device; jobs; a 24 h history ring buffer; SD card logging; and the /schedule page and its
// JSON API.

#include "esphome/core/defines.h"

#include <array>
#include <string>
#include <vector>

#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/time/real_time_clock.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/button/button.h"
#include "esphome/components/json/json_util.h"
#ifdef USE_API
#include "esphome/components/api/custom_api_device.h"
#endif
#include "esphome/components/viv_core/rlog.h"
#include "esphome/components/viv_core/schedule.h"
#include "esphome/components/viv_core/cron.h"
#include "esphome/components/viv_core/jobs.h"
#include <map>
#include <mutex>
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "sd_logger.h"

#ifdef VIV_SCHEDULE_WEB
#include "esphome/components/web_server_base/web_server_base.h"
#endif
#include "web_assets.h"

namespace esphome {
namespace viv_schedule {

// The plain C++ this component builds on (components/viv_core).
using namespace viv_core::schedule;  // NOLINT(google-build-using-namespace)
namespace rlog = viv_core::rlog;

static constexpr int HISTORY_SLOTS = 1440;  // 24 h at 1-minute resolution
static constexpr int EVENT_RING = 40;

/// One zone's schedule as stored: one record per zone, so any number of zones fits, and adding
/// a zone leaves the others' schedules alone.
struct __attribute__((packed)) ZoneScheduleStore {
  uint32_t magic;
  uint8_t count;
  SchedulePoint points[MAX_POINTS];
};

/// One relay's statistics as stored, keyed by the relay's name.
struct RelayStats {
  uint32_t magic;
  uint32_t count;  // OFF->ON transitions
  uint32_t on_s;   // accumulated on-time, seconds
};

struct RelayConfig {
  std::string name;
  switch_::Switch *sw{nullptr};
  bool last{false};
  uint32_t on_since_ms{0};
};

struct ZoneConfig {
  std::string name;
  sensor::Sensor *humidity{nullptr};
  sensor::Sensor *temperature{nullptr};
  sensor::Sensor *target{nullptr};
  number::Number *min{nullptr};
  number::Number *max{nullptr};
  text_sensor::TextSensor *schedule_text{nullptr};
};

struct HeaterConfig {
  std::string name;
  sensor::Sensor *output{nullptr};
};

class VivSchedule;

#ifdef VIV_SCHEDULE_WEB
class ScheduleWebHandler : public AsyncWebHandler {
 public:
  explicit ScheduleWebHandler(VivSchedule *parent) : parent_(parent) {}
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  bool isRequestHandlerTrivial() const override { return false; }

 protected:
  void get_api_(AsyncWebServerRequest *request, const std::string &u);
  void post_job_(AsyncWebServerRequest *request);
  void post_self_test_(AsyncWebServerRequest *request);
  void post_schedule_(AsyncWebServerRequest *request);
#ifdef VIV_SD
  void serve_file_(AsyncWebServerRequest *request, const std::string &name, bool csv);
  void serve_raw_(AsyncWebServerRequest *request, const std::string &path, const std::string &name, const char *type);
  void serve_csv_(AsyncWebServerRequest *request, const std::string &path, const std::string &filename);
  void serve_logdata_(AsyncWebServerRequest *request);
  void serve_summary_(AsyncWebServerRequest *request);
#endif
  VivSchedule *parent_;
};

/// Serves the controller's page: index.html at /, its files at /ui/<name>. /schedule (the page's old
/// address) redirects to /. ESPHome's own entity page stays at /?entities.
class PageHandler : public AsyncWebHandler {
 public:
  explicit PageHandler(const VivSchedule *parent) : parent_(parent) {}
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;

 protected:
  const VivSchedule *parent_;
};

/// Registers PageHandler before ESPHome's web_server registers its own handler for /: the server
/// asks its handlers in the order they were added, and VivSchedule sets up too late for that.
class WebEntry : public Component {
 public:
  explicit WebEntry(const VivSchedule *parent) : parent_(parent) {}
  void setup() override;
  float get_setup_priority() const override { return setup_priority::WIFI; }  // web_server is WIFI - 1

 protected:
  const VivSchedule *parent_;
};
#endif

/// One Home Assistant state a job listens to. The API keeps pointers to `entity` and
/// `attribute`, and a subscription can't be undone, so once made it stays on this buffer.
struct HaSubscription {
  std::array<char, 72> entity{};
  std::array<char, 72> attribute{};
  bool registered{false};  ///< subscribed with the API
  bool used{false};        ///< the job uses it now (a registered subscription stays put when it stops)
  bool have{false};        ///< a state has arrived since it was (re)pointed
  std::string state;
};

struct JobSlot {
#ifdef USE_TEXT
  text::Text *def{nullptr};
#endif
  switch_::Switch *enabled{nullptr};
  binary_sensor::BinarySensor *running{nullptr};
  text_sensor::TextSensor *status{nullptr};
  std::string ha_result;  // last Home Assistant answer for this job ("" = none / OK)
  std::string last_status;
  HaSubscription input;     // what its if= / level= reads
  HaSubscription feedback;  // for on/off actions: the target's own state, to confirm it really switched
  enum class Expect : uint8_t { NONE, ON, OFF };
  Expect expect{Expect::NONE};  // what the feedback should show after the last on/off action
  uint32_t expect_by{0};
  int tries{0};
  std::string fault;  // "switch.viv1_fogger didn't turn on (unavailable)"
};

/// "Job N run now".
class RunJobButton : public button::Button {
 public:
  void set_parent(VivSchedule *parent, int job) {
    this->parent_ = parent;
    this->job_ = job;
  }

 protected:
  void press_action() override;
  VivSchedule *parent_{nullptr};
  int job_{0};
};

class VivSchedule : public PollingComponent
#ifdef USE_API
    ,
                    public api::CustomAPIDevice
#endif
{
 public:
  void setup() override;
  void loop() override;
  void update() override;  // history sampling
  void dump_config() override;

  // --- Jobs (aux relays or Home Assistant actions, on a schedule or a condition) ---
#ifdef USE_TEXT
  void add_job(text::Text *def, switch_::Switch *en, binary_sensor::BinarySensor *run, text_sensor::TextSensor *st) {
    JobSlot j;
    j.def = def;
    j.enabled = en;
    j.running = run;
    j.status = st;
    this->jobs_.push_back(j);
  }
#endif
  /// Controller state the jobs can react to; call every second.
  void set_job_inputs(bool alarm, bool scram, const std::string &alarm_text) {
    this->job_alarm_ = alarm;
    this->job_scram_ = scram;
    this->job_alarm_text_ = alarm_text;
  }
  /// What job text may refer to (z1..zN, h1..hN, aux1..auxN). Called by viv_control at setup.
  void set_job_limits(int zones, int heaters, int aux) {
    this->engine_.set_limits({zones, heaters, aux, static_cast<int>(this->jobs_.size())});
  }
  /// Jobs whose Home Assistant device didn't do what it was told ("" if none). Part of the alarms.
  std::string job_faults() const;
  /// A zone's probe is live (reporting, not stuck). Stale zones read as "no reading".
  void set_zone_fresh(int zone, bool fresh) {
    if (zone >= 0 && zone < static_cast<int>(this->zone_fresh_.size()))
      this->zone_fresh_[zone] = fresh;
  }
  void job_run_now(int i) {
    if (i >= 0 && i < static_cast<int>(this->jobs_.size()))
      this->engine_.run_now(i, millis());
  }
  /// Any running job wants aux relay a (0-based) on.
  bool job_aux_demand(int a) const;
  bool job_running(int i) const { return this->engine_.running(i); }
  /// Plays a job's sound (set from YAML, where the buzzer lives).
  void set_sound_handler(std::function<void(const std::string &)> &&f) { this->sound_handler_ = std::move(f); }
  /// Home Assistant (re)connected: re-send every job's current state a few seconds later.
  void jobs_resync() {
    this->resync_at_ = millis() + 5000;
    this->resync_pending_ = true;
  }
  /// Thread-safe (web server task): apply on the main loop. enabled: -1 leave, 0 off, 1 on.
  /// Returns why the definition was refused, "" if accepted.
  std::string queue_job(int i, bool set_def, const std::string &def, int enabled, bool run_now);
  /// The jobs list for the web page (JSON). Thread-safe.
  std::string jobs_json();
  int job_count() const { return static_cast<int>(this->jobs_.size()); }

  float get_setup_priority() const override { return setup_priority::LATE; }

  void set_time(time::RealTimeClock *t) { this->time_ = t; }
  void add_zone(const std::string &name, sensor::Sensor *temp, sensor::Sensor *target, number::Number *mn,
                number::Number *mx, text_sensor::TextSensor *txt) {
    ZoneConfig z;
    z.name = name;
    z.temperature = temp;
    z.target = target;
    z.min = mn;
    z.max = mx;
    z.schedule_text = txt;
    this->zones_.push_back(z);
  }
  void set_zone_humidity(int zone, sensor::Sensor *s) {
    if (zone >= 0 && zone < static_cast<int>(this->zones_.size()))
      this->zones_[zone].humidity = s;
  }
  void add_relay(const std::string &name, switch_::Switch *sw) {
    RelayConfig r;
    r.name = name;
    r.sw = sw;
    this->relays_.push_back(r);
  }
  void set_sd_present_sensor(binary_sensor::BinarySensor *b) { this->sd_present_sensor_ = b; }
  void set_sd_free_sensor(sensor::Sensor *s) { this->sd_free_sensor_ = s; }
#ifdef VIV_SD
  void set_sd_pins(int cs, int clk, int mosi, int miso) { this->sd_.configure(cs, clk, mosi, miso); }
  SdLogger &sd() { return this->sd_; }
#endif

  /// Record an event (RAM ring for the UI + events-YYYYMM.txt on the SD card). Main loop only.
  void log_event(const std::string &text);
  /// Relay statistics (count of switch-ons, accumulated on-time in hours).
  uint32_t relay_count(int i) const;
  float relay_on_hours(int i) const;

  void add_heater(const std::string &name, sensor::Sensor *out) {
    HeaterConfig h;
    h.name = name;
    h.output = out;
    this->heaters_.push_back(h);
  }
  void set_default_schedule(int zone, const std::string &s) {
    if (zone < 0)
      return;
    if (zone >= static_cast<int>(this->defaults_.size()))
      this->defaults_.resize(zone + 1);
    this->defaults_[zone] = s;
  }

  // --- Schedule engine ---
  /// Raw scheduled target at minute-of-day (fractional), NAN if no points.
  float scheduled_target(int zone, float minute) const;
  /// Scheduled target at the current time, or the coolest scheduled temperature
  /// if the clock is not valid. NAN if the zone has no schedule.
  float current_target(int zone) const;
  /// Lowest temperature in the zone's schedule (safe fallback), NAN if none.
  float coolest_temp(int zone) const;
  bool time_valid() const;
  float minute_of_day() const;
  /// Today's UTC day number (days since 1970-01-01), or -1 if the clock is not set.
  long utc_day() const;

  /// Replace a zone's schedule from text: "HH:MM=temp/style/ramp;HH:MM=...".
  /// Returns false (and changes nothing) if the text is invalid.
  bool set_schedule_string(int zone, const std::string &text);
  /// "Self-test schedule" (cron text), for the page's picker.
  void set_test_schedule(text::Text *t) { this->test_schedule_ = t; }
  /// Thread-safe: checks `cron` and, if it's good, sets "Self-test schedule" on the main loop.
  /// Returns "" or why it was refused.
  std::string queue_test_schedule(const std::string &cron);
  /// Thread-safe: apply a (pre-validated) schedule on the main loop.
  void queue_schedule(int zone, const std::string &text) {
    this->defer([this, zone, text]() { this->set_schedule_string(zone, text); });
  }
  std::string get_schedule_string(int zone) const;

  int zone_count() const { return static_cast<int>(this->zones_.size()); }

  /// A file of the controller's page (from __init__.py, at build time).
  void add_web_asset(const char *path, const char *content_type, const uint8_t *data, size_t size) {
    this->web_assets_.push_back({path, content_type, data, size});
  }
  /// The page file served at `path`, or nullptr.
  const WebAsset *find_web_asset(const char *path, size_t len) const;

  // --- JSON for the web UI / API ---
  std::string state_json() const;
  std::string logs_json();
  std::string history_json(int step) const;

  // Home Assistant action
  void api_set_zone_schedule(int32_t zone, std::string schedule);

 protected:
  void jobs_tick_();
  void jobs_publish_(bool force);
  void apply_job_change_(int i, bool set_def, const std::string &def, int enabled, bool run_now);
  std::string job_status_(int i, uint32_t now) const;
  float job_value_(const viv_core::jobs::Source &s) const;
  void log_transitions_(bool &any_ha_change);
  void ha_sync_(uint32_t now, bool resync);
  void ha_wanted_(std::map<std::string, int> &want, std::map<std::string, int> &stopper) const;
  void ha_sync_key_(const std::string &key, int running, int stopper, uint32_t now, bool resync, bool connected);
  void expect_feedback_(const std::string &key, bool on, uint32_t now);
  void ha_send_(int i, bool start);
  uint32_t ask_ha_to_confirm_(int i, const std::string &action);
  std::string ha_data_value_(int i, const std::string &text) const;
  void sync_subscription_(int i, HaSubscription &sub, const std::string &entity, const std::string &attribute,
                          bool is_input);
  void register_subscription_(int i, HaSubscription &sub, bool is_input);
  std::string job_key_(int i) const;
  std::vector<JobSlot> jobs_;
  viv_core::jobs::Engine engine_;
  bool job_alarm_{false};
  bool job_scram_{false};
  uint32_t resubscribe_ms_{0};
  bool resubscribe_{false};
  void jobs_subscriptions_(uint32_t now);
  void jobs_feedback_(uint32_t now);
  void check_feedback_(int i, uint32_t now);
  std::string job_alarm_text_;
  std::function<void(const std::string &)> sound_handler_;
  std::vector<bool> zone_fresh_;       // sized at setup
  std::map<std::string, bool> ha_on_;  // last state sent per Home Assistant entity (or one-shot key)
  uint32_t jobs_tick_ms_{0};
  uint32_t jobs_pub_ms_{0};
  uint32_t resync_at_{0};
  bool resync_pending_{false};
  int ha_unanswered_{0};
  std::mutex jobs_json_mutex_;
  text::Text *test_schedule_{nullptr};
  std::string jobs_json_cache_;
  bool api_connected_{false};
  void setup_relay_stats_();
  void record_history_();
  void add_zone_json_(JsonObject o, int z) const;
  void relay_switched_(size_t i, bool state);
#ifdef VIV_SD
  void setup_sd_();
#endif
  void save_(int zone);
  void load_schedules_();
  void publish_texts_();
  std::string timestamp_str_() const;
  void save_relays_();
#ifdef VIV_SD
  void log_minute_();
#endif

  time::RealTimeClock *time_{nullptr};
  std::vector<ZoneConfig> zones_;
  std::vector<HeaterConfig> heaters_;
  std::vector<RelayConfig> relays_;
  std::vector<RelayStats> relay_stats_;  // one per relay
  std::vector<ESPPreferenceObject> relay_prefs_;
  uint32_t minutes_since_relay_save_{0};
  std::array<std::string, EVENT_RING> events_{};
  int event_head_{0};
  int event_count_{0};
  binary_sensor::BinarySensor *sd_present_sensor_{nullptr};
  sensor::Sensor *sd_free_sensor_{nullptr};
#ifdef VIV_SD
  SdLogger sd_;
#endif
  std::vector<std::string> defaults_;

  std::vector<ZoneScheduleStore> store_;  // one per zone
  std::vector<ESPPreferenceObject> prefs_;

  // History ring buffer (PSRAM when available)
  float *hist_{nullptr};
  uint32_t *hist_time_{nullptr};
  int hist_series_{0};
  int hist_head_{0};
  int hist_count_{0};

  std::vector<WebAsset> web_assets_;
#ifdef VIV_SCHEDULE_WEB
  ScheduleWebHandler *handler_{nullptr};
#endif
};

}  // namespace viv_schedule
}  // namespace esphome
