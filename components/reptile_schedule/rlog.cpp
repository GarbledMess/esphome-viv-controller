#include "rlog.h"

#include <algorithm>
#include <cstring>

namespace esphome {
namespace reptile_schedule {
namespace rlog {

uint16_t record_size_for(int n_values) {
  const int raw = 4 + 2 * n_values + 1;
  int s = 8;
  while (s < raw)
    s *= 2;
  return static_cast<uint16_t>(s);
}

std::vector<uint8_t> build_header(const Layout &l, bool slotted, uint32_t day) {
  std::vector<uint8_t> h(HEADER_SIZE, 0);
  uint8_t *p = h.data();
  static const char MAGIC[4] = {'R', 'L', 'G', '1'};
  std::copy(MAGIC, MAGIC + 4, p);
  p[4] = l.n_values;
  p[5] = l.n_relays;
  put_u16(p + 6, l.record_size);
  put_u16(p + 8, INTERVAL_S);
  put_u16(p + 10, slotted ? SLOTS : 0);
  put_u16(p + 12, HEADER_SIZE);
  put_u32(p + 16, slotted ? day : 0);
  // Summary: filled = 0, min/max = "no data"
  uint8_t *s = p + SUMMARY_OFFSET + 2;
  for (int i = 0; i < 2 * l.n_values; i++, s += 2)
    put_u16(s, (uint16_t) NO_VALUE);
  // Names in sector 1, truncated to fit
  size_t pos = 0;
  for (const auto &n : l.names) {
    const size_t len = std::min(n.size(), (size_t) 63);
    if (pos + len + 1 > SECTOR)
      break;
    std::copy(n.data(), n.data() + len, p + SECTOR + pos);
    pos += len + 1;  // NUL already present
  }
  put_u16(p + 14, (uint16_t) pos);
  return h;
}

bool read_info(FILE *f, Info &out, bool with_names) {
  uint8_t b[SECTOR];
  if (fseek(f, 0, SEEK_SET) != 0 || fread(b, 1, SECTOR, f) != SECTOR)
    return false;
  if (memcmp(b, "RLG1", 4) != 0)
    return false;
  out.n_values = b[4];
  out.n_relays = b[5];
  out.record_size = get_u16(b + 6);
  out.interval_s = get_u16(b + 8);
  out.slots = get_u16(b + 10);
  out.header_size = get_u16(b + 12);
  out.day = get_u32(b + 16);
  if (out.n_values > MAX_VALUES || out.n_relays > MAX_RELAYS || out.record_size < 4 + 2 * out.n_values + 1 ||
      out.record_size > RECORD_MAX || out.header_size < HEADER_SIZE)
    return false;
  const uint8_t *s = b + SUMMARY_OFFSET;
  out.filled = get_u16(s);
  s += 2;
  for (int i = 0; i < out.n_values; i++, s += 2)
    out.mn[i] = get_i16(s);
  for (int i = 0; i < out.n_values; i++, s += 2)
    out.mx[i] = get_i16(s);
  for (int i = 0; i < out.n_relays; i++, s += 2)
    out.on_min[i] = get_u16(s);
  out.names.clear();
  if (with_names) {
    const uint16_t names_len = get_u16(b + 14);
    if (fread(b, 1, SECTOR, f) != SECTOR)
      return false;
    size_t pos = 0;
    while (pos < names_len && pos < SECTOR && out.names.size() < (size_t) (out.n_values + out.n_relays)) {
      const char *c = (const char *) b + pos;
      const size_t len = strnlen(c, SECTOR - pos);
      out.names.emplace_back(c, len);
      pos += len + 1;
    }
    while (out.names.size() < (size_t) (out.n_values + out.n_relays))
      out.names.push_back("value " + std::to_string(out.names.size() + 1));
  }
  return true;
}

bool matches(const Info &i, const Layout &l) {
  return i.n_values == l.n_values && i.n_relays == l.n_relays && i.record_size == l.record_size && i.slots == SLOTS &&
         i.header_size == HEADER_SIZE;
}

bool create_slotted(FILE *f, const Layout &l, uint32_t day) {
  const auto h = build_header(l, true, day);
  if (fwrite(h.data(), 1, h.size(), f) != h.size())
    return false;
  static const uint8_t zeros[SECTOR] = {0};
  size_t left = (size_t) SLOTS * l.record_size;
  while (left > 0) {
    const size_t n = left < SECTOR ? left : SECTOR;
    if (fwrite(zeros, 1, n, f) != n)
      return false;
    left -= n;
  }
  return fflush(f) == 0;
}

bool write_slots(FILE *f, const Layout &l, const uint16_t *slots, const uint8_t *recs, int n) {
  uint8_t sum[SECTOR];
  if (fseek(f, 0, SEEK_SET) != 0 || fread(sum, 1, SECTOR, f) != SECTOR)
    return false;
  uint8_t *s = sum + SUMMARY_OFFSET;
  uint16_t filled = get_u16(s);
  const size_t nv2 = 2 * static_cast<size_t>(l.n_values);
  uint8_t *mn = s + 2, *mx = mn + nv2, *on = mx + nv2;

  for (int k = 0; k < n; k++) {
    if (slots[k] >= SLOTS)
      continue;
    const uint8_t *r = recs + (size_t) k * l.record_size;
    const long off = (long) HEADER_SIZE + (long) slots[k] * l.record_size;
    uint8_t old[4];
    if (fseek(f, off, SEEK_SET) != 0 || fread(old, 1, 4, f) != 4)
      return false;
    const bool was_empty = get_u32(old) == 0;
    if (fseek(f, off, SEEK_SET) != 0 || fwrite(r, 1, l.record_size, f) != l.record_size)
      return false;
    // Summary
    for (int i = 0; i < l.n_values; i++) {
      const int16_t v = get_i16(r + 4 + 2 * static_cast<size_t>(i));
      if (v == NO_VALUE)
        continue;
      const int16_t a = get_i16(mn + 2 * static_cast<size_t>(i)), b = get_i16(mx + 2 * static_cast<size_t>(i));
      if (a == NO_VALUE || v < a)
        put_u16(mn + 2 * static_cast<size_t>(i), (uint16_t) v);
      if (b == NO_VALUE || v > b)
        put_u16(mx + 2 * static_cast<size_t>(i), (uint16_t) v);
    }
    if (was_empty) {
      filled++;
      const uint8_t bits = r[4 + nv2];
      for (int i = 0; i < l.n_relays; i++)
        if (bits & (1 << i))
          put_u16(on + 2 * static_cast<size_t>(i), get_u16(on + 2 * static_cast<size_t>(i)) + 1);
    }
  }
  put_u16(s, filled);
  if (fseek(f, 0, SEEK_SET) != 0 || fwrite(sum, 1, SECTOR, f) != SECTOR)
    return false;
  return fflush(f) == 0;
}

// Howard Hinnant's civil-from-days / days-from-civil.
void civil(uint32_t day, int &y, int &m, int &d) {
  const long z = (long) day + 719468;
  const long era = z / 146097;
  const unsigned doe = (unsigned) (z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = (int) (doy - (153 * mp + 2) / 5 + 1);
  m = (int) (mp < 10 ? mp + 3 : mp - 9);
  y = (int) (yoe + era * 400 + (m <= 2 ? 1 : 0));
}

static long days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const long era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned) (y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (long) doe - 719468;
}

std::string day_file(uint32_t day) {
  int y, m, d;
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
  const int y = std::stoi(s.substr(0, 4)), m = std::stoi(s.substr(4, 2)), d = std::stoi(s.substr(6, 2));
  if (y < 2000 || y > 2200 || m < 1 || m > 12 || d < 1 || d > 31)
    return false;
  const long n = days_from_civil(y, m, d);
  int yy, mm, dd;
  civil((uint32_t) n, yy, mm, dd);
  if (yy != y || mm != m || dd != d)
    return false;
  day = (uint32_t) n;
  return true;
}

}  // namespace rlog
}  // namespace reptile_schedule
}  // namespace esphome
