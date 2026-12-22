#include "kept_settings.h"

#include <cmath>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_control {

static const char *const TAG = "viv_control.settings";
static constexpr uint32_t KEPT_MAGIC = 0x4B505431;   // "KPT1"
static const char *const KEPT_KEY = "viv_kept_v1_";  // + the setting's key

namespace {

const EntityBase *entity_of(const number::Number *n, const select::Select *s) {
  return n != nullptr ? static_cast<const EntityBase *>(n) : static_cast<const EntityBase *>(s);
}

template <typename T>
bool load(uint32_t key, T &out) {
  ESPPreferenceObject p = global_preferences->make_preference<T>(key);
  return p.load(&out);
}

/// What ESPHome stored for an entity called `name`. From 2026.12 its key is the name's own hash;
/// before, the hash of the name made into an object id.
template <typename T>
bool load_named(const std::string &name, T &out) {
  return load(fnv1_hash(name), out) || load(fnv1_hash_object_id(name.c_str(), name.size()), out);
}

}  // namespace

void KeptSettings::add(const std::string &key, const std::string &before, number::Number *n) {
  if (n != nullptr)
    this->items_.push_back({key, before, n, nullptr, {}, {}});
}

void KeptSettings::add(const std::string &key, const std::string &before, select::Select *s) {
  if (s != nullptr)
    this->items_.push_back({key, before, nullptr, s, {}, {}});
}

uint32_t KeptSettings::name_hash(const Item &i) {
  char buffer[ENTITY_NAME_BUF_SIZE];
  const auto name = entity_of(i.number, i.select)->get_name_to(buffer);
  return fnv1_hash(std::string(name.c_str(), name.size()));
}

/// ESPHome has a value stored under the entity's name as it is now.
bool KeptSettings::own_value(const Item &i) {
  if (i.number != nullptr) {
    float v;
    return i.number->make_entity_preference<float>().load(&v);
  }
  size_t index;
  return i.select->make_entity_preference<size_t>().load(&index);
}

/// The value stored under the name it had in earlier firmware, if there is one.
bool KeptSettings::value_before(const Item &i, float &value) {
  if (i.number != nullptr)
    return load_named(i.before, value) && std::isfinite(value);
  size_t index = 0;
  if (!load_named(i.before, index) || !i.select->has_index(index))
    return false;
  value = static_cast<float>(index);
  return true;
}

float KeptSettings::value_now(const Item &i) {
  if (i.number != nullptr)
    return i.number->state;
  const auto index = i.select->active_index();
  return index.has_value() ? static_cast<float>(*index) : NAN;
}

void KeptSettings::set(const Item &i, float value) {
  if (i.number != nullptr)
    i.number->make_call().set_value(value).perform();
  else if (i.select->has_index(static_cast<size_t>(value)))
    i.select->make_call().set_index(static_cast<size_t>(value)).perform();
}

void KeptSettings::restore_one(Item &i) {
  i.pref = global_preferences->make_preference<Record>(fnv1_hash(KEPT_KEY + i.key));
  const bool kept = i.pref.load(&i.kept) && i.kept.magic == KEPT_MAGIC;
  float value = NAN;
  if (kept && i.kept.name != name_hash(i))
    value = i.kept.value;  // renamed since: its own stored value, if any, is from longer ago
  else if (!kept && !own_value(i))
    value_before(i, value);
  if (std::isfinite(value)) {
    set(i, value);
    char buffer[ENTITY_NAME_BUF_SIZE];
    ESP_LOGI(TAG, "%s: setting carried over to its new name",
             entity_of(i.number, i.select)->get_name_to(buffer).c_str());
  }
  if (!kept)
    i.kept = Record{};
}

/// The copy brought up to date, if the value or the name has changed.
void KeptSettings::keep(Item &i) {
  const float value = value_now(i);
  const uint32_t name = name_hash(i);
  if (!std::isfinite(value) || (i.kept.magic == KEPT_MAGIC && i.kept.name == name && i.kept.value == value))
    return;
  i.kept = Record{KEPT_MAGIC, name, value};
  i.pref.save(&i.kept);
}

void KeptSettings::restore() {
  for (Item &i : this->items_) {
    restore_one(i);
    keep(i);
    Item *item = &i;
    if (i.number != nullptr)
      i.number->add_on_state_callback([item](float) { keep(*item); });
    else
      i.select->add_on_state_callback([item](size_t) { keep(*item); });
  }
}

}  // namespace viv_control
}  // namespace esphome
