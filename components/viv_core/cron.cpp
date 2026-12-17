#include "cron.h"

#include <cstdlib>
#include <sstream>
#include <vector>

namespace esphome::viv_core {

namespace {

struct Field {
  const char *name;
  int lo;
  int hi;
};

constexpr Field FIELDS[5] = {
    {"minute", 0, 59}, {"hour", 0, 23}, {"day of month", 1, 31}, {"month", 1, 12}, {"day of week", 0, 7}};

/// A whole non-negative number, or -1.
int number(const std::string &s) {
  if (s.empty() || s.size() > 2)
    return -1;
  for (const char c : s) {
    if (c < '0' || c > '9')
      return -1;
  }
  return std::atoi(s.c_str());
}

std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> out;
  std::string part;
  std::istringstream in(s);
  while (std::getline(in, part, sep))
    out.push_back(part);
  if (!s.empty() && s.back() == sep)
    out.emplace_back();
  return out;
}

/// One comma-separated item ("*", "5", "1-5", "*/15", "8-18/2"): sets its values in `bits`.
bool parse_item(const std::string &item, const Field &f, std::vector<bool> &bits) {
  std::string range = item;
  int step = 1;
  const size_t slash = item.find('/');
  if (slash != std::string::npos) {
    range = item.substr(0, slash);
    step = number(item.substr(slash + 1));
    if (step < 1)
      return false;
  }
  int a = f.lo;
  int b = f.hi;
  if (range != "*") {
    const size_t dash = range.find('-');
    a = number(range.substr(0, dash));
    b = dash == std::string::npos ? (slash == std::string::npos ? a : f.hi) : number(range.substr(dash + 1));
  }
  if (a < f.lo || b > f.hi || a > b)
    return false;
  for (int v = a; v <= b; v += step)
    bits[static_cast<size_t>(v)] = true;
  return true;
}

bool parse_field(const std::string &text, const Field &f, std::vector<bool> &bits) {
  bits.assign(static_cast<size_t>(f.hi) + 1, false);
  for (const std::string &item : split(text, ',')) {
    if (!parse_item(item, f, bits))
      return false;
  }
  return true;
}

template <size_t N>
std::bitset<N> to_bits(const std::vector<bool> &v) {
  std::bitset<N> b;
  for (size_t i = 0; i < v.size() && i < N; i++)
    b[i] = v[i];
  return b;
}

}  // namespace

bool Cron::parse(const std::string &text) {
  std::vector<std::string> parts;
  std::istringstream in(text);
  std::string word;
  while (in >> word)
    parts.push_back(word);
  if (parts.size() != 5) {
    this->error_ = "needs 5 fields: minute hour day-of-month month day-of-week";
    return false;
  }
  std::vector<bool> bits[5];
  for (int i = 0; i < 5; i++) {
    if (!parse_field(parts[i], FIELDS[i], bits[i])) {
      this->error_ = std::string("bad ") + FIELDS[i].name + " \"" + parts[i] + "\"";
      return false;
    }
  }
  if (number(parts[0]) < 0) {
    this->error_ = "the minute must be a single number (at most one test an hour)";
    return false;
  }
  bits[4][0] = bits[4][0] || bits[4][7];  // 7 is Sunday too
  this->minute_ = to_bits<60>(bits[0]);
  this->hour_ = to_bits<24>(bits[1]);
  this->dom_ = to_bits<32>(bits[2]);
  this->month_ = to_bits<13>(bits[3]);
  this->dow_ = to_bits<8>(bits[4]);
  this->dom_any_ = parts[2] == "*";
  this->dow_any_ = parts[4] == "*";
  this->text_ = text;
  this->error_.clear();
  return true;
}

bool Cron::matches(const CalendarTime &t) const {
  if (t.minute < 0 || t.minute > 59 || t.hour < 0 || t.hour > 23 || t.day_of_month < 1 || t.day_of_month > 31 ||
      t.month < 1 || t.month > 12 || t.day_of_week < 0 || t.day_of_week > 6)
    return false;
  if (!this->minute_[t.minute] || !this->hour_[t.hour] || !this->month_[t.month])
    return false;
  const bool dom = this->dom_[t.day_of_month];
  const bool dow = this->dow_[t.day_of_week];
  if (!this->dom_any_ && !this->dow_any_)
    return dom || dow;
  return dom && dow;
}

}  // namespace esphome::viv_core
