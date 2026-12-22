#pragma once
// Small text helpers for event messages and alarm lists.

#include <cstdint>
#include <string>
#include <vector>

namespace esphome::viv_core {

/// printf into a std::string.
std::string format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/// A duration for messages: "5 min", "1 h", "40 s".
std::string duration(uint32_t ms);

/// Items joined with "; ", the separator used by the "Alarms" and "Self-test" entities.
std::string join(const std::vector<std::string> &items);

/// The items of `list` ("; "-joined) that are in `other` too, or (`in` false) that aren't.
std::string items_in(const std::string &list, const std::string &other, bool in);

}  // namespace esphome::viv_core
