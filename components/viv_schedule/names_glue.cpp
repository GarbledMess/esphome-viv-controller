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

NameRecord record_of(const std::string &name) {
  NameRecord rec{};
  rec.magic = NAME_MAGIC;
  strncpy(rec.name, name.c_str(), viv_core::ZONE_NAME_MAX);
  return rec;
}

}  // namespace

/// At start-up, before viv_control: the stored names.
void VivSchedule::load_names_() {
  NameRecord rec{};
  for (size_t h = 0; h < this->heaters_.size(); h++)
    if (this->pref_(key(HEATER_NAME_KEY, h + 1), sizeof(rec)).load(&rec) && rec.magic == NAME_MAGIC)
      this->heaters_[h].label.assign(rec.name, strnlen(rec.name, viv_core::ZONE_NAME_MAX));
  for (size_t i = 0; i < this->relays_.size(); i++)
    if (this->pref_(key(RELAY_NAME_KEY, i + 1), sizeof(rec)).load(&rec) && rec.magic == NAME_MAGIC)
      this->relays_[i].label.assign(rec.name, strnlen(rec.name, viv_core::ZONE_NAME_MAX));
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

std::string VivSchedule::queue_name(const std::string &kind, long which, const std::string &name) {
  const std::string t = viv_core::trimmed_name(name);
  if (!t.empty() && !viv_core::check_label(t).empty())
    return viv_core::check_label(t);
  long count = 0;
  if (kind == "heater")
    count = static_cast<long>(this->heaters_.size());
  else if (kind == "relay")
    count = static_cast<long>(this->relays_.size());
  else if (kind == "probe")
    count = viv_core::PROBE_ADDRESS_MAX;
  else
    return "kind must be heater, relay or probe";
  if (which < 1 || which > count)
    return "there's no such " + kind;
  if (kind == "probe" && which == viv_core::PROBE_NEW_ADDRESS)
    return "a new probe is named once it has an address of its own";
  if (kind == "probe" && !t.empty() && this->probe_names_.size() >= MAX_PROBE_NAMES &&
      this->probe_names_.count(static_cast<uint8_t>(which)) == 0)
    return "there are already " + std::to_string(MAX_PROBE_NAMES) + " probe names, the most there can be";
  const int w = static_cast<int>(which);
  this->defer([this, kind, w, t]() { this->apply_name_(kind, w, t); });
  return "";
}

/// Main loop: the name set, kept, and passed on (heaters to the controller; all to the jobs).
void VivSchedule::apply_name_(const std::string &kind, int which, const std::string &name) {
  const std::pair<std::string, std::string> change = kind == "probe"
                                                         ? this->rename_probe_(static_cast<uint8_t>(which), name)
                                                         : this->rename_output_(kind == "heater", which - 1, name);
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
