#pragma once
// Small helpers for the JSON the page reads. They take the object and key (or the array), never a
// JsonVariant: o["key"] turned into a JsonVariant before the key exists is a null variant, and
// setting it does nothing.

#include <cmath>
#include <string>

#include "esphome/components/json/json_util.h"

namespace esphome {
namespace viv_schedule {

/// A reading rounded to `decimals`.
inline double rounded(float v, int decimals) {
  const double scale = std::pow(10.0, decimals);
  return std::round(static_cast<double>(v) * scale) / scale;
}

/// o[key]: a reading rounded to `decimals`, null if there's none.
inline void set_number(JsonObject o, const char *key, float v, int decimals = 1) {
  if (std::isfinite(v))
    o[key] = rounded(v, decimals);
  else
    o[key] = nullptr;
}

/// The same, added to the end of an array.
inline void add_number(JsonArray a, float v, int decimals = 1) {
  if (std::isfinite(v))
    a.add(rounded(v, decimals));
  else
    a.add(nullptr);
}

inline std::string serialize(const JsonDocument &doc) {
  std::string out;
  out.reserve(measureJson(doc));  // growing it bit by bit takes twice the room
  serializeJson(doc, out);
  return out;
}

}  // namespace viv_schedule
}  // namespace esphome
