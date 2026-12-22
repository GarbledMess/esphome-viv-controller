// Zones: the list the user sets up on the page (viv_core/zone_list.h), kept in flash, and the
// first boot with this firmware, which builds the list from what the firmware before it stored.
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
static constexpr uint32_t ZONE_MAGIC_V1 = 0x565A5231;     // "VZR1"
static constexpr uint32_t ZONE_MAGIC_V2 = 0x565A5232;     // "VZR2"
static constexpr uint32_t ZONE_MAGIC = 0x565A5233;        // "VZR3"
static constexpr uint32_t LINKS_MAGIC = 0x564C4B31;       // "VLK1"
static const char *const ZONE_INDEX_KEY = "viv_zones_v1";
static const char *const CLEANED_KEY = "viv_cleaned_v1";  // the starters below were removed
/// What earlier firmware set up by itself on every controller: Zone 1-3 (ids 1-3) and this job.
static constexpr uint16_t OLD_STARTING_ZONES = 3;
static const char *const OLD_STARTING_JOB = "name=Lights;run=window;from=08:00;to=20:00;do=aux1";
static const char *const ZONE_KEY_V1 = "viv_zone_v1_";        // + zone id: before the watcher cut-off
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

/// One zone, under its own key, as the firmware before the watcher's cut-offs moved here kept it.
struct __attribute__((packed)) ZoneRecordV1 {
  uint32_t magic;
  uint8_t address;
  float min;
  float max;
  char name[ZONE_NAME_MAX + 1];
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
template <typename Old>
void from_one_probe(const Old &old, ZoneRecord &rec) {
  rec = ZoneRecord{};
  rec.magic = ZONE_MAGIC;
  rec.min = old.min;
  rec.max = old.max;
  memcpy(rec.name, old.name, sizeof(rec.name));
  rec.watch_cut = NAN;
  rec.count = 1;
  rec.probes[0] = old.address;
  put_rules(rec, viv_core::ProbeRules{});
}

// ---------------------------------------------------------------------------
// What the firmware before this one stored for its fixed zone and job entities. ESPHome keys an
// entity's stored value by a hash of its name (EntityBase::get_preference_hash(): the object id
// hash, as there are no sub-devices); a template text adds its length limits and pattern.
// ---------------------------------------------------------------------------
uint32_t entity_key(const std::string &name) { return fnv1_hash_object_id(name.c_str(), name.size()); }

template <typename T>
bool load_old(uint32_t key, T &out) {
  ESPPreferenceObject p = global_preferences->make_preference<T>(key);
  return p.load(&out);
}

/// A template number's stored value ("Zone 1 min temperature").
bool old_number(const std::string &name, float &out) { return load_old(entity_key(name), out) && std::isfinite(out); }

}  // namespace

bool old_switch(const std::string &name, bool &out) { return load_old(entity_key(name), out); }

/// A template text's stored value ("Job 1"): max_length 255, no min_length or pattern, as job.yaml had.
bool old_text(const std::string &name, std::string &out) {
  static constexpr uint32_t MAX_LENGTH = 255;
  uint32_t key = entity_key(name);
  key += MAX_LENGTH << 4;
  key += fnv1_hash("") << 6;
  uint8_t raw[MAX_LENGTH + 1];
  if (!load_old(key, raw))
    return false;
  out.assign(reinterpret_cast<const char *>(raw + 1), std::min<size_t>(raw[0], MAX_LENGTH));
  return true;
}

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
    // A starting zone's schedule, if it has no stored one (its number's schedule, before).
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

/// Zone `id`'s record, or (once, after an update) the one earlier firmware kept: that's then stored
/// as a new record and the old one freed.
bool VivSchedule::load_zone_record_(uint16_t id, ZoneRecord &rec) {
  if (this->pref_(id_key(ZONE_KEY, id), sizeof(rec)).load(&rec) && rec.magic == ZONE_MAGIC)
    return true;
  if (!this->load_older_zone_record_(id, rec))
    return false;
  this->pref_(id_key(ZONE_KEY, id), sizeof(rec)).save(&rec);
  this->forget_record_(id_key(ZONE_KEY_V2, id));
  this->forget_record_(id_key(ZONE_KEY_V1, id));
  return true;
}

bool VivSchedule::load_older_zone_record_(uint16_t id, ZoneRecord &rec) {
  ZoneRecordV2 v2{};
  if (this->pref_(id_key(ZONE_KEY_V2, id), sizeof(v2)).load(&v2) && v2.magic == ZONE_MAGIC_V2) {
    from_one_probe(v2, rec);
    rec.watch_cut = v2.watch_cut;
    return true;
  }
  ZoneRecordV1 v1{};
  if (!this->pref_(id_key(ZONE_KEY_V1, id), sizeof(v1)).load(&v1) || v1.magic != ZONE_MAGIC_V1)
    return false;
  from_one_probe(v1, rec);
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

/// No list stored: this is the first boot with this firmware. The zones are the YAML's starting
/// ones (first_boot: zones), each with the id the firmware before this numbered it with, so its
/// schedule (stored under that number) and any job naming it ("z2t") carry over. Its min, max and
/// heater links come from what the old "Zone N min/max temperature" and "Heater N linked to zone
/// M" entities stored, where they did.
void VivSchedule::first_boot_zones_() {
  std::vector<std::vector<uint16_t>> links(this->zones_.heaters());
  for (size_t k = 0; k < this->starting_zones_.size(); k++) {
    this->add_starting_zone_(k);
    this->starting_links_(k, links);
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

/// Starting zone k (0-based), id k + 1, with the min and max the old entities stored if they're
/// usable. Returns whether it used them.
bool VivSchedule::add_starting_zone_(size_t k) {
  const StartingZone &sz = this->starting_zones_[k];
  ZoneDef z;
  z.id = static_cast<uint16_t>(k + 1);
  z.name = sz.name;
  z.probes = sz.probes;
  z.min = sz.min;
  z.max = sz.max;
  ZoneDef old = z;
  const std::string label = "Zone " + std::to_string(k + 1);
  const bool had_min = old_number(label + " min temperature", old.min);
  const bool had_max = old_number(label + " max temperature", old.max);
  if ((had_min || had_max) && this->zones_.add(old).empty())
    return true;
  const std::string err = this->zones_.add(z);
  if (!err.empty())
    ESP_LOGE(TAG, "Starting zone %s not added: %s", sz.name.c_str(), err.c_str());
  return false;
}

/// Which heaters heat starting zone k: the old "Heater N linked to zone M" switches if they
/// stored a state, else the YAML's heaters. Returns how many old states it found.
int VivSchedule::starting_links_(size_t k, std::vector<std::vector<uint16_t>> &links) {
  const StartingZone &sz = this->starting_zones_[k];
  const auto id = static_cast<uint16_t>(k + 1);
  if (this->zones_.find(id) == nullptr)
    return 0;
  int found = 0;
  for (int h = 0; h < this->zones_.heaters(); h++) {
    bool on = std::find(sz.heaters.begin(), sz.heaters.end(), h + 1) != sz.heaters.end();
    if (old_switch("Heater " + std::to_string(h + 1) + " linked to zone " + std::to_string(k + 1), on))
      found++;
    if (on)
      links[h].push_back(id);
  }
  return found;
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

/// The runtime entry of a zone now in the list (loaded or just added): its schedule (stored, or
/// `schedule`) and a pair of history columns, cleared of whoever had them before.
ZoneRuntime VivSchedule::make_runtime_(uint16_t id, const std::string &schedule) {
  ZoneRuntime rt;
  rt.id = id;
  rt.slot = this->free_history_slot_();
  if (this->hist_ != nullptr && rt.slot >= 0) {
    for (int r = 0; r < HISTORY_SLOTS; r++) {
      float *row = this->hist_ + static_cast<ptrdiff_t>(r) * this->hist_series_;
      const auto col = static_cast<size_t>(rt.slot) * 2;
      row[col] = NAN;
      row[col + 1] = NAN;
    }
  }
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

void VivSchedule::set_zone_state(int index, const viv_core::ZoneProbes &probes, float target) {
  if (index < 0 || index >= static_cast<int>(this->zrt_.size()))
    return;
  std::lock_guard<std::mutex> lock(this->lists_mutex_);  // the web server's task reads them
  ZoneRuntime &rt = this->zrt_[index];
  rt.temp = probes.now().heat;
  rt.humidity = probes.now().humidity;
  rt.fresh = probes.now().fresh;
  rt.standing_in = probes.now().standing_in;
  rt.stood_in = probes.stood_in();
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
  this->log_event("Zone added: " + made->name + ", " + spoken(made->probes) +
                  (this->sd_zone_ids_.empty() ? "" : " (in the SD card log from the next restart)"));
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
  this->log_event("Zone " + before + " set to: " + after.name + ", " + spoken(after.probes) + limits);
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

/// Once (main loop, after start-up): removes the zones and job that earlier firmware set up by
/// itself on every controller, where they're still as it made them (a zone still named "Zone N"
/// with id N; the job's text unchanged) and the YAML no longer lists them. Removing a zone sets
/// its heaters to 0 first, so this only ever takes heat away.
void VivSchedule::remove_old_starters_() {
  uint8_t done = 0;
  ESPPreferenceObject &flag = this->pref_(CLEANED_KEY, sizeof(done));
  if (flag.load(&done) && done == 1)
    return;
  int removed = 0;
  for (uint16_t id = 1; id <= OLD_STARTING_ZONES; id++)
    removed += this->remove_old_zone_(id) ? 1 : 0;
  std::vector<uint16_t> jobs;
  for (const viv_core::JobDef &j : this->jobs_list_.jobs())
    if (j.text == OLD_STARTING_JOB && this->starting_jobs_.empty())
      jobs.push_back(j.id);
  for (const uint16_t id : jobs)
    removed += this->apply_job_remove_(id).empty() ? 1 : 0;
  done = 1;
  flag.save(&done);
  global_preferences->sync();
  if (removed > 0)
    this->log_event("Removed " + std::to_string(removed) + " zones and jobs the firmware had set up by itself");
}

bool VivSchedule::remove_old_zone_(uint16_t id) {
  const std::string name = "Zone " + std::to_string(id);
  const ZoneDef *z = this->zones_.find(id);
  if (z == nullptr || z->name != name)
    return false;  // gone, or renamed: yours
  for (const StartingZone &sz : this->starting_zones_)
    if (sz.name == name)
      return false;  // the YAML still asks for it (the host tests)
  return this->apply_zone_remove_(id).empty();
}

}  // namespace viv_schedule
}  // namespace esphome
