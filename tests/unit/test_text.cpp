#include <doctest/doctest.h>

#include "text.h"

using namespace esphome::viv_control;

TEST_CASE("format") {
  CHECK(format("Zone %d at %.1f C", 2, 31.25f) == "Zone 2 at 31.2 C");
  CHECK(format("%s", "") == "");
  const std::string long_text(500, 'x');
  CHECK(format("%s!", long_text.c_str()).size() == 501);
}

TEST_CASE("join") {
  CHECK(join({}) == "");
  CHECK(join({"a"}) == "a");
  CHECK(join({"a", "b", "c"}) == "a; b; c");
}

TEST_CASE("has_new_item") {
  CHECK_FALSE(has_new_item("", ""));
  CHECK(has_new_item("a", ""));
  CHECK_FALSE(has_new_item("a; b", "b; a"));
  CHECK(has_new_item("a; c", "a; b"));
  CHECK_FALSE(has_new_item("a", "a; b"));
}

TEST_CASE("duration") {
  CHECK(duration(5 * 60000) == "5 min");
  CHECK(duration(3600000) == "1 h");
  CHECK(duration(90000) == "90 s");
  CHECK(duration(40000) == "40 s");
}
