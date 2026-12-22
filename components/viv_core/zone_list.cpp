#include "zone_list.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "watch_config.h"

namespace esphome::viv_core {

bool same_name(const std::string &a, const std::string &b) {
  return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
           return tolower(static_cast<unsigned char>(x)) == tolower(static_cast<unsigned char>(y));
         });
}

namespace {

bool printable(const std::string &s) {
  return std::all_of(s.begin(), s.end(), [](char c) { return static_cast<unsigned char>(c) >= 0x20 && c != 0x7F; });
}

std::string check_limits(const ZoneDef &z) {
  if (std::isnan(z.min) || z.min < ZONE_MIN_LOW || z.min > ZONE_MIN_HIGH)
    return "min must be 5–50 °C";
  if (std::isnan(z.max) || z.max < ZONE_MAX_LOW || z.max > ZONE_MAX_HIGH)
    return "max must be 20–55 °C";
  if (z.max - z.min < ZONE_MIN_SPAN)
    return "max must be at least 1 °C above min";
  return "";
}

}  // namespace

std::string check_watch_cut(float cut, float max) {
  if (std::isnan(cut))
    return "";
  char b[80];
  if (cut < watch::CUT_OFF_MIN || cut > watch::CUT_OFF_MAX) {
    snprintf(b, sizeof(b), "the watcher cut-off must be %.0f–%.0f °C", watch::CUT_OFF_MIN, watch::CUT_OFF_MAX);
    return b;
  }
  if (cut <= max) {
    snprintf(b, sizeof(b), "the watcher cut-off must be above the zone's max (%.1f °C)", max);
    return b;
  }
  return "";
}

std::string trimmed_name(const std::string &name) {
  const auto first = name.find_first_not_of(' ');
  if (first == std::string::npos)
    return "";
  return name.substr(first, name.find_last_not_of(' ') - first + 1);
}

bool ZoneDef::has_probe(uint8_t address) const {
  return std::find(this->probes.begin(), this->probes.end(), address) != this->probes.end();
}

std::string probes_text(const std::vector<uint8_t> &addresses) {
  std::string out;
  for (const uint8_t a : addresses)
    out += (out.empty() ? "" : ", ") + std::to_string(a);
  return (addresses.size() == 1 ? "probe " : "probes ") + out;
}

int ZoneList::index_of(uint16_t id) const {
  for (size_t i = 0; i < this->zones_.size(); i++)
    if (this->zones_[i].id == id)
      return static_cast<int>(i);
  return -1;
}

const ZoneDef *ZoneList::by_address(uint8_t address) const {
  const auto it = std::find_if(this->zones_.begin(), this->zones_.end(),
                               [address](const ZoneDef &z) { return z.has_probe(address); });
  return it == this->zones_.end() ? nullptr : &*it;
}

const ZoneDef *ZoneList::find(uint16_t id) const {
  const int i = this->index_of(id);
  return i < 0 ? nullptr : &this->zones_[static_cast<size_t>(i)];
}

std::string check_label(const std::string &name) {
  const std::string t = trimmed_name(name);
  if (t.empty() || t.size() > ZONE_NAME_MAX || !printable(t))
    return "the name must be 1–24 ordinary characters";
  return "";
}

/// A zone's probes: at least one, none twice, none another zone's, and not too many in all.
std::string ZoneList::check_probes_(const ZoneDef &z, uint16_t self) const {
  if (z.probes.empty())
    return "a zone needs a probe";
  if (z.probes.size() > MAX_ZONE_PROBES)
    return "a zone can have " + std::to_string(MAX_ZONE_PROBES) + " probes at most";
  for (const uint8_t a : z.probes) {
    if (a < PROBE_ADDRESS_MIN || a > PROBE_ADDRESS_MAX)
      return "the probe address must be 1–247";
    if (std::count(z.probes.begin(), z.probes.end(), a) > 1)
      return "probe " + std::to_string(a) + " is there twice";
    const ZoneDef *owner = this->by_address(a);
    if (owner != nullptr && owner->id != self)
      return "probe " + std::to_string(a) + " is already " + owner->name + "'s";
  }
  size_t others = 0;
  for (const ZoneDef &other : this->zones_)
    others += other.id == self ? 0 : other.probes.size();
  if (others + z.probes.size() > MAX_ZONES)
    return "zones can have " + std::to_string(MAX_ZONES) + " probes between them at most";
  return check_probe_rules(z.rules, z.probes);
}

/// Name, probes and limits, against every zone but `self`.
std::string ZoneList::check_fields_(const ZoneDef &z, uint16_t self) const {
  const std::string name = trimmed_name(z.name);
  if (name.empty())
    return "a zone needs a name";
  if (!check_label(name).empty())
    return check_label(name);
  for (const ZoneDef &other : this->zones_) {
    if (other.id != self && same_name(other.name, name))
      return "there's already a zone called " + other.name;
  }
  const std::string err = this->check_probes_(z, self);
  return err.empty() ? check_limits(z) : err;
}

std::vector<uint8_t> ZoneList::probes_apart() const {
  std::vector<uint8_t> out;
  for (const ZoneDef &z : this->zones_)
    if (z.probes.size() > 1)
      out.insert(out.end(), z.probes.begin(), z.probes.end());
  return out;
}

std::string ZoneList::check_add(const ZoneDef &z) const {
  if (this->size() >= MAX_ZONES)
    return "there are already " + std::to_string(MAX_ZONES) + " zones, the most there can be";
  return this->check_fields_(z, 0);
}

std::string ZoneList::check_update(const ZoneDef &z) const {
  const ZoneDef *now = this->find(z.id);
  if (now == nullptr)
    return "there's no such zone";
  std::string err = this->check_fields_(z, z.id);
  if (!err.empty() || std::isnan(now->watch_cut) || now->watch_cut > z.max)
    return err;
  char b[96];
  snprintf(b, sizeof(b), "max must be below its watcher cut-off (%.1f °C): change that first", now->watch_cut);
  return b;
}

std::string ZoneList::add(ZoneDef z, uint16_t *id) {
  std::string err = this->check_add(z);
  if (z.id != 0 && this->find(z.id) != nullptr)
    err = "zone id " + std::to_string(z.id) + " is in use";
  if (!err.empty())
    return err;
  if (!check_watch_cut(z.watch_cut, z.max).empty())
    z.watch_cut = NAN;  // a stored cut-off that no longer fits: back to the default
  if (z.id == 0)
    z.id = this->next_id_;
  if (z.id == 0)
    return "no zone ids left";  // 65535 zones added since the controller was new
  this->next_id_ = std::max<uint16_t>(this->next_id_, static_cast<uint16_t>(z.id + 1));
  z.name = trimmed_name(z.name);
  this->zones_.push_back(z);
  if (id != nullptr)
    *id = z.id;
  return "";
}

std::string ZoneList::update(const ZoneDef &z) {
  std::string err = this->check_update(z);
  if (!err.empty())
    return err;
  ZoneDef &mine = this->zones_[static_cast<size_t>(this->index_of(z.id))];
  const float cut = mine.watch_cut;
  mine = z;
  mine.name = trimmed_name(z.name);
  mine.watch_cut = cut;
  return "";
}

std::string ZoneList::set_watch_cut(uint16_t id, float cut) {
  const int i = this->index_of(id);
  if (i < 0)
    return "there's no such zone";
  ZoneDef &z = this->zones_[static_cast<size_t>(i)];
  std::string err = check_watch_cut(cut, z.max);
  if (!err.empty())
    return err;
  z.watch_cut = cut;
  return "";
}

std::string ZoneList::remove(uint16_t id, std::vector<int> *unlinked) {
  const int i = this->index_of(id);
  if (i < 0)
    return "there's no such zone";
  for (size_t h = 0; h < this->links_.size(); h++) {
    auto &l = this->links_[h];
    const auto it = std::find(l.begin(), l.end(), id);
    if (it == l.end())
      continue;
    l.erase(it);
    if (unlinked != nullptr)
      unlinked->push_back(static_cast<int>(h));
  }
  this->zones_.erase(this->zones_.begin() + i);
  return "";
}

const std::vector<uint16_t> &ZoneList::links(int h) const {
  static const std::vector<uint16_t> NONE;
  return h >= 0 && h < this->heaters() ? this->links_[static_cast<size_t>(h)] : NONE;
}

std::string ZoneList::set_links(int h, const std::vector<uint16_t> &ids) {
  if (h < 0 || h >= this->heaters())
    return "there's no such dimmer";
  std::vector<uint16_t> keep;
  for (const uint16_t id : ids) {
    if (this->find(id) == nullptr)
      return "there's no zone " + std::to_string(id);
    if (std::find(keep.begin(), keep.end(), id) == keep.end())
      keep.push_back(id);
  }
  this->links_[static_cast<size_t>(h)] = keep;
  return "";
}

bool ZoneList::linked(int h, uint16_t id) const {
  const auto &l = this->links(h);
  return std::find(l.begin(), l.end(), id) != l.end();
}

bool ZoneList::heated(uint16_t id) const {
  for (int h = 0; h < this->heaters(); h++)
    if (this->linked(h, id))
      return true;
  return false;
}

IndexSet ZoneList::link_indices(int h) const {
  IndexSet s;
  for (const uint16_t id : this->links(h))
    s.add(this->index_of(id));
  return s;
}

}  // namespace esphome::viv_core
