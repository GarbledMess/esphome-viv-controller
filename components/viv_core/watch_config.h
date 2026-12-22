#pragma once
// What the independent watcher watches: worked out by the controller from its zones and heater
// links, sent to the watcher over the wire between them, and stored by the watcher (pure C++, unit-tested).
//
// The watcher watches exactly the probes of zones that at least one heater heats: a probe that
// nothing heats can't overheat anything, so it's left alone, and a probe that isn't fitted never
// holds heating up. Each watched probe has its own cut-off, by default 2 °C above its zone's SCRAM
// point (max + SCRAM margin, capped at 58 °C), so the controller always acts first.

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "calibration.h"

namespace esphome::viv_core {
class ZoneList;
struct ZoneDef;
}  // namespace esphome::viv_core

namespace esphome::viv_core::watch {

/// A probe cut-off is kept within these, whatever the controller asks for. The top is the
/// controller's own SCRAM ceiling (zone_guard.h TRIP_CEILING): the probes read to 60 °C.
static constexpr float CUT_OFF_MIN = 25.0f;
static constexpr float CUT_OFF_MAX = 58.0f;
/// The lowest the watcher takes. Lower than CUT_OFF_MIN because the watcher compares with what the probe
/// itself reads: one that reads 20 °C low (calibration.h) is cut off 20 °C lower.
static constexpr float CUT_OFF_RAW_MIN = CUT_OFF_MIN - PROBE_OFFSET_TEMP_MAX;
/// The default cut-off sits this far above the zone's SCRAM point.
static constexpr float CUT_OFF_ABOVE_SCRAM = 2.0f;
/// The watcher's own controller box sensor (optional): its cut-off's range and default.
static constexpr float BOX_CUT_OFF_MIN = 40.0f;
static constexpr float BOX_CUT_OFF_MAX = 70.0f;
static constexpr float BOX_CUT_OFF_DEFAULT = 65.0f;
/// Most probes the watcher watches (the controller's most probes in zones).
static constexpr size_t MAX_WATCHED = 16;
static constexpr size_t WATCH_NAME_MAX = 24;

struct WatchProbe {
  uint8_t address{0};  ///< the probe's Modbus address
  std::string zone;    ///< its zone's name, for messages
  float cut_off{CUT_OFF_MAX};
  bool may_be_silent{false};  ///< watched for its cut-off, but its silence cuts nothing
};

struct WatchConfig {
  std::vector<WatchProbe> probes;  ///< by address, lowest first
  float box_cut_off{BOX_CUT_OFF_DEFAULT};
};

/// The settings as the watcher stores them in flash: a fixed size, cut-offs in tenths of a degree.
struct __attribute__((packed)) WatchRecord {
  static constexpr uint32_t MAGIC = 0x57435632;  // "WCV2"
  struct __attribute__((packed)) Probe {
    uint8_t address;
    int16_t cut_off10;
    char zone[WATCH_NAME_MAX + 1];
  };
  uint32_t magic;
  uint8_t count;
  int16_t box_cut_off10;
  uint16_t may_be_silent;  ///< bit i: probes[i]
  Probe probes[MAX_WATCHED];
};
WatchRecord to_record(const WatchConfig &c);
/// False (and `c` untouched) if `r` isn't a stored config.
bool from_record(const WatchRecord &r, WatchConfig &c);

/// A zone's default cut-off: 2 °C above where the controller trips SCRAM for it.
float default_cut_off(float zone_max, float scram_margin);
/// `c` within CUT_OFF_MIN..CUT_OFF_MAX (a missing value is CUT_OFF_MAX).
float clamp_cut_off(float c);
float clamp_box_cut_off(float c);
/// Zone `z`'s cut-off: its own if it has one, else the default.
float zone_cut_off(const ZoneDef &z, float scram_margin);
/// Probe `address`'s: the zone's, unless that's the default and the zone's SCRAM is set not to follow
/// this probe when it's the hottest. Then it may be hotter than the SCRAM point: CUT_OFF_MAX.
float probe_cut_off(const ZoneDef &z, uint8_t address, float scram_margin);

/// `c` made safe to apply: cut-offs clamped, names shortened, bad or repeated addresses dropped,
/// at most MAX_WATCHED probes.
WatchConfig sanitised(const WatchConfig &c);
/// Identifies a config: the controller and the watcher both work it out, so the watcher's answer
/// shows which settings it has. Cut-offs count to 0.1 °C.
uint32_t fingerprint(const WatchConfig &c);

/// What the watcher should watch: the probes of every zone at least one heater is linked to. The ones in
/// `may_be_silent` count only for their cut-off: lost ones that others stand in for, and those of zones
/// whose heaters are all Off (an unplugged vivarium). `offsets`: the probes' calibration. Each cut-off is sent
/// as what the probe itself will read at that temperature, at most CUT_OFF_MAX.
WatchConfig config_from_zones(const ZoneList &zones, float scram_margin, float box_cut_off,
                              const std::vector<uint8_t> &may_be_silent = {},
                              const std::map<uint8_t, ProbeOffset> &offsets = {});
/// What the watcher calls probe `address` of zone `z`: the zone's name, with "#3" if it has several.
std::string watch_name(const ZoneDef &z, uint8_t address);

}  // namespace esphome::viv_core::watch
