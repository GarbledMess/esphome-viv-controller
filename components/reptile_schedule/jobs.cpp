#include "jobs.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace esphome {
namespace reptile_jobs {

namespace {

std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && isspace((unsigned char) s[a]))
    a++;
  while (b > a && isspace((unsigned char) s[b - 1]))
    b--;
  return s.substr(a, b - a);
}

std::string lower(std::string s) {
  for (auto &c : s)
    c = (char) tolower((unsigned char) c);
  return s;
}

bool parse_float(const std::string &s, float &out) {
  const std::string t = trim(s);
  if (t.empty())
    return false;
  char *end = nullptr;
  out = strtof(t.c_str(), &end);
  return end != nullptr && *end == '\0' && std::isfinite(out);
}

// HH:MM -> minute of day
bool parse_hhmm(const std::string &s, int &m) {
  const std::string t = trim(s);
  int h, mi;
  char extra;
  if (sscanf(t.c_str(), "%d:%d%c", &h, &mi, &extra) != 2)
    return false;
  if (h < 0 || h > 24 || mi < 0 || mi > 59 || (h == 24 && mi != 0))
    return false;
  m = (h * 60 + mi) % 1440;
  return true;
}

// "30" (in default units), "30s", "5m", "2h" -> seconds
bool parse_duration(const std::string &s, uint32_t unit_s, uint32_t &out) {
  std::string t = lower(trim(s));
  if (t.empty())
    return false;
  uint32_t mult = unit_s;
  const char u = t.back();
  if (u == 's' || u == 'm' || u == 'h') {
    mult = u == 's' ? 1 : u == 'm' ? 60 : 3600;
    t.pop_back();
  }
  float v;
  if (!parse_float(t, v) || v < 0 || v > 7 * 86400)
    return false;
  out = static_cast<uint32_t>(lroundf(v * static_cast<float>(mult)));
  return true;
}

/// Home Assistant ids: lower-case letters, digits and underscores (and dots between parts).
bool id_char(char c, bool dot_ok) {
  return islower(static_cast<unsigned char>(c)) || isdigit(static_cast<unsigned char>(c)) || c == '_' ||
         (dot_ok && c == '.');
}

bool all_id_chars(const std::string &s, bool dot_ok) {
  return std::all_of(s.begin(), s.end(), [dot_ok](char c) { return id_char(c, dot_ok); });
}

bool valid_action(const std::string &a) {
  if (a.empty() || a.find('.') == std::string::npos || a.front() == '.' || a.back() == '.')
    return false;
  return all_id_chars(a, true);
}

bool valid_entity(const std::string &e) {
  const size_t dot = e.find('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 >= e.size() || e.find('.', dot + 1) != std::string::npos)
    return false;
  return all_id_chars(e, true);
}

// "ha:sensor.room_temperature" or "ha:climate.viv.current_temperature" (an attribute after a
// second dot). One Home Assistant entity per job: a second, different one is refused.
bool parse_ha(const std::string &t, Job &j, Source &s, std::string &err) {
  std::string e = t.substr(3), attr;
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

bool parse_source(const std::string &raw, Source &s) {
  const std::string t = lower(trim(raw));
  auto num = [&](size_t pos, int lo, int hi, int &v) {
    if (pos >= t.size() || !isdigit((unsigned char) t[pos]))
      return false;
    v = t[pos] - '0';
    if (pos + 1 < t.size() && isdigit((unsigned char) t[pos + 1]))
      v = v * 10 + (t[pos + 1] - '0');
    return v >= lo && v <= hi;
  };
  int n;
  if (t == "alarm") {
    s = {Src::ALARM, 0};
    return true;
  }
  if (t == "scram") {
    s = {Src::SCRAM, 0};
    return true;
  }
  if (t.size() == 3 && t[0] == 'z' && num(1, 1, 3, n)) {
    if (t[2] == 't') {
      s = {Src::TEMP, n - 1};
      return true;
    }
    if (t[2] == 'h') {
      s = {Src::HUM, n - 1};
      return true;
    }
    if (t[2] == 'd') {
      s = {Src::DEV, n - 1};
      return true;
    }
    return false;
  }
  if (t.size() == 2 && t[0] == 'h' && num(1, 1, 4, n)) {
    s = {Src::HEAT, n - 1};
    return true;
  }
  if (t.rfind("job", 0) == 0 && t.size() <= 5 && num(3, 1, Engine::MAX_JOBS, n) && t.size() == (n >= 10 ? 5u : 4u)) {
    s = {Src::JOB, n - 1};
    return true;
  }
  return false;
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

}  // namespace

std::string fmt_minute(int m) {
  char b[8];
  snprintf(b, sizeof(b), "%02d:%02d", (m / 60) % 24, m % 60);
  return b;
}

std::string source_name(const Job &j, const Source &s) {
  if (s.kind == Src::HA)
    return j.ha_entity + (j.ha_attr.empty() ? "" : " " + j.ha_attr);
  if (s.kind == Src::TIME)
    return "time of day";
  char b[40];
  switch (s.kind) {
    case Src::TEMP:
      snprintf(b, sizeof(b), "Zone %d temperature", s.idx + 1);
      break;
    case Src::HUM:
      snprintf(b, sizeof(b), "Zone %d humidity", s.idx + 1);
      break;
    case Src::DEV:
      snprintf(b, sizeof(b), "Zone %d above target", s.idx + 1);
      break;
    case Src::HEAT:
      snprintf(b, sizeof(b), "Heater %d output", s.idx + 1);
      break;
    case Src::ALARM:
      snprintf(b, sizeof(b), "Any alarm");
      break;
    case Src::SCRAM:
      snprintf(b, sizeof(b), "SCRAM tripped");
      break;
    case Src::JOB:
      snprintf(b, sizeof(b), "Job %d running", s.idx + 1);
      break;
    default:
      snprintf(b, sizeof(b), "?");
      break;
  }
  return b;
}

Job parse_job(const std::string &text) {
  Job j;
  const std::string all = trim(text);
  if (all.empty())
    return j;
  auto fail = [&](const std::string &e) {
    Job bad;
    bad.error = e;
    bad.name = j.name;
    return bad;
  };

  bool have_stop = false, have_for = false;
  std::string run, cond, hys, from, to, level, step;
  size_t pos = 0;
  while (pos < all.size()) {
    size_t semi = all.find(';', pos);
    std::string field = all.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
    const size_t eq = field.find('=');
    std::string key = lower(trim(eq == std::string::npos ? field : field.substr(0, eq)));
    if (key == "data") {  // the rest of the line, ';' included
      const size_t d = all.find('=', pos);
      std::string rest = all.substr(d + 1);
      size_t p = 0;
      while (p <= rest.size()) {
        size_t amp = rest.find('&', p);
        std::string pair = trim(rest.substr(p, amp == std::string::npos ? std::string::npos : amp - p));
        if (!pair.empty()) {
          const size_t e = pair.find('=');
          if (e == std::string::npos || trim(pair.substr(0, e)).empty())
            return fail("data needs key=value pairs separated by &");
          j.data.emplace_back(trim(pair.substr(0, e)), trim(pair.substr(e + 1)));
        }
        if (amp == std::string::npos)
          break;
        p = amp + 1;
      }
      break;
    }
    pos = semi == std::string::npos ? all.size() : semi + 1;
    if (trim(field).empty())
      continue;
    if (eq == std::string::npos)
      return fail("'" + trim(field) + "' needs key=value");
    const std::string val = trim(field.substr(eq + 1));
    if (key == "name")
      j.name = val;
    else if (key == "run")
      run = lower(val);
    else if (key == "from")
      from = val;
    else if (key == "to")
      to = val;
    else if (key == "at") {
      size_t p = 0;
      while (p <= val.size()) {
        size_t c = val.find(',', p);
        const std::string tm = trim(val.substr(p, c == std::string::npos ? std::string::npos : c - p));
        int m;
        if (!tm.empty()) {
          if (!parse_hhmm(tm, m))
            return fail("at: '" + tm + "' isn't HH:MM");
          j.at.push_back(m);
        }
        if (c == std::string::npos)
          break;
        p = c + 1;
      }
    } else if (key == "every") {
      uint32_t s;
      if (!parse_duration(val, 60, s) || s < 60 || s % 60 != 0)
        return fail("every: whole minutes, at least 1");
      j.every = (int) (s / 60);
    } else if (key == "for") {
      if (!parse_duration(val, 1, j.for_s) || j.for_s == 0)
        return fail("for: a duration such as 30s or 5m");
      have_for = true;
    } else if (key == "if") {
      cond = val;
    } else if (key == "hys") {
      hys = val;
    } else if (key == "level") {
      level = val;
    } else if (key == "step") {
      step = val;
    } else if (key == "max") {
      if (!parse_duration(val, 60, j.max_s))
        return fail("max: a duration such as 10 (minutes) or 30s");
    } else if (key == "rest") {
      if (!parse_duration(val, 60, j.rest_s))
        return fail("rest: a duration such as 10 (minutes) or 30s");
    } else if (key == "do") {
      const std::string d = lower(val);
      if (d == "ha") {
        j.target = Target::HA;
      } else if (d == "sound") {
        j.target = Target::SOUND;
      } else if (d.size() == 4 && d.rfind("aux", 0) == 0 && d[3] >= '1' && d[3] <= '4') {
        j.target = Target::AUX;
        j.aux = d[3] - '1';
      } else {
        return fail("do: aux1 to aux4, ha, or sound");
      }
    } else if (key == "start") {
      j.start = lower(val);
    } else if (key == "stop") {
      j.stop = lower(val);
      have_stop = true;
    } else if (key == "entity") {
      j.entity = lower(val);
    } else if (key == "sound") {
      j.sound = val;
      const std::string l = lower(val);
      const bool preset = l == "chirp" || l == "chime" || l == "alert" || l == "scram";
      if (!preset && val.find(':') == std::string::npos)
        return fail("sound: chirp, chime, alert, scram, or an RTTTL tune (name:d=8,o=6,b=140:c,e,g)");
    } else {
      return fail("unknown field '" + key + "'");
    }
  }

  // Window
  if (!from.empty() || !to.empty()) {
    if (from.empty() || to.empty())
      return fail("from and to go together");
    if (!parse_hhmm(from, j.from))
      return fail("from: HH:MM");
    if (!parse_hhmm(to, j.to))
      return fail("to: HH:MM");
    if (j.from == j.to)
      j.from = j.to = -1;  // same time = all day
  }

  // Trigger
  if (run == "always")
    j.run = Run::ALWAYS;
  else if (run == "window")
    j.run = Run::WINDOW;
  else if (run == "times")
    j.run = Run::TIMES;
  else if (run == "every")
    j.run = Run::EVERY;
  else if (run == "when")
    j.run = Run::WHEN;
  else
    return fail(run.empty() ? "run is missing (always, window, times, every or when)"
                            : "run: always, window, times, every or when");
  if (j.run == Run::WINDOW && j.from < 0)
    return fail("run=window needs from and to");
  if (j.run == Run::TIMES) {
    if (j.at.empty())
      return fail("run=times needs at=HH:MM,HH:MM");
    if (!have_for)
      return fail("run=times needs for (how long each run lasts)");
  }
  if (j.run == Run::EVERY) {
    if (j.every <= 0)
      return fail("run=every needs every (minutes)");
    if (!have_for)
      return fail("run=every needs for (how long each run lasts)");
    if (j.for_s >= (uint32_t) j.every * 60)
      return fail("for must be shorter than every");
  }

  if (have_for && j.run == Run::WINDOW)
    return fail("for doesn't apply to run=window (use run=every to repeat)");
  if (have_for && (j.run == Run::WHEN || j.run == Run::ALWAYS) && j.rest_s == 0)
    return fail("for with run=" + run + " repeats while it holds: give it a rest time too");

  // Condition
  auto is_flag = [](Src k) { return k == Src::ALARM || k == Src::SCRAM || k == Src::JOB; };
  if (j.run == Run::WHEN) {
    if (cond.empty())
      return fail("run=when needs if, e.g. if=z1h<60");
    std::string c = trim(cond);
    if (!c.empty() && c[0] == '!' && c.find_first_of("<>=") == std::string::npos) {
      j.negate = true;
      c = c.substr(1);
    }
    const size_t op = c.find_first_of("<>=!");
    const std::string lhs = lower(trim(op == std::string::npos ? c : c.substr(0, op)));
    std::string err;
    if (lhs.rfind("ha:", 0) == 0) {
      if (!parse_ha(lhs, j, j.src, err))
        return fail("if: " + err);
    } else if (!parse_source(lhs, j.src)) {
      return fail("if: e.g. z1h<60, z2t>32, alarm, !job2, ha:sensor.room_temperature<18");
    }
    if (op == std::string::npos) {  // on/off: alarm, scram, jobN, or an HA entity that's on/open/home
      if (!is_flag(j.src.kind) && j.src.kind != Src::HA)
        return fail("if: needs < or > and a threshold");
      j.op = Op::FLAG;
    } else if (c[op] == '=' || (c[op] == '!' && op + 1 < c.size() && c[op + 1] == '=')) {
      if (j.src.kind != Src::HA)
        return fail("if: = and != compare a Home Assistant state, e.g. ha:climate.viv=heat");
      j.op = c[op] == '=' ? Op::EQ : Op::NE;
      j.text = trim(c.substr(op + (c[op] == '=' ? 1 : 2)));
      if (j.text.empty())
        return fail("if: missing the state to compare with");
    } else if (c[op] == '<' || c[op] == '>') {
      if (is_flag(j.src.kind))
        return fail("if: alarm, scram and jobN are on/off: use them on their own or with !");
      j.op = c[op] == '>' ? Op::GT : Op::LT;
      const std::string t = trim(c.substr(op + 1));
      if (t.find('=') == std::string::npos) {
        float v;
        if (!parse_float(t, v))
          return fail("if: threshold isn't a number");
        j.thr.emplace_back(0, v);
      } else {  // time-of-day thresholds: 08:00=70,20:00=85
        size_t p = 0;
        while (p <= t.size()) {
          size_t cm = t.find(',', p);
          const std::string e = trim(t.substr(p, cm == std::string::npos ? std::string::npos : cm - p));
          if (!e.empty()) {
            const size_t q = e.find('=');
            int m;
            float v;
            if (q == std::string::npos || !parse_hhmm(e.substr(0, q), m) || !parse_float(e.substr(q + 1), v))
              return fail("if: thresholds by time look like 08:00=70,20:00=85");
            j.thr.emplace_back(m, v);
          }
          if (cm == std::string::npos)
            break;
          p = cm + 1;
        }
        if (j.thr.empty())
          return fail("if: missing threshold");
        for (size_t a = 1; a < j.thr.size(); a++)
          for (size_t b = a; b > 0 && j.thr[b].first < j.thr[b - 1].first; b--)
            std::swap(j.thr[b], j.thr[b - 1]);
      }
    } else {
      return fail("if: use <, >, = or !=");
    }
    j.has_cond = true;
    j.hys = default_hys(j.src.kind);
    if (!hys.empty()) {
      if (!parse_float(hys, j.hys) || j.hys < 0)
        return fail("hys: a number, 0 or more");
    }
  } else if (!cond.empty()) {
    return fail("if only applies to run=when");
  }

  // Level: source:x=y,x=y,... worked out continuously while running, sent as {level}
  if (!level.empty()) {
    const size_t colon = level.find(':', level.rfind("ha:", 0) == 0 ? 3 : 0);
    if (colon == std::string::npos)
      return fail("level: source:points, e.g. time:07:00=0,08:00=100 or z2d:0=30,3=100");
    const std::string ls = lower(trim(level.substr(0, colon)));
    std::string err;
    const bool by_time = ls == "time";
    if (by_time) {
      j.level_src = {Src::TIME, 0};
    } else if (ls.rfind("ha:", 0) == 0) {
      if (!parse_ha(ls, j, j.level_src, err))
        return fail("level: " + err);
    } else if (!parse_source(ls, j.level_src) || is_flag(j.level_src.kind)) {
      return fail("level: source is time, z1t-z3t, z1h-z3h, z1d-z3d, h1-h4 or ha:entity");
    }
    const std::string pts = level.substr(colon + 1);
    size_t p = 0;
    while (p <= pts.size()) {
      size_t cm = pts.find(',', p);
      const std::string e = trim(pts.substr(p, cm == std::string::npos ? std::string::npos : cm - p));
      if (!e.empty()) {
        const size_t q = e.rfind('=');
        float x, y;
        int m;
        if (q == std::string::npos || !parse_float(e.substr(q + 1), y))
          return fail("level: points look like 0=30,3=100");
        if (by_time) {
          if (!parse_hhmm(e.substr(0, q), m))
            return fail("level: time points look like 07:00=0,08:00=100");
          x = (float) m;
        } else if (!parse_float(e.substr(0, q), x)) {
          return fail("level: points look like 0=30,3=100");
        }
        j.level_pts.emplace_back(x, y);
      }
      if (cm == std::string::npos)
        break;
      p = cm + 1;
    }
    if (j.level_pts.size() < 2)
      return fail("level: needs at least two points");
    for (size_t a = 1; a < j.level_pts.size(); a++)
      for (size_t b = a; b > 0 && j.level_pts[b].first < j.level_pts[b - 1].first; b--)
        std::swap(j.level_pts[b], j.level_pts[b - 1]);
    j.has_level = true;
    if (!step.empty() && (!parse_float(step, j.step) || j.step <= 0))
      return fail("step: a number above 0");
  } else if (!step.empty()) {
    return fail("step only applies with level");
  }

  // Target
  if (j.target == Target::NONE)
    return fail("do is missing (aux1 to aux4, ha, or sound)");
  if (j.target == Target::SOUND && j.sound.empty())
    return fail("do=sound needs sound=chirp, chime, alert, scram or a tune");
  if (j.target == Target::HA) {
    if (j.start.empty()) {
      if (j.entity.empty())
        return fail("do=ha needs entity, or a start action");
      j.start = "homeassistant.turn_on";
    }
    if (!valid_action(j.start))
      return fail("start: an action such as switch.turn_on");
    const std::string on = ".turn_on";
    if (!have_stop && j.start.size() > on.size() && j.start.compare(j.start.size() - on.size(), on.size(), on) == 0)
      j.stop = j.start.substr(0, j.start.size() - on.size()) + ".turn_off";
    if (j.stop == "none" || j.stop == "-")
      j.stop.clear();
    if (!j.stop.empty() && !valid_action(j.stop))
      return fail("stop: an action such as switch.turn_off, or none");
    if (j.has_level) {
      bool used = false;
      for (const auto &kv : j.data)
        used |= kv.second.find("{level}") != std::string::npos;
      if (!used)
        return fail("level: put {level} in data, e.g. data=brightness_pct={level}");
    }
    if (!j.entity.empty()) {
      size_t p = 0;
      while (p <= j.entity.size()) {
        size_t cm = j.entity.find(',', p);
        const std::string e = trim(j.entity.substr(p, cm == std::string::npos ? std::string::npos : cm - p));
        if (!valid_entity(e))
          return fail("entity: '" + e + "' isn't an entity id (domain.name)");
        if (cm == std::string::npos)
          break;
        p = cm + 1;
      }
    }
  } else if (!j.start.empty() || have_stop || !j.entity.empty() || !j.data.empty()) {
    return fail("start, stop, entity and data are for do=ha");
  } else if (j.has_level) {
    return fail("level is for do=ha");
  }
  j.valid = true;
  return j;
}

std::string buzzer_tune(const std::string &name) {
  // Around 2-4 kHz, where a small piezo is loudest.
  const std::string n = lower(trim(name));
  if (n == "chirp")
    return "chirp:d=32,o=7,b=200:b";
  if (n == "chime")
    return "chime:d=8,o=6,b=160:c,e,g,4c7";
  if (n == "alert")
    return "alert:d=8,o=7,b=160:e,p,e,p,4b";
  if (n == "scram")
    return "scram:d=16,o=7,b=200:b,p,b,p,b,p,b,p,b,p,4b";
  return trim(name);
}

float ha_number(const std::string &state) {
  const std::string t = lower(trim(state));
  if (t.empty())
    return NAN;
  char *end = nullptr;
  const float v = strtof(t.c_str(), &end);
  if (end != nullptr && *end == '\0' && std::isfinite(v))
    return v;
  static const char *const ON[] = {"on",      "true",   "open", "opening",  "home", "detected",
                                   "playing", "active", "yes",  "unlocked", "wet"};
  static const char *const OFF[] = {"off",  "false",  "closed", "closing", "not_home", "away",   "clear",
                                    "idle", "paused", "no",     "locked",  "dry",      "standby"};
  for (auto *o : ON)
    if (t == o)
      return 1.0f;
  for (auto *o : OFF)
    if (t == o)
      return 0.0f;
  return NAN;
}

static float interp(const std::vector<std::pair<float, float>> &p, float x) {
  if (p.empty() || std::isnan(x))
    return NAN;
  if (x <= p.front().first)
    return p.front().second;
  if (x >= p.back().first)
    return p.back().second;
  for (size_t k = 1; k < p.size(); k++) {
    if (x <= p[k].first) {
      const float span = p[k].first - p[k - 1].first;
      if (span <= 0)
        return p[k].second;
      return p[k - 1].second + (p[k].second - p[k - 1].second) * (x - p[k - 1].first) / span;
    }
  }
  return p.back().second;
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

void Engine::set_def(int i, const std::string &text) {
  if (i < 0 || i >= this->n_)
    return;
  if (this->set_[i] && text == this->text_[i])
    return;  // republished unchanged: keep its state
  this->set_[i] = true;
  this->text_[i] = text;
  this->jobs_[i] = parse_job(text);
  auto &s = this->st_[i];
  s.cond = false;
  s.max_latched = false;
  s.note.clear();
  // A running job stops on the next tick if its new definition no longer wants it.
}

void Engine::set_enabled(int i, bool en) {
  if (i < 0 || i >= this->n_)
    return;
  this->st_[i].enabled = en;
}

void Engine::run_now(int i, uint32_t now_ms) {
  if (i < 0 || i >= this->n_ || !this->jobs_[i].valid)
    return;
  auto &s = this->st_[i];
  const uint32_t len = this->jobs_[i].for_s ? this->jobs_[i].for_s : 300;
  if (s.running) {
    s.manual = true;
    s.end = now_ms + len * 1000;
    if (s.end == 0)
      s.end = 1;
    return;
  }
  this->start_(i, now_ms, "run now", len);
  s.manual = true;
}

bool Engine::in_window_(const Job &j, int m) const {
  if (j.from < 0)
    return true;
  if (m < 0)
    return false;  // a window needs the clock
  return j.from < j.to ? (m >= j.from && m < j.to) : (m >= j.from || m < j.to);
}

void Engine::start_(int i, uint32_t now, const std::string &why, uint32_t for_s) {
  auto &s = this->st_[i];
  s.running = true;
  s.since = now;
  s.end = for_s ? now + for_s * 1000 : 0;
  if (for_s && s.end == 0)
    s.end = 1;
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
  const uint32_t now = in.now_ms;
  bool was_running[MAX_JOBS];
  for (int i = 0; i < this->n_; i++)
    was_running[i] = this->st_[i].running;
  char why[128];

  for (int i = 0; i < this->n_; i++) {
    const Job &j = this->jobs_[i];
    State &s = this->st_[i];
    if (s.resting && (int32_t) (now - s.rest_until) >= 0)
      s.resting = false;

    if (!j.valid || !s.enabled) {
      if (s.running)
        this->stop_(i, now, !j.valid ? "definition changed" : "disabled");
      s.cond = false;
      s.max_latched = false;
      continue;
    }
    const bool win = this->in_window_(j, in.minute);

    auto value = [&](const Source &src) { return this->source_value_(i, src, in, was_running); };
    float lv = NAN;  // level jobs: worked out first, so a start sends the current level
    if (j.has_level) {
      lv = interp(j.level_pts, j.level_src.kind == Src::TIME ? in.minute_f : value(j.level_src));
      if (!std::isnan(lv))
        s.level = lv;
    }
    // What the trigger wants now: a level (always / window / when) or an event (times / every).
    bool level = false, event = false;
    std::string reason;
    switch (j.run) {
      case Run::ALWAYS:
        level = true;
        reason = "always";
        break;
      case Run::WINDOW:
        level = win;
        reason = fmt_minute(j.from) + "-" + fmt_minute(j.to);
        break;
      case Run::WHEN: {
        const float v = value(j.src);
        s.value = v;
        const std::string name = source_name(j, j.src);
        if (j.op == Op::EQ || j.op == Op::NE) {
          const std::string *st = in.ha_state ? in.ha_state(i) : nullptr;
          const bool known = st != nullptr && *st != "unavailable" && *st != "unknown";
          const bool eq = known && lower(trim(*st)) == lower(j.text);
          s.cond = known && (j.op == Op::EQ ? eq : !eq);
          snprintf(why, sizeof(why), "%s is %s", name.c_str(), st ? st->c_str() : "unknown");
        } else if (j.op == Op::FLAG) {
          s.cond = !std::isnan(v) && ((v > 0.5f) != j.negate);
          snprintf(why, sizeof(why), "%s%s", j.negate ? "not " : "", name.c_str());
        } else {
          const float t = threshold_at(j, in.minute);
          // No reading (probe lost or stale): the condition drops, so a fogger or pump never
          // keeps running on a dead probe. Use "alarm" in another job to react to the loss.
          const bool above = j.op == Op::GT;
          if (std::isnan(v))
            s.cond = false;
          else if (above)
            s.cond = s.cond ? v > t - j.hys : v >= t;
          else
            s.cond = s.cond ? v < t + j.hys : v <= t;
          if (std::isnan(v))
            snprintf(why, sizeof(why), "%s: no reading", name.c_str());
          else
            snprintf(why, sizeof(why), "%s %.1f, on %s %.1f", name.c_str(), v, above ? "above" : "below", t);
        }
        reason = why;
        level = win && s.cond;
        break;
      }
      case Run::TIMES:
      case Run::EVERY: {
        if (in.minute < 0 || !win)
          break;
        bool hit = false;
        if (j.run == Run::TIMES) {
          for (int m : j.at)
            hit |= m == in.minute;
        } else {
          const int base = j.from < 0 ? 0 : j.from;
          hit = ((in.minute - base + 1440) % 1440) % j.every == 0;
        }
        const int64_t key = (int64_t) in.day * 1440 + in.minute;
        if (hit && key != s.last_event) {
          s.last_event = key;
          event = true;
          reason = fmt_minute(in.minute);
        }
        break;
      }
      default:
        break;
    }
    if (!level)
      s.max_latched = false;

    if (s.running) {
      const bool pulse_over = s.end != 0 && (int32_t) (now - s.end) >= 0;
      if (s.manual) {
        if (pulse_over)
          this->stop_(i, now, "run-now time up");
      } else if (j.max_s && now - s.since >= j.max_s * 1000) {
        s.max_latched = level;
        this->stop_(i, now, "max run reached");
      } else if (s.end != 0) {
        if (pulse_over)
          this->stop_(i, now, "run time up");
      } else if (!level) {
        this->stop_(i, now, j.run != Run::WHEN ? "window ended" : j.op == Op::FLAG ? reason + " cleared" : reason);
      }
    } else if (event) {
      if (s.resting)
        s.note = reason + " skipped: resting";
      else
        this->start_(i, now, reason, j.for_s);
    } else if (level && !s.resting && !s.max_latched) {
      this->start_(i, now, reason, j.for_s);  // for_s set: a pulse, repeated after rest while still wanted
    }

    // Level jobs: send again while running whenever the level has moved by "step" (at most every 10 s).
    if (j.has_level) {
      if (s.running && !this->trans_.empty() && this->trans_.back().job == i && this->trans_.back().on) {
        // just started: the start sends the current level
      } else if (s.running && !std::isnan(lv) && fabsf(lv - s.sent_level) >= j.step && now - s.sent_ms >= 10000) {
        snprintf(why, sizeof(why), "level %.0f", lv);
        this->trans_.push_back({i, true, true, why});
      }
    }
  }
}

float Engine::source_value_(int i, const Source &src, const Inputs &in, const bool *was_running) const {
  switch (src.kind) {
    case Src::JOB:
      return (src.idx < this->n_ && was_running[src.idx]) ? 1.0f : 0.0f;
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
  char b[96];
  if (this->text_[i].empty())
    return "Unused";
  if (!j.valid)
    return "Error: " + j.error;
  if (!s.enabled)
    return "Disabled";
  if (s.running) {
    if (s.end != 0) {
      const uint32_t left = (int32_t) (s.end - now) > 0 ? (s.end - now + 999) / 1000 : 0;
      if (left >= 120)
        snprintf(b, sizeof(b), "Running, %u min left", (unsigned) (left / 60));
      else
        snprintf(b, sizeof(b), "Running, %u s left", (unsigned) left);
    } else {
      snprintf(b, sizeof(b), "Running %u min", (unsigned) ((now - s.since) / 60000));
    }
    return b;
  }
  if (s.resting) {
    const uint32_t left = (s.rest_until - now + 999) / 1000;
    if (left >= 120)
      snprintf(b, sizeof(b), "Resting, %u min left", (unsigned) (left / 60));
    else
      snprintf(b, sizeof(b), "Resting, %u s left", (unsigned) left);
    return b;
  }
  if (s.max_latched)
    return "Stopped at max run: waiting for the trigger to clear";
  if (!s.note.empty())
    return "Idle (" + s.note + ")";
  return "Idle";
}

}  // namespace reptile_jobs
}  // namespace esphome
