#include "text.h"

#include <cstdarg>
#include <cstdio>

namespace esphome {
namespace viv_control {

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

bool has_new_item(const std::string &current, const std::string &seen) {
  size_t pos = 0;
  while (pos < current.size()) {
    const size_t end = current.find(SEPARATOR, pos);
    const std::string item = current.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    if (!item.empty() && seen.find(item) == std::string::npos)
      return true;
    if (end == std::string::npos)
      break;
    pos = end + 2;
  }
  return false;
}

}  // namespace viv_control
}  // namespace esphome
