#pragma once
// Small text helpers for event messages and alarm lists.

#include <cstdint>
#include <string>
#include <vector>

namespace esphome {
namespace viv_control {

/// printf into a std::string.
std::string format(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/// A duration for messages: "5 min", "1 h", "40 s".
std::string duration(uint32_t ms);

/// Items joined with "; ", the separator used by the "Alarms" and "Self-test" entities.
std::string join(const std::vector<std::string> &items);

/// True if `current` (a "; "-joined list) has an item that isn't in `seen`.
bool has_new_item(const std::string &current, const std::string &seen);

}  // namespace viv_control
}  // namespace esphome
