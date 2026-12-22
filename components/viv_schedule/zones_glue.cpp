// Zones: the list the user sets up on the page (viv_core/zone_list.h), kept in flash.
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.zones";

using viv_core::MAX_ZONES;
using viv_core::ZONE_NAME_MAX;
using viv_core::ZoneDef;

static constexpr uint32_t ZONE_INDEX_MAGIC = 0x565A4931;  // "VZI1"
static constexpr uint32_t ZONE_MAGIC_V2 = 0x565A5232;     // "VZR2"
static constexpr uint32_t ZONE_MAGIC = 0x565A5233;        // "VZR3"
static constexpr uint32_t LINKS_MAGIC = 0x564C4B31;       // "VLK1"
static const char *const ZONE_INDEX_KEY = "viv_zones_v1";
static const char *const ZONE_KEY_V2 = "viv_zone_v2_";        // + zone id: before several probes
static const char *const ZONE_KEY = "viv_zone_v3_";           // + zone id
static const char *const LINKS_KEY = "viv_links_v1_h";        // + heater number
static const char *const SCHEDULE_KEY = "viv_schedule_v3_z";  // + zone id (the zone number, before)
static const char *const FALLBACK_SCHEDULE = "08:00=30/smooth/60;20:00=24/smooth/60";

/// Which zones there are, in order, and the next id to give.
struct __attribute__((packed)) ZoneIndexRecord {
  uint32_t magic;
  uint16_t next_id;
  uint8_t count;
  uint16_t ids[MAX_ZONES];
};

/// One zone, as the firmware with one probe for each kept it.
struct __attribute__((packed)) ZoneRecordV2 {
  uint32_t magic;
  uint8_t address;
  float min;
  float max;
  char name[ZONE_NAME_MAX + 1];
  float watch_cut;
};

/// One zone, under its own key.
struct __attribute__((packed)) ZoneRecord {
  uint32_t magic;
  float min;
  float max;
  char name[ZONE_NAME_MAX + 1];
  float watch_cut;  ///< NAN: the default
  uint8_t count;
  uint8_t probes[viv_core::MAX_ZONE_PROBES];
  uint8_t heat_pick;  ///< viv_core::ProbePick, and for ONE, which
  uint8_t heat_probe;
  uint8_t scram_pick;
  uint8_t scram_probe;
  uint8_t lost;  ///< viv_core::LostOne
  float gap;
};

/// The zones one heater heats.
struct __attribute__((packed)) LinksRecord {
  uint32_t magic;
  uint8_t count;
  uint16_t ids[MAX_ZONES];
};

namespace {

std::string id_key(const char *prefix, unsigned n) { return prefix + std::to_string(n); }

void put_rules(ZoneRecord &rec, const viv_core::ProbeRules &r) {
  rec.heat_pick = static_cast<uint8_t>(r.heat.pick);
  rec.heat_probe = r.heat.address;
  rec.scram_pick = static_cast<uint8_t>(r.scram.pick);
  rec.scram_probe = r.scram.address;
  rec.lost = static_cast<uint8_t>(r.lost);
  rec.gap = r.gap;
}

viv_core::ProbeChoice choice(uint8_t pick, uint8_t probe) {
  return {pick <= static_cast<uint8_t>(viv_core::ProbePick::ONE) ? static_cast<viv_core::ProbePick>(pick)
                                                                 : viv_core::ProbePick::HOTTEST,
          probe};
}

/// The stored rules, or the defaults if they no longer fit the zone's probes.
viv_core::ProbeRules rules_of(const ZoneRecord &rec, const std::vector<uint8_t> &probes) {
  viv_core::ProbeRules r;
  r.heat = choice(rec.heat_pick, rec.heat_probe);
  r.scram = choice(rec.scram_pick, rec.scram_probe);
  r.lost =
      rec.lost == static_cast<uint8_t>(viv_core::LostOne::STOP) ? viv_core::LostOne::STOP : viv_core::LostOne::STAND_IN;
  r.gap = rec.gap;
  return viv_core::check_probe_rules(r, probes).empty() ? r : viv_core::ProbeRules{};
}

/// A record from a zone with one probe, and the default rules.
void from_one_probe(const ZoneRecordV2 &old, ZoneRecord &rec) {
  rec = ZoneRecord{};
  rec.magic = ZONE_MAGIC;
  rec.min = old.min;
  rec.max = old.max;
  memcpy(rec.name, old.name, sizeof(rec.name));
  rec.watch_cut = old.watch_cut;
  rec.count = 1;
  rec.probes[0] = old.address;
  put_rules(rec, viv_core::ProbeRules{});
}

}  // namespace

ESPPreferenceObject &VivSchedule::pref_(const std::string &key, size_t size) {
  auto it = this->prefs_.find(key);
  if (it == this->prefs_.end())
    it = this->prefs_.emplace(key, global_preferences->make_preference(size, fnv1_hash(key))).first;
  return it->second;
}

/// A record that's no longer needed (a removed zone or job) is cut to one byte, freeing its room.
void VivSchedule::forget_record_(const std::string &key) {
  const uint8_t gone = 0;
  this->pref_(key, 1).save(&gone, 1);
}

// ---------------------------------------------------------------------------
// Loading and saving
// ---------------------------------------------------------------------------
void VivSchedule::load_zones_() {
  const bool stored = this->read_zone_list_();
  if (!stored)
    this->first_boot_zones_();
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  for (const ZoneDef &z : this->zones_.zones()) {
    // A starting zone's schedule, if it has no stored one.
    const bool starting = !stored && z.id >= 1 && z.id <= this->starting_zones_.size() &&
                          !this->starting_zones_[z.id - 1].schedule.empty();
    this->zrt_.push_back(
        this->make_runtime_(z.id, starting ? this->starting_zones_[z.id - 1].schedule : FALLBACK_SCHEDULE));
  }
  ESP_LOGI(TAG, "%d zones", this->zones_.size());
}

/// The stored list, if there is one.
bool VivSchedule::read_zone_list_() {
  ZoneIndexRecord index{};
  if (!this->pref_(ZONE_INDEX_KEY, sizeof(index)).load(&index) || index.magic != ZONE_INDEX_MAGIC)
    return false;
  for (int k = 0; k < index.count && k < MAX_ZONES; k++)
    this->read_zone_(index.ids[k]);
  this->zones_.set_next_id(std::max(this->zones_.next_id(), index.next_id));
  for (int h = 0; h < this->zones_.heaters(); h++)
    this->read_links_(h);
  return true;
}

/// Zone `id`'s record, or (once, after an update) the one the firmware with one probe a zone kept:
/// that's then stored as a new record and the old one freed.
bool VivSchedule::load_zone_record_(uint16_t id, ZoneRecord &rec) {
  if (this->pref_(id_key(ZONE_KEY, id), sizeof(rec)).load(&rec) && rec.magic == ZONE_MAGIC)
    return true;
  ZoneRecordV2 old{};
  if (!this->pref_(id_key(ZONE_KEY_V2, id), sizeof(old)).load(&old) || old.magic != ZONE_MAGIC_V2)
    return false;
  from_one_probe(old, rec);
  this->pref_(id_key(ZONE_KEY, id), sizeof(rec)).save(&rec);
  this->forget_record_(id_key(ZONE_KEY_V2, id));
  return true;
}

void VivSchedule::read_zone_(uint16_t id) {
  ZoneRecord rec{};
  if (!this->load_zone_record_(id, rec)) {
    ESP_LOGW(TAG, "Zone %u: its record is missing", id);
    return;
  }
  rec.name[ZONE_NAME_MAX] = '\0';
  ZoneDef z;
  z.id = id;
  z.name = rec.name;
  z.probes.assign(rec.probes, rec.probes + std::min<size_t>(rec.count, viv_core::MAX_ZONE_PROBES));
  z.rules = rules_of(rec, z.probes);
  z.min = rec.min;
  z.max = rec.max;
  z.watch_cut = rec.watch_cut;
  const std::string err = this->zones_.add(z);
  if (!err.empty())
    ESP_LOGW(TAG, "Zone %u not loaded: %s", id, err.c_str());
}

/// Heater h's stored links, keeping only zones that are there.
void VivSchedule::read_links_(int h) {
  LinksRecord rec{};
  if (!this->pref_(id_key(LINKS_KEY, h + 1), sizeof(rec)).load(&rec) || rec.magic != LINKS_MAGIC)
    return;
  std::vector<uint16_t> ids;
  for (int k = 0; k < rec.count && k < MAX_ZONES; k++)
    if (this->zones_.find(rec.ids[k]) != nullptr)
      ids.push_back(rec.ids[k]);
  this->zones_.set_links(h, ids);
}

/// No list stored: the first boot. The zones are the YAML's starting ones (first_boot: zones), if any.
void VivSchedule::first_boot_zones_() {
  std::vector<std::vector<uint16_t>> links(this->zones_.heaters());
  for (size_t k = 0; k < this->starting_zones_.size(); k++) {
    const StartingZone &sz = this->starting_zones_[k];
    ZoneDef z;
    z.id = static_cast<uint16_t>(k + 1);
    z.name = sz.name;
    z.probes = sz.probes;
    z.min = sz.min;
    z.max = sz.max;
    const std::string err = this->zones_.add(z);
    if (!err.empty()) {
      ESP_LOGE(TAG, "Starting zone %s not added: %s", sz.name.c_str(), err.c_str());
      continue;
    }
    for (const int h : sz.heaters)
      links[h - 1].push_back(z.id);
  }
  for (int h = 0; h < this->zones_.heaters(); h++) {
    this->zones_.set_links(h, links[h]);
    this->save_links_(h);
  }
  for (const ZoneDef &z : this->zones_.zones())
    this->save_zone_(z.id);
  this->save_zone_index_();
  this->log_event(this->zones_.size() > 0 ? "Starting zones set up" : "No zones yet: add them on the page");
}

void VivSchedule::save_zone_(uint16_t id) {
  const ZoneDef *z = this->zones_.find(id);
  if (z == nullptr)
    return;
  ZoneRecord rec{};
  rec.magic = ZONE_MAGIC;
  rec.count = static_cast<uint8_t>(std::min(z->probes.size(), viv_core::MAX_ZONE_PROBES));
  std::copy_n(z->probes.begin(), rec.count, rec.probes);
  put_rules(rec, z->rules);
  rec.min = z->min;
  rec.max = z->max;
  strncpy(rec.name, z->name.c_str(), ZONE_NAME_MAX);
  rec.watch_cut = z->watch_cut;
  this->pref_(id_key(ZONE_KEY, id), sizeof(rec)).save(&rec);
  global_preferences->sync();
}

void VivSchedule::save_zone_index_() {
  ZoneIndexRecord index{};
  index.magic = ZONE_INDEX_MAGIC;
  index.next_id = this->zones_.next_id();
  index.count = static_cast<uint8_t>(this->zones_.size());
  for (int k = 0; k < this->zones_.size(); k++)
    index.ids[k] = this->zones_.zones()[k].id;
  this->pref_(ZONE_INDEX_KEY, sizeof(index)).save(&index);
  global_preferences->sync();
}

void VivSchedule::save_links_(int h) {
  LinksRecord rec{};
  rec.magic = LINKS_MAGIC;
  const auto &ids = this->zones_.links(h);
  rec.count = static_cast<uint8_t>(std::min<size_t>(ids.size(), MAX_ZONES));
  for (int k = 0; k < rec.count; k++)
    rec.ids[k] = ids[k];
  this->pref_(id_key(LINKS_KEY, h + 1), sizeof(rec)).save(&rec);
  global_preferences->sync();
}

// ---------------------------------------------------------------------------
// The runtime side of a zone: readings, schedule, history columns
// ---------------------------------------------------------------------------
int VivSchedule::free_history_slot_() const {
  for (int s = 0; s < MAX_ZONES; s++) {
    const bool used =
        std::any_of(this->zrt_.begin(), this->zrt_.end(), [s](const ZoneRuntime &r) { return r.slot == s; });
    if (!used)
      return s;
  }
  return -1;
}

/// Empties `count` columns of the history ring from `first`.
void VivSchedule::clear_history_(int first, int count) {
  if (this->hist_ == nullptr)
    return;
  for (int r = 0; r < HISTORY_SLOTS; r++) {
    float *row = this->hist_ + static_cast<ptrdiff_t>(r) * this->hist_series_ + first;
    std::fill(row, row + count, NAN);
  }
}

/// Where a probe's readings are in the history ring, or -1.
int VivSchedule::probe_column_(uint8_t address) const {
  const auto it = std::find(this->hist_probes_.begin(), this->hist_probes_.end(), address);
  return it == this->hist_probes_.end()
             ? -1
             : 2 * MAX_ZONES + this->heater_count_ + static_cast<int>(it - this->hist_probes_.begin());
}

/// Gives each probe with a reading of its own (ZoneList::probes_apart) a column: its own if it has one,
/// else one nobody uses now, emptied. There are as many columns as probes there can be in zones.
void VivSchedule::claim_probe_columns_() {
  const std::vector<uint8_t> wanted = this->zones_.probes_apart();
  for (uint8_t &a : this->hist_probes_)
    if (std::find(wanted.begin(), wanted.end(), a) == wanted.end())
      a = 0;
  for (const uint8_t a : wanted) {
    const auto free = std::find(this->hist_probes_.begin(), this->hist_probes_.end(), 0);
    if (this->probe_column_(a) >= 0 || free == this->hist_probes_.end())
      continue;
    *free = a;
    this->clear_history_(this->probe_column_(a), 1);
  }
}

/// A zone's probe, as last seen (no readings if it isn't one).
ZoneRuntime::Probe VivSchedule::probe_now_(uint8_t address) const {
  for (const ZoneRuntime &z : this->zrt_)
    for (const ZoneRuntime::Probe &p : z.probes)
      if (p.address == address)
        return p;
  return {address, NAN, NAN};
}

/// The runtime entry of a zone now in the list (loaded or just added): its schedule (stored, or
/// `schedule`) and a pair of history columns, cleared of whoever had them before.
ZoneRuntime VivSchedule::make_runtime_(uint16_t id, const std::string &schedule) {
  ZoneRuntime rt;
  rt.id = id;
  rt.slot = this->free_history_slot_();
  if (rt.slot >= 0)
    this->clear_history_(rt.slot * 2, 2);
  this->load_schedule_(rt, schedule);
  return rt;
}

/// The zone's stored schedule (under its id), or `fallback` if it has none.
void VivSchedule::load_schedule_(ZoneRuntime &rt, const std::string &fallback) {
  ESPPreferenceObject &p = this->pref_(id_key(SCHEDULE_KEY, rt.id), sizeof(ZoneScheduleStore));
  if (p.load(&rt.sched) && rt.sched.magic == STORE_MAGIC && rt.sched.count <= MAX_POINTS)
    return;
  rt.sched = ZoneScheduleStore{};
  std::vector<SchedulePoint> pts;
  if (!parse_schedule(fallback, pts) && !parse_schedule(FALLBACK_SCHEDULE, pts))
    return;
  rt.sched.magic = STORE_MAGIC;
  rt.sched.count = static_cast<uint8_t>(pts.size());
  for (size_t i = 0; i < pts.size(); i++)
    rt.sched.points[i] = pts[i];
  p.save(&rt.sched);
}

const ZoneRuntime *VivSchedule::zone_rt_(uint16_t id) const {
  const int i = this->zones_.index_of(id);
  return i < 0 ? nullptr : &this->zrt_[i];
}

const ZoneRuntime *VivSchedule::fresh_zone_(uint16_t id) const {
  const ZoneRuntime *rt = this->zone_rt_(id);
  return rt != nullptr && rt->fresh ? rt : nullptr;
}

void VivSchedule::set_zone_state(int index, const viv_core::ZoneProbes &probes, float target, bool in_use) {
  if (index < 0 || index >= static_cast<int>(this->zrt_.size()))
    return;
  std::lock_guard<std::mutex> lock(this->lists_mutex_);  // the web server's task reads them
  ZoneRuntime &rt = this->zrt_[index];
  rt.temp = probes.now().heat;
  rt.humidity = probes.now().humidity;
  rt.fresh = probes.now().fresh;
  rt.standing_in = probes.now().standing_in;
  rt.stood_in = probes.stood_in();
  rt.in_use = in_use;
  rt.target = target;
  rt.probes.clear();
  for (size_t i = 0; i < probes.size(); i++)
    rt.probes.push_back({probes.address(i), probes.temp(i), probes.humidity(i)});
}

bool VivSchedule::has_zone(uint16_t id) {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  return this->zones_.find(id) != nullptr;
}

// ---------------------------------------------------------------------------
// Changes from the page (or Home Assistant)
// ---------------------------------------------------------------------------
std::string VivSchedule::queue_zone_change(const std::string &op, const ZoneDef &z) {
  std::string err;
  if (op != "remove" && z.has_probe(viv_core::PROBE_NEW_ADDRESS))
    return "address 1 is where new probes arrive (the controller gives each one an address of its own): "
           "pick the probe's own address";
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (op == "add")
      err = this->zones_.check_add(z);
    else if (op == "edit")
      err = this->zones_.check_update(z);
    else if (op == "remove")
      err = this->zones_.find(z.id) == nullptr ? "there's no such zone" : "";
    else
      err = "op must be add, edit or remove";
  }
  if (err.empty())
    this->defer([this, op, z]() { this->apply_zone_change(op, z); });
  return err;
}

std::string VivSchedule::apply_zone_change(const std::string &op, const ZoneDef &z) {
  std::string err = "op must be add, edit or remove";
  if (op == "add")
    err = this->apply_zone_add_(z);
  else if (op == "edit")
    err = this->apply_zone_edit_(z);
  else if (op == "remove")
    err = this->apply_zone_remove_(z.id);
  if (!err.empty())
    this->log_event("Zone change refused: " + err);
  return err;
}

/// "probes 2 / 5": the event log has no commas.
static std::string spoken(const std::vector<uint8_t> &probes) {
  std::string text = viv_core::probes_text(probes);
  for (size_t at = text.find(','); at != std::string::npos; at = text.find(','))
    text.replace(at, 1, " /");
  return text;
}

/// For the event log: the SD card log's columns are fixed at start-up, and something isn't in them.
std::string VivSchedule::sd_note_() const {
  const auto missing = [](const auto &wanted, const auto &have, const auto &id) {
    return std::any_of(wanted.begin(), wanted.end(),
                       [&](const auto &w) { return std::find(have.begin(), have.end(), id(w)) == have.end(); });
  };
  const bool behind = missing(this->zones_.zones(), this->sd_zone_ids_, [](const ZoneDef &z) { return z.id; }) ||
                      missing(this->zones_.probes_apart(), this->sd_probes_, [](uint8_t a) { return a; });
  return behind && this->sd_logging_ ? " (in the SD card log from the next restart)" : "";
}

std::string VivSchedule::apply_zone_add_(const ZoneDef &z) {
  uint16_t id = 0;
  // A new zone starts with the first zone's schedule, so it isn't left cold or at a stranger's.
  const std::string schedule = this->zone_count() > 0 ? this->get_schedule_string(0) : std::string(FALLBACK_SCHEDULE);
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    const std::string err = this->zones_.add(z, &id);
    if (!err.empty())
      return err;
    this->zrt_.push_back(this->make_runtime_(id, schedule));
  }
  this->save_zone_(id);
  this->save_zone_index_();
  this->jobs_limits_changed_();
  const ZoneDef *made = this->zones_.find(id);
  this->log_event("Zone added: " + made->name + ", " + spoken(made->probes) + this->sd_note_());
  return "";
}

std::string VivSchedule::apply_zone_edit_(const ZoneDef &z) {
  const ZoneDef *now = this->zones_.find(z.id);
  if (now == nullptr)
    return "there's no such zone";
  const std::string before = now->name;
  std::string err;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    err = this->zones_.update(z);
  }
  if (!err.empty())
    return err;
  this->save_zone_(z.id);
  this->jobs_limits_changed_();
  const ZoneDef &after = *this->zones_.find(z.id);
  char limits[48];
  snprintf(limits, sizeof(limits), ", min %.1f C, max %.1f C", after.min, after.max);
  this->log_event("Zone " + before + " set to: " + after.name + ", " + spoken(after.probes) + limits +
                  this->sd_note_());
  return "";
}

std::string VivSchedule::apply_zone_remove_(uint16_t id) {
  const int i = this->zones_.index_of(id);
  if (i < 0)
    return "there's no such zone";
  const std::string name = this->zones_.zones()[i].name;
  if (this->zone_removing_)
    this->zone_removing_(id);  // its heaters to 0 first
  std::vector<int> unlinked;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    this->zones_.remove(id, &unlinked);
    this->zrt_.erase(this->zrt_.begin() + i);
  }
  for (const int h : unlinked)
    this->save_links_(h);
  this->save_zone_index_();
  this->forget_record_(id_key(ZONE_KEY, id));
  this->forget_record_(id_key(SCHEDULE_KEY, id));
  this->jobs_limits_changed_();
  std::string heaters;
  for (const int h : unlinked)
    heaters += (heaters.empty() ? "" : " / ") + this->heaters_[h].label;  // the event log has no commas
  this->log_event("Zone removed: " + name + (heaters.empty() ? "" : "; set to 0 and unlinked: " + heaters));
  return "";
}

std::string VivSchedule::queue_links(int h, const std::vector<uint16_t> &ids) {
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (h < 0 || h >= this->zones_.heaters())
      return "there's no such dimmer";
    for (const uint16_t id : ids)
      if (this->zones_.find(id) == nullptr)
        return "there's no zone " + std::to_string(id);
  }
  this->defer([this, h, ids]() { this->apply_links(h, ids); });
  return "";
}

std::string VivSchedule::apply_links(int h, const std::vector<uint16_t> &ids) {
  std::string err;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    err = this->zones_.set_links(h, ids);
  }
  if (!err.empty())
    return err;
  this->save_links_(h);
  std::string names;
  for (const uint16_t id : this->zones_.links(h))
    names += (names.empty() ? "" : " / ") + this->zones_.find(id)->name;  // the event log has no commas
  this->log_event(this->heaters_[h].label + " heats: " + (names.empty() ? std::string("no zone") : names));
  return "";
}

}  // namespace viv_schedule
}  // namespace esphome
