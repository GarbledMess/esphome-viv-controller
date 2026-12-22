#include <doctest/doctest.h>

#include <cmath>

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

#include "rlog.h"

using namespace esphome::viv_core::rlog;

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
  CHECK(record_size_for(0, 0) == 8);
  CHECK(record_size_for(1, 1) == 8);
  CHECK(record_size_for(10, 8) == 32);
  CHECK(record_size_for(60, 8) == 128);
  CHECK(record_size_for(61, 9) == 128);   // 4 + 122 + 2 relay bytes = 128
  CHECK(record_size_for(61, 17) == 256);  // a third relay byte makes it 129
  CHECK(record_size_for(300, 20) == 1024);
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
  l.record_size = record_size_for(2, 1);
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
  Layout other = l;  // a zone swapped for another: as many columns, but not the same ones
  other.names[0] = "Another zone temperature";
  CHECK_FALSE(matches(info, other));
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

TEST_CASE("rlog: any number of values and relays (v2)") {
  Layout l;
  l.n_values = 300;
  l.n_relays = 20;
  l.record_size = record_size_for(l.n_values, l.n_relays);
  for (int i = 0; i < l.n_values + l.n_relays; i++)
    l.names.push_back("name " + std::to_string(i));
  FILE *f = tmpfile();
  REQUIRE(f != nullptr);
  REQUIRE(create_slotted(f, l, 20000));
  std::vector<uint8_t> rec(l.record_size, 0);
  put_u32(rec.data(), 20000u * 86400u + 60u);
  put_u16(rec.data() + value_at(299), static_cast<uint16_t>(to_value(42.5f)));
  set_relay(rec.data(), l.n_values, 19);
  const uint16_t slot = 1;
  REQUIRE(write_slots(f, l, &slot, rec.data(), 1));

  Info info;
  REQUIRE(read_info(f, info, true));
  CHECK(info.version == 2);
  CHECK(matches(info, l));
  CHECK(info.header_size % SECTOR == 0);
  CHECK(info.header_size > 2 * SECTOR);  // the summary and names each take more than a sector
  CHECK(info.mx[299] == 425);
  CHECK(info.on_min[19] == 1);
  CHECK(info.on_min[0] == 0);
  CHECK(info.names == l.names);
  std::vector<uint8_t> back(l.record_size);
  REQUIRE(fseek(f, info.header_size + l.record_size, SEEK_SET) == 0);
  REQUIRE(fread(back.data(), 1, back.size(), f) == back.size());
  CHECK(relay_on(back.data(), l.n_values, 19));
  CHECK_FALSE(relay_on(back.data(), l.n_values, 18));
  fclose(f);
}

TEST_CASE("rlog: layouts too big for the format are refused") {
  Layout l;
  l.n_values = 300;
  l.n_relays = 20;
  l.names.assign(320, std::string(40, 'x'));
  CHECK(fits(l));
  l.n_values = 16400;  // records over 32 kB
  l.names.assign(1, "x");
  CHECK_FALSE(fits(l));
  l.n_values = 300;
  l.names.assign(1700, std::string(40, 'x'));  // names over 64 kB
  CHECK_FALSE(fits(l));
}

TEST_CASE("rlog: v1 files still read, and are never appended to") {
  // A v1 header by hand: counts as bytes, one summary sector, names in the second.
  std::vector<uint8_t> h(2 * SECTOR, 0);
  std::copy_n("RLG1", 4, h.begin());
  h[4] = 1;  // values
  h[5] = 1;  // relays
  put_u16(h.data() + 6, 8);
  put_u16(h.data() + 8, INTERVAL_S);
  put_u16(h.data() + 10, SLOTS);
  put_u16(h.data() + 12, 2 * SECTOR);
  const std::string names("Zone 1 temperature\0SCRAM\0", 25);
  put_u16(h.data() + 14, static_cast<uint16_t>(names.size()));
  std::copy(names.begin(), names.end(), h.begin() + SECTOR);
  put_u16(h.data() + SUMMARY_OFFSET + 2, 250);  // min
  put_u16(h.data() + SUMMARY_OFFSET + 4, 310);  // max
  put_u16(h.data() + SUMMARY_OFFSET + 6, 7);    // relay on-minutes
  FILE *f = tmpfile();
  REQUIRE(f != nullptr);
  REQUIRE(fwrite(h.data(), 1, h.size(), f) == h.size());
  Info info;
  REQUIRE(read_info(f, info, true));
  CHECK(info.version == 1);
  CHECK(info.mx[0] == 310);
  CHECK(info.on_min[0] == 7);
  CHECK(info.names == std::vector<std::string>{"Zone 1 temperature", "SCRAM"});
  Layout same;
  same.n_values = 1;
  same.n_relays = 1;
  same.record_size = 8;
  same.names = info.names;
  CHECK_FALSE(matches(info, same));  // a new v2 file is started instead
  fclose(f);
}
