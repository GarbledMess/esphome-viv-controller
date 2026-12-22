#pragma once
// RLOG v2: compact, fixed-layout binary log files, for any number of values and relays. Plain
// C++/stdio, no ESP dependencies (tested on the host). Reads v1 files too.
//
// Designed for cheap reads, writes and searches on an SD card, not just size:
//
// * One file per UTC day, created once at full size (47 104 bytes for the default
//   configuration) and never grown. Writes overwrite in place, so the FAT and directory entry
//   are not rewritten as the day fills.
// * Fixed slots: the record for minute m of the day is always at
//       header_size + m * record_size
//   so finding any time is one seek; no scanning, no index.
// * record_size is a power of two and the header a whole number of 512-byte sectors, so a
//   record up to 512 bytes never straddles an SD sector.
// * The first sectors hold a running day summary (min/max of every value, relay on-minutes),
//   so searching across days reads only those.
// * Undated records (clock not yet set) go to undated.rlg, append-only.
//
// Layout (little-endian):
//   Summary sectors (summary_size bytes, a multiple of 512)
//     0   char[4]  "RLG2"
//     4   uint16   0 (v1: the counts as two bytes)
//     6   uint16   record_size   bytes per record (power of two)
//     8   uint16   interval_s    seconds per slot (60)
//     10  uint16   slots         1440 = slotted day file, 0 = append-only file
//     12  uint16   header_size   summary_size + the names' sectors
//     14  uint16   names_len     bytes of names
//     16  uint32   day           UTC days since 1970-01-01 (slotted files)
//     20  uint16   n_values      int16 values per record
//     22  uint16   n_relays
//     24  uint16   summary_size  where the names start
//     26  ...      reserved (0)
//     32  uint16   filled        slots holding a record
//     34  int16    min[n_values] (INT16_MIN = no data yet)
//         int16    max[n_values]
//         uint16   on_min[n_relays]  minutes each relay was on
//   Names (from summary_size): n_values + n_relays NUL-terminated UTF-8 names
//   Records from header_size:
//     uint32 time    unix seconds (UTC); 0 = empty slot;
//                    bit 31 set = seconds since boot (clock not set)
//     int16  v[n]    value x10; INT16_MIN = no reading
//     uint8  relays[relay_bytes]  bit i % 8 of byte i / 8 = relay i on (at least one byte)
//     padding to record_size (0)
//
// v1 ("RLG1") is the same with the counts as uint8 at 4 and 5 (60 values, 8 relays at most),
// one summary sector and the names in the second.

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace esphome::viv_core::rlog {

static constexpr uint16_t SECTOR = 512;
static constexpr uint16_t SLOTS = 1440;
static constexpr uint16_t INTERVAL_S = 60;
static constexpr uint16_t SUMMARY_OFFSET = 32;
static constexpr uint16_t NO_SLOT = 0xFFFF;
static constexpr int16_t NO_VALUE = INT16_MIN;
static constexpr uint32_t UPTIME_FLAG = 0x80000000u;
static constexpr size_t TIME_BYTES = 4;
static constexpr size_t MAX_NAME = 63;  ///< longer names are cut short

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

/// Bytes of relay bits in a record (at least one).
inline size_t relay_bytes(int n_relays) { return n_relays <= 8 ? 1 : (static_cast<size_t>(n_relays) + 7) / 8; }
/// Where value i starts in a record.
inline size_t value_at(int i) { return TIME_BYTES + 2 * static_cast<size_t>(i); }
/// Where the relay bits start in a record.
inline size_t relays_at(int n_values) { return value_at(n_values); }
inline bool relay_on(const uint8_t *rec, int n_values, int i) {
  return (rec[relays_at(n_values) + static_cast<size_t>(i) / 8] >> (i % 8)) & 1U;
}
inline void set_relay(uint8_t *rec, int n_values, int i) {
  rec[relays_at(n_values) + static_cast<size_t>(i) / 8] |= static_cast<uint8_t>(1U << (i % 8));
}

/// Smallest power of two (>= 8) holding a record with these counts.
uint16_t record_size_for(int n_values, int n_relays);

struct Layout {
  uint16_t n_values{0};
  uint16_t n_relays{0};
  uint16_t record_size{0};
  std::vector<std::string> names;  // n_values + n_relays
};

struct Info {
  int version{0};
  uint16_t n_values{0};
  uint16_t n_relays{0};
  uint16_t record_size{0};
  uint16_t interval_s{0};
  uint16_t slots{0};
  uint16_t header_size{0};
  uint16_t summary_size{0};
  uint32_t day{0};
  uint16_t filled{0};
  std::vector<int16_t> mn;
  std::vector<int16_t> mx;
  std::vector<uint16_t> on_min;
  std::vector<std::string> names;
};

/// False if the layout is too big for the format's 16-bit sizes (header over 64 kB, or a
/// record over 32 kB): a few hundred zones. Check before logging with it.
bool fits(const Layout &l);

/// Bytes of the summary sectors for a layout.
uint16_t summary_size_for(const Layout &l);
/// Header (summary + names, whole sectors) for a new file. day only used when slotted.
std::vector<uint8_t> build_header(const Layout &l, bool slotted, uint32_t day);

/// Parse a header. Returns false if not an RLOG v1 or v2 file.
bool read_info(FILE *f, Info &out, bool with_names);
/// The file has this layout's columns, by name (read_info with names).
bool same_columns(const Info &i, const Layout &l);
/// It was also written as a day file of this version, so records can be added to it.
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
