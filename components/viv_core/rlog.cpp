#include "rlog.h"

#include <algorithm>
#include <cstring>

namespace esphome::viv_core::rlog {

namespace {

constexpr size_t V1_MAX_VALUES = 60;
constexpr size_t V1_MAX_RELAYS = 8;

size_t whole_sectors(size_t bytes) { return std::max<size_t>(1, (bytes + SECTOR - 1) / SECTOR) * SECTOR; }

size_t summary_bytes(int n_values, int n_relays) {
  return SUMMARY_OFFSET + 2 + 4 * static_cast<size_t>(n_values) + 2 * static_cast<size_t>(n_relays);
}

/// The names, each NUL-terminated and cut to MAX_NAME characters.
std::vector<uint8_t> pack_names(const std::vector<std::string> &names) {
  std::vector<uint8_t> out;
  for (const auto &n : names) {
    const size_t len = std::min(n.size(), MAX_NAME);
    out.insert(out.end(), n.begin(), n.begin() + static_cast<long>(len));
    out.push_back(0);
  }
  return out;
}

/// Version and counts from the first sector; false if it isn't an RLOG file.
bool read_counts(const uint8_t *b, Info &out) {
  if (memcmp(b, "RLG2", 4) == 0) {
    out.version = 2;
    out.n_values = get_u16(b + 20);
    out.n_relays = get_u16(b + 22);
    out.summary_size = get_u16(b + 24);
  } else if (memcmp(b, "RLG1", 4) == 0) {
    out.version = 1;
    out.n_values = b[4];
    out.n_relays = b[5];
    out.summary_size = SECTOR;
    if (out.n_values > V1_MAX_VALUES || out.n_relays > V1_MAX_RELAYS)
      return false;
  } else {
    return false;
  }
  return out.summary_size >= summary_bytes(out.n_values, out.n_relays);
}

/// The summary (and the counts before it) from the start of the file.
bool read_summary(FILE *f, Info &out) {
  uint8_t first[SECTOR];
  if (fseek(f, 0, SEEK_SET) != 0 || fread(first, 1, SECTOR, f) != SECTOR || !read_counts(first, out))
    return false;
  std::vector<uint8_t> b(out.summary_size);
  if (fseek(f, 0, SEEK_SET) != 0 || fread(b.data(), 1, b.size(), f) != b.size())
    return false;
  out.record_size = get_u16(b.data() + 6);
  out.interval_s = get_u16(b.data() + 8);
  out.slots = get_u16(b.data() + 10);
  out.header_size = get_u16(b.data() + 12);
  out.day = get_u32(b.data() + 16);
  const size_t needed = relays_at(out.n_values) + relay_bytes(out.n_relays);
  if (out.record_size < needed || out.header_size < out.summary_size + SECTOR)
    return false;
  const uint8_t *s = b.data() + SUMMARY_OFFSET;
  out.filled = get_u16(s);
  s += 2;
  out.mn.resize(out.n_values);
  out.mx.resize(out.n_values);
  out.on_min.resize(out.n_relays);
  for (auto &v : out.mn) {
    v = get_i16(s);
    s += 2;
  }
  for (auto &v : out.mx) {
    v = get_i16(s);
    s += 2;
  }
  for (auto &v : out.on_min) {
    v = get_u16(s);
    s += 2;
  }
  return true;
}

bool read_names(FILE *f, Info &out, uint16_t names_len) {
  std::vector<uint8_t> b(names_len);
  if (fseek(f, out.summary_size, SEEK_SET) != 0 || fread(b.data(), 1, b.size(), f) != b.size())
    return false;
  const size_t wanted = static_cast<size_t>(out.n_values) + out.n_relays;
  for (size_t pos = 0; pos < b.size() && out.names.size() < wanted;) {
    const char *c = reinterpret_cast<const char *>(b.data()) + pos;
    const size_t len = strnlen(c, b.size() - pos);
    out.names.emplace_back(c, len);
    pos += len + 1;
  }
  while (out.names.size() < wanted)
    out.names.push_back("value " + std::to_string(out.names.size() + 1));
  return true;
}

}  // namespace

uint16_t record_size_for(int n_values, int n_relays) {
  const size_t raw = relays_at(n_values) + relay_bytes(n_relays);
  size_t s = 8;
  while (s < raw)
    s *= 2;
  return static_cast<uint16_t>(s);
}

bool fits(const Layout &l) {
  const size_t record = relays_at(l.n_values) + relay_bytes(l.n_relays);
  const size_t header =
      whole_sectors(summary_bytes(l.n_values, l.n_relays)) + whole_sectors(pack_names(l.names).size());
  return record <= 0x8000 && header <= 0xFFFF;
}

uint16_t summary_size_for(const Layout &l) {
  return static_cast<uint16_t>(whole_sectors(summary_bytes(l.n_values, l.n_relays)));
}

std::vector<uint8_t> build_header(const Layout &l, bool slotted, uint32_t day) {
  const std::vector<uint8_t> names = pack_names(l.names);
  const size_t summary = summary_size_for(l);
  std::vector<uint8_t> h(summary + whole_sectors(names.size()), 0);
  uint8_t *p = h.data();
  static const char MAGIC[4] = {'R', 'L', 'G', '2'};
  std::copy(MAGIC, MAGIC + 4, p);
  put_u16(p + 6, l.record_size);
  put_u16(p + 8, INTERVAL_S);
  put_u16(p + 10, slotted ? SLOTS : 0);
  put_u16(p + 12, static_cast<uint16_t>(h.size()));
  put_u16(p + 14, static_cast<uint16_t>(names.size()));
  put_u32(p + 16, slotted ? day : 0);
  put_u16(p + 20, l.n_values);
  put_u16(p + 22, l.n_relays);
  put_u16(p + 24, static_cast<uint16_t>(summary));
  // Summary: filled = 0, min/max = "no data"
  uint8_t *s = p + SUMMARY_OFFSET + 2;
  for (int i = 0; i < 2 * l.n_values; i++, s += 2)
    put_u16(s, static_cast<uint16_t>(NO_VALUE));
  std::copy(names.begin(), names.end(), p + summary);
  return h;
}

bool read_info(FILE *f, Info &out, bool with_names) {
  out = Info();
  if (!read_summary(f, out))
    return false;
  if (!with_names)
    return true;
  uint8_t first[16];
  if (fseek(f, 0, SEEK_SET) != 0 || fread(first, 1, sizeof(first), f) != sizeof(first))
    return false;
  return read_names(f, out, get_u16(first + 14));
}

bool same_columns(const Info &i, const Layout &l) {
  return i.version == 2 && i.n_values == l.n_values && i.n_relays == l.n_relays && i.record_size == l.record_size &&
         pack_names(i.names) == pack_names(l.names);
}

bool matches(const Info &i, const Layout &l) {
  return same_columns(i, l) && i.slots == SLOTS && i.header_size == build_header(l, true, 0).size();
}

bool create_slotted(FILE *f, const Layout &l, uint32_t day) {
  const auto h = build_header(l, true, day);
  if (fwrite(h.data(), 1, h.size(), f) != h.size())
    return false;
  static const uint8_t zeros[SECTOR] = {0};
  size_t left = static_cast<size_t>(SLOTS) * l.record_size;
  while (left > 0) {
    const size_t n = left < SECTOR ? left : SECTOR;
    if (fwrite(zeros, 1, n, f) != n)
      return false;
    left -= n;
  }
  return fflush(f) == 0;
}

namespace {

/// Folds one record into the day summary: min/max of every value, and (for a slot written for
/// the first time) the relays' on-minutes.
void add_to_summary(const Layout &l, const uint8_t *r, bool was_empty, uint8_t *mn, uint8_t *mx, uint8_t *on) {
  for (size_t i = 0; i < l.n_values; i++) {
    const int16_t v = get_i16(r + value_at(static_cast<int>(i)));
    if (v == NO_VALUE)
      continue;
    const int16_t lo = get_i16(mn + 2 * i);
    const int16_t hi = get_i16(mx + 2 * i);
    if (lo == NO_VALUE || v < lo)
      put_u16(mn + 2 * i, static_cast<uint16_t>(v));
    if (hi == NO_VALUE || v > hi)
      put_u16(mx + 2 * i, static_cast<uint16_t>(v));
  }
  if (!was_empty)
    return;
  for (int i = 0; i < l.n_relays; i++) {
    uint8_t *count = on + 2 * static_cast<size_t>(i);
    if (relay_on(r, l.n_values, i))
      put_u16(count, static_cast<uint16_t>(get_u16(count) + 1));
  }
}

/// Writes one record into its slot; `was_empty` says whether the slot held nothing before.
bool write_slot(FILE *f, const Layout &l, long header, uint16_t slot, const uint8_t *r, bool &was_empty) {
  const long off = header + static_cast<long>(slot) * l.record_size;
  uint8_t old[TIME_BYTES];
  if (fseek(f, off, SEEK_SET) != 0 || fread(old, 1, TIME_BYTES, f) != TIME_BYTES)
    return false;
  was_empty = get_u32(old) == 0;
  return fseek(f, off, SEEK_SET) == 0 && fwrite(r, 1, l.record_size, f) == l.record_size;
}

}  // namespace

bool write_slots(FILE *f, const Layout &l, const uint16_t *slots, const uint8_t *recs, int n) {
  std::vector<uint8_t> sum(summary_size_for(l));
  if (fseek(f, 0, SEEK_SET) != 0 || fread(sum.data(), 1, sum.size(), f) != sum.size())
    return false;
  const long header = get_u16(sum.data() + 12);
  uint8_t *s = sum.data() + SUMMARY_OFFSET;
  uint16_t filled = get_u16(s);
  const size_t nv2 = 2 * static_cast<size_t>(l.n_values);
  uint8_t *mn = s + 2;
  uint8_t *mx = mn + nv2;
  uint8_t *on = mx + nv2;
  for (int k = 0; k < n; k++) {
    if (slots[k] >= SLOTS)
      continue;
    const uint8_t *r = recs + static_cast<size_t>(k) * l.record_size;
    bool was_empty = false;
    if (!write_slot(f, l, header, slots[k], r, was_empty))
      return false;
    add_to_summary(l, r, was_empty, mn, mx, on);
    if (was_empty)
      filled++;
  }
  put_u16(s, filled);
  if (fseek(f, 0, SEEK_SET) != 0 || fwrite(sum.data(), 1, sum.size(), f) != sum.size())
    return false;
  return fflush(f) == 0;
}

// Howard Hinnant's civil-from-days / days-from-civil.
void civil(uint32_t day, int &y, int &m, int &d) {
  const long z = static_cast<long>(day) + 719468;
  const long era = z / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  m = static_cast<int>(mp < 10 ? mp + 3 : mp - 9);
  y = static_cast<int>(yoe + era * 400 + (m <= 2 ? 1 : 0));
}

static long days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<long>(doe) - 719468;
}

std::string day_file(uint32_t day) {
  int y = 0;
  int m = 0;
  int d = 0;
  civil(day, y, m, d);
  char b[16];
  snprintf(b, sizeof(b), "%04d%02d%02d.rlg", y, m, d);
  return b;
}

bool parse_day(const std::string &s, uint32_t &day) {
  if (s.size() < 8)
    return false;
  for (int i = 0; i < 8; i++)
    if (s[i] < '0' || s[i] > '9')
      return false;
  const int y = std::stoi(s.substr(0, 4));
  const int m = std::stoi(s.substr(4, 2));
  const int d = std::stoi(s.substr(6, 2));
  if (y < 2000 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31)
    return false;
  const long n = days_from_civil(y, m, d);
  int yy = 0;
  int mm = 0;
  int dd = 0;
  civil(static_cast<uint32_t>(n), yy, mm, dd);
  if (yy != y || mm != m || dd != d)
    return false;
  day = static_cast<uint32_t>(n);
  return true;
}

}  // namespace esphome::viv_core::rlog
