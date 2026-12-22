#include "watch_config.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>

#include "zone_guard.h"
#include "zone_list.h"

namespace esphome::viv_core::watch {

static_assert(CUT_OFF_MAX == TRIP_CEILING, "the watcher's top cut-off is the controller's SCRAM ceiling");
static_assert(MAX_WATCHED == MAX_ZONES, "the watcher can watch every zone's probes");

namespace {

constexpr uint32_t FNV_OFFSET = 2166136261U;
constexpr uint32_t FNV_PRIME = 16777619U;

uint32_t mix(uint32_t h, uint32_t v) {
  for (int i = 0; i < 4; i++) {
    h ^= (v >> (8 * i)) & 0xFFU;
    h *= FNV_PRIME;
  }
  return h;
}

uint32_t mix(uint32_t h, const std::string &s) {
  for (const char c : s) {
    h ^= static_cast<unsigned char>(c);
    h *= FNV_PRIME;
  }
  return mix(h, static_cast<uint32_t>(s.size()));
}

/// Tenths of a degree, as a number the fingerprint can take.
uint32_t tenths(float v) { return static_cast<uint32_t>(static_cast<int32_t>(std::lround(v * 10.0f))); }

bool printable(char c) { return static_cast<unsigned char>(c) >= 0x20 && c != 0x7F; }

/// At most `max` bytes of `s`, never part of a character (UTF-8): Home Assistant drops the connection over one.
std::string cut_text(const std::string &s, size_t max) {
  if (s.size() <= max)
    return s;
  while (max > 0 && (static_cast<unsigned char>(s[max]) & 0xC0U) == 0x80U)
    max--;
  return s.substr(0, max);
}

float clamp_raw_cut_off(float c) { return std::isnan(c) ? CUT_OFF_MAX : std::clamp(c, CUT_OFF_RAW_MIN, CUT_OFF_MAX); }

std::string clean_name(const std::string &name, uint8_t address) {
  std::string out;
  std::copy_if(name.begin(), name.end(), std::back_inserter(out), printable);
  out = cut_text(out, WATCH_NAME_MAX);
  return out.empty() ? "Probe " + std::to_string(address) : out;
}

}  // namespace

float default_cut_off(float zone_max, float scram_margin) {
  return clamp_cut_off(std::min(zone_max + scram_margin, TRIP_CEILING) + CUT_OFF_ABOVE_SCRAM);
}

float clamp_cut_off(float c) { return std::isnan(c) ? CUT_OFF_MAX : std::clamp(c, CUT_OFF_MIN, CUT_OFF_MAX); }

float clamp_box_cut_off(float c) {
  return std::isnan(c) ? BOX_CUT_OFF_DEFAULT : std::clamp(c, BOX_CUT_OFF_MIN, BOX_CUT_OFF_MAX);
}

float zone_cut_off(const ZoneDef &z, float scram_margin) {
  return std::isnan(z.watch_cut) ? default_cut_off(z.max, scram_margin) : clamp_cut_off(z.watch_cut);
}

float probe_cut_off(const ZoneDef &z, uint8_t address, float scram_margin) {
  const ProbeChoice &follows = z.rules.scram;
  const bool counts =
      follows.pick == ProbePick::HOTTEST || (follows.pick == ProbePick::ONE && follows.address == address);
  return counts || !std::isnan(z.watch_cut) ? zone_cut_off(z, scram_margin) : CUT_OFF_MAX;
}

WatchConfig sanitised(const WatchConfig &c) {
  WatchConfig out;
  out.box_cut_off = clamp_box_cut_off(c.box_cut_off);
  for (const WatchProbe &p : c.probes) {
    const bool repeated =
        std::any_of(out.probes.begin(), out.probes.end(), [&p](const WatchProbe &q) { return q.address == p.address; });
    if (p.address < PROBE_ADDRESS_MIN || p.address > PROBE_ADDRESS_MAX || repeated || out.probes.size() >= MAX_WATCHED)
      continue;
    out.probes.push_back({p.address, clean_name(p.zone, p.address), clamp_raw_cut_off(p.cut_off), p.may_be_silent});
  }
  std::sort(out.probes.begin(), out.probes.end(),
            [](const WatchProbe &a, const WatchProbe &b) { return a.address < b.address; });
  return out;
}

uint32_t fingerprint(const WatchConfig &c) {
  uint32_t h = mix(FNV_OFFSET, static_cast<uint32_t>(c.probes.size()));
  for (const WatchProbe &p : c.probes) {
    h = mix(h, p.address);
    h = mix(h, p.zone);
    h = mix(h, tenths(p.cut_off));
    h = mix(h, p.may_be_silent ? 1U : 0U);
  }
  return mix(h, tenths(c.box_cut_off));
}

WatchRecord to_record(const WatchConfig &c) {
  const WatchConfig safe = sanitised(c);
  WatchRecord r{};
  r.magic = WatchRecord::MAGIC;
  r.count = static_cast<uint8_t>(safe.probes.size());
  r.box_cut_off10 = static_cast<int16_t>(std::lround(safe.box_cut_off * 10.0f));
  for (size_t i = 0; i < safe.probes.size(); i++) {
    WatchRecord::Probe &p = r.probes[i];
    p.address = safe.probes[i].address;
    p.cut_off10 = static_cast<int16_t>(std::lround(safe.probes[i].cut_off * 10.0f));
    r.may_be_silent |= static_cast<uint16_t>((safe.probes[i].may_be_silent ? 1U : 0U) << i);
    safe.probes[i].zone.copy(p.zone, WATCH_NAME_MAX);
  }
  return r;
}

bool from_record(const WatchRecord &r, WatchConfig &c) {
  if (r.magic != WatchRecord::MAGIC || r.count > MAX_WATCHED)
    return false;
  WatchConfig out;
  out.box_cut_off = static_cast<float>(r.box_cut_off10) / 10.0f;
  for (int i = 0; i < r.count; i++) {
    const WatchRecord::Probe &p = r.probes[i];
    out.probes.push_back({p.address, std::string(p.zone, strnlen(p.zone, WATCH_NAME_MAX)),
                          static_cast<float>(p.cut_off10) / 10.0f, ((r.may_be_silent >> i) & 1U) != 0});
  }
  c = sanitised(out);
  return true;
}

std::string watch_name(const ZoneDef &z, uint8_t address) {
  if (z.probes.size() < 2)
    return z.name;
  const std::string number = " #" + std::to_string(address);
  return cut_text(z.name, WATCH_NAME_MAX - number.size()) + number;
}

WatchConfig config_from_zones(const ZoneList &zones, float scram_margin, float box_cut_off,
                              const std::vector<uint8_t> &may_be_silent,
                              const std::map<uint8_t, ProbeOffset> &offsets) {
  WatchConfig c;
  c.box_cut_off = clamp_box_cut_off(box_cut_off);
  for (const ZoneDef &z : zones.zones()) {
    if (!zones.heated(z.id))
      continue;
    for (const uint8_t a : z.probes) {
      const auto it = offsets.find(a);
      const float offset = it == offsets.end() ? 0.0f : it->second.temp;
      c.probes.push_back({a, watch_name(z, a), probe_cut_off(z, a, scram_margin) - offset,
                          std::find(may_be_silent.begin(), may_be_silent.end(), a) != may_be_silent.end()});
    }
  }
  return sanitised(c);
}

}  // namespace esphome::viv_core::watch
