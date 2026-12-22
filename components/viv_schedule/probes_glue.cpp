// The page's Probes tab: every probe on the RS485 bus (viv_core/probe_poll.h finds them between
// the zones' own polls), which zone uses each, changing a probe's address, and the addresses kept
// for probes that aren't plugged in (which can be freed).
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

constexpr uint32_t KEPT_MAGIC = 0x504B4E33;  // "PKN3"
/// v3: the addresses a probe has answered at, and those given to a probe that hasn't answered there
/// yet. Both are kept for their probe until freed on the page.
const char *const KEPT_KEY = "viv_pknown_v3";
/// v2 held one list; it's read once into "given", so nothing it kept is handed out again without
/// being freed on the page. (v1 is left unread: it held every address ever handed out.)
constexpr uint32_t KNOWN_V2_MAGIC = 0x504B4E32;  // "PKN2"
const char *const KNOWN_V2_KEY = "viv_pknown_v2";

constexpr size_t BITMAP_BYTES = viv_core::PROBE_ADDRESS_MAX / 8 + 1;

struct KnownV2Record {
  uint32_t magic;
  uint8_t bits[BITMAP_BYTES];
};

struct KeptRecord {
  uint32_t magic;
  uint8_t known[BITMAP_BYTES];
  uint8_t given[BITMAP_BYTES];
};

bool bit(const uint8_t *bits, int address) { return (bits[address / 8] & (1 << (address % 8))) != 0; }

void set_bits(uint8_t *bits, const std::vector<uint8_t> &addresses) {
  for (const uint8_t a : addresses)
    bits[a / 8] |= static_cast<uint8_t>(1 << (a % 8));
}

const char *const NEW_ADDRESS_TAKEN =
    "address 1 is where new probes arrive: the controller gives each one an address of its own";

const char *readdress_text(viv_core::Readdress r) {
  switch (r) {
    case viv_core::Readdress::PENDING:
    case viv_core::Readdress::SENT:
      return "checking";
    case viv_core::Readdress::DONE:
      return "done";
    case viv_core::Readdress::NOT_YET:
      return "power_cycle";
    case viv_core::Readdress::UNCONFIRMED:
      return "unconfirmed";
    default:
      return "idle";
  }
}

bool answering(const viv_core::ProbePoller &p, uint8_t address) {
  return std::any_of(p.found().begin(), p.found().end(),
                     [address](const viv_core::ProbeAnswer &a) { return a.address == address && a.ok; });
}

}  // namespace

/// The addresses kept for probes, so a probe on the shelf never finds another at its address.
void VivSchedule::load_kept_probes_() {
  this->kept_probes_loaded_ = true;
  KeptRecord rec{};
  if (this->pref_(KEPT_KEY, sizeof(rec)).load(&rec) && rec.magic == KEPT_MAGIC) {
    for (int a = 2; a <= viv_core::PROBE_ADDRESS_MAX; a++) {
      if (bit(rec.known, a))
        this->probes_->add_known(static_cast<uint8_t>(a));
      else if (bit(rec.given, a))
        this->probes_->add_given(static_cast<uint8_t>(a));
    }
    return;
  }
  KnownV2Record old{};
  if (!this->pref_(KNOWN_V2_KEY, sizeof(old)).load(&old) || old.magic != KNOWN_V2_MAGIC)
    return;
  for (int a = 2; a <= viv_core::PROBE_ADDRESS_MAX; a++) {
    if (bit(old.bits, a))
      this->probes_->add_given(static_cast<uint8_t>(a));
  }
}

void VivSchedule::save_kept_probes_() {
  const viv_core::ProbePoller &p = *this->probes_;
  if (p.kept_version() == this->kept_probes_saved_)
    return;
  KeptRecord rec{};
  rec.magic = KEPT_MAGIC;
  set_bits(rec.known, p.known());
  set_bits(rec.given, p.given());
  this->pref_(KEPT_KEY, sizeof(rec)).save(&rec);
  global_preferences->sync();  // at once: the next thing done is often unplugging the probe
  this->kept_probes_saved_ = p.kept_version();
}

/// Each new probe's address, once it's been told it, in the log.
void VivSchedule::log_new_probe_() {
  const viv_core::ProbePoller &p = *this->probes_;
  const bool told =
      p.readdress_state() == viv_core::Readdress::NOT_YET || p.readdress_state() == viv_core::Readdress::UNCONFIRMED;
  if (!told || p.readdress_from() != viv_core::PROBE_NEW_ADDRESS || p.readdress_to() == this->new_probe_logged_)
    return;
  this->new_probe_logged_ = p.readdress_to();
  this->log_event("New probe set to address " + std::to_string(this->new_probe_logged_));
}

/// Every second (main loop): /api/probes' answer, from the poller and the zone list.
void VivSchedule::probes_tick_() {
  if (this->probes_ == nullptr)
    return;
  if (!this->kept_probes_loaded_)
    this->load_kept_probes_();
  this->save_kept_probes_();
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
    const viv_core::ProbeOffset offset = this->probe_offset_(a.address);
    set_number(o, "temp", viv_core::corrected_temp(a.temperature, offset.temp));
    set_number(o, "rh", viv_core::corrected_humidity(a.humidity, offset.humidity));
    set_number(o, "raw_temp", a.temperature);  // what the probe itself says
    set_number(o, "raw_rh", a.humidity);
    set_number(o, "offset_temp", offset.temp);
    set_number(o, "offset_rh", offset.humidity);
    const viv_core::ZoneDef *z = this->zones_.by_address(a.address);
    if (z != nullptr)
      o["zone"] = z->name;
    else
      o["zone"] = nullptr;
  }
  // Addresses kept for probes that aren't answering now: "had" if a probe has answered there.
  JsonArray kept = doc["kept"].to<JsonArray>();
  std::vector<uint8_t> all = p.known();
  all.insert(all.end(), p.given().begin(), p.given().end());
  std::sort(all.begin(), all.end());
  for (const uint8_t a : all) {
    if (answering(p, a) || this->zones_.by_address(a) != nullptr)
      continue;
    JsonObject o = kept.add<JsonObject>();
    o["address"] = a;
    o["had"] = std::find(p.known().begin(), p.known().end(), a) != p.known().end();
  }
  JsonObject re = doc["readdress"].to<JsonObject>();
  re["state"] = readdress_text(p.readdress_state());
  re["from"] = p.readdress_from();
  re["to"] = p.readdress_to();
  std::string out = serialize(doc);
  std::lock_guard<std::mutex> lock(this->probes_mutex_);
  this->probes_json_ = std::move(out);
  this->probes_kept_ = std::move(all);
}

std::string VivSchedule::probes_json() {
  std::lock_guard<std::mutex> lock(this->probes_mutex_);
  if (!this->probes_json_.empty())
    return this->probes_json_;
  JsonDocument doc;  // no probe bus, or not ticked yet
  doc["available"] = false;
  return serialize(doc);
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
  const auto &k = this->probes_kept_;
  if (std::find(k.begin(), k.end(), static_cast<uint8_t>(to)) != k.end())
    return "address " + std::to_string(to) +
           " is kept for another probe. If that probe is gone for good, free the address first";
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
    this->move_probe_offset_(f, t);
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
  const auto f = static_cast<uint8_t>(from);
  const auto t = static_cast<uint8_t>(to);
  std::replace(z.probes.begin(), z.probes.end(), f, t);
  for (viv_core::ProbeChoice *c : {&z.rules.heat, &z.rules.scram})
    if (c->address == f)
      c->address = t;
  this->defer([this, f, t, z]() {
    if (!this->probes_->readdress(f, t)) {
      this->log_event("Probe move refused: another address change is still going on");
      return;
    }
    this->move_probe_name_(f, t);
    this->move_probe_offset_(f, t);
    if (this->apply_zone_change("edit", z).empty())
      this->log_event(z.name + "'s probe asked to move from address " + std::to_string(f) + " to " + std::to_string(t) +
                      ", from its next power-up");
  });
  return "";
}

std::string VivSchedule::queue_probe_free(long address) {
  if (this->probes_ == nullptr)
    return "this build has no probe bus";
  if (address < 2 || address > viv_core::PROBE_ADDRESS_MAX)
    return "addresses are 2 to 247";
  {
    std::lock_guard<std::mutex> lock(this->lists_mutex_);
    if (this->zones_.by_address(static_cast<uint8_t>(address)) != nullptr)
      return "a zone uses probe " + std::to_string(address);
  }
  const auto a = static_cast<uint8_t>(address);
  this->defer([this, a]() {
    if (!this->probes_->free_address(a)) {
      this->log_event("Probe address " + std::to_string(a) + " not freed: a probe answers there");
      return;
    }
    if (!this->probe_offset_(a).none())
      this->apply_probe_offset_(a, {});  // the next probe there is another one
    this->log_event("Probe address " + std::to_string(a) + " freed for another probe");
  });
  return "";
}

}  // namespace viv_schedule
}  // namespace esphome
