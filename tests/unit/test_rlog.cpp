#include <doctest/doctest.h>

#include <cmath>

#include <cstdio>
#include <vector>

#include "rlog.h"

using namespace esphome::reptile_schedule::rlog;

TEST_CASE("rlog: value encoding") {
  CHECK(to_value(23.46f) == 235);
  CHECK(to_value(-0.04f) == 0);
  CHECK(to_value(-1.25f) == -13);
  CHECK(to_value(NAN) == NO_VALUE);
  CHECK(to_value(1e9f) == 32767);
  uint8_t b[4];
  put_u32(b, 0x12345678);
  CHECK(get_u32(b) == 0x12345678u);
  put_u16(b, 0xBEEF);
  CHECK(get_u16(b) == 0xBEEF);
  put_u16(b, static_cast<uint16_t>(-5));
  CHECK(get_i16(b) == -5);
}

TEST_CASE("rlog: record sizes are powers of two") {
  CHECK(record_size_for(0) == 8);
  CHECK(record_size_for(1) == 8);
  CHECK(record_size_for(10) == 32);
  CHECK(record_size_for(60) == 128);
}

TEST_CASE("rlog: day files") {
  CHECK(day_file(0) == "19700101.rlg");
  uint32_t day = 0;
  REQUIRE(parse_day("20261123", day));
  CHECK(day_file(day) == "20261123.rlg");
  REQUIRE(parse_day("20240229.rlg", day));
  int y = 0, m = 0, d = 0;
  civil(day, y, m, d);
  CHECK(y == 2024);
  CHECK(m == 2);
  CHECK(d == 29);
  CHECK_FALSE(parse_day("2026-11-23", day));
  CHECK_FALSE(parse_day("20261332", day));
}

TEST_CASE("rlog: a slotted day file round trip, with its summary") {
  Layout l;
  l.n_values = 2;
  l.n_relays = 1;
  l.record_size = record_size_for(2);
  l.names = {"Zone 1 temperature", "Zone 1 target", "SCRAM"};
  FILE *f = tmpfile();
  REQUIRE(f != nullptr);
  REQUIRE(create_slotted(f, l, 20000));

  std::vector<uint8_t> recs(2 * l.record_size, 0);
  const uint16_t slots[2] = {600, 601};
  for (int i = 0; i < 2; i++) {
    uint8_t *r = recs.data() + i * l.record_size;
    put_u32(r, 20000u * 86400u + slots[i] * 60u);
    put_u16(r + 4, static_cast<uint16_t>(to_value(30.0f + static_cast<float>(i))));
    put_u16(r + 6, static_cast<uint16_t>(to_value(31.0f)));
    r[8] = 1;
  }
  REQUIRE(write_slots(f, l, slots, recs.data(), 2));

  Info info;
  rewind(f);
  REQUIRE(read_info(f, info, true));
  CHECK(matches(info, l));
  CHECK(info.slots == SLOTS);
  CHECK(info.day == 20000);
  CHECK(info.filled == 2);
  CHECK(info.mn[0] == 300);
  CHECK(info.mx[0] == 310);
  CHECK(info.on_min[0] == 2);
  CHECK(info.names == l.names);
  fclose(f);
}

TEST_CASE("rlog: not an rlog file") {
  FILE *f = tmpfile();
  REQUIRE(f != nullptr);
  fputs("hello", f);
  rewind(f);
  Info info;
  CHECK_FALSE(read_info(f, info, true));
  fclose(f);
}
