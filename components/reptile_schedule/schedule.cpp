#include "schedule.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace esphome {
namespace reptile_schedule {

namespace {

std::string format_temp(float t) {
  char buf[16];
  snprintf(buf, sizeof(buf), "%.1f", t);
  std::string s(buf);
  if (s.size() > 2 && s.compare(s.size() - 2, 2, ".0") == 0)
    s.erase(s.size() - 2);
  return s;
}

float temp_of(const SchedulePoint &p) { return static_cast<float>(p.temp10) / 10.0f; }

/// One "HH:MM=temp/style/ramp" item.
bool parse_point(const std::string &item, SchedulePoint &p) {
  int hh = 0;
  int mm = 0;
  char rest[48] = {0};
  if (sscanf(item.c_str(), "%d:%d=%47s", &hh, &mm, rest) != 3)
    return false;
  if (hh < 0 || hh > 23 || mm < 0 || mm > 59)
    return false;
  const std::string r(rest);
  std::string temp_text = r;
  std::string style_text = "linear";
  std::string ramp_text = "0";
  const size_t s1 = r.find('/');
  if (s1 != std::string::npos) {
    temp_text = r.substr(0, s1);
    const std::string r2 = r.substr(s1 + 1);
    const size_t s2 = r2.find('/');
    if (s2 != std::string::npos) {
      style_text = r2.substr(0, s2);
      ramp_text = r2.substr(s2 + 1);
    } else {
      style_text = r2;
    }
  }
  char *end = nullptr;
  const float temp = strtof(temp_text.c_str(), &end);
  if (end == temp_text.c_str() || std::isnan(temp) || temp < SCHEDULE_MIN_TEMP || temp > SCHEDULE_MAX_TEMP)
    return false;
  const int style = parse_style(style_text);
  if (style < 0)
    return false;
  const long ramp = strtol(ramp_text.c_str(), &end, 10);
  if (end == ramp_text.c_str() || ramp < 0 || ramp > MAX_RAMP_MINUTES)
    return false;
  p.minute = static_cast<uint16_t>(hh * 60 + mm);
  p.temp10 = static_cast<int16_t>(lroundf(temp * 10.0f));
  p.style = static_cast<uint8_t>(style);
  p.ramp = static_cast<uint16_t>(ramp);
  return true;
}

/// Where the schedule stood when point `idx` began (its ramp's starting value).
float value_at_point_start(const SchedulePoint *points, int count, int idx, int depth) {
  const int prev = (idx - 1 + count) % count;
  const SchedulePoint &pp = points[prev];
  const float prev_to = temp_of(pp);
  if (depth >= count)
    return prev_to;
  const SchedulePoint &p = points[idx];
  const int since = (static_cast<int>(p.minute) - static_cast<int>(pp.minute) + MINUTES_PER_DAY) % MINUTES_PER_DAY;
  if (pp.style == RAMP_STEP || pp.ramp == 0 || since >= pp.ramp)
    return prev_to;
  const float from = value_at_point_start(points, count, prev, depth + 1);
  return from + (prev_to - from) * ease(pp.style, static_cast<float>(since) / pp.ramp);
}

}  // namespace

const char *style_name(uint8_t style) {
  switch (style) {
    case RAMP_STEP:
      return "step";
    case RAMP_SMOOTH:
      return "smooth";
    case RAMP_EASE_IN:
      return "ease-in";
    case RAMP_EASE_OUT:
      return "ease-out";
    case RAMP_LINEAR:
    default:
      return "linear";
  }
}

int parse_style(const std::string &name) {
  for (uint8_t i = 0; i < RAMP_STYLE_COUNT; i++)
    if (name == style_name(i))
      return i;
  return -1;
}

float ease(uint8_t style, float f) {
  if (f <= 0.0f)
    return 0.0f;
  if (f >= 1.0f)
    return 1.0f;
  switch (style) {
    case RAMP_STEP:
      return 1.0f;
    case RAMP_SMOOTH:
      return f * f * (3.0f - 2.0f * f);
    case RAMP_EASE_IN:
      return f * f;
    case RAMP_EASE_OUT:
      return 1.0f - (1.0f - f) * (1.0f - f);
    case RAMP_LINEAR:
    default:
      return f;
  }
}

bool parse_schedule(const std::string &text, std::vector<SchedulePoint> &points) {
  points.clear();
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t end = text.find(';', pos);
    if (end == std::string::npos)
      end = text.size();
    std::string item = text.substr(pos, end - pos);
    pos = end + 1;
    item.erase(std::remove(item.begin(), item.end(), ' '), item.end());
    if (!item.empty()) {
      SchedulePoint p{};
      if (!parse_point(item, p))
        return false;
      // A later entry at the same time replaces an earlier one.
      points.erase(
          std::remove_if(points.begin(), points.end(), [&p](const SchedulePoint &q) { return q.minute == p.minute; }),
          points.end());
      points.push_back(p);
      if (points.size() > MAX_POINTS)
        return false;
    }
    if (end == text.size())
      break;
  }
  if (points.empty())
    return false;
  std::sort(points.begin(), points.end(),
            [](const SchedulePoint &a, const SchedulePoint &b) { return a.minute < b.minute; });
  return true;
}

std::string format_schedule(const SchedulePoint *points, int count) {
  std::string out;
  for (int i = 0; i < count; i++) {
    const SchedulePoint &p = points[i];
    char buf[48];
    snprintf(buf, sizeof(buf), "%s%02d:%02d=%s/%s/%d", i ? ";" : "", p.minute / 60, p.minute % 60,
             format_temp(temp_of(p)).c_str(), style_name(p.style), static_cast<int>(p.ramp));
    out += buf;
  }
  return out;
}

float target_at(const SchedulePoint *points, int count, float minute) {
  if (count <= 0)
    return NAN;
  if (count == 1)
    return temp_of(points[0]);
  const float day = static_cast<float>(MINUTES_PER_DAY);
  minute = fmodf(fmodf(minute, day) + day, day);
  int k = count - 1;
  for (int i = 0; i < count; i++)
    if (static_cast<float>(points[i].minute) <= minute)
      k = i;
  const SchedulePoint &p = points[k];
  const float to = temp_of(p);
  const float since = fmodf(minute - static_cast<float>(p.minute) + day, day);
  if (p.style == RAMP_STEP || p.ramp == 0 || since >= static_cast<float>(p.ramp))
    return to;
  const float from = value_at_point_start(points, count, k, 0);
  return from + (to - from) * ease(p.style, since / static_cast<float>(p.ramp));
}

float coolest(const SchedulePoint *points, int count) {
  if (count <= 0)
    return NAN;
  float c = temp_of(points[0]);
  for (int i = 1; i < count; i++)
    c = std::min(c, temp_of(points[i]));
  return c;
}

}  // namespace reptile_schedule
}  // namespace esphome
