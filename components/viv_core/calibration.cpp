#include "calibration.h"

#include "text.h"

namespace esphome::viv_core {

std::string check_probe_offset(const ProbeOffset &o) {
  // Written so that NAN fails too.
  if (!(std::fabs(o.temp) <= PROBE_OFFSET_TEMP_MAX))
    return format("the temperature correction must be within %.0f °C either way", PROBE_OFFSET_TEMP_MAX);
  if (!(std::fabs(o.humidity) <= PROBE_OFFSET_HUMIDITY_MAX))
    return format("the humidity correction must be within %.0f %% either way", PROBE_OFFSET_HUMIDITY_MAX);
  return "";
}

}  // namespace esphome::viv_core
