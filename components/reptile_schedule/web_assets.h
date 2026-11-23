#pragma once
// The /schedule page's files (web/*.html, *.css, *.js), gzip-compressed into flash at build time
// by __init__.py. Defined in the generated main.cpp.

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace esphome {
namespace reptile_schedule {

struct WebAsset {
  const char *path;  ///< URL path, e.g. "/schedule/main.js"
  const char *content_type;
  const uint8_t *data;  ///< gzip-compressed
  size_t size;
};

extern const WebAsset WEB_ASSETS[];
extern const size_t WEB_ASSET_COUNT;

/// The asset served at `path`, or nullptr.
inline const WebAsset *find_web_asset(const char *path, size_t len) {
  for (size_t i = 0; i < WEB_ASSET_COUNT; i++)
    if (strlen(WEB_ASSETS[i].path) == len && memcmp(WEB_ASSETS[i].path, path, len) == 0)
      return &WEB_ASSETS[i];
  return nullptr;
}

}  // namespace reptile_schedule
}  // namespace esphome
