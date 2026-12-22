#pragma once
// The zones the user has set up on the page, and which zones each heater heats.
//
// A zone is one or more probes (by their Modbus addresses) with a name, a min and a max. Each has a stable id:
// ids are never reused, so a heater link, a job ("z4t") or a stored schedule keeps meaning the
// same zone when others are added or removed. Heaters are fixed by the hardware (one per dimmer
// channel); each one's links are a list of zone ids.
//
// Pure C++ (no ESPHome headers): the rules are unit-tested on a PC. Storing the list in flash
// is the ESPHome side's job (viv_schedule).

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "types.h"
#include "zone_probes.h"

namespace esphome::viv_core {

/// Most probes in zones, and so most zones: they're on one RS485 bus, each polled every 5 s. With 16
/// a probe that's gone still costs the poll a 0.5 s timeout, so a cycle stays well inside the 30 s
/// "probe fresh".
static constexpr int MAX_ZONES = 16;
static constexpr size_t ZONE_NAME_MAX = 24;
static constexpr uint8_t PROBE_ADDRESS_MIN = 1;
static constexpr uint8_t PROBE_ADDRESS_MAX = 247;
/// Every new XY-MD02's address. Never a zone's: a new probe arriving there is given the next free
/// address by the controller (probe_poll.h), so it can't collide with one already in use.
static constexpr uint8_t PROBE_NEW_ADDRESS = 1;
/// The limits a zone's min and max may be set to (the old "Zone N min/max temperature" ranges).
static constexpr float ZONE_MIN_LOW = 5.0f;
static constexpr float ZONE_MIN_HIGH = 50.0f;
static constexpr float ZONE_MAX_LOW = 20.0f;
static constexpr float ZONE_MAX_HIGH = 55.0f;
/// Targets are kept between min and max - 1 °C, so the max must be at least this far above min.
static constexpr float ZONE_MIN_SPAN = 1.0f;

struct ZoneDef {
  uint16_t id{0};
  std::string name;
  std::vector<uint8_t> probes;  ///< their Modbus addresses, in the order given
  ProbeRules rules;             ///< what the heating and SCRAM follow, and what losing one does
  float min{20.0f};
  float max{40.0f};
  /// The independent watcher's cut-off for its probes; NAN: the default (watch_config.h), which
  /// follows the max and SCRAM margin. Only used while a heater heats the zone.
  float watch_cut{NAN};
  bool has_probe(uint8_t address) const;
};

class ZoneList {
 public:
  explicit ZoneList(int heaters = 0) { this->set_heaters(heaters); }
  void set_heaters(int heaters) { this->links_.resize(heaters < 0 ? 0 : static_cast<size_t>(heaters)); }
  int heaters() const { return static_cast<int>(this->links_.size()); }

  const std::vector<ZoneDef> &zones() const { return this->zones_; }
  int size() const { return static_cast<int>(this->zones_.size()); }
  /// Position of zone `id` in zones(), or -1.
  int index_of(uint16_t id) const;
  const ZoneDef *find(uint16_t id) const;
  /// The zone with the probe at `address`, or nullptr.
  const ZoneDef *by_address(uint8_t address) const;
  /// The probes of the zones with more than one: each is logged, graphed and sent to Home Assistant by
  /// itself. (With one, the zone's reading is the probe's.)
  std::vector<uint8_t> probes_apart() const;

  /// Why `z` can't be added ("" if it can). Its id is ignored.
  std::string check_add(const ZoneDef &z) const;
  /// Why zone `z.id` can't be changed to `z` ("" if it can).
  std::string check_update(const ZoneDef &z) const;
  /// Adds `z` with the next free id (or its own, if it has one that's free: used when loading
  /// from flash). Returns "" and sets `id`, or why not.
  std::string add(ZoneDef z, uint16_t *id = nullptr);
  /// Changes zone `z.id`'s name, probes, rules, min and max (its watcher cut-off stays). Returns "" or
  /// why not.
  std::string update(const ZoneDef &z);
  /// Sets zone `id`'s watcher cut-off (NAN: the default). Returns "" or why not.
  std::string set_watch_cut(uint16_t id, float cut);
  /// Removes zone `id` and every heater's link to it. `unlinked` gets the heaters (0-based) that
  /// were linked to it. Returns "" or why not.
  std::string remove(uint16_t id, std::vector<int> *unlinked = nullptr);

  /// The zones heater `h` (0-based) heats, by id.
  const std::vector<uint16_t> &links(int h) const;
  /// Sets heater `h`'s links (ids of zones that exist; duplicates are dropped). Returns "" or why not.
  std::string set_links(int h, const std::vector<uint16_t> &ids);
  bool linked(int h, uint16_t id) const;
  /// Any heater heats zone `id`.
  bool heated(uint16_t id) const;
  /// Heater `h`'s links as positions in zones(), for the controller.
  IndexSet link_indices(int h) const;

  /// The id the next zone gets. Kept in flash with the list, so ids are never reused.
  uint16_t next_id() const { return this->next_id_; }
  void set_next_id(uint16_t id) { this->next_id_ = id; }

 protected:
  std::string check_fields_(const ZoneDef &z, uint16_t self) const;
  std::string check_probes_(const ZoneDef &z, uint16_t self) const;

  std::vector<ZoneDef> zones_;
  std::vector<std::vector<uint16_t>> links_;
  uint16_t next_id_{1};
};

/// "probe 2", or "probes 2, 5".
std::string probes_text(const std::vector<uint8_t> &addresses);

/// Why `cut` can't be a zone's own watcher cut-off ("" if it can): it must be within the
/// watcher's range (watch_config.h) and above the zone's `max`. NAN (the default) always can.
std::string check_watch_cut(float cut, float max);

/// `name` trimmed; "" if it holds nothing but spaces.
std::string trimmed_name(const std::string &name);

/// Whether two names are the same, ignoring upper and lower case.
bool same_name(const std::string &a, const std::string &b);

/// Why `name` (trimmed) can't be a name you give a zone, heater, relay or probe ("" if it can):
/// 1-ZONE_NAME_MAX ordinary characters.
std::string check_label(const std::string &name);

}  // namespace esphome::viv_core
