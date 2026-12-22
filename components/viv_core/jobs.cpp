#include "jobs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>

namespace esphome::viv_core::jobs {

namespace {

constexpr int MINUTES_PER_DAY = 1440;
constexpr uint32_t SECONDS_PER_MINUTE = 60;
constexpr uint32_t SECONDS_PER_HOUR = 3600;
constexpr uint32_t MAX_DURATION_S = 7 * 24 * SECONDS_PER_HOUR;
constexpr uint32_t RUN_NOW_DEFAULT_S = 5 * SECONDS_PER_MINUTE;
constexpr uint32_t LEVEL_RESEND_MS = 10000;  // a moving level is sent at most this often
constexpr float FLAG_ON = 0.5f;              // a flag source above this counts as on

// ---------------------------------------------------------------------------
// Text helpers
// ---------------------------------------------------------------------------
std::string trim(const std::string &s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && isspace(static_cast<unsigned char>(s[a])))
    a++;
  while (b > a && isspace(static_cast<unsigned char>(s[b - 1])))
    b--;
  return s.substr(a, b - a);
}

std::string lower(std::string s) {
  for (auto &c : s)
    c = static_cast<char>(tolower(static_cast<unsigned char>(c)));
  return s;
}

bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

bool ends_with(const std::string &s, const std::string &suffix) {
  return s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0;
}

/// Splits on `sep`; each part trimmed, empty parts dropped.
std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p <= s.size()) {
    const size_t q = s.find(sep, p);
    std::string part = trim(s.substr(p, q == std::string::npos ? std::string::npos : q - p));
    if (!part.empty())
      out.push_back(std::move(part));
    if (q == std::string::npos)
      break;
    p = q + 1;
  }
  return out;
}

/// "key=value" -> key, value (both trimmed). False if there's no '='.
bool split_pair(const std::string &s, std::string &key, std::string &value, bool last_equals = false) {
  const size_t eq = last_equals ? s.rfind('=') : s.find('=');
  if (eq == std::string::npos)
    return false;
  key = trim(s.substr(0, eq));
  value = trim(s.substr(eq + 1));
  return true;
}

bool parse_float(const std::string &s, float &out) {
  const std::string t = trim(s);
  if (t.empty())
    return false;
  char *end = nullptr;
  out = strtof(t.c_str(), &end);
  return end != nullptr && *end == '\0' && std::isfinite(out);
}

/// HH:MM -> minute of day; 24:00 is `midnight`.
bool parse_hhmm(const std::string &s, int &m, int midnight = 0) {
  const std::string t = trim(s);
  int h = 0;
  int mi = 0;
  char extra = 0;
  if (sscanf(t.c_str(), "%d:%d%c", &h, &mi, &extra) != 2)
    return false;
  if (h < 0 || h > 24 || mi < 0 || mi > 59 || (h == 24 && mi != 0))
    return false;
  m = h == 24 ? midnight : h * 60 + mi;
  return true;
}

uint32_t unit_seconds(char unit) {
  switch (unit) {
    case 's':
      return 1;
    case 'm':
      return SECONDS_PER_MINUTE;
    default:
      return SECONDS_PER_HOUR;
  }
}

/// "30" (in `unit_s` units), "30s", "5m" or "2h" -> seconds.
bool parse_duration(const std::string &s, uint32_t unit_s, uint32_t &out) {
  std::string t = lower(trim(s));
  if (t.empty())
    return false;
  uint32_t mult = unit_s;
  const char u = t.back();
  if (u == 's' || u == 'm' || u == 'h') {
    mult = unit_seconds(u);
    t.pop_back();
  }
  float v = 0;
  if (!parse_float(t, v) || v < 0 || v * static_cast<float>(mult) > static_cast<float>(MAX_DURATION_S))
    return false;
  out = static_cast<uint32_t>(lroundf(v * static_cast<float>(mult)));
  return true;
}

/// "12" -> 12, if it's 1..max (up to five digits: a zone or job id by default).
bool parse_id(const std::string &digits, int &n, int max = UINT16_MAX) {
  if (digits.empty() || digits.size() > 5 ||
      !std::all_of(digits.begin(), digits.end(), [](char c) { return isdigit(static_cast<unsigned char>(c)); }))
    return false;
  n = std::stoi(digits);
  return n >= 1 && n <= max;
}

bool has_id(const std::vector<Named> &list, int id) {
  return std::any_of(list.begin(), list.end(), [id](const Named &x) { return x.id == id; });
}

/// The name of zone or job `id` in `list`, or "<prefix> <id>".
std::string name_in(const std::vector<Named> &list, int id, const char *prefix) {
  for (const Named &x : list)
    if (x.id == id && !x.name.empty())
      return x.name;
  return std::string(prefix) + " " + std::to_string(id);
}

/// Points "x=y,x=y": time-of-day x "08:00=70,20:00=85" or numeric "0=30,3=100", sorted by input.
template <typename X>
bool parse_points(const std::string &text, bool by_time, std::vector<std::pair<X, float>> &out, int end_of_day = 0) {
  for (const std::string &p : split(text, ',')) {
    std::string xs;
    std::string ys;
    float x = 0;
    float y = 0;
    int m = 0;
    if (!split_pair(p, xs, ys, true) || !parse_float(ys, y))
      return false;
    if (by_time) {
      if (!parse_hhmm(xs, m, end_of_day))
        return false;
      x = static_cast<float>(m);
    } else if (!parse_float(xs, x)) {
      return false;
    }
    out.emplace_back(static_cast<X>(x), y);
  }
  std::stable_sort(out.begin(), out.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  return !out.empty();
}

// ---------------------------------------------------------------------------
// Home Assistant ids and the controller's own sources
// ---------------------------------------------------------------------------
/// Home Assistant ids: lower-case letters, digits and underscores (and dots between parts).
bool all_id_chars(const std::string &s, bool dot_ok) {
  return std::all_of(s.begin(), s.end(), [dot_ok](char c) {
    const auto u = static_cast<unsigned char>(c);
    return islower(u) || isdigit(u) || c == '_' || (dot_ok && c == '.');
  });
}

bool valid_action(const std::string &a) {
  return !a.empty() && a.find('.') != std::string::npos && a.front() != '.' && a.back() != '.' && all_id_chars(a, true);
}

bool valid_entity(const std::string &e) {
  const size_t dot = e.find('.');
  return dot != std::string::npos && dot != 0 && dot + 1 < e.size() && e.find('.', dot + 1) == std::string::npos &&
         all_id_chars(e, true);
}

bool is_flag(Src k) { return k == Src::ALARM || k == Src::SCRAM || k == Src::JOB; }

// "ha:sensor.room_temperature" or "ha:climate.viv.current_temperature" (an attribute after a
// second dot). One Home Assistant entity per job: a second, different one is refused.
bool parse_ha(const std::string &t, Job &j, Source &s, std::string &err) {
  std::string e = t.substr(3);
  std::string attr;
  const size_t d1 = e.find('.');
  const size_t d2 = d1 == std::string::npos ? std::string::npos : e.find('.', d1 + 1);
  if (d2 != std::string::npos) {
    attr = e.substr(d2 + 1);
    e = e.substr(0, d2);
  }
  if (!valid_entity(e)) {
    err = "'" + e + "' isn't an entity id (domain.name)";
    return false;
  }
  if (!all_id_chars(attr, false)) {
    err = "bad attribute name";
    return false;
  }
  if (!j.ha_entity.empty() && (j.ha_entity != e || j.ha_attr != attr)) {
    err = "a job can read one Home Assistant entity";
    return false;
  }
  j.ha_entity = e;
  j.ha_attr = attr;
  s = {Src::HA, 0};
  return true;
}

/// "<now>N" (relay2, d1), or as jobs written by earlier firmware have it ("<before>N": aux2, h1).
bool parse_output(const std::string &t, const char *now, const char *before, int count, int &n) {
  for (const std::string prefix : {now, before})
    if (starts_with(t, prefix.c_str()) && parse_id(t.substr(prefix.size()), n, count))
      return true;
  return false;
}

/// z<N>t, z<N>h, z<N>d (zone temperature, humidity, above target), d<N> (dimmer output; h<N> before),
/// job<N> (running), alarm, scram.
bool parse_source(const std::string &raw, const Limits &lim, Source &s) {
  const std::string t = lower(trim(raw));
  int n = 0;
  if (t == "alarm" || t == "scram") {
    s = {t == "alarm" ? Src::ALARM : Src::SCRAM, 0};
    return true;
  }
  if (t.size() >= 3 && t[0] == 'z' && parse_id(t.substr(1, t.size() - 2), n) && has_id(lim.zones, n)) {
    static const std::map<char, Src> ZONE_KINDS{{'t', Src::TEMP}, {'h', Src::HUM}, {'d', Src::DEV}};
    const auto kind = ZONE_KINDS.find(t.back());
    if (kind == ZONE_KINDS.end())
      return false;
    s = {kind->second, n};
    return true;
  }
  if (starts_with(t, "job") && parse_id(t.substr(3), n) && has_id(lim.jobs, n)) {
    s = {Src::JOB, n};
    return true;
  }
  if (parse_output(t, "d", "h", lim.heaters, n)) {
    s = {Src::HEAT, n - 1};
    return true;
  }
  return false;
}

/// A source for if= or level=: one of the controller's, or ha:entity.
bool parse_any_source(const std::string &text, const Limits &lim, Job &j, Source &s, std::string &err) {
  if (starts_with(text, "ha:"))
    return parse_ha(text, j, s, err);
  return parse_source(text, lim, s);
}

float default_hys(Src k) {
  switch (k) {
    case Src::HUM:
      return 3.0f;
    case Src::HEAT:
      return 5.0f;
    default:
      return 0.5f;
  }
}

// ---------------------------------------------------------------------------
// The parts of a job line, each checked on its own
// ---------------------------------------------------------------------------
using Fields = std::map<std::string, std::string>;

const char *const KNOWN_KEYS[] = {"name", "run", "from", "to", "at",    "every", "for",    "if",    "hys", "level",
                                  "step", "max", "rest", "do", "start", "stop",  "entity", "sound", "data"};

bool known_key(const std::string &k) {
  return std::any_of(std::begin(KNOWN_KEYS), std::end(KNOWN_KEYS), [&k](const char *x) { return k == x; });
}

std::string field(const Fields &f, const char *key) {
  const auto it = f.find(key);
  return it == f.end() ? std::string() : it->second;
}

bool has(const Fields &f, const char *key) { return f.count(key) != 0; }

/// key=value fields, ';'-separated; "data" takes the rest of the line.
bool split_fields(const std::string &all, Fields &f, std::string &err) {
  size_t pos = 0;
  while (pos < all.size()) {
    const size_t start = pos;
    const size_t semi = all.find(';', pos);
    const std::string item = all.substr(start, semi == std::string::npos ? std::string::npos : semi - start);
    pos = semi == std::string::npos ? all.size() : semi + 1;
    if (trim(item).empty())
      continue;
    std::string key;
    std::string value;
    if (!split_pair(item, key, value)) {
      err = "'" + trim(item) + "' needs key=value";
      return false;
    }
    key = lower(key);
    if (!known_key(key)) {
      err = "unknown field '" + key + "'";
      return false;
    }
    if (key == "data") {  // the rest of the line, ';' included
      f[key] = trim(all.substr(all.find('=', start) + 1));
      return true;
    }
    f[key] = value;
  }
  return true;
}

/// from= and to=, both or neither.
bool parse_window(const Fields &f, Job &j, std::string &err) {
  const std::string from = field(f, "from");
  const std::string to = field(f, "to");
  if (from.empty() && to.empty())
    return true;
  if (from.empty() || to.empty()) {
    err = "from and to go together";
    return false;
  }
  if (!parse_hhmm(from, j.from) || !parse_hhmm(to, j.to)) {
    err = "from and to: HH:MM";
    return false;
  }
  if (j.from == j.to)
    j.from = j.to = -1;  // same time = all day
  return true;
}

/// at= (times of day) and every= (whole minutes).
bool parse_times(const Fields &f, Job &j, std::string &err) {
  for (const std::string &t : split(field(f, "at"), ',')) {
    int m = 0;
    if (!parse_hhmm(t, m)) {
      err = "at: '" + t + "' isn't HH:MM";
      return false;
    }
    j.at.push_back(m);
  }
  if (!has(f, "every"))
    return true;
  uint32_t s = 0;
  if (!parse_duration(field(f, "every"), SECONDS_PER_MINUTE, s) || s < SECONDS_PER_MINUTE ||
      s % SECONDS_PER_MINUTE != 0 || s > MINUTES_PER_DAY * SECONDS_PER_MINUTE) {
    err = "every: whole minutes, 1 to 1440 (a day)";
    return false;
  }
  j.every = static_cast<int>(s / SECONDS_PER_MINUTE);
  return true;
}

/// for=, max= and rest=.
bool parse_durations(const Fields &f, Job &j, std::string &err) {
  if (has(f, "for") && (!parse_duration(field(f, "for"), 1, j.for_s) || j.for_s == 0))
    err = "for: a duration such as 30s or 5m";
  else if (has(f, "max") && !parse_duration(field(f, "max"), SECONDS_PER_MINUTE, j.max_s))
    err = "max: a duration such as 10 (minutes) or 30s";
  else if (has(f, "rest") && !parse_duration(field(f, "rest"), SECONDS_PER_MINUTE, j.rest_s))
    err = "rest: a duration such as 10 (minutes) or 30s";
  return err.empty();
}

bool parse_window_and_times(const Fields &f, Job &j, std::string &err) {
  return parse_window(f, j, err) && parse_times(f, j, err) && parse_durations(f, j, err);
}

std::string every_problem(const Job &j, bool has_for) {
  if (j.every <= 0)
    return "run=every needs every (minutes)";
  if (!has_for)
    return "run=every needs for (how long each run lasts)";
  if (j.for_s >= static_cast<uint32_t>(j.every) * SECONDS_PER_MINUTE)
    return "for must be shorter than every";
  return "";
}

/// What's missing or contradictory for the job's run= type ("" if nothing).
std::string trigger_problem(const Job &j, const std::string &run, bool has_for) {
  switch (j.run) {
    case Run::WINDOW:
      if (j.from < 0)
        return "run=window needs from and to";
      return has_for ? "for doesn't apply to run=window (use run=every to repeat)" : "";
    case Run::TIMES:
      if (j.at.empty())
        return "run=times needs at=HH:MM,HH:MM";
      return has_for ? "" : "run=times needs for (how long each run lasts)";
    case Run::EVERY:
      return every_problem(j, has_for);
    case Run::WHEN:
    case Run::ALWAYS:
      if (has_for && j.rest_s == 0)
        return "for with run=" + run + " repeats while it holds: give it a rest time too";
      return "";
    case Run::NONE:
      break;
  }
  return "";
}

bool parse_trigger(const Fields &f, Job &j, std::string &err) {
  static const std::map<std::string, Run> RUNS{{"always", Run::ALWAYS},
                                               {"window", Run::WINDOW},
                                               {"times", Run::TIMES},
                                               {"every", Run::EVERY},
                                               {"when", Run::WHEN}};
  const std::string run = lower(field(f, "run"));
  const auto it = RUNS.find(run);
  if (it == RUNS.end()) {
    err = run.empty() ? "run is missing (always, window, times, every or when)"
                      : "run: always, window, times, every or when";
    return false;
  }
  j.run = it->second;
  err = trigger_problem(j, run, has(f, "for"));
  return err.empty();
}

/// The part of if= after < or >: a number, or time-of-day thresholds "08:00=70,20:00=85".
bool parse_threshold(const std::string &t, Job &j, std::string &err) {
  float v = 0;
  if (t.find('=') == std::string::npos) {
    if (!parse_float(t, v)) {
      err = "if: threshold isn't a number";
      return false;
    }
    j.thr.emplace_back(0, v);
    return true;
  }
  if (!parse_points(t, true, j.thr)) {
    err = "if: thresholds by time look like 08:00=70,20:00=85";
    return false;
  }
  return true;
}

/// if=ha:entity=state or ha:entity!=state.
bool parse_state_match(const std::string &c, size_t op, bool ne, Job &j, std::string &err) {
  if (j.src.kind != Src::HA) {
    err = "if: = and != compare a Home Assistant state, e.g. ha:climate.viv=heat";
    return false;
  }
  j.op = ne ? Op::NE : Op::EQ;
  j.text = trim(c.substr(op + (ne ? 2 : 1)));
  if (j.text.empty())
    err = "if: missing the state to compare with";
  return err.empty();
}

bool parse_comparison(const std::string &c, size_t op, Job &j, std::string &err) {
  if (op == std::string::npos) {  // on/off: alarm, scram, jobN, or an HA entity that's on/open/home
    if (!is_flag(j.src.kind) && j.src.kind != Src::HA) {
      err = "if: needs < or > and a threshold";
      return false;
    }
    j.op = Op::FLAG;
    return true;
  }
  const bool ne = c[op] == '!' && op + 1 < c.size() && c[op + 1] == '=';
  if (c[op] == '=' || ne)
    return parse_state_match(c, op, ne, j, err);
  if (c[op] != '<' && c[op] != '>') {
    err = "if: use <, >, = or !=";
    return false;
  }
  if (is_flag(j.src.kind)) {
    err = "if: alarm, scram and jobN are on/off: use them on their own or with !";
    return false;
  }
  j.op = c[op] == '>' ? Op::GT : Op::LT;
  return parse_threshold(trim(c.substr(op + 1)), j, err);
}

bool parse_condition(const Fields &f, const Limits &lim, Job &j, std::string &err) {
  std::string c = trim(field(f, "if"));
  if (j.run != Run::WHEN) {
    if (!c.empty())
      err = "if only applies to run=when";
    return err.empty();
  }
  if (c.empty()) {
    err = "run=when needs if, e.g. if=z1h<60";
    return false;
  }
  if (c[0] == '!' && c.find_first_of("<>=") == std::string::npos) {
    j.negate = true;
    c = c.substr(1);
  }
  const size_t op = c.find_first_of("<>=!");
  const std::string lhs = lower(trim(c.substr(0, op)));
  if (!parse_any_source(lhs, lim, j, j.src, err)) {
    err =
        "if: " + (err.empty() ? std::string("e.g. z1h<60, z2t>32, alarm, !job2, ha:sensor.room_temperature<18") : err);
    return false;
  }
  if (!parse_comparison(c, op, j, err))
    return false;
  j.has_cond = true;
  j.hys = default_hys(j.src.kind);
  if (has(f, "hys") && (!parse_float(field(f, "hys"), j.hys) || j.hys < 0)) {
    err = "hys: a number, 0 or more";
    return false;
  }
  return true;
}

/// The source part of level=: time, or a reading that has a value (not an on/off flag).
bool parse_level_source(const std::string &src, const Limits &lim, Job &j, std::string &err) {
  if (src == "time") {
    j.level_src = {Src::TIME, 0};
    return true;
  }
  if (parse_any_source(src, lim, j, j.level_src, err) && !is_flag(j.level_src.kind))
    return true;
  if (err.empty())
    err = "source is time, a zone reading (z1t, z1h, z1d), a dimmer (d1) or ha:entity";
  err = "level: " + err;
  return false;
}

/// level=source:points, worked out continuously while running and sent as {level}.
bool parse_level(const Fields &f, const Limits &lim, Job &j, std::string &err) {
  const std::string level = field(f, "level");
  if (level.empty()) {
    if (has(f, "step"))
      err = "step only applies with level";
    return err.empty();
  }
  const size_t colon = level.find(':', starts_with(level, "ha:") ? 3 : 0);
  if (colon == std::string::npos) {
    err = "level: source:points, e.g. time:07:00=0,08:00=100 or z2d:0=30,3=100";
    return false;
  }
  const std::string src = lower(trim(level.substr(0, colon)));
  const bool by_time = src == "time";
  if (!parse_level_source(src, lim, j, err))
    return false;
  if (!parse_points(level.substr(colon + 1), by_time, j.level_pts, MINUTES_PER_DAY) || j.level_pts.size() < 2) {
    err = by_time ? "level: at least two time points, e.g. 07:00=0,08:00=100"
                  : "level: at least two points, e.g. 0=30,3=100";
    return false;
  }
  j.has_level = true;
  if (has(f, "step") && (!parse_float(field(f, "step"), j.step) || j.step <= 0)) {
    err = "step: a number above 0";
    return false;
  }
  return true;
}

bool parse_sound(const Fields &f, Job &j, std::string &err) {
  j.sound = field(f, "sound");
  if (j.sound.empty())
    return true;
  const std::string l = lower(j.sound);
  const bool preset = l == "chirp" || l == "chime" || l == "alert" || l == "scram";
  if (!preset && j.sound.find(':') == std::string::npos)
    err = "sound: chirp, chime, alert, scram, or an RTTTL tune (name:d=8,o=6,b=140:c,e,g)";
  return err.empty();
}

bool parse_data(const Fields &f, Job &j, std::string &err) {
  for (const std::string &pair : split(field(f, "data"), '&')) {
    std::string key;
    std::string value;
    if (!split_pair(pair, key, value) || key.empty()) {
      err = "data needs key=value pairs separated by &";
      return false;
    }
    j.data.emplace_back(key, value);
  }
  return true;
}

/// do=ha: the actions, the entity (or entities) and what the level goes into.
bool parse_ha_target(const Fields &f, Job &j, std::string &err) {
  j.start = lower(field(f, "start"));
  j.stop = lower(field(f, "stop"));
  j.entity = lower(field(f, "entity"));
  if (j.start.empty()) {
    if (j.entity.empty()) {
      err = "do=ha needs entity, or a start action";
      return false;
    }
    j.start = "homeassistant.turn_on";
  }
  if (!valid_action(j.start)) {
    err = "start: an action such as switch.turn_on";
    return false;
  }
  const std::string on = ".turn_on";
  if (!has(f, "stop") && ends_with(j.start, on))
    j.stop = j.start.substr(0, j.start.size() - on.size()) + ".turn_off";
  if (j.stop == "none" || j.stop == "-")
    j.stop.clear();
  if (!j.stop.empty() && !valid_action(j.stop)) {
    err = "stop: an action such as switch.turn_off, or none";
    return false;
  }
  const bool level_used = std::any_of(j.data.begin(), j.data.end(),
                                      [](const auto &kv) { return kv.second.find("{level}") != std::string::npos; });
  if (j.has_level && !level_used) {
    err = "level: put {level} in data, e.g. data=brightness_pct={level}";
    return false;
  }
  for (const std::string &e : split(j.entity, ',')) {
    if (!valid_entity(e)) {
      err = "entity: '" + e + "' isn't an entity id (domain.name)";
      return false;
    }
  }
  return true;
}

bool parse_target(const Fields &f, const Limits &lim, Job &j, std::string &err) {
  const std::string d = lower(field(f, "do"));
  int n = 0;
  if (d == "ha") {
    j.target = Target::HA;
  } else if (d == "sound") {
    j.target = Target::SOUND;
  } else if (parse_output(d, "relay", "aux", lim.aux, n)) {
    j.target = Target::AUX;
    j.aux = n - 1;
  } else {
    err = d.empty() ? "do is missing (a relay, ha, or sound)"
                    : "do: a relay (relay1 to relay" + std::to_string(lim.aux) + "), ha, or sound";
    return false;
  }
  if (!parse_sound(f, j, err) || !parse_data(f, j, err))
    return false;
  if (j.target == Target::SOUND && j.sound.empty()) {
    err = "do=sound needs sound=chirp, chime, alert, scram or a tune";
    return false;
  }
  if (j.target == Target::HA)
    return parse_ha_target(f, j, err);
  if (has(f, "start") || has(f, "stop") || has(f, "entity") || has(f, "data"))
    err = "start, stop, entity and data are for do=ha";
  else if (j.has_level)
    err = "level is for do=ha";
  return err.empty();
}

float interp(const std::vector<std::pair<float, float>> &p, float x) {
  if (p.empty() || std::isnan(x))
    return NAN;
  if (x <= p.front().first)
    return p.front().second;
  for (size_t k = 1; k < p.size(); k++) {
    if (x > p[k].first)
      continue;
    const float span = p[k].first - p[k - 1].first;
    if (span <= 0)
      return p[k].second;
    return p[k - 1].second + (p[k].second - p[k - 1].second) * (x - p[k - 1].first) / span;
  }
  return p.back().second;
}

/// now + seconds, never 0 (0 means "no deadline").
uint32_t deadline(uint32_t now, uint32_t seconds) {
  const uint32_t d = now + seconds * 1000;
  return d == 0 ? 1 : d;
}

/// "Running, 5 min left" / "Resting, 40 s left".
std::string time_left(const char *what, uint32_t ms) {
  const uint32_t left = (ms + 999) / 1000;
  char b[48];
  if (left >= 2 * SECONDS_PER_MINUTE)
    snprintf(b, sizeof(b), "%s, %u min left", what, static_cast<unsigned>(left / SECONDS_PER_MINUTE));
  else
    snprintf(b, sizeof(b), "%s, %u s left", what, static_cast<unsigned>(left));
  return b;
}

}  // namespace

// ---------------------------------------------------------------------------
// Public helpers
// ---------------------------------------------------------------------------
std::string fmt_minute(int m) {
  char b[8];
  snprintf(b, sizeof(b), "%02d:%02d", (m / 60) % 24, m % 60);
  return b;
}

std::vector<Named> numbered(const char *prefix, int n) {
  std::vector<Named> out;
  for (int i = 1; i <= n; i++)
    out.push_back({static_cast<uint16_t>(i), std::string(prefix) + " " + std::to_string(i)});
  return out;
}

/// What heater `h` (0-based) is called: its own name, or "Heater <h + 1>".
static std::string heater_label(const Limits &limits, int h) {
  const bool named = h < static_cast<int>(limits.heater_names.size()) && !limits.heater_names[h].empty();
  return named ? limits.heater_names[h] : "Dimmer " + std::to_string(h + 1);
}

std::string source_name(const Job &j, const Source &s, const Limits &limits) {
  switch (s.kind) {
    case Src::HA:
      return j.ha_entity + (j.ha_attr.empty() ? "" : " " + j.ha_attr);
    case Src::TIME:
      return "time of day";
    case Src::TEMP:
      return name_in(limits.zones, s.idx, "Zone") + " temperature";
    case Src::HUM:
      return name_in(limits.zones, s.idx, "Zone") + " humidity";
    case Src::DEV:
      return name_in(limits.zones, s.idx, "Zone") + " above target";
    case Src::HEAT:
      return heater_label(limits, s.idx) + " output";
    case Src::ALARM:
      return "Any alarm";
    case Src::SCRAM:
      return "SCRAM tripped";
    case Src::JOB:
      return name_in(limits.jobs, s.idx, "Job") + " running";
    case Src::NONE:
      break;
  }
  return "?";
}

namespace {
bool source_reads(const Source &s, int zone_id, int job_id) {
  const bool zone = s.kind == Src::TEMP || s.kind == Src::HUM || s.kind == Src::DEV;
  return (zone_id != 0 && zone && s.idx == zone_id) || (job_id != 0 && s.kind == Src::JOB && s.idx == job_id);
}
}  // namespace

bool reads(const Job &j, int zone_id, int job_id) {
  return (j.has_cond && source_reads(j.src, zone_id, job_id)) ||
         (j.has_level && source_reads(j.level_src, zone_id, job_id));
}

Job parse_job(const std::string &text, const Limits &limits) {
  Job j;
  const std::string all = trim(text);
  if (all.empty())
    return j;
  Fields f;
  std::string err;
  const bool ok = split_fields(all, f, err) && parse_window_and_times(f, j, err) && parse_trigger(f, j, err) &&
                  parse_condition(f, limits, j, err) && parse_level(f, limits, j, err) &&
                  parse_target(f, limits, j, err);
  if (!ok) {
    Job bad;
    bad.error = err;
    bad.name = field(f, "name");
    return bad;
  }
  j.name = field(f, "name");
  j.valid = true;
  return j;
}

std::string buzzer_tune(const std::string &name) {
  // Around 2-4 kHz, where a small piezo is loudest.
  static const std::map<std::string, std::string> TUNES{
      {"chirp", "chirp:d=32,o=7,b=200:b"},
      {"chime", "chime:d=8,o=6,b=160:c,e,g,4c7"},
      {"alert", "alert:d=8,o=7,b=160:e,p,e,p,4b"},
      {"scram", "scram:d=16,o=7,b=200:b,p,b,p,b,p,b,p,b,p,4b"},
  };
  const auto it = TUNES.find(lower(trim(name)));
  return it == TUNES.end() ? trim(name) : it->second;
}

float ha_number(const std::string &state) {
  const std::string t = lower(trim(state));
  float v = 0;
  if (parse_float(t, v))
    return v;
  static const char *const ON[] = {"on",      "true",   "open", "opening",  "home", "detected",
                                   "playing", "active", "yes",  "unlocked", "wet"};
  static const char *const OFF[] = {"off",  "false",  "closed", "closing", "not_home", "away",   "clear",
                                    "idle", "paused", "no",     "locked",  "dry",      "standby"};
  const auto is = [&t](const char *x) { return t == x; };
  if (std::any_of(std::begin(ON), std::end(ON), is))
    return 1.0f;
  if (std::any_of(std::begin(OFF), std::end(OFF), is))
    return 0.0f;
  return NAN;
}

float threshold_at(const Job &j, int m) {
  if (j.thr.empty())
    return NAN;
  if (j.thr.size() == 1 || m < 0)
    return j.thr.front().second;
  float v = j.thr.back().second;  // before the first time of day: last one from yesterday
  for (const auto &p : j.thr)
    if (p.first <= m)
      v = p.second;
  return v;
}

// ---------------------------------------------------------------------------
// Engine
// ---------------------------------------------------------------------------
void Engine::resize(int n) {
  std::vector<uint16_t> ids;
  for (int i = 1; i <= n; i++)
    ids.push_back(static_cast<uint16_t>(i));
  this->set_ids(ids);
}

int Engine::index_of(uint16_t id) const {
  for (int i = 0; i < this->n_; i++)
    if (this->ids_[i] == id)
      return i;
  return -1;
}

void Engine::set_ids(const std::vector<uint16_t> &ids) {
  if (ids == this->ids_)
    return;
  std::vector<Job> jobs(ids.size());
  std::vector<std::string> text(ids.size());
  std::vector<bool> set(ids.size(), false);
  std::vector<State> st(ids.size());
  for (size_t k = 0; k < ids.size(); k++) {
    const int was = this->index_of(ids[k]);
    if (was < 0)
      continue;
    jobs[k] = std::move(this->jobs_[was]);
    text[k] = std::move(this->text_[was]);
    set[k] = this->set_[was];
    st[k] = std::move(this->st_[was]);
  }
  this->ids_ = ids;
  this->n_ = static_cast<int>(ids.size());
  this->jobs_ = std::move(jobs);
  this->text_ = std::move(text);
  this->set_ = std::move(set);
  this->st_ = std::move(st);
  this->trans_.clear();  // positions have moved: transitions not yet taken would name the wrong job
}

void Engine::set_limits(const Limits &limits) {
  if (limits == this->limits_)
    return;
  this->limits_ = limits;
  std::fill(this->set_.begin(), this->set_.end(), false);  // read every job's text again
}

void Engine::set_def(int i, const std::string &text) {
  if (i < 0 || i >= this->n_)
    return;
  if (this->set_[i] && text == this->text_[i])
    return;  // republished unchanged: keep its state
  const bool same = this->text_[i] == text;
  this->set_[i] = true;
  this->text_[i] = text;
  this->jobs_[i] = parse_job(text, this->limits_);
  if (same)
    return;  // only read again because a zone or job was renamed: keep its state
  auto &s = this->st_[i];
  s.cond = false;
  s.max_latched = false;
  s.note.clear();
  // A running job stops on the next tick if its new definition no longer wants it.
}

void Engine::set_enabled(int i, bool en) {
  if (i >= 0 && i < this->n_)
    this->st_[i].enabled = en;
}

void Engine::run_now(int i, uint32_t now_ms) {
  if (i < 0 || i >= this->n_ || !this->jobs_[i].valid || !this->st_[i].enabled)
    return;
  auto &s = this->st_[i];
  uint32_t len = this->jobs_[i].for_s ? this->jobs_[i].for_s : RUN_NOW_DEFAULT_S;
  if (this->jobs_[i].max_s != 0)
    len = std::min(len, this->jobs_[i].max_s);
  if (!s.running)
    this->start_(i, now_ms, "run now", len);
  s.manual = true;
  s.end = deadline(now_ms, len);
}

void Engine::start_(int i, uint32_t now, const std::string &why, uint32_t for_s) {
  auto &s = this->st_[i];
  s.running = true;
  s.since = now;
  s.end = for_s ? deadline(now, for_s) : 0;
  s.resting = false;
  s.note.clear();
  this->trans_.push_back({i, true, false, why});
}

void Engine::stop_(int i, uint32_t now, const std::string &why) {
  auto &s = this->st_[i];
  s.running = false;
  s.manual = false;
  s.end = 0;
  const uint32_t rest = this->jobs_[i].rest_s;
  s.resting = rest > 0;
  s.rest_until = now + rest * 1000;
  this->trans_.push_back({i, false, false, why});
}

void Engine::tick(const Inputs &in) {
  std::vector<bool> was_running(this->n_);
  for (int i = 0; i < this->n_; i++)
    was_running[i] = this->st_[i].running;

  for (int i = 0; i < this->n_; i++)
    this->tick_job_(i, in, was_running);
}

void Engine::tick_job_(int i, const Inputs &in, const std::vector<bool> &was_running) {
  const uint32_t now = in.now_ms;
  const Job &j = this->jobs_[i];
  State &s = this->st_[i];
  if (s.resting && static_cast<int32_t>(now - s.rest_until) >= 0)
    s.resting = false;
  if (!j.valid || !s.enabled) {
    if (s.running)
      this->stop_(i, now, j.valid ? "disabled" : "definition changed");
    s.cond = false;
    s.max_latched = false;
    return;
  }
  const float lv = this->update_level_(i, in, was_running);  // first, so a start sends the current level
  const Want w = this->want_(i, in, was_running);
  const size_t before = this->trans_.size();
  this->advance_(i, now, w);
  const bool just_started = this->trans_.size() > before && this->trans_.back().on;
  if (j.has_level && s.running && !just_started)  // a start sends the current level itself
    this->send_level_(i, now, lv);
}

/// Level jobs: the level now (NaN without a reading, keeping the last good one), else NaN.
float Engine::update_level_(int i, const Inputs &in, const std::vector<bool> &was_running) {
  const Job &j = this->jobs_[i];
  if (!j.has_level)
    return NAN;
  const float x = j.level_src.kind == Src::TIME ? in.minute_f : this->source_value_(i, j.level_src, in, was_running);
  const float lv = interp(j.level_pts, x);
  if (!std::isnan(lv))
    this->st_[i].level = lv;
  return lv;
}

Engine::Want Engine::want_(int i, const Inputs &in, const std::vector<bool> &was_running) {
  const Job &j = this->jobs_[i];
  const bool win = this->in_window_(j, in.minute);
  Want w;
  switch (j.run) {
    case Run::ALWAYS:
      w.level = true;
      w.reason = "always";
      break;
    case Run::WINDOW:
      w.level = win;
      w.reason = fmt_minute(j.from) + "-" + fmt_minute(j.to);
      break;
    case Run::WHEN:
      w.level = this->condition_(i, in, was_running, w.reason) && win;
      break;
    case Run::TIMES:
    case Run::EVERY:
      w.event = win && this->event_due_(i, in);
      if (w.event)
        w.reason = fmt_minute(in.minute);
      break;
    case Run::NONE:
      break;
  }
  return w;
}

bool Engine::in_window_(const Job &j, int m) const {
  if (j.from < 0)
    return true;
  if (m < 0)
    return false;  // a window needs the clock
  return j.from < j.to ? (m >= j.from && m < j.to) : (m >= j.from || m < j.to);
}

/// run=when: the condition, with hysteresis on < and >. A lost reading drops it, so a fogger
/// or pump never keeps running on a dead probe ("alarm" in another job reacts to the loss).
bool Engine::condition_(int i, const Inputs &in, const std::vector<bool> &was_running, std::string &reason) {
  const Job &j = this->jobs_[i];
  State &s = this->st_[i];
  const float v = this->source_value_(i, j.src, in, was_running);
  s.value = v;
  const std::string name = source_name(j, j.src, this->limits_);
  switch (j.op) {
    case Op::EQ:
    case Op::NE: {
      const std::string *st = in.ha_state ? in.ha_state(i) : nullptr;
      const bool known = st != nullptr && *st != "unavailable" && *st != "unknown";
      const bool eq = known && lower(trim(*st)) == lower(j.text);
      s.cond = known && (j.op == Op::EQ) == eq;
      reason = name + " is " + (st ? *st : std::string("unknown"));
      break;
    }
    case Op::FLAG:
      s.cond = !std::isnan(v) && ((v > FLAG_ON) != j.negate);
      reason = (j.negate ? "not " : "") + name;
      break;
    case Op::LT:
    case Op::GT:
      reason = compare_(j, s, v, threshold_at(j, in.minute), name);
      break;
  }
  return s.cond;
}

/// run=when with < or >: sets s.cond with hysteresis. Once on, it stays on until the reading is
/// back past the threshold by the hysteresis. Returns the reason text.
std::string Engine::compare_(const Job &j, State &s, float v, float t, const std::string &name) {
  if (std::isnan(v)) {
    s.cond = false;
    return name + ": no reading";
  }
  const bool above = j.op == Op::GT;
  if (above)
    s.cond = s.cond ? v > t - j.hys : v >= t;
  else
    s.cond = s.cond ? v < t + j.hys : v <= t;
  char why[96];
  snprintf(why, sizeof(why), " %.1f, on %s %.1f", v, above ? "above" : "below", t);
  return name + why;
}

/// run=times / run=every: true once at each matching minute.
bool Engine::event_due_(int i, const Inputs &in) {
  const Job &j = this->jobs_[i];
  if (in.minute < 0)
    return false;
  bool hit = false;
  if (j.run == Run::TIMES) {
    hit = std::find(j.at.begin(), j.at.end(), in.minute) != j.at.end();
  } else {
    const int base = j.from < 0 ? 0 : j.from;
    hit = ((in.minute - base + MINUTES_PER_DAY) % MINUTES_PER_DAY) % j.every == 0;
  }
  const int64_t key = static_cast<int64_t>(in.day) * MINUTES_PER_DAY + in.minute;
  if (!hit || key == this->st_[i].last_event)
    return false;
  this->st_[i].last_event = key;
  return true;
}

/// Starts or stops the job for what its trigger wants now.
void Engine::advance_(int i, uint32_t now, const Want &w) {
  State &s = this->st_[i];
  if (!w.level)
    s.max_latched = false;
  if (s.running) {
    this->stop_if_done_(i, now, w);
  } else if (w.event && s.resting) {
    s.note = w.reason + " skipped: resting";
    s.last_event = -1;  // it may still run within this minute
  } else if (w.event || (w.level && !s.resting && !s.max_latched)) {
    this->start_(i, now, w.reason, this->jobs_[i].for_s);  // for_s set: a pulse, repeated after rest while wanted
  }
}

/// A "Run now", once it has had its time: it stops, or carries on if the job is wanted on anyway.
void Engine::end_run_now_(int i, uint32_t now, const Want &w) {
  State &s = this->st_[i];
  if (static_cast<int32_t>(now - s.end) < 0)
    return;
  if (!w.level || this->jobs_[i].for_s != 0) {
    this->stop_(i, now, "run-now time up");
    return;
  }
  s.manual = false;
  s.end = 0;
}

/// A running job: stops when its run-now or pulse time is up, at max run, or when no longer wanted.
void Engine::stop_if_done_(int i, uint32_t now, const Want &w) {
  const Job &j = this->jobs_[i];
  State &s = this->st_[i];
  if (s.end == 0 && j.for_s != 0)  // for= added while it was running
    s.end = deadline(now, j.for_s);
  const bool pulse_over = s.end != 0 && static_cast<int32_t>(now - s.end) >= 0;
  if (s.manual) {
    this->end_run_now_(i, now, w);
  } else if (j.max_s && now - s.since >= j.max_s * 1000) {
    s.max_latched = w.level;
    this->stop_(i, now, "max run reached");
  } else if (s.end != 0) {
    if (pulse_over)
      this->stop_(i, now, "run time up");
  } else if (!w.level) {
    std::string why = "window ended";
    if (j.run == Run::WHEN)
      why = j.op == Op::FLAG ? w.reason + " cleared" : w.reason;
    this->stop_(i, now, why);
  }
}

/// Level jobs, while running: send again whenever the level has moved by "step", or got to an end of its line.
void Engine::send_level_(int i, uint32_t now, float level) {
  const State &s = this->st_[i];
  if (std::isnan(level) || level == s.sent_level)
    return;
  const auto &line = this->jobs_[i].level_pts;
  const bool at_end = !line.empty() && (level == line.front().second || level == line.back().second);
  if ((!at_end && fabsf(level - s.sent_level) < this->jobs_[i].step) || now - s.sent_ms < LEVEL_RESEND_MS)
    return;
  char why[32];
  snprintf(why, sizeof(why), "level %.0f", level);
  this->trans_.push_back({i, true, true, why});
}

float Engine::source_value_(int i, const Source &src, const Inputs &in, const std::vector<bool> &was_running) const {
  switch (src.kind) {
    case Src::JOB: {
      const int k = this->index_of(static_cast<uint16_t>(src.idx));
      return k >= 0 && was_running[k] ? 1.0f : 0.0f;
    }
    case Src::HA: {
      const std::string *st = in.ha_state ? in.ha_state(i) : nullptr;
      return st ? ha_number(*st) : NAN;
    }
    case Src::TIME:
      return in.minute_f;
    default:
      return in.value ? in.value(src) : NAN;
  }
}

std::string Engine::status(int i, uint32_t now) const {
  if (i < 0 || i >= this->n_)
    return "";
  const Job &j = this->jobs_[i];
  const State &s = this->st_[i];
  if (this->text_[i].empty())
    return "Unused";
  if (!j.valid)
    return "Error: " + j.error;
  if (!s.enabled)
    return "Disabled";
  if (s.running && s.end != 0)
    return time_left("Running", static_cast<int32_t>(s.end - now) > 0 ? s.end - now : 0);
  if (s.running)
    return "Running " + std::to_string((now - s.since) / 60000) + " min";
  if (s.resting)
    return time_left("Resting", s.rest_until - now);
  if (s.max_latched)
    return "Stopped at max run: waiting for the trigger to clear";
  if (!s.note.empty())
    return "Idle (" + s.note + ")";
  return "Idle";
}

}  // namespace esphome::viv_core::jobs
