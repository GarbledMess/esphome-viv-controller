#pragma once
// RLOG v1: compact, fixed-layout binary log files. Plain C++/stdio, no ESP
// dependencies (tested on the host).
//
// Designed for cheap reads, writes and searches on an SD card, not just size:
//
// * One file per UTC day, created once at full size (47 104 bytes for the
//   default configuration) and never grown. Writes overwrite in place, so the
//   FAT and directory entry are not rewritten as the day fills.
// * Fixed slots: the record for minute m of the day is always at
//       header_size + m * record_size
//   so finding any time is one seek; no scanning, no index.
// * record_size is a power of two and the header is two 512-byte sectors, so
//   a record never straddles an SD sector: one record = one sector read.
// * Sector 0 holds a running day summary (min/max of every value, relay
//   on-minutes), so searching across days reads one sector per day.
// * Undated records (clock not yet set) go to undated.rlg, append-only.
//
// Layout (little-endian):
//   Sector 0 (512 bytes)
//     0   char[4]  "RLG1"
//     4   uint8    n_values      int16 values per record
//     5   uint8    n_relays      bits used in the relay byte
//     6   uint16   record_size   bytes per record (power of two)
//     8   uint16   interval_s    seconds per slot (60)
//     10  uint16   slots         1440 = slotted day file, 0 = append-only file
//     12  uint16   header_size   1024
//     14  uint16   names_len     bytes used in sector 1
//     16  uint32   day           UTC days since 1970-01-01 (slotted files)
//     20  ...      reserved (0)
//     32  uint16   filled        slots holding a record
//     34  int16    min[n_values] (INT16_MIN = no data yet)
//         int16    max[n_values]
//         uint16   on_min[n_relays]  minutes each relay was on
//   Sector 1 (512 bytes): n_values + n_relays NUL-terminated UTF-8 names
//   Records from offset 1024:
//     uint32 time    unix seconds (UTC); 0 = empty slot;
//                    bit 31 set = seconds since boot (clock not set)
//     int16  v[n]    value x10; INT16_MIN = no reading
//     uint8  relays  bit i = relay i on
//     padding to record_size (0)

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace esphome::viv_core::rlog {

static constexpr uint16_t SECTOR = 512;
static constexpr uint16_t HEADER_SIZE = 1024;
static constexpr uint16_t SLOTS = 1440;
static constexpr uint16_t INTERVAL_S = 60;
static constexpr uint16_t SUMMARY_OFFSET = 32;
static constexpr uint16_t NO_SLOT = 0xFFFF;
static constexpr int16_t NO_VALUE = INT16_MIN;
static constexpr uint32_t UPTIME_FLAG = 0x80000000u;
static constexpr int MAX_VALUES = 60;  // keeps record_size <= 128
static constexpr int MAX_RELAYS = 8;
static constexpr size_t RECORD_MAX = 128;

inline uint16_t get_u16(const uint8_t *p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
inline int16_t get_i16(const uint8_t *p) { return static_cast<int16_t>(get_u16(p)); }
inline uint32_t get_u32(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
inline void put_u16(uint8_t *p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFF);
  p[1] = static_cast<uint8_t>(v >> 8);
}
inline void put_u32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = (v >> (8 * i)) & 0xFF;
}
inline int16_t to_value(float v) {
  if (v != v)  // NaN
    return NO_VALUE;
  float s = v * 10.0f;
  if (s > 32767.0f)
    s = 32767.0f;
  if (s < -32767.0f)
    s = -32767.0f;
  return static_cast<int16_t>(s < 0 ? s - 0.5f : s + 0.5f);
}

/// Smallest power of two (>= 8) holding a record with n values.
uint16_t record_size_for(int n_values);

struct Layout {
  uint8_t n_values{0};
  uint8_t n_relays{0};
  uint16_t record_size{0};
  std::vector<std::string> names;  // n_values + n_relays
};

struct Info {
  uint8_t n_values{0};
  uint8_t n_relays{0};
  uint16_t record_size{0};
  uint16_t interval_s{0};
  uint16_t slots{0};
  uint16_t header_size{0};
  uint32_t day{0};
  uint16_t filled{0};
  int16_t mn[MAX_VALUES]{};
  int16_t mx[MAX_VALUES]{};
  uint16_t on_min[MAX_RELAYS]{};
  std::vector<std::string> names;
};

/// Header (HEADER_SIZE bytes) for a new file. day only used when slotted.
std::vector<uint8_t> build_header(const Layout &l, bool slotted, uint32_t day);

/// Parse a header. Returns false if not an RLOG v1 file.
bool read_info(FILE *f, Info &out, bool with_names);
bool matches(const Info &i, const Layout &l);

/// Create a full-size slotted day file (header + empty slots) in an empty
/// file opened "w+b".
bool create_slotted(FILE *f, const Layout &l, uint32_t day);

/// Write n records into their slots and update the day summary.
/// recs holds n * record_size bytes. File opened "r+b".
bool write_slots(FILE *f, const Layout &l, const uint16_t *slots, const uint8_t *recs, int n);

/// File name for a UTC day number: "YYYYMMDD.rlg".
std::string day_file(uint32_t day);
/// Parse "YYYYMMDD" (or "YYYYMMDD.rlg"); returns false if invalid.
bool parse_day(const std::string &s, uint32_t &day);
/// Civil date for a day number.
void civil(uint32_t day, int &y, int &m, int &d);

}  // namespace esphome::viv_core::rlog
