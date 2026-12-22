#pragma once
// A five-field cron schedule (pure C++, unit-tested on the PC), for the relay self-test.
//
//   minute hour day-of-month month day-of-week      e.g. "0 12 * * *" (12:00 every day),
//                                                         "30 3 * * 0" (03:30 on Sundays)
//
// Each field takes *, a number, a range a-b, a list a,b,c, and steps */n or a-b/n. Day of week
// is 0–7 with 0 and 7 both Sunday. As in standard cron, when both day fields are restricted a day
// matching either one counts. The minute must be a single number, so the test runs at most once
// an hour.

#include <cstdint>
#include <string>

namespace esphome::viv_core {

/// A moment in local time, as the clock reports it.
struct CalendarTime {
  int minute{-1};
  int hour{-1};
  int day_of_month{-1};  ///< 1–31
  int month{-1};         ///< 1–12
  int day_of_week{-1};   ///< 0–6, 0 = Sunday
  int day_of_year{-1};   ///< 1–366
};

class Cron {
 public:
  static constexpr const char *DEFAULT = "7 12 * * *";  // off the hour, where jobs start

  Cron() { this->parse(DEFAULT); }
  /// Parses `text`. On failure returns false, leaves the schedule unchanged and sets error().
  bool parse(const std::string &text);
  bool matches(const CalendarTime &t) const;
  const std::string &text() const { return this->text_; }
  /// Why the last parse failed ("" if it didn't).
  const std::string &error() const { return this->error_; }

 protected:
  // Bit n: the field matches n
  uint64_t minute_{0};
  uint64_t hour_{0};
  uint64_t dom_{0};
  uint64_t month_{0};
  uint64_t dow_{0};
  bool dom_any_{true};
  bool dow_any_{true};
  std::string text_;
  std::string error_;
};

}  // namespace esphome::viv_core
