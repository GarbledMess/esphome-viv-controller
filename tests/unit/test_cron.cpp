#include <doctest/doctest.h>

#include "cron.h"

using esphome::viv_core::CalendarTime;
using esphome::viv_core::Cron;

namespace {
/// Monday 1 December (day 335) at hh:mm.
CalendarTime when(int hour, int minute, int dow = 1, int dom = 1, int month = 12) {
  CalendarTime t;
  t.minute = minute;
  t.hour = hour;
  t.day_of_month = dom;
  t.month = month;
  t.day_of_week = dow;
  t.day_of_year = 335;
  return t;
}
}  // namespace

TEST_CASE("cron: the default is 12:07 every day") {
  const Cron c;
  CHECK(c.text() == "7 12 * * *");
  CHECK(c.matches(when(12, 7)));
  CHECK_FALSE(c.matches(when(12, 0)));
  CHECK_FALSE(c.matches(when(13, 7)));
  CHECK(c.matches(when(12, 7, 0, 25, 6)));
}

TEST_CASE("cron: weekly, lists, ranges and steps") {
  Cron c;
  REQUIRE(c.parse("30 3 * * 0"));  // Sundays 03:30
  CHECK(c.matches(when(3, 30, 0)));
  CHECK_FALSE(c.matches(when(3, 30, 1)));
  REQUIRE(c.parse("15 9 * * 7"));  // 7 is Sunday too
  CHECK(c.matches(when(9, 15, 0)));
  REQUIRE(c.parse("0 8-18/2 * * 1-5"));  // weekdays, every 2 h from 08:00 to 18:00
  CHECK(c.matches(when(8, 0, 1)));
  CHECK(c.matches(when(18, 0, 5)));
  CHECK_FALSE(c.matches(when(9, 0, 1)));
  CHECK_FALSE(c.matches(when(8, 0, 6)));
  REQUIRE(c.parse("0 12 * * 1,3,5"));
  CHECK(c.matches(when(12, 0, 3)));
  CHECK_FALSE(c.matches(when(12, 0, 2)));
  REQUIRE(c.parse("0 */6 * * *"));
  CHECK(c.matches(when(18, 0)));
  CHECK_FALSE(c.matches(when(19, 0)));
}

TEST_CASE("cron: both day fields restricted means either") {
  Cron c;
  REQUIRE(c.parse("0 12 1 * 0"));  // the 1st of each month, and every Sunday
  CHECK(c.matches(when(12, 0, 3, 1)));
  CHECK(c.matches(when(12, 0, 0, 14)));
  CHECK_FALSE(c.matches(when(12, 0, 3, 14)));
  REQUIRE(c.parse("0 12 1 6 *"));  // 1 June only
  CHECK(c.matches(when(12, 0, 3, 1, 6)));
  CHECK_FALSE(c.matches(when(12, 0, 3, 1, 7)));
}

TEST_CASE("cron: bad text is refused and the last good schedule stays") {
  Cron c;
  REQUIRE(c.parse("30 3 * * 0"));
  CHECK_FALSE(c.parse("0 12 * *"));
  CHECK(c.error() == "needs 5 fields: minute hour day-of-month month day-of-week");
  CHECK_FALSE(c.parse("0 24 * * *"));
  CHECK(c.error() == "bad hour \"24\"");
  CHECK_FALSE(c.parse("* 12 * * *"));
  CHECK(c.error() == "the minute must be a single number (at most one test an hour)");
  CHECK_FALSE(c.parse("0 12 * * mon"));
  CHECK_FALSE(c.parse("0 5-2 * * *"));
  CHECK_FALSE(c.parse("0 */0 * * *"));
  CHECK_FALSE(c.parse("0 1,,2 * * *"));
  CHECK(c.text() == "30 3 * * 0");
  CHECK(c.matches(when(3, 30, 0)));
  REQUIRE(c.parse("0 12 * * *"));
  CHECK(c.error().empty());
  CHECK_FALSE(c.matches(when(12, 0, 0, 1, 0)));  // nonsense times never match
}
