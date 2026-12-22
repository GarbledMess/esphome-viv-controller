#pragma once
// Jobs: things the controller switches or adjusts on a schedule or on a condition, either on one
// of its own aux relays or by asking Home Assistant to perform an action.
//
// Each job is one line of text (max 255 characters), so it can be edited on the device's web
// page or set from Home Assistant like any text entity. Fields are key=value, separated by ';'.
// "data" must come last: everything after "data=" belongs to it.
//
//   name=Fogger;run=when;if=z1h<08:00=70,20:00=85;hys=5;for=45s;rest=20;do=ha;entity=switch.fogger
//   name=Sunrise;run=window;from=07:00;to=20:00;do=ha;entity=light.uvb;start=light.turn_on;
//     level=time:07:00=0,08:00=100,19:00=100,20:00=0;data=brightness_pct={level}
//   name=Cold room;run=when;if=ha:sensor.room_temperature<18;do=ha;entity=climate.room;
//     start=climate.set_temperature;stop=none;data=temperature=21
//
// Pure C++ (no ESPHome headers) so it can be unit-tested on a PC.

#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace esphome::viv_core::jobs {

enum class Run : uint8_t { NONE, ALWAYS, WINDOW, TIMES, EVERY, WHEN };
enum class Target : uint8_t { NONE, AUX, HA, SOUND };
enum class Src : uint8_t { NONE, TEMP, HUM, DEV, HEAT, ALARM, SCRAM, JOB, HA, TIME };
enum class Op : uint8_t { FLAG, LT, GT, EQ, NE };

static constexpr size_t MAX_TEXT = 255;  ///< longest job line (a Home Assistant text entity's limit)

/// A zone or a job as a job sees it: its stable id (the N in z<N>t or job<N>) and its name.
struct Named {
  uint16_t id{0};
  std::string name;
  bool operator==(const Named &) const = default;
};
/// {1, "<prefix> 1"} .. {n, "<prefix> n"}.
std::vector<Named> numbered(const char *prefix, int n);

/// What a job may refer to: zones and jobs by their ids (z<id>t, job<id>), heaters h1..hN and aux
/// relays aux1..auxN by number (they're fixed by the hardware). The defaults are three zones and
/// eight jobs numbered from 1, four heaters and four aux relays; the device passes its own.
struct Limits {
  std::vector<Named> zones{numbered("Zone", 3)};
  int heaters{4};
  int aux{4};
  std::vector<std::string> heater_names;  ///< what a heater's called in labels ("Dimmer <n>" if none)
  std::vector<Named> jobs{numbered("Job", 8)};
  bool operator==(const Limits &) const = default;
};

struct Source {
  Src kind{Src::NONE};
  int idx{0};  // zone or job: its id; heater: 0-based
};

struct Job {
  bool valid{false};
  std::string error;  // why the text didn't parse ("" if it did, or if empty)
  std::string name;
  Run run{Run::NONE};
  int from{-1};         // window start, minute of day; -1 = all day
  int to{-1};           // window end
  std::vector<int> at;  // TIMES: minutes of day
  int every{0};         // EVERY: minutes
  uint32_t for_s{0};    // pulse length; 0 = follow the trigger
  bool has_cond{false};
  Source src;
  Op op{Op::FLAG};
  bool negate{false};                      // flags: "!alarm"
  std::vector<std::pair<int, float>> thr;  // (minute, threshold); one entry = fixed
  std::string text;                        // EQ / NE: the state to compare with
  float hys{-1};
  uint32_t max_s{0};   // longest single run, 0 = no limit
  uint32_t rest_s{0};  // off at least this long between runs
  // One Home Assistant entity (optionally an attribute) a job can read, in if= and/or level=.
  std::string ha_entity;
  std::string ha_attr;
  // level=: a value worked out continuously from a source, sent as {level} while running.
  bool has_level{false};
  Source level_src;
  std::vector<std::pair<float, float>> level_pts;  // (input, output), sorted by input
  float step{1.0f};
  Target target{Target::NONE};
  int aux{0};  // 0-based
  std::string start;
  std::string stop;
  std::string entity;
  std::string sound;  // buzzer tune when it starts: chirp, chime, alert, scram, or an RTTTL string
  std::vector<std::pair<std::string, std::string>> data;
};

/// Parses one job line. Empty text gives an invalid job with no error (an unused slot).
Job parse_job(const std::string &text, const Limits &limits = Limits());
/// Threshold in force at minute m (-1 = clock not set: first value).
float threshold_at(const Job &j, int m);
/// Human-readable source name, e.g. "Hot end humidity" (zones and jobs by their names in `limits`).
std::string source_name(const Job &j, const Source &s, const Limits &limits = Limits());
/// Whether job `j` reads zone `zone_id` or job `job_id` (0: don't check that one).
bool reads(const Job &j, int zone_id, int job_id);
std::string fmt_minute(int m);
/// The buzzer tune for a name (chirp, chime, alert, scram) as RTTTL; anything else is returned as given.
std::string buzzer_tune(const std::string &name);
/// A Home Assistant state as a number: numbers as they are, on/open/home/... = 1, off/closed/... = 0,
/// unavailable / unknown / anything else = NaN.
float ha_number(const std::string &state);

struct Transition {
  int job;
  bool on;
  bool update{false};  // already running: its level changed enough to send again
  std::string why;     // e.g. "Zone 1 humidity 54.0, on below 60.0", "08:00", "max run reached"
};

class Engine {
 public:
  struct Inputs {
    uint32_t now_ms{0};
    int minute{-1};                              // local minute of day, -1 = clock not set
    float minute_f{-1};                          // the same with seconds, for smooth time levels
    int32_t day{0};                              // any number that changes once a day (with minute: unique event key)
    std::function<float(const Source &)> value;  // controller readings; NaN = no reading
    std::function<const std::string *(int job)> ha_state;  // job's HA input; nullptr = nothing yet
  };

  /// The jobs, by id, in list order. A job keeps its state (running, resting...) when others are
  /// added or removed; a new one starts idle; a removed one is simply forgotten (its owner stops
  /// whatever it switched).
  void set_ids(const std::vector<uint16_t> &ids);
  /// Jobs numbered 1..n (tests, and a fixed list).
  void resize(int n);
  const std::vector<uint16_t> &ids() const { return this->ids_; }
  /// Position of job `id`, or -1.
  int index_of(uint16_t id) const;
  /// What job text may refer to (zones, heaters, aux relays, jobs). When it changes, every job's
  /// text is read again, so one that refers to a zone or job that's gone shows the error.
  void set_limits(const Limits &limits);
  const Limits &limits() const { return this->limits_; }
  int size() const { return this->n_; }
  void set_def(int i, const std::string &text);
  void set_enabled(int i, bool en);
  /// Run once now for the job's "for" time (5 minutes if it has none), ignoring conditions.
  void run_now(int i, uint32_t now_ms);
  void tick(const Inputs &in);
  std::vector<Transition> take_transitions() {
    std::vector<Transition> t;
    t.swap(this->trans_);
    return t;
  }
  bool running(int i) const { return i >= 0 && i < this->n_ && this->st_[i].running; }
  bool enabled(int i) const { return i >= 0 && i < this->n_ && this->st_[i].enabled; }
  const Job &job(int i) const { return this->jobs_[i]; }
  const std::string &text(int i) const { return this->text_[i]; }
  std::string status(int i, uint32_t now_ms) const;
  float last_value(int i) const { return this->st_[i].value; }
  float level(int i) const { return this->st_[i].level; }
  /// Record that the level was sent (the engine sends updates only when it moves by "step").
  void level_sent(int i, uint32_t now_ms) {
    this->st_[i].sent_level = this->st_[i].level;
    this->st_[i].sent_ms = now_ms;
  }

 protected:
  struct State {
    bool enabled{false};
    bool running{false};
    bool cond{false};         // condition state with hysteresis
    bool max_latched{false};  // stopped by max run: wait for the trigger to clear
    bool manual{false};
    uint32_t since{0};
    uint32_t end{0};  // pulse end (valid while running && end != 0)
    uint32_t rest_until{0};
    bool resting{false};
    int64_t last_event{-1};
    float value{0.0f};
    float level{0.0f};
    float sent_level{0.0f};
    uint32_t sent_ms{0};
    std::string note;  // e.g. "08:00 skipped: resting"
  };
  /// What the trigger wants this tick: on while `level` holds (always / window / when), or one
  /// run at an `event` (times / every).
  struct Want {
    bool level{false};
    bool event{false};
    std::string reason;
  };
  float update_level_(int i, const Inputs &in, const std::vector<bool> &was_running);
  Want want_(int i, const Inputs &in, const std::vector<bool> &was_running);
  void tick_job_(int i, const Inputs &in, const std::vector<bool> &was_running);
  bool condition_(int i, const Inputs &in, const std::vector<bool> &was_running, std::string &reason);
  static std::string compare_(const Job &j, State &s, float v, float t, const std::string &name);
  bool event_due_(int i, const Inputs &in);
  bool in_window_(const Job &j, int m) const;
  void advance_(int i, uint32_t now, const Want &w);
  void end_run_now_(int i, uint32_t now, const Want &w);
  void stop_if_done_(int i, uint32_t now, const Want &w);
  void send_level_(int i, uint32_t now, float level);
  void start_(int i, uint32_t now, const std::string &why, uint32_t for_s);
  void stop_(int i, uint32_t now, const std::string &why);
  float source_value_(int i, const Source &s, const Inputs &in, const std::vector<bool> &was_running) const;

  int n_{0};
  std::vector<uint16_t> ids_;
  Limits limits_;
  std::vector<Job> jobs_;
  std::vector<std::string> text_;
  std::vector<bool> set_;
  std::vector<State> st_;
  std::vector<Transition> trans_;
};

}  // namespace esphome::viv_core::jobs
