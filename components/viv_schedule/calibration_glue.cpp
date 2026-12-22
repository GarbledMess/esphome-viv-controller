// Each probe's calibration, set on the page's Probes tab: kept here in flash, by address, and passed on
// to the controller, which corrects every reading with it (viv_core/calibration.h).
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <cmath>
#include <cstdio>

namespace esphome {
namespace viv_schedule {

using viv_core::ProbeOffset;

namespace {

constexpr uint32_t OFFSETS_MAGIC = 0x50434C31;  // "PCL1"
const char *const OFFSETS_KEY = "viv_pcal_v1";
/// As many as fit in the host build's 255-byte limit; zones have at most 16 probes between them.
constexpr size_t MAX_OFFSETS = 48;

struct __attribute__((packed)) OffsetsRecord {
  struct __attribute__((packed)) Item {
    uint8_t address;
    int16_t temp10;      ///< tenths of a °C
    int16_t humidity10;  ///< tenths of a % RH
  };
  uint32_t magic;
  uint8_t count;
  Item items[MAX_OFFSETS];
};

int16_t tenths(float v) { return static_cast<int16_t>(std::lround(v * 10.0f)); }

}  // namespace

/// At start-up, before viv_control.
void VivSchedule::load_probe_offsets_() {
  OffsetsRecord rec{};
  if (!this->pref_(OFFSETS_KEY, sizeof(rec)).load(&rec) || rec.magic != OFFSETS_MAGIC)
    return;
  for (size_t i = 0; i < rec.count && i < MAX_OFFSETS; i++) {
    const ProbeOffset o{static_cast<float>(rec.items[i].temp10) / 10.0f,
                        static_cast<float>(rec.items[i].humidity10) / 10.0f};
    if (viv_core::check_probe_offset(o).empty())
      this->probe_offsets_[rec.items[i].address] = o;
  }
}

void VivSchedule::save_probe_offsets_() {
  OffsetsRecord rec{};
  rec.magic = OFFSETS_MAGIC;
  for (const auto &kv : this->probe_offsets_)
    if (rec.count < MAX_OFFSETS)
      rec.items[rec.count++] = {kv.first, tenths(kv.second.temp), tenths(kv.second.humidity)};
  this->pref_(OFFSETS_KEY, sizeof(rec)).save(&rec);
  global_preferences->sync();
}

void VivSchedule::set_probe_offset_handler(std::function<void(uint8_t, const ProbeOffset &)> &&f) {
  this->probe_offset_changed_ = std::move(f);
  for (const auto &kv : this->probe_offsets_)
    this->probe_offset_changed_(kv.first, kv.second);
}

ProbeOffset VivSchedule::probe_offset_(uint8_t address) const {
  const auto it = this->probe_offsets_.find(address);
  return it == this->probe_offsets_.end() ? ProbeOffset{} : it->second;
}

std::string VivSchedule::queue_probe_offset(long address, const ProbeOffset &offset) {
  if (address <= viv_core::PROBE_NEW_ADDRESS || address > viv_core::PROBE_ADDRESS_MAX)
    return "a probe is calibrated once it has an address of its own, 2 to 247";
  const std::string err = viv_core::check_probe_offset(offset);
  if (!err.empty())
    return err;
  const auto a = static_cast<uint8_t>(address);
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (!offset.none() && this->probe_offsets_.size() >= MAX_OFFSETS && this->probe_offsets_.count(a) == 0)
      return "there are already " + std::to_string(MAX_OFFSETS) + " calibrated probes, the most there can be";
  }
  const ProbeOffset o{viv_core::to_tenth(offset.temp), viv_core::to_tenth(offset.humidity)};
  this->defer([this, a, o]() {
    this->apply_probe_offset_(a, o);
    const std::string name = this->probe_name(a);
    char text[96];
    snprintf(text, sizeof(text), " calibrated: %+.1f C, %+.1f %% RH added to what it reads", o.temp, o.humidity);
    this->log_event((name.empty() ? "Probe " + std::to_string(a) : name) + text);
  });
  return "";
}

/// Main loop: the correction set, kept, and passed on.
void VivSchedule::apply_probe_offset_(uint8_t address, const ProbeOffset &offset) {
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (offset.none())
      this->probe_offsets_.erase(address);
    else
      this->probe_offsets_[address] = offset;
  }
  this->save_probe_offsets_();
  if (this->probe_offset_changed_)
    this->probe_offset_changed_(address, offset);
}

/// A probe that changed address keeps its calibration, and whatever is next at the old one starts without.
void VivSchedule::move_probe_offset_(uint8_t from, uint8_t to) {
  const ProbeOffset o = this->probe_offset_(from);
  if (o.none() && this->probe_offset_(to).none())
    return;
  this->apply_probe_offset_(to, o);
  this->apply_probe_offset_(from, {});
}

}  // namespace viv_schedule
}  // namespace esphome
