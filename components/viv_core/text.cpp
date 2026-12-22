#include "text.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>

namespace esphome::viv_core {

static const char *const SEPARATOR = "; ";

std::string format(const char *fmt, ...) {
  va_list args;
  va_start(args, fmt);
  // The analyser doesn't follow va_start on GCC's va_list: a known false positive.
  const int n = vsnprintf(nullptr, 0, fmt, args);  // NOLINT(clang-analyzer-valist.Uninitialized)
  va_end(args);
  if (n <= 0)
    return {};
  std::string out(static_cast<size_t>(n) + 1, '\0');
  va_start(args, fmt);
  vsnprintf(&out[0], out.size(), fmt, args);
  va_end(args);
  out.resize(static_cast<size_t>(n));
  return out;
}

std::string duration(uint32_t ms) {
  constexpr uint32_t MIN_MS = 60000;
  constexpr uint32_t HOUR_MS = 60 * MIN_MS;
  if (ms >= HOUR_MS && ms % HOUR_MS == 0)
    return format("%u h", static_cast<unsigned>(ms / HOUR_MS));
  if (ms >= MIN_MS && ms % MIN_MS == 0)
    return format("%u min", static_cast<unsigned>(ms / MIN_MS));
  return format("%u s", static_cast<unsigned>(ms / 1000));
}

std::string join(const std::vector<std::string> &items) {
  std::string out;
  for (const auto &item : items) {
    if (!out.empty())
      out += SEPARATOR;
    out += item;
  }
  return out;
}

namespace {
bool has_item(const std::string &list, const std::string &item) {
  return (SEPARATOR + list + SEPARATOR).find(SEPARATOR + item + SEPARATOR) != std::string::npos;
}
}  // namespace

std::string items_in(const std::string &list, const std::string &other, bool in) {
  std::vector<std::string> out;
  for (size_t pos = 0; pos < list.size();) {
    const size_t end = std::min(list.find(SEPARATOR, pos), list.size());
    const std::string item = list.substr(pos, end - pos);
    if (!item.empty() && has_item(other, item) == in)
      out.push_back(item);
    pos = end + 2;
  }
  return join(out);
}

}  // namespace esphome::viv_core
