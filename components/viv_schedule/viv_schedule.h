#pragma once
// Viv Climate Controller: the zones and jobs the user sets up on the page (stored on the device,
// added and removed at run time), per-zone time-of-day temperature schedules with ramp styles,
// a 24 h history ring buffer, SD card logging, and the page at / with its JSON API.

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
#include "json_out.h"
#include "esphome/components/viv_core/calibration.h"
#include "esphome/components/viv_core/rlog.h"
#include "esphome/components/viv_core/schedule.h"
#include "esphome/components/viv_core/cron.h"
#include "esphome/components/viv_core/jobs.h"
#include "esphome/components/viv_core/job_list.h"
#include "esphome/components/viv_core/zone_list.h"
#include <deque>
#include <functional>
#include <map>
#include <utility>
#include <mutex>
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "sd_logger.h"
#include "watcher_link.h"
#include "esphome/components/viv_core/probe_poll.h"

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

static constexpr uint32_t STORE_MAGIC = 0x52535631;  // "RSV1"

/// One zone's schedule as stored: one record per zone (keyed by its id), so adding or removing a
/// zone leaves the others' schedules alone.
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
  std::string name;                   ///< its own, fixed ("Dimmer 2", "Relay 1")
  std::string label;                  ///< what it's called on the page and in the log: its own name, or `name`
  std::string entity_prefix;          ///< its entities' names start with this (set at build)
  std::vector<std::string> entities;  ///< its entities' names (an aux relay's; set at build)
  switch_::Switch *sw{nullptr};
  bool last{false};
  uint32_t on_since_ms{0};
};

/// A zone as this component keeps it beside its definition (viv_core::ZoneList): its latest
/// readings, its schedule and its column in the 24 h history. Same order as the list.
struct ZoneRuntime {
  /// One of its probes, as the controller last saw it.
  struct Probe {
    uint8_t address;
    float temp;  ///< NAN if it isn't reporting (or is stuck)
    float humidity;
  };
  uint16_t id{0};
  float temp{NAN};  ///< what its heating follows
  float humidity{NAN};
  float target{NAN};
  bool fresh{false};        ///< its probes report, or others stand in for a lost one
  bool standing_in{false};  ///< the second of those
  std::vector<Probe> probes;
  std::vector<uint8_t> stood_in;  ///< the lost probes others stand in for
  bool in_use{true};              ///< a heater that isn't Off heats it
  ZoneScheduleStore sched{};
  int slot{-1};  ///< its pair of columns in the history ring
};

/// A zone to create on the first boot with this firmware, when there's no zone list stored yet
/// (from YAML: first_boot).
struct StartingZone {
  std::string name;
  std::vector<uint8_t> probes;
  float min{20.0f};
  float max{40.0f};
  std::string schedule;
  std::vector<int> heaters;  ///< 1-based
};

struct HeaterConfig {
  std::string name;                   ///< its own, fixed ("Dimmer 2", "Relay 1")
  std::string label;                  ///< what it's called on the page and in the log: its own name, or `name`
  std::string entity_prefix;          ///< its entities' names start with this (set at build)
  std::vector<std::string> entities;  ///< its entities' names (set at build)
  sensor::Sensor *output{nullptr};
};

class VivSchedule;
struct ZoneRecord;  // a zone as kept in flash (zones_glue.cpp)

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
  void post_zone_(AsyncWebServerRequest *request);
  void post_links_(AsyncWebServerRequest *request);
  void post_self_test_(AsyncWebServerRequest *request);
  void post_schedule_(AsyncWebServerRequest *request);
  void post_watcher_(AsyncWebServerRequest *request);
  void post_probes_(AsyncWebServerRequest *request);
  void post_names_(AsyncWebServerRequest *request);
  void post_warning_(AsyncWebServerRequest *request);
  using PostHandler = void (ScheduleWebHandler::*)(AsyncWebServerRequest *);
  static PostHandler post_handler(const std::string &u);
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
/// address) redirects to /. ESPHome's own entity page stays at /?entities=1.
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

/// One Home Assistant state the jobs listen to. The API keeps pointers to `entity` and `attribute`, and
/// a subscription can't be undone or pointed elsewhere, so once made it stays as it is.
struct HaSubscription {
  const std::string entity;
  const std::string attribute;  // "" = the entity's state
  bool have{false};             ///< a state has arrived
  std::string state;
};

/// Home Assistant entities for one zone, made when the firmware was built from the device's list
/// then (ha_entities_from in YAML). Bound to the zone's id: if the zone is removed they stop
/// reporting until the next build drops them.
struct HaZoneEntities {
  uint16_t id{0};
  sensor::Sensor *temperature{nullptr};
  sensor::Sensor *humidity{nullptr};
  sensor::Sensor *target{nullptr};
  binary_sensor::BinarySensor *probe_fault{nullptr};
};

/// The same for one probe of a zone with several, bound to its address.
struct HaProbeEntities {
  uint8_t address{0};
  sensor::Sensor *temperature{nullptr};
  sensor::Sensor *humidity{nullptr};
};

/// A job's on/off, from Home Assistant.
class JobEnableSwitch : public switch_::Switch {
 public:
  void set_parent(VivSchedule *parent, uint16_t job) {
    this->parent_ = parent;
    this->job_ = job;
  }

 protected:
  void write_state(bool state) override;
  VivSchedule *parent_{nullptr};
  uint16_t job_{0};
};

/// A job's "run now", from Home Assistant.
class JobRunButton : public button::Button {
 public:
  void set_parent(VivSchedule *parent, uint16_t job) {
    this->parent_ = parent;
    this->job_ = job;
  }

 protected:
  void press_action() override;
  VivSchedule *parent_{nullptr};
  uint16_t job_{0};
};

/// Home Assistant entities for one job, as for a zone (HaZoneEntities).
struct HaJobEntities {
  uint16_t id{0};
  binary_sensor::BinarySensor *running{nullptr};
  text_sensor::TextSensor *status{nullptr};
  JobEnableSwitch *enabled{nullptr};
  JobRunButton *run_now{nullptr};
};

/// What this component keeps for each job beside its definition (viv_core::JobList), in the same
/// order: its Home Assistant subscriptions and what it last heard back.
struct JobRuntime {
  uint16_t id{0};
  std::string ha_result;  // last Home Assistant answer for this job ("" = none / OK)
  std::string status;
  HaSubscription *input{nullptr};     // what its if= / level= reads, if that's in HA
  HaSubscription *feedback{nullptr};  // for on/off actions: the target's own state, to confirm it switched
  enum class Expect : uint8_t { NONE, ON, OFF };
  Expect expect{Expect::NONE};  // what the feedback should show after the last on/off action
  uint32_t expect_by{0};
  int tries{0};
  std::string fault;  // "switch.viv1_fogger didn't turn on (unavailable)"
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

  // --- First boot: what to start with when nothing is stored, and the old entities to read ---
  void add_starting_zone(const StartingZone &z) { this->starting_zones_.push_back(z); }
  void add_starting_job(const std::string &text) { this->starting_jobs_.push_back(text); }
  /// The fixed hardware: how many heaters and aux relays (set by viv_control at its setup).
  void set_hardware(int heaters, int aux);

  // --- Home Assistant entities per zone and job, made at build time (ha_items.cpp) ---
  void add_ha_zone(const HaZoneEntities &e) { this->ha_zones_.push_back(e); }
  void add_ha_job(const HaJobEntities &e) { this->ha_jobs_.push_back(e); }
  void add_ha_probe(const HaProbeEntities &e) { this->ha_probes_.push_back(e); }
  /// The lists' fingerprint (viv_core::lists_fingerprint) when the firmware was built.
  void set_built_lists(uint32_t fingerprint) {
    this->built_lists_ = fingerprint;
    this->ha_items_ = true;
  }
  /// The lists' fingerprint now: differs from the built one once a zone or job is added, removed
  /// or renamed, until the firmware is rebuilt.
  uint32_t lists_fingerprint() const;
  /// GET /api/lists: the zones and jobs by id and name, with their fingerprint (what the build
  /// reads to make the entities). Thread-safe.
  std::string lists_json();
  /// From Home Assistant (main loop): job `id` on or off, or run it now.
  void ha_job_enabled(uint16_t id, bool on);
  void ha_job_run(uint16_t id);

  // --- Zones (the user's list; viv_control reads it every 100 ms) ---
  const viv_core::ZoneList &zone_list() const { return this->zones_; }
  const ZoneRuntime &zone_runtime(int index) const { return this->zrt_[index]; }
  /// Zone at `index` as the controller sees it now: its probes, and its target.
  void set_zone_state(int index, const viv_core::ZoneProbes &probes, float target, bool in_use);
  /// Called just before a zone is removed (viv_control sets its heaters to 0).
  void set_zone_removing_handler(std::function<void(uint16_t)> &&f) { this->zone_removing_ = std::move(f); }

  // --- Names you give the heaters, relays and probes (names_glue.cpp) ---
  /// Called with each heater's name now, and again whenever one changes (viv_control passes it on
  /// to the controller, for its messages and alarms).
  void set_heater_name_handler(std::function<void(int, const std::string &)> &&f);
  /// kind "heater" or "relay" (`which`: 1-based) or "probe" (`which`: its address). An empty name
  /// puts a heater or relay back to its own ("Heater 2") and takes a probe's away.
  std::string queue_name(const std::string &kind, long which, const std::string &name);
  /// At build: the heater or relay whose own name is `own` has entities named `names`, all
  /// starting with `prefix` (its own name, or the one it was given when the firmware was built).
  void set_entity_names(const std::string &own, const std::string &prefix, std::vector<std::string> names);
  /// At build, in page order: a section of the page and its entities' names (/api/sections).
  void add_section(const std::string &name, std::vector<std::string> entities) {
    this->sections_.push_back({name, std::move(entities)});
  }
  std::string sections_json() const;
  /// Thread-safe: the page's danger warning has been read, so no browser is shown it again.
  void queue_warning_read();
  /// A probe's name, or "" if it has none.
  std::string probe_name(uint8_t address) const;
  /// Main loop: apply a change to the zones (op "add", "edit" or "remove"). Returns "" or why not.
  std::string apply_zone_change(const std::string &op, const viv_core::ZoneDef &z);
  /// Main loop: heater `h` (0-based) heats these zones (ids). Returns "" or why not.
  std::string apply_links(int h, const std::vector<uint16_t> &ids);
  /// Thread-safe (web server task): checks a change to the zones and, if it can be made, makes
  /// it on the main loop. Returns "" or why not.
  std::string queue_zone_change(const std::string &op, const viv_core::ZoneDef &z);
  std::string queue_links(int h, const std::vector<uint16_t> &ids);

  // --- Jobs (aux relays or Home Assistant actions, on a schedule or a condition) ---
  /// Controller state the jobs can react to; call every second.
  void set_job_inputs(bool alarm, bool scram, const std::string &alarm_text) {
    this->job_alarm_ = alarm;
    this->job_scram_ = scram;
    this->job_alarm_text_ = alarm_text;
  }
  /// What job text may refer to now: the zones and jobs by id and name, the heaters and aux relays.
  viv_core::jobs::Limits job_limits() const;
  /// Jobs whose Home Assistant device didn't do what it was told ("" if none). Part of the alarms.
  std::string job_faults() const;
  /// Any running job wants aux relay a (0-based) on.
  bool job_aux_demand(int a) const;
  /// Main loop: change the jobs. op "add" (text, enabled), "edit" (id; text if set_text, enabled
  /// if >= 0, run now if run_now) or "remove" (id). Returns "" or why not; `id` gets a new job's id.
  struct JobChange {
    std::string op;
    uint16_t id{0};
    bool set_text{false};
    std::string text;
    int enabled{-1};
    bool run_now{false};
  };
  std::string apply_job_change(const JobChange &c, uint16_t *id = nullptr);
  /// Plays a job's sound (set from YAML, where the buzzer lives).
  void set_sound_handler(std::function<void(const std::string &)> &&f) { this->sound_handler_ = std::move(f); }
  /// Home Assistant (re)connected: re-send every job's current state a few seconds later.
  void jobs_resync() {
    this->resync_at_ = millis() + 5000;
    this->resync_pending_ = true;
    this->ha_unanswered_ = 0;
  }
  /// Thread-safe (web server task): checks the change and makes it on the main loop.
  /// Returns "" or why it was refused.
  std::string queue_job_change(const JobChange &c);
  /// The jobs list for the web page (JSON). Thread-safe.
  std::string jobs_json();

  // --- The independent watcher's settings, sent to it over the wire between them (watcher_link.h) ---
  /// `fitted`: "Independent watcher fitted"; `margin`: the SCRAM margin (for the default cut-offs);
  /// `box_cut_off`: the watcher's controller box cut-off (optional).
  void set_watcher(WatcherLink *link, switch_::Switch *fitted, number::Number *margin, number::Number *box_cut_off) {
    this->watcher_ = link;
    this->watcher_fitted_ = fitted;
    this->scram_margin_ = margin;
    this->watcher_box_cut_ = box_cut_off;
  }
  /// The watcher hasn't taken the latest settings for 10 min: an alarm (viv_control).
  bool watcher_behind();
  /// The wire to it is down (Wi-Fi stands in), or nothing gets through at all: alarms too.
  bool watcher_wire_warning();
  bool watcher_lost();
  /// The controller box's temperature, for a watcher with no working box sensor of its own (NAN: none
  /// here either), and what the watcher's own says (NAN if it has none, or isn't answering).
  void share_box_temperature(float temp);
  float watcher_box_temperature();
  /// Thread-safe: zone `id`'s watcher cut-off (NAN: the default), set on the main loop. Returns
  /// "" or why not.
  std::string queue_watch_cut(uint16_t id, float cut);
  /// Thread-safe: passes "Reset watcher" on to the watcher. Returns "" or why not.
  std::string watcher_reset();

  // --- The Probes tab (probes_glue.cpp) ---
  /// The probe bus's poller (viv_control's, main loop only), or none in builds without one.
  void set_probe_poller(viv_core::ProbePoller *p) { this->probes_ = p; }
  /// Thread-safe: /api/probes, as of the last second.
  std::string probes_json();
  /// Thread-safe: start finding probes, on the main loop. Returns "" or why not.
  std::string queue_probe_scan();
  /// Thread-safe: ask the probe at `from` to take address `to`. Returns "" or why not.
  std::string queue_readdress(long from, long to);
  /// The probe of the zone at `from` takes address `to`, and the zone follows it (so a probe never
  /// has to stay at address 1, where every new probe starts).
  std::string queue_probe_move(long from, long to);
  /// Thread-safe: let another probe have `address` (one kept for a probe that isn't plugged in).
  /// Returns "" or why not.
  std::string queue_probe_free(long address);

  // --- Probe calibration (calibration_glue.cpp) ---
  /// Called with each probe's correction now, and again whenever one changes (viv_control passes it on
  /// to the controller, which corrects the readings).
  void set_probe_offset_handler(std::function<void(uint8_t, const viv_core::ProbeOffset &)> &&f);
  /// Thread-safe: what's added to the readings of the probe at `address`. Returns "" or why not.
  std::string queue_probe_offset(long address, const viv_core::ProbeOffset &offset);

  // Before viv_control (LATE), which reads the zone list at its setup.
  float get_setup_priority() const override { return setup_priority::LATE + 1.0f; }

  void set_time(time::RealTimeClock *t) { this->time_ = t; }
  void add_relay(const std::string &name, switch_::Switch *sw) {
    RelayConfig r;
    r.name = name;
    r.label = name;
    r.entity_prefix = name;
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
    h.label = name;
    h.entity_prefix = name;
    h.output = out;
    this->heaters_.push_back(h);
  }
  // --- Schedule engine (zones by position in the list) ---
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
  /// Returns false (and changes nothing) if the text is invalid. Zone by position.
  bool set_schedule_string(int zone, const std::string &text);
  /// "Self-test schedule" (cron text), for the page's picker.
  void set_test_schedule(text::Text *t) { this->test_schedule_ = t; }
  /// Thread-safe: checks `cron` and, if it's good, sets "Self-test schedule" on the main loop.
  /// Returns "" or why it was refused.
  std::string queue_test_schedule(const std::string &cron);
  /// Thread-safe: apply a (pre-validated) schedule to zone `id` on the main loop.
  void queue_schedule(uint16_t id, const std::string &text) {
    this->defer([this, id, text]() { this->set_schedule_string(this->zones_.index_of(id), text); });
  }
  std::string get_schedule_string(int zone) const;

  int zone_count() const { return this->zones_.size(); }
  /// Thread-safe: zone `id` exists.
  bool has_zone(uint16_t id);

  /// A file of the controller's page (from __init__.py, at build time).
  void add_web_asset(const char *path, const char *content_type, const uint8_t *data, size_t size) {
    this->web_assets_.push_back({path, content_type, data, size});
  }
  /// The page file served at `path`, or nullptr.
  const WebAsset *find_web_asset(const char *path, size_t len) const;

  // --- JSON for the web UI / API ---
  /// Thread-safe (web server task).
  std::string state_json();
  std::string logs_json();
  /// Thread-safe (web server task).
  std::string history_json(int step);

  // Home Assistant actions
  void api_set_zone_schedule(int32_t zone, std::string schedule);
  void api_set_job(std::string name, std::string definition, bool enabled);
  void api_remove_job(std::string name);
  void api_run_job(std::string name);

 protected:
  // Zones: the list in flash (zones_glue.cpp)
  void load_zones_();
  bool read_zone_list_();
  void read_zone_(uint16_t id);
  bool load_zone_record_(uint16_t id, ZoneRecord &rec);
  void read_links_(int h);
  /// Zone `id`'s runtime entry, or nullptr; fresh_zone_: only if its probe is reporting.
  const ZoneRuntime *zone_rt_(uint16_t id) const;
  const ZoneRuntime *fresh_zone_(uint16_t id) const;
  void first_boot_zones_();
  ZoneRuntime make_runtime_(uint16_t id, const std::string &schedule);
  void save_zone_(uint16_t id);
  void save_zone_index_();
  void save_links_(int h);
  void forget_record_(const std::string &key);
  std::string apply_zone_add_(const viv_core::ZoneDef &z);
  std::string apply_zone_edit_(const viv_core::ZoneDef &z);
  std::string apply_zone_remove_(uint16_t id);
  int free_history_slot_() const;
  void clear_history_(int first, int count);
  std::string sd_note_() const;
  int probe_column_(uint8_t address) const;
  void claim_probe_columns_();
  ZoneRuntime::Probe probe_now_(uint8_t address) const;
  void jobs_limits_changed_();
  // Jobs: the list in flash, and running them (jobs_glue.cpp)
  void load_jobs_();
  void first_boot_jobs_();
  void save_job_(uint16_t id);
  void save_job_index_();
  void sync_job_runtime_();
  JobRuntime *job_runtime_(uint16_t id);
  int find_job_by_name_(const std::string &name) const;
  std::string apply_job_edit_(const JobChange &c);
  std::string apply_job_remove_(uint16_t id);
  void jobs_tick_();
  void jobs_publish_(bool force);
  void publish_ha_items_();
  void publish_ha_zone_(const HaZoneEntities &e);
  void publish_ha_job_(const HaJobEntities &e);
  std::string job_status_(int i, uint32_t now) const;
  std::string job_label_(int i) const;
  float job_value_(const viv_core::jobs::Source &s) const;
  void log_transitions_();
  void ha_sync_(uint32_t now);
  void ha_wanted_(std::map<std::string, int> &want, std::map<std::string, int> &stopper) const;
  void ha_sync_key_(const std::string &key, int running, int stopper, uint32_t now, bool resync, bool connected);
  void expect_feedback_(const std::string &key, bool on, uint32_t now);
  void ha_send_(int i, bool start);
  uint32_t next_confirm_id_();
  void ask_ha_to_confirm_(uint32_t call_id, int i, const std::string &action, bool sent);
  std::string ha_data_value_(int i, const std::string &text) const;
  HaSubscription *ha_subscription_(const std::string &entity, const std::string &attribute);
  std::string job_key_(int i) const;
  viv_core::JobList jobs_list_;
  std::vector<JobRuntime> jrt_;      // same order as jobs_list_
  std::deque<HaSubscription> subs_;  // every one made since start-up (a deque: they never move)
  viv_core::jobs::Engine engine_;
  std::vector<std::string> starting_jobs_;
  int heater_count_{0};
  int aux_count_{0};
  std::vector<HaZoneEntities> ha_zones_;
  std::vector<HaJobEntities> ha_jobs_;
  std::vector<HaProbeEntities> ha_probes_;
  bool ha_items_{false};  // built with ha_entities_from
  uint32_t built_lists_{0};
  bool job_alarm_{false};
  bool job_scram_{false};
  uint32_t resubscribe_ms_{0};
  bool resubscribe_{false};
  void jobs_subscriptions_(uint32_t now);
  void jobs_feedback_(uint32_t now);
  void check_feedback_(int i, uint32_t now);
  std::string job_alarm_text_;
  std::function<void(const std::string &)> sound_handler_;
  /// What was last sent for a Home Assistant entity, and how to switch it off once its job is gone.
  struct HaSent {
    std::string on;  // ha_run_() of the job it was sent for, "" = off
    std::string entity;
    std::string stop;  // the action, "" if there's none
  };
  void ha_stop_(const HaSent &sent);
  std::string ha_run_(int i) const;
  void count_alarms_();
  std::map<std::string, HaSent> ha_sent_;  // by entity (or one-shot key)
  uint32_t ha_seen_ms_{0};                 // Home Assistant was last connected
  uint32_t jobs_tick_ms_{0};
  uint32_t jobs_pub_ms_{0};
  uint32_t resync_at_{0};
  bool resync_pending_{false};
  bool ha_first_sync_{true};
  int ha_unanswered_{0};
  std::string alarms_told_;  // since they were last all clear
  uint32_t alarms_told_n_{0};
  std::mutex jobs_json_mutex_;
  // Held while the zone or job list changes (main loop) and while the web server task reads them.
  std::mutex lists_mutex_;
  text::Text *test_schedule_{nullptr};
  std::string test_schedule_text_;  // its state, under lists_mutex_
  std::string jobs_json_cache_;
  int api_clients_{0};
  void setup_relay_stats_();
  void record_history_();
  void add_zone_json_(JsonObject o, int z) const;
  void add_zone_probes_json_(JsonObject o, const viv_core::ZoneDef &d, const ZoneRuntime &rt) const;
  void add_heaters_json_(JsonArray heaters) const;
  void watcher_tick_(uint32_t now);
  void probes_tick_();
  void load_kept_probes_();
  void save_kept_probes_();
  void log_new_probe_();
  std::string readdress_problem_(long from, long to);
  void load_probe_offsets_();
  void save_probe_offsets_();
  viv_core::ProbeOffset probe_offset_(uint8_t address) const;
  void apply_probe_offset_(uint8_t address, const viv_core::ProbeOffset &offset);
  void move_probe_offset_(uint8_t from, uint8_t to);
  void load_warning_read_();
  void load_names_();
  void apply_name_(const std::string &kind, int which, const std::string &name);
  std::string own_name_(const std::string &kind, long which) const;
  std::string name_taken_(const std::string &self, const std::string &name) const;
  std::string queue_probe_name_(long address, const std::string &t);
  std::pair<std::string, std::string> rename_output_(bool heater, int i, const std::string &name);
  std::pair<std::string, std::string> rename_probe_(uint8_t a, const std::string &name);
  void save_probe_names_();
  void move_probe_name_(uint8_t from, uint8_t to);
  float scram_margin_now_() const;
  void add_watcher_json_(JsonObject o);
  void add_watcher_zone_json_(JsonObject o, const viv_core::ZoneDef &z, const viv_core::watch::WireStatus &s) const;
  void add_history_row_(JsonArray row, const float *values) const;
  void relay_switched_(size_t i, bool state);
#ifdef VIV_SD
  void setup_sd_();
#endif
  void save_(int zone);
  void load_schedule_(ZoneRuntime &rt, const std::string &fallback);
  std::string timestamp_str_() const;
  void save_relays_();
#ifdef VIV_SD
  void log_minute_();
#endif

  time::RealTimeClock *time_{nullptr};
  viv_core::ZoneList zones_;
  std::vector<ZoneRuntime> zrt_;  // same order as zones_
  std::vector<StartingZone> starting_zones_;
  std::function<void(uint16_t)> zone_removing_;
  std::vector<uint16_t> sd_zone_ids_;  // the zones in the SD log's columns (fixed at boot)
  std::vector<uint8_t> sd_probes_;     // and its probe columns
  bool sd_logging_{false};
  std::map<std::string, ESPPreferenceObject> prefs_;  // by key, made once each
  std::vector<HeaterConfig> heaters_;
  std::function<void(int, const std::string &)> heater_named_;
  std::function<void(uint8_t, const viv_core::ProbeOffset &)> probe_offset_changed_;
  std::map<uint8_t, viv_core::ProbeOffset> probe_offsets_;                  // under lists_mutex_
  std::map<uint8_t, std::string> probe_names_;                              // under lists_mutex_
  std::vector<std::pair<std::string, std::vector<std::string>>> sections_;  // set at build
  bool warning_read_{false};                                                // under lists_mutex_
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
  ESPPreferenceObject &pref_(const std::string &key, size_t size);

  // History ring buffer (PSRAM when available): two columns per zone slot (MAX_ZONES of them, so
  // a zone added at run time has room), then one per heater.
  float *hist_{nullptr};
  uint32_t *hist_time_{nullptr};
  int hist_series_{0};
  std::array<uint8_t, viv_core::MAX_ZONES> hist_probes_{};  ///< whose reading each probe column holds (0: none)
  int hist_head_{0};
  int hist_count_{0};

  WatcherLink *watcher_{nullptr};
  viv_core::ProbePoller *probes_{nullptr};
  uint32_t kept_probes_saved_{0};  // the poller's kept_version() last stored in flash
  bool kept_probes_loaded_{false};
  uint8_t new_probe_logged_{0};
  std::mutex probes_mutex_;  // probes_json_, probes_kept_
  std::string probes_json_;
  std::vector<uint8_t> probes_kept_;  // a copy of the poller's known() and given(), for queue_readdress
  switch_::Switch *watcher_fitted_{nullptr};
  number::Number *scram_margin_{nullptr};
  number::Number *watcher_box_cut_{nullptr};
  uint32_t watcher_tick_ms_{0};

  std::vector<WebAsset> web_assets_;
#ifdef VIV_SCHEDULE_WEB
  ScheduleWebHandler *handler_{nullptr};
#endif
};

}  // namespace viv_schedule
}  // namespace esphome
