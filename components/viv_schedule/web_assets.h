#pragma once
// One of the /schedule page's files (web/*.html, *.css, *.js), gzip-compressed into flash at build
// time by __init__.py and registered with VivSchedule::add_web_asset().

#include <cstddef>
#include <cstdint>

namespace esphome {
namespace viv_schedule {

struct WebAsset {
  const char *path;  ///< URL path, e.g. "/schedule/main.js"
  const char *content_type;
  const uint8_t *data;  ///< gzip-compressed
  size_t size;
};

}  // namespace viv_schedule
}  // namespace esphome
