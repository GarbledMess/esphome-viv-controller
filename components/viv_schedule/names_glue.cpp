// Names you give the heaters, relays and probes on the page. Zones and jobs have their own (their
// lists). A heater or relay keeps its fixed name ("Heater 2", "Aux 1") for its entities; the name
// you give it is what the page, the event log, alarms and SCRAM's reasons call it. A probe's name
// follows it when its address changes.
//
// Kept in flash, one small record each, so none is over the host build's 255-byte limit.
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <cstring>

#include "esphome/components/viv_core/zone_list.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.names";

namespace {

constexpr uint32_t NAME_MAGIC = 0x4E414D31;         // "NAM1"
constexpr uint32_t PROBE_NAMES_MAGIC = 0x504E4D31;  // "PNM1"
constexpr size_t MAX_PROBE_NAMES = 32;
const char *const HEATER_NAME_KEY = "viv_hname_v1_";  // + heater number
const char *const RELAY_NAME_KEY = "viv_rname_v1_";   // + relay number (in the relay list)
const char *const PROBE_NAME_KEY = "viv_pname_v1_";   // + probe address
const char *const PROBE_NAMES_KEY = "viv_pnames_v1";  // which addresses have a name

struct NameRecord {
  uint32_t magic;
  char name[viv_core::ZONE_NAME_MAX + 1];
};

struct ProbeNamesRecord {
  uint32_t magic;
  uint8_t count;
  uint8_t addresses[MAX_PROBE_NAMES];
};

std::string key(const char *prefix, unsigned n) { return prefix + std::to_string(n); }

/// A stored name, or `own` if it's only what earlier firmware called it ("Heater 2", "Aux 1").
std::string stored_label(const NameRecord &rec, const std::string &own) {
  std::string name(rec.name, strnlen(rec.name, viv_core::ZONE_NAME_MAX));
  const std::string number = own.substr(own.find_last_of(' ') + 1);
  return name == "Heater " + number || name == "Aux " + number ? own : name;
}

NameRecord record_of(const std::string &name) {
  NameRecord rec{};
  rec.magic = NAME_MAGIC;
  strncpy(rec.name, name.c_str(), viv_core::ZONE_NAME_MAX);
  return rec;
}

}  // namespace

/// GET /api/sections: [{name, entities: [names]}], in page order. Set at build, so it never changes.
std::string VivSchedule::sections_json() const {
  JsonDocument doc;
  JsonArray list = doc.to<JsonArray>();
  for (const auto &s : this->sections_) {
    JsonObject o = list.add<JsonObject>();
    o["name"] = s.first;
    JsonArray names = o["entities"].to<JsonArray>();
    for (const std::string &n : s.second)
      names.add(n);
  }
  return serialize(doc);
}

/// At start-up, before viv_control: the stored names.
void VivSchedule::load_names_() {
  NameRecord rec{};
  for (size_t h = 0; h < this->heaters_.size(); h++)
    if (this->pref_(key(HEATER_NAME_KEY, h + 1), sizeof(rec)).load(&rec) && rec.magic == NAME_MAGIC)
      this->heaters_[h].label = stored_label(rec, this->heaters_[h].name);
  for (size_t i = 0; i < this->relays_.size(); i++)
    if (this->pref_(key(RELAY_NAME_KEY, i + 1), sizeof(rec)).load(&rec) && rec.magic == NAME_MAGIC)
      this->relays_[i].label = stored_label(rec, this->relays_[i].name);
  ProbeNamesRecord index{};
  if (!this->pref_(PROBE_NAMES_KEY, sizeof(index)).load(&index) || index.magic != PROBE_NAMES_MAGIC)
    return;
  for (size_t k = 0; k < index.count && k < MAX_PROBE_NAMES; k++) {
    const uint8_t a = index.addresses[k];
    if (this->pref_(key(PROBE_NAME_KEY, a), sizeof(rec)).load(&rec) && rec.magic == NAME_MAGIC)
      this->probe_names_[a].assign(rec.name, strnlen(rec.name, viv_core::ZONE_NAME_MAX));
  }
  ESP_LOGI(TAG, "%u probe names", static_cast<unsigned>(this->probe_names_.size()));
}

void VivSchedule::set_heater_name_handler(std::function<void(int, const std::string &)> &&f) {
  this->heater_named_ = std::move(f);
  for (size_t h = 0; h < this->heaters_.size(); h++)
    this->heater_named_(static_cast<int>(h), this->heaters_[h].label);
}

std::string VivSchedule::probe_name(uint8_t address) const {
  const auto it = this->probe_names_.find(address);
  return it == this->probe_names_.end() ? "" : it->second;
}

void VivSchedule::set_entity_names(const std::string &own, const std::string &prefix, std::vector<std::string> names) {
  for (HeaterConfig &h : this->heaters_)
    if (h.name == own) {
      h.entity_prefix = prefix;
      h.entities = std::move(names);
      return;
    }
  for (RelayConfig &r : this->relays_)
    if (r.name == own) {
      r.entity_prefix = prefix;
      r.entities = std::move(names);
      return;
    }
}

/// Why heater or relay `self` (its own name) can't be called `name`: Home Assistant's entities
/// are named after it at the next build, so no two heaters or relays may share a name, nor take
/// another's own name ("Heater 2").
std::string VivSchedule::name_taken_(const std::string &self, const std::string &name) const {
  const auto same = [&name](const std::string &other) { return viv_core::same_name(other, name); };
  for (const HeaterConfig &h : this->heaters_)
    if (h.name != self && (same(h.name) || same(h.label)))
      return h.label + " is already called that";
  for (const RelayConfig &r : this->relays_)
    if (r.name != self && (same(r.name) || same(r.label)))
      return r.label + " is already called that";
  return "";
}

/// The own name of heater or relay `which` (1-based) of `kind`, or "" if there's no such one.
std::string VivSchedule::own_name_(const std::string &kind, long which) const {
  if (kind == "dimmer" && which >= 1 && which <= static_cast<long>(this->heaters_.size()))
    return this->heaters_[which - 1].name;
  if (kind == "relay" && which >= 1 && which <= static_cast<long>(this->relays_.size()))
    return this->relays_[which - 1].name;
  return "";
}

std::string VivSchedule::queue_name(const std::string &kind, long which, const std::string &name) {
  std::lock_guard<std::mutex> lock(this->lists_mutex_);
  const std::string t = viv_core::trimmed_name(name);
  if (!t.empty() && !viv_core::check_label(t).empty())
    return viv_core::check_label(t);
  if (t.find('/') != std::string::npos)
    return "a name can't have a / in it";  // its entities take the name, and their web addresses can't
  if (kind == "probe")
    return this->queue_probe_name_(which, t);
  const std::string own = this->own_name_(kind, which);
  if (own.empty())
    return kind == "dimmer" || kind == "relay" ? "there's no such " + kind : "kind must be dimmer, relay or probe";
  if (kind == "relay" && own.rfind("Relay ", 0) != 0)
    return "only the relays are named";
  const std::string taken = t.empty() ? "" : this->name_taken_(own, t);
  if (!taken.empty())
    return taken;
  const int w = static_cast<int>(which);
  this->defer([this, kind, w, t]() { this->apply_name_(kind, w, t); });
  return "";
}

std::string VivSchedule::queue_probe_name_(long address, const std::string &t) {
  if (address < 1 || address > viv_core::PROBE_ADDRESS_MAX)
    return "there's no such probe";
  if (address == viv_core::PROBE_NEW_ADDRESS)
    return "a new probe is named once it has an address of its own";
  const auto a = static_cast<uint8_t>(address);
  if (!t.empty() && this->probe_names_.size() >= MAX_PROBE_NAMES && this->probe_names_.count(a) == 0)
    return "there are already " + std::to_string(MAX_PROBE_NAMES) + " probe names, the most there can be";
  const int w = static_cast<int>(address);
  this->defer([this, w, t]() { this->apply_name_("probe", w, t); });
  return "";
}

/// Main loop: the name set, kept, and passed on (heaters to the controller; all to the jobs).
void VivSchedule::apply_name_(const std::string &kind, int which, const std::string &name) {
  const std::pair<std::string, std::string> change = kind == "probe"
                                                         ? this->rename_probe_(static_cast<uint8_t>(which), name)
                                                         : this->rename_output_(kind == "dimmer", which - 1, name);
  this->jobs_limits_changed_();
  if (change.first != change.second)
    this->log_event("Renamed: " + change.first + " is now " + change.second);
}

/// Heater or relay `i` (0-based) called `name` ("": its fixed name again). Returns before, after.
std::pair<std::string, std::string> VivSchedule::rename_output_(bool heater, int i, const std::string &name) {
  std::string &label = heater ? this->heaters_[i].label : this->relays_[i].label;
  const std::string &fixed = heater ? this->heaters_[i].name : this->relays_[i].name;
  const std::string was = label;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    label = name.empty() ? fixed : name;
  }
  const NameRecord rec = record_of(label);
  this->pref_(key(heater ? HEATER_NAME_KEY : RELAY_NAME_KEY, i + 1), sizeof(rec)).save(&rec);
  global_preferences->sync();
  if (heater && this->heater_named_)
    this->heater_named_(i, label);
  return {was, label};
}

/// The probe at `a` called `name` ("": no name). Returns before, after (unnamed: "Probe <a>").
std::pair<std::string, std::string> VivSchedule::rename_probe_(uint8_t a, const std::string &name) {
  const std::string number = "Probe " + std::to_string(a);
  const std::string was = this->probe_name(a);
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (name.empty())
      this->probe_names_.erase(a);
    else
      this->probe_names_[a] = name;
  }
  if (!name.empty()) {
    const NameRecord rec = record_of(name);
    this->pref_(key(PROBE_NAME_KEY, a), sizeof(rec)).save(&rec);
  }
  this->save_probe_names_();
  return {was.empty() ? number : was, name.empty() ? number : name};
}

void VivSchedule::save_probe_names_() {
  ProbeNamesRecord index{};
  index.magic = PROBE_NAMES_MAGIC;
  for (const auto &kv : this->probe_names_)
    if (index.count < MAX_PROBE_NAMES)
      index.addresses[index.count++] = kv.first;
  this->pref_(PROBE_NAMES_KEY, sizeof(index)).save(&index);
  global_preferences->sync();
}

/// A probe that changed address keeps its name.
void VivSchedule::move_probe_name_(uint8_t from, uint8_t to) {
  const std::string name = this->probe_name(from);
  if (name.empty())
    return;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    this->probe_names_.erase(from);
    this->probe_names_[to] = name;
  }
  const NameRecord rec = record_of(name);
  this->pref_(key(PROBE_NAME_KEY, to), sizeof(rec)).save(&rec);
  this->save_probe_names_();
}

}  // namespace viv_schedule
}  // namespace esphome
