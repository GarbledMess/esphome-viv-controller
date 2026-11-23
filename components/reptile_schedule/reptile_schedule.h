#pragma once
// Reptile thermostat: per-zone time-of-day temperature schedules with ramp
// styles, stored on the device, plus an in-memory history ring buffer and a
// self-hosted web UI / JSON API.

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
#include "rlog.h"
#include "zero_cross.h"
#include "jobs.h"
#include <map>
#include <mutex>
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "sd_logger.h"

#ifdef REPTILE_SCHEDULE_WEB
#include "esphome/components/web_server_base/web_server_base.h"
#endif

namespace esphome {
namespace reptile_schedule {

static constexpr int MAX_ZONES = 4;
static constexpr int MAX_POINTS = 12;
static constexpr int HISTORY_SLOTS = 1440;  // 24 h at 1-minute resolution
static constexpr int MAX_SERIES = 16;
static constexpr int MAX_RELAYS = 8;
static constexpr int EVENT_RING = 40;

enum RampStyle : uint8_t {
  RAMP_STEP = 0,
  RAMP_LINEAR = 1,
  RAMP_SMOOTH = 2,    // S-curve (smoothstep)
  RAMP_EASE_IN = 3,   // slow start, like a sunrise
  RAMP_EASE_OUT = 4,  // fast start, gentle settle
  RAMP_STYLE_COUNT = 5,
};

struct __attribute__((packed)) SchedulePoint {
  uint16_t minute;  // 0..1439
  int16_t temp10;   // target x10 (degC)
  uint8_t style;    // RampStyle
  uint16_t ramp;    // minutes to reach temp, starting at `minute`
};

struct __attribute__((packed)) ScheduleStore {
  uint32_t magic;
  uint8_t count[MAX_ZONES];
  SchedulePoint points[MAX_ZONES][MAX_POINTS];
};

struct __attribute__((packed)) RelayStore {
  uint32_t magic;
  uint32_t count[MAX_RELAYS];   // OFF->ON transitions
  uint32_t on_s[MAX_RELAYS];    // accumulated on-time, seconds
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

class ReptileSchedule;

#ifdef REPTILE_SCHEDULE_WEB
class ScheduleWebHandler : public AsyncWebHandler {
 public:
  explicit ScheduleWebHandler(ReptileSchedule *parent) : parent_(parent) {}
  bool canHandle(AsyncWebServerRequest *request) const override;
  void handleRequest(AsyncWebServerRequest *request) override;
  bool isRequestHandlerTrivial() const override { return false; }

 protected:
#ifdef REPTILE_SD
  void serve_file_(AsyncWebServerRequest *request, const std::string &name, bool csv);
  void serve_logdata_(AsyncWebServerRequest *request);
  void serve_summary_(AsyncWebServerRequest *request);
#endif
  ReptileSchedule *parent_;
};
#endif

struct JobSlot {
#ifdef USE_TEXT
  text::Text *def{nullptr};
#endif
  switch_::Switch *enabled{nullptr};
  binary_sensor::BinarySensor *running{nullptr};
  text_sensor::TextSensor *status{nullptr};
  std::string ha_result;   // last Home Assistant answer for this job ("" = none / OK)
  std::string last_status;
  // Home Assistant states this job reads: its input (if= / level=) and, for on/off actions, the
  // target's own state, to confirm it really switched. Buffers the API subscriptions point at.
  std::array<char, 72> in_entity{}, in_attr{}, fb_entity{};
  bool in_registered{false}, fb_registered{false};
  bool in_used{false}, fb_used{false};   // a registered subscription stays put when a job stops using it
  std::string in_state, fb_state;
  bool in_have{false}, fb_have{false};
  int fb_expect{0};          // 0 nothing pending, 1 expect on, 2 expect off
  uint32_t fb_deadline{0};
  int fb_tries{0};
  std::string fb_fault;      // "switch.viv1_fogger didn't turn on (unavailable)"
};

class ReptileSchedule : public PollingComponent {
 public:
  void setup() override;
  void loop() override;    // zero-cross monitor polling
  void update() override;  // history sampling
  /// Dimmer zero-cross pulse rate (Hz): ~100 while mains reaches the dimmer, 0 when it doesn't.
  /// NAN if not configured or not measured yet.
  float zero_cross_hz() const { return this->zc_.hz(); }
  void set_zero_cross_pin(int pin) { this->zc_.set_pin(pin); }
  void set_zero_cross_sensor(sensor::Sensor *s) { this->zc_sensor_ = s; }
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
  /// Jobs whose Home Assistant device didn't do what it was told ("" if none). Part of the alarms.
  std::string job_faults() const;
  /// A zone's probe is live (reporting, not stuck). Stale zones read as "no reading".
  void set_zone_fresh(int zone, bool fresh) {
    if (zone >= 0 && zone < MAX_ZONES) this->zone_fresh_[zone] = fresh;
  }
  void job_run_now(int i) {
    if (i >= 0 && i < (int) this->jobs_.size()) this->engine_.run_now(i, millis());
  }
  /// Any running job wants aux relay a (0-based) on.
  bool job_aux_demand(int a) const;
  bool job_running(int i) const { return this->engine_.running(i); }
  /// Plays a job's sound (set from YAML, where the buzzer lives).
  void set_sound_handler(std::function<void(const std::string &)> &&f) { this->sound_handler_ = std::move(f); }
  /// Home Assistant (re)connected: re-send every job's current state a few seconds later.
  void jobs_resync() { this->resync_at_ = millis() + 5000; this->resync_pending_ = true; }
  /// Thread-safe (web server task): apply on the main loop. enabled: -1 leave, 0 off, 1 on.
  /// Returns why the definition was refused, "" if accepted.
  std::string queue_job(int i, bool set_def, const std::string &def, int enabled, bool run_now);
  std::string jobs_json();
  int job_count() const { return (int) this->jobs_.size(); }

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
    if (zone >= 0 && zone < (int) this->zones_.size())
      this->zones_[zone].humidity = s;
  }
  void add_relay(const std::string &name, switch_::Switch *sw) {
    if (this->relays_.size() >= MAX_RELAYS)
      return;
    RelayConfig r;
    r.name = name;
    r.sw = sw;
    this->relays_.push_back(r);
  }
  void set_sd_present_sensor(binary_sensor::BinarySensor *b) { this->sd_present_sensor_ = b; }
  void set_sd_free_sensor(sensor::Sensor *s) { this->sd_free_sensor_ = s; }
#ifdef REPTILE_SD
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
    if (zone >= 0 && zone < MAX_ZONES)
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
  /// Thread-safe: apply a (pre-validated) schedule on the main loop.
  void queue_schedule(int zone, const std::string &text) {
    this->defer([this, zone, text]() { this->set_schedule_string(zone, text); });
  }
  static bool parse_schedule(const std::string &text, std::vector<SchedulePoint> &pts);
  std::string get_schedule_string(int zone) const;

  int zone_count() const { return (int) this->zones_.size(); }

  // --- JSON for the web UI / API ---
  std::string state_json() const;
  std::string logs_json();
  std::string history_json(int step) const;

  static const char *style_name(uint8_t s);
  static int parse_style(const std::string &s);
  static float ease(uint8_t style, float f);

 protected:
  void jobs_tick_();
  void jobs_publish_(bool force);
  void ha_send_(int job, bool start);
  std::string job_key_(int i) const;
  std::vector<JobSlot> jobs_;
  reptile_jobs::Engine engine_;
  bool job_alarm_{false}, job_scram_{false};
  uint32_t resubscribe_ms_{0};
  bool resubscribe_{false};
  void jobs_subscriptions_(uint32_t now);
  void jobs_feedback_(uint32_t now);
  std::string job_alarm_text_;
  std::function<void(const std::string &)> sound_handler_;
  std::array<bool, MAX_ZONES> zone_fresh_{};
  std::map<std::string, bool> ha_on_;   // last state sent per Home Assistant entity (or one-shot key)
  uint32_t jobs_tick_ms_{0};
  uint32_t jobs_pub_ms_{0};
  uint32_t resync_at_{0};
  bool resync_pending_{false};
  int ha_unanswered_{0};
  std::mutex jobs_json_mutex_;
  std::string jobs_json_cache_{"{\"jobs\":[]}"};
  ZeroCrossMonitor zc_;
  sensor::Sensor *zc_sensor_{nullptr};
  uint32_t zc_published_ms_{0};
  float target_at_point_start_(int zone, int idx, int depth) const;
  void apply_defaults_();
  void save_();
  void publish_texts_();
  std::string timestamp_str_() const;
  void save_relays_();

  time::RealTimeClock *time_{nullptr};
  std::vector<ZoneConfig> zones_;
  std::vector<HeaterConfig> heaters_;
  std::vector<RelayConfig> relays_;
  RelayStore relay_store_{};
  ESPPreferenceObject relay_pref_;
  uint32_t minutes_since_relay_save_{0};
  std::array<std::string, EVENT_RING> events_{};
  int event_head_{0};
  int event_count_{0};
  binary_sensor::BinarySensor *sd_present_sensor_{nullptr};
  sensor::Sensor *sd_free_sensor_{nullptr};
#ifdef REPTILE_SD
  SdLogger sd_;
#endif
  std::array<std::string, MAX_ZONES> defaults_{};

  ScheduleStore store_{};
  ESPPreferenceObject pref_;

  // History ring buffer (PSRAM when available)
  float *hist_{nullptr};
  uint32_t *hist_time_{nullptr};
  int hist_series_{0};
  int hist_head_{0};
  int hist_count_{0};

#ifdef REPTILE_SCHEDULE_WEB
  ScheduleWebHandler *handler_{nullptr};
#endif
};

}  // namespace reptile_schedule
}  // namespace esphome
