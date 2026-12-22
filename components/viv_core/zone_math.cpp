#include "zone_math.h"

#include <algorithm>
#include <cmath>

namespace esphome::viv_core {

LinkSummary summarise_links(const IndexSet &links, const std::vector<ZoneReading> &zones) {
  LinkSummary s;
  for (int z = 0; z < static_cast<int>(zones.size()); z++) {
    if (!linked_to(links, z))
      continue;
    s.linked++;
    const ZoneReading &zr = zones[z];
    if (!zr.fresh || std::isnan(zr.temp)) {
      s.all_fresh = false;
      continue;
    }
    const float hot = std::isnan(zr.scram) ? zr.temp : zr.scram;
    s.limit = std::min(s.limit, std::clamp((zr.max - hot) / MAX_THROTTLE_BAND, 0.0f, 1.0f));
    if (zr.temp < zr.min)
      s.any_below_min = true;
    if (zr.temp < zr.min + MIN_BOOST_HYSTERESIS)
      s.all_above_min_band = false;
  }
  return s;
}

Regulated regulated_value(const IndexSet &links, Aggregate how, const std::vector<ZoneReading> &zones) {
  float sum_t = 0.0f;
  float sum_g = 0.0f;
  int n = 0;
  Regulated cool{NAN, NAN};
  Regulated hot{NAN, NAN};
  for (int z = 0; z < static_cast<int>(zones.size()); z++) {
    const ZoneReading &zr = zones[z];
    if (!linked_to(links, z) || !zr.fresh || std::isnan(zr.temp) || std::isnan(zr.target))
      continue;
    sum_t += zr.temp;
    sum_g += zr.target;
    n++;
    if (std::isnan(cool.temp) || zr.temp < cool.temp)
      cool = {zr.temp, zr.target};
    if (std::isnan(hot.temp) || zr.temp > hot.temp)
      hot = {zr.temp, zr.target};
  }
  if (n == 0)
    return {NAN, NAN};
  switch (how) {
    case Aggregate::AVERAGE:
      return {sum_t / static_cast<float>(n), sum_g / static_cast<float>(n)};
    case Aggregate::COOLEST:
      return cool;
    case Aggregate::HOTTEST:
    default:
      return hot;
  }
}

int gain_share(int heater, const std::vector<IndexSet> &links, const std::vector<HeaterMode> &modes, int zones) {
  int share = 1;
  for (int z = 0; z < zones; z++) {
    if (!linked_to(links[heater], z))
      continue;
    int on_zone = 0;
    for (size_t k = 0; k < links.size(); k++)
      if (modes[k] == HeaterMode::AUTO && linked_to(links[k], z))
        on_zone++;
    share = std::max(share, on_zone);
  }
  return share;
}

IndexSet zone_peers(int heater, const std::vector<IndexSet> &links, const std::vector<HeaterMode> &modes) {
  IndexSet peers;
  for (int k = 0; k < static_cast<int>(links.size()); k++)
    if (k != heater && modes[k] == HeaterMode::AUTO && links[k].intersects(links[heater]))
      peers.add(k);
  return peers;
}

float clamp_target(float scheduled, float min, float max) {
  if (std::isnan(scheduled))
    return NAN;
  float t = std::max(scheduled, min);
  t = std::min(t, max - MAX_THROTTLE_BAND);
  return roundf(t * 10.0f) / 10.0f;
}

}  // namespace esphome::viv_core
