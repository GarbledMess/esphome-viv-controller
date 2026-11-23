#pragma once
// Time-of-day temperature schedules (pure C++, unit-tested on the PC).
//
// Text format:  HH:MM=temp/style/ramp;HH:MM=temp/style/ramp;...
// Each point means: "at TIME, start moving to TEMP over RAMP minutes using STYLE". The starting
// value is whatever the schedule was at that time, so overlapping ramps chain smoothly.
// Styles: step, linear, smooth, ease-in, ease-out.

#include <cstdint>
#include <string>
#include <vector>

namespace esphome {
namespace reptile_schedule {

static constexpr int MAX_POINTS = 12;
static constexpr int MINUTES_PER_DAY = 1440;
static constexpr float SCHEDULE_MIN_TEMP = 5.0f;
static constexpr float SCHEDULE_MAX_TEMP = 65.0f;
static constexpr int MAX_RAMP_MINUTES = 720;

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

const char *style_name(uint8_t style);
/// RampStyle for a name, or -1 if unknown.
int parse_style(const std::string &name);
/// Fraction of the way through a ramp (0..1) -> fraction of the change (0..1).
float ease(uint8_t style, float fraction);

/// Parses schedule text into points sorted by time. Returns false (and an empty or partial
/// list) if the text is invalid.
bool parse_schedule(const std::string &text, std::vector<SchedulePoint> &points);
/// The text form of a list of points (sorted by time).
std::string format_schedule(const SchedulePoint *points, int count);

/// Scheduled target at a (fractional) minute of the day; NAN if there are no points.
float target_at(const SchedulePoint *points, int count, float minute);
/// Lowest temperature in the schedule (the safe fallback with no clock); NAN if none.
float coolest(const SchedulePoint *points, int count);

}  // namespace reptile_schedule
}  // namespace esphome
