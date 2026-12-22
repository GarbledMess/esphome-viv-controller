#pragma once
// Keeps the dimmers' and relays' settings when their entities are renamed.
//
// ESPHome stores a setting under its entity's name, and Home Assistant's entities are named after
// the dimmer or relay they belong to. So naming one on the page and rebuilding (or this firmware
// calling "Heater 1" "Dimmer 1") would put its mode, gains and limits back to their defaults. This
// keeps a copy of each under a key that never changes, with the name it was stored under, and puts
// it back when the name is different.

#include "esphome/core/defines.h"

#include <cstdint>
#include <deque>
#include <string>

#include "esphome/components/number/number.h"
#include "esphome/components/select/select.h"
#include "esphome/core/preferences.h"

namespace esphome {
namespace viv_control {

class KeptSettings {
 public:
  /// `key`: what the setting is, for good ("dimmer1.mode"). `before`: the name its entity had in
  /// firmware without this ("Heater 1 mode"). Does nothing if the entity is nullptr.
  void add(const std::string &key, const std::string &before, number::Number *n);
  void add(const std::string &key, const std::string &before, select::Select *s);
  /// Once, when every entity has its own stored value (or default): puts back what a rename lost,
  /// then keeps each copy up to date.
  void restore();

 protected:
  /// A setting's copy: a number, or a select's option by position.
  struct Record {
    uint32_t magic;
    uint32_t name;  ///< hash of the entity's name when it was kept
    float value;
  };
  struct Item {
    std::string key;
    std::string before;
    number::Number *number;
    select::Select *select;
    ESPPreferenceObject pref;
    Record kept;
  };
  static uint32_t name_hash(const Item &i);
  static bool own_value(const Item &i);
  static bool value_before(const Item &i, float &value);
  static float value_now(const Item &i);
  static void set(const Item &i, float value);
  static void restore_one(Item &i);
  static void keep(Item &i);
  std::deque<Item> items_;  // a deque: the callbacks point into it
};

}  // namespace viv_control
}  // namespace esphome
