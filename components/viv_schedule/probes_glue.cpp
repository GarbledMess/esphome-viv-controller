// The page's Probes tab: every probe on the RS485 bus (viv_core/probe_poll.h finds them between
// the zones' own polls), which zone uses each, addresses where more than one probe answers at
// once, and changing a probe's address.
//
// The poller lives on the main loop (viv_control's probe bus); the web server's task only reads a
// copy taken here every second (/api/probes) and asks for a scan or a change through defer().
#include "viv_schedule.h"
#include "esphome/core/defines.h"

#include <algorithm>
#include <cmath>

namespace esphome {
namespace viv_schedule {

namespace {

constexpr uint32_t KNOWN_MAGIC = 0x504B4E32;  // "PKN2"
/// v2: only addresses a probe has answered at, or has said it stored. The v1 record also held every
/// address handed out to a probe that never took it (up to 20 on one controller), so it's left
/// unread: the probes plugged in are found again within seconds, and their addresses kept from then.
const char *const KNOWN_KEY = "viv_pknown_v2";

/// Every address a probe has had: one bit each.
struct KnownRecord {
  uint32_t magic;
  uint8_t bits[viv_core::PROBE_ADDRESS_MAX / 8 + 1];
};

const char *const NEW_ADDRESS_TAKEN =
    "address 1 is where new probes arrive: the controller gives each one an address of its own";

const char *readdress_text(viv_core::Readdress r) {
  switch (r) {
    case viv_core::Readdress::PENDING:
    case viv_core::Readdress::CHECKING:
      return "checking";
    case viv_core::Readdress::DONE:
      return "done";
    case viv_core::Readdress::NOT_YET:
      return "power_cycle";
    case viv_core::Readdress::UNCONFIRMED:
      return "unconfirmed";
    case viv_core::Readdress::UNREADABLE:
      return "unreadable";
    default:
      return "idle";
  }
}

/// o[key]: a number to one decimal, or null if there's none. (Not a JsonVariant parameter: o["key"]
/// turned into a JsonVariant before the key exists is a null variant, and setting it does nothing.)
void set_tenths(JsonObject o, const char *key, float v) {
  if (std::isfinite(v))
    o[key] = std::round(v * 10.0f) / 10.0f;
  else
    o[key] = nullptr;
}

/// Bytes as they'd be written down: "01 04 04".
std::string hex_text(const std::vector<uint8_t> &bytes) {
  static const char *const DIGITS = "0123456789ABCDEF";
  std::string out;
  for (const uint8_t b : bytes) {
    if (!out.empty())
      out += ' ';
    out += DIGITS[b >> 4];
    out += DIGITS[b & 0x0F];
  }
  return out;
}

}  // namespace

/// The addresses already taken, so a probe on the shelf never finds another at its address.
void VivSchedule::load_known_probes_() {
  this->known_probes_loaded_ = true;
  KnownRecord rec{};
  if (!this->pref_(KNOWN_KEY, sizeof(rec)).load(&rec) || rec.magic != KNOWN_MAGIC)
    return;
  for (int a = 1; a <= viv_core::PROBE_ADDRESS_MAX; a++) {
    if (!(rec.bits[a / 8] & (1 << (a % 8))))
      continue;
    this->probes_->add_known(static_cast<uint8_t>(a));
    this->known_probes_saved_++;
  }
}

void VivSchedule::save_known_probes_() {
  const std::vector<uint8_t> &known = this->probes_->known();
  if (known.size() == this->known_probes_saved_)
    return;
  KnownRecord rec{};
  rec.magic = KNOWN_MAGIC;
  for (const uint8_t a : known)
    rec.bits[a / 8] |= static_cast<uint8_t>(1 << (a % 8));
  this->pref_(KNOWN_KEY, sizeof(rec)).save(&rec);
  global_preferences->sync();  // at once: the next thing done is often switching off to replug it
  this->known_probes_saved_ = known.size();
}

/// Each new probe's address, once it's stored it, in the log.
void VivSchedule::log_new_probe_() {
  const viv_core::ProbePoller &p = *this->probes_;
  if (p.readdress_state() != viv_core::Readdress::NOT_YET || p.readdress_from() != viv_core::PROBE_NEW_ADDRESS ||
      p.readdress_to() == this->new_probe_logged_)
    return;
  this->new_probe_logged_ = p.readdress_to();
  this->log_event("New probe set to address " + std::to_string(this->new_probe_logged_));
}

/// Every second (main loop): /api/probes' answer, from the poller and the zone list.
void VivSchedule::probes_tick_() {
  if (this->probes_ == nullptr)
    return;
  if (!this->known_probes_loaded_)
    this->load_known_probes_();
  this->save_known_probes_();
  this->log_new_probe_();
  const viv_core::ProbePoller &p = *this->probes_;
  JsonDocument doc;
  doc["available"] = true;
  doc["scanning"] = p.scanning();
  doc["at"] = p.scan_position();
  doc["max"] = viv_core::PROBE_ADDRESS_MAX;
  doc["next"] = p.next_free();  // what a new probe at address 1 would be given
  JsonArray found = doc["found"].to<JsonArray>();
  for (const viv_core::ProbeAnswer &a : p.found()) {
    JsonObject o = found.add<JsonObject>();
    o["address"] = a.address;
    o["answering"] = a.ok;
    const std::string name = this->probe_name(a.address);
    if (name.empty())
      o["name"] = nullptr;
    else
      o["name"] = name;
    set_tenths(o, "temp", a.temperature);
    set_tenths(o, "rh", a.humidity);
    const viv_core::ZoneDef *z = this->zones_.by_address(a.address);
    if (z != nullptr)
      o["zone"] = z->name;
    else
      o["zone"] = nullptr;
  }
  JsonArray garbled = doc["garbled"].to<JsonArray>();
  for (const uint8_t a : p.garbled())
    garbled.add(a);
  doc["garbled_reply"] = hex_text(p.garbled_reply());
  JsonObject re = doc["readdress"].to<JsonObject>();
  re["state"] = readdress_text(p.readdress_state());
  re["from"] = p.readdress_from();
  re["to"] = p.readdress_to();
  std::string out;
  serializeJson(doc, out);
  std::lock_guard<std::mutex> lock(this->probes_mutex_);
  this->probes_json_ = std::move(out);
  this->probes_garbled_ = p.garbled();
}

std::string VivSchedule::probes_json() {
  std::lock_guard<std::mutex> lock(this->probes_mutex_);
  if (!this->probes_json_.empty())
    return this->probes_json_;
  JsonDocument doc;  // no probe bus, or not ticked yet
  doc["available"] = false;
  std::string out;
  serializeJson(doc, out);
  return out;
}

std::string VivSchedule::queue_probe_scan() {
  if (this->probes_ == nullptr)
    return "this build has no probe bus";
  this->defer([this]() {
    this->probes_->start_scan();
    this->log_event("Finding probes on the bus");
  });
  return "";
}

/// Why the probe at `from` can't be given address `to` ("" if it can). Takes lists_mutex_ and
/// probes_mutex_ itself.
std::string VivSchedule::readdress_problem_(long from, long to) {
  if (this->probes_ == nullptr)
    return "this build has no probe bus";
  if (from < 1 || from > viv_core::PROBE_ADDRESS_MAX || to < 1 || to > viv_core::PROBE_ADDRESS_MAX)
    return "addresses are 1 to 247";
  if (from == to)
    return "that's already its address";
  if (to == viv_core::PROBE_NEW_ADDRESS)
    return NEW_ADDRESS_TAKEN;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (this->zones_.by_address(static_cast<uint8_t>(to)) != nullptr)
      return "a zone already uses probe " + std::to_string(to);
  }
  std::lock_guard<std::mutex> lock(this->probes_mutex_);
  const auto &g = this->probes_garbled_;
  if (std::find(g.begin(), g.end(), static_cast<uint8_t>(from)) != g.end())
    return "the replies at address " + std::to_string(from) +
           " are garbled: if several probes share it, changing it would change them all. "
           "Leave only one connected at that address";
  return "";
}

std::string VivSchedule::queue_readdress(long from, long to) {
  const std::string err = this->readdress_problem_(from, to);
  if (!err.empty())
    return err;
  const auto f = static_cast<uint8_t>(from);
  const auto t = static_cast<uint8_t>(to);
  this->defer([this, f, t]() {
    if (!this->probes_->readdress(f, t))
      return;
    this->move_probe_name_(f, t);
    this->log_event("Probe " + std::to_string(f) + " asked to change to address " + std::to_string(t));
  });
  return "";
}

std::string VivSchedule::queue_probe_move(long from, long to) {
  std::string err = this->readdress_problem_(from, to);
  if (!err.empty())
    return err;
  viv_core::ZoneDef z;
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    const viv_core::ZoneDef *now = this->zones_.by_address(static_cast<uint8_t>(from));
    if (now == nullptr)
      return "no zone uses probe " + std::to_string(from);
    z = *now;
  }
  z.address = static_cast<uint8_t>(to);
  const auto f = static_cast<uint8_t>(from);
  this->defer([this, f, z]() {
    if (!this->probes_->readdress(f, z.address)) {
      this->log_event("Probe move refused: another address change is still going on");
      return;
    }
    this->move_probe_name_(f, z.address);
    if (this->apply_zone_change("edit", z).empty())
      this->log_event(z.name + "'s probe asked to move from address " + std::to_string(f) + " to " +
                      std::to_string(z.address) + ", from its next power-up");
  });
  return "";
}

}  // namespace viv_schedule
}  // namespace esphome
