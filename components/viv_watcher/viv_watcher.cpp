#include "viv_watcher.h"
#include "esphome/core/defines.h"

#include <cmath>
#include <cstring>

#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace viv_watcher {

static const char *const TAG = "viv_watcher";
static constexpr uint32_t PREF_HASH = 0x57415431;      // "WAT1": the latched cut
static constexpr uint32_t SETTINGS_HASH = 0x57435631;  // "WCV1": what it watches (watch_config.h)
static constexpr uint32_t DECIDE_EVERY_MS = 1000;
static constexpr int READ_BUDGET = 256;     // bytes per loop: never hog it
static constexpr float PROBE_MIN = -40.0f;  // outside the probe's range: not a real reading
static constexpr float PROBE_MAX = 90.0f;
/// Open for the proof test this long after the last PROOF_OPEN: the controller repeats it every
/// second, so a wire pulled out mid-test can't leave the watcher open (and stopped heating) for
/// longer than this.
static constexpr uint32_t PROOF_HOLD_MS = 5000;
/// How often the log says the controller hasn't been heard (it asks every 2 s).
static constexpr uint32_t LINK_REPORT_MS = 60 * 1000;
/// No valid message for this long: the controller isn't heard.
static constexpr uint32_t LINK_SILENT_MS = 5000;
/// While it isn't heard, STATUS goes out unasked this often.
static constexpr uint32_t SPEAK_EVERY_MS = 3000;

using viv_core::watch::WatchEntry;
using viv_core::watch::WatchProbe;
using viv_core::watch::WatchRecord;
using viv_core::watch::WireProbe;
using viv_core::watch::WireStatus;
using viv_core::watch::WireType;

/// Switches `sw` to `on` if it isn't already (and if it's configured).
static void set_switch(switch_::Switch *sw, bool on) {
  if (sw == nullptr || sw->state == on)
    return;
  if (on)
    sw->turn_on();
  else
    sw->turn_off();
}

namespace {

/// What the firmware before this one stored for a template entity of `name` (ESPHome keys an
/// entity's stored value by a hash of its object id).
template <typename T>
bool load_old(const char *name, T &out) {
  ESPPreferenceObject p = global_preferences->make_preference<T>(fnv1_hash_object_id(name, strlen(name)));
  return p.load(&out);
}

}  // namespace

void ResetButton::press_action() {
  if (this->parent_ != nullptr)
    this->parent_->reset();
}

// ---------------------------------------------------------------------------
// Start-up and settings
// ---------------------------------------------------------------------------
void VivWatcher::setup() {
  this->pref_ = global_preferences->make_preference<bool>(PREF_HASH);
  bool tripped = false;
  if (this->pref_.load(&tripped))
    this->logic_.set_tripped(tripped);
  this->load_settings_();
  if (this->box_sensor_ != nullptr) {
    this->box_sensor_->add_on_state_callback([this](float t) {
      if (std::isnan(t))
        return;  // a failed read: let the last good one age
      this->box_temp_ = t;
      const uint32_t now = millis();
      this->box_last_ms_ = now == 0 ? 1 : now;
    });
  }
}

/// The stored settings; on the first boot with this firmware, the old ones (or none).
void VivWatcher::load_settings_() {
  this->settings_pref_ = global_preferences->make_preference<WatchRecord>(SETTINGS_HASH);
  WatchRecord rec{};
  WatchConfig c;
  if (this->settings_pref_.load(&rec) && viv_core::watch::from_record(rec, c)) {
    this->set_.load(c);
    ESP_LOGI(TAG, "Watching %u probes (stored settings)", (unsigned) c.probes.size());
    return;
  }
  const bool old = this->import_old_settings_(c);
  this->set_.load(c);
  rec = viv_core::watch::to_record(this->set_.config());
  this->settings_pref_.save(&rec);
  global_preferences->sync();
  ESP_LOGW(TAG, "No stored settings: watching %u probes %s until the controller sends its own",
           (unsigned) c.probes.size(), old ? "from the previous firmware's settings" : "(none)");
}

/// The previous firmware's "Zone N watcher cut-off" numbers and "Zone N watched" switches (with
/// the addresses its YAML gave them), and "Controller box watcher cut-off". Returns whether any
/// were found.
bool VivWatcher::import_old_settings_(WatchConfig &c) const {
  bool found = false;
  for (size_t k = 0; k < this->old_addresses_.size(); k++) {
    const std::string zone = "Zone " + std::to_string(k + 1);
    float cut = NAN;
    bool watched = true;  // its default
    if (!load_old((zone + " watcher cut-off").c_str(), cut) || !std::isfinite(cut))
      continue;
    found = true;
    load_old((zone + " watched").c_str(), watched);
    if (watched)
      c.probes.push_back({this->old_addresses_[k], zone, cut});
  }
  float box = NAN;
  if (load_old("Controller box watcher cut-off", box) && std::isfinite(box))
    c.box_cut_off = box;
  return found;
}

/// New settings from the controller (main loop): applied, then stored.
void VivWatcher::apply_settings_(const WatchConfig &c) {
  const uint32_t before = viv_core::watch::fingerprint(this->set_.config());
  this->set_.apply(c, millis(), this->logic_.running());
  if (viv_core::watch::fingerprint(this->set_.config()) == before)
    return;
  const WatchRecord rec = viv_core::watch::to_record(this->set_.config());
  this->settings_pref_.save(&rec);
  global_preferences->sync();
  std::string list;
  for (const WatchProbe &p : this->set_.config().probes)
    list += (list.empty() ? "" : ", ") + p.zone + " (probe " + std::to_string(p.address) + ")";
  ESP_LOGI(TAG, "New settings from the controller: watching %s", list.empty() ? "no probes" : list.c_str());
}

void VivWatcher::save_tripped_(bool tripped) {
  this->pref_.save(&tripped);
  global_preferences->sync();  // now, not at the next flash_write_interval: a cut must survive a power cut
}

void VivWatcher::reset() {
  this->logic_.reset();
  this->save_tripped_(false);
  ESP_LOGW(TAG, "Trip reset by user");
  this->decide_(millis());
}

// ---------------------------------------------------------------------------
// Listening and deciding
// ---------------------------------------------------------------------------
void VivWatcher::loop() {
  const uint32_t now = millis();
  this->read_bus_(now);
  this->read_link_(now);
  this->speak_up_(now);
  this->report_link_(now);
  if (now - this->decided_ms_ >= DECIDE_EVERY_MS) {
    this->decided_ms_ = now;
    this->decide_(now);
  }
}

void VivWatcher::read_bus_(uint32_t now) {
  uint8_t b;
  ModbusSniffer::Reply r;
  int budget = READ_BUDGET;
  while (budget-- > 0 && this->available() && this->read_byte(&b)) {
    // XY-MD0x: input registers 1 and 2 = temperature x10 (signed), humidity x10
    if (!this->sniff_.feed(b, r) || r.count != 4)
      continue;
    const float t = static_cast<int16_t>((r.data[0] << 8) | r.data[1]) / 10.0f;
    const float h = static_cast<uint16_t>((r.data[2] << 8) | r.data[3]) / 10.0f;
    if (t >= PROBE_MIN && t <= PROBE_MAX)
      this->set_.heard(r.addr, t, h, now);
  }
  if (this->sniff_.frames() != this->frames_seen_) {
    this->frames_seen_ = this->sniff_.frames();
    this->bus_last_ms_ = now == 0 ? 1 : now;
  }
}

/// The watched probes, and the box sensor if it's fitted.
std::vector<WatchedZone> VivWatcher::watched_(uint32_t now) const {
  std::vector<WatchedZone> in = this->set_.zones(now);
  if (this->box_sensor_ != nullptr) {
    WatchedZone box;
    box.name = "Controller box";
    box.probe = false;
    box.age_ms = this->box_last_ms_ == 0 ? NEVER : now - this->box_last_ms_;
    box.temp = this->box_temp_;
    box.cut_off = this->set_.config().box_cut_off;
    in.push_back(box);
  }
  return in;
}

void VivWatcher::decide_(uint32_t now) {
  this->set_.expire(now);
  const uint32_t bus_age = this->bus_last_ms_ == 0 ? NEVER : now - this->bus_last_ms_;
  const bool test = this->proof_open_(now);
  const bool was_tripped = this->logic_.tripped();
  std::string cut;
  const WatchDecision d = this->logic_.update(this->watched_(now), bus_age, test, &cut);
  if (!cut.empty())
    ESP_LOGE(TAG, "CUT: %s", cut.c_str());
  if (this->logic_.tripped() != was_tripped)
    this->save_tripped_(this->logic_.tripped());
  this->publish_(d);
  this->last_ = d;
}

void VivWatcher::publish_(const WatchDecision &d) {
  set_switch(this->relay_, d.allow);
  // "Allows heating" follows the relay, once it has closed.
  const bool ok = d.allow && this->relay_ != nullptr && this->relay_->state;
  set_switch(this->ok_line_, ok);
  if (this->allowing_ != nullptr)
    this->allowing_->publish_state(ok);
  if (this->hears_ != nullptr)
    this->hears_->publish_state(this->link_heard_);
  if (this->tripped_ != nullptr)
    this->tripped_->publish_state(this->logic_.tripped());
  if (this->state_ != nullptr && this->state_->state != d.status)
    this->state_->publish_state(d.status);
}

void VivWatcher::dump_config() {
  ESP_LOGCONFIG(TAG, "RS485 watcher (receive only): %u probes watched, controller box sensor: %s",
                (unsigned) this->set_.config().probes.size(), YESNO(this->box_sensor_ != nullptr));
  for (const WatchProbe &p : this->set_.config().probes)
    ESP_LOGCONFIG(TAG, "  %s: probe %u, cut-off %.1f C", p.zone.c_str(), p.address, p.cut_off);
}

// ---------------------------------------------------------------------------
// The wire from the controller
// ---------------------------------------------------------------------------
void VivWatcher::read_link_(uint32_t now) {
  if (this->link_ == nullptr)
    return;
  uint8_t b;
  int budget = READ_BUDGET;
  while (budget-- > 0 && this->link_->available() && this->link_->read_byte(&b)) {
    this->link_bytes_++;
    if (this->reader_.feed(b)) {
      this->link_messages_++;
      this->link_heard_ = true;
      this->link_heard_ms_ = now;
      this->act_(this->reader_.type(), this->reader_.payload(), now);
      this->send_status_(now, false);
    }
  }
}

/// While nothing valid comes from the controller, tells it so (its pin 18 may still work).
void VivWatcher::speak_up_(uint32_t now) {
  if (this->link_heard_ && now - this->link_heard_ms_ >= LINK_SILENT_MS)
    this->link_heard_ = false;
  if (this->link_ == nullptr || this->link_heard_ || now - this->status_sent_ms_ < SPEAK_EVERY_MS)
    return;
  this->send_status_(now, true);
}

/// Once a minute, if nothing valid came from the controller: says so in the log (its USB-C port),
/// with whether any bytes came at all, so a wiring fault can be told from a firmware mismatch.
void VivWatcher::report_link_(uint32_t now) {
  if (this->link_ == nullptr || now - this->link_report_ms_ < LINK_REPORT_MS)
    return;
  this->link_report_ms_ = now;
  if (this->link_messages_ == 0)
    ESP_LOGW(TAG, "Nothing valid from the controller in the last minute (%u bytes came on the wire from its pin 42)",
             static_cast<unsigned>(this->link_bytes_));
  this->link_bytes_ = 0;
  this->link_messages_ = 0;
}

#ifdef VIV_WATCHER_RADIO
void VivWatcher::set_radio(viv_radio::VivRadio *radio) {
  this->radio_ = radio;
  radio->set_listener([this](const viv_core::watch::RadioMessage &m) { this->on_radio_(m); });
}

/// A message over Wi-Fi: the wire is down, in one direction at least. While the controller is still
/// heard on the wire, that's the one acted on, and only the answer needs Wi-Fi.
void VivWatcher::on_radio_(const viv_core::watch::RadioMessage &m) {
  viv_core::watch::WireReader reader;
  bool whole = false;
  for (const uint8_t b : m.frame)
    whole = reader.feed(b);
  if (!whole)
    return;
  const uint32_t now = millis();
  if (m.fresh && !this->link_heard_)
    this->act_(reader.type(), reader.payload(), now);
  const size_t room =
      viv_core::watch::RADIO_MAX_PACKET - viv_core::watch::RADIO_OVERHEAD - viv_core::watch::WIRE_OVERHEAD;
  this->radio_->send(
      viv_core::watch::wire_frame(WireType::STATUS, viv_core::watch::status_payload(this->status_(now), room)),
      m.fresh || this->link_heard_);
}
#endif

/// Does what a message from the controller asks.
void VivWatcher::act_(WireType type, const std::vector<uint8_t> &payload, uint32_t now) {
  WatchConfig c;
  switch (type) {
    case WireType::CONFIG:
      if (viv_core::watch::read_config(payload, c))  // made safe as it's read
        this->apply_settings_(c);
      break;
    case WireType::PROOF_OPEN:
      this->proof_until_ = (now + PROOF_HOLD_MS) | 1;  // never 0
      break;
    case WireType::PROOF_CLOSE:
      this->proof_until_ = 0;
      break;
    case WireType::RESET:
      this->reset();
      break;
    default:
      break;  // POLL: just the answer
  }
}

bool VivWatcher::proof_open_(uint32_t now) const {
  return this->proof_until_ != 0 && static_cast<int32_t>(this->proof_until_ - now) > 0;
}

/// How it is, over the wire: an answer, or unasked.
void VivWatcher::send_status_(uint32_t now, bool unasked) {
  this->status_sent_ms_ = now;
  WireStatus s = this->status_(now);
  s.unasked = unasked;
  const std::vector<uint8_t> frame = viv_core::watch::wire_frame(WireType::STATUS, viv_core::watch::status_payload(s));
  this->link_->write_array(frame.data(), frame.size());
}

/// STATUS: the settings it holds (by fingerprint), its state, and every probe it watches.
WireStatus VivWatcher::status_(uint32_t now) const {
  WireStatus s;
  s.fingerprint = viv_core::watch::fingerprint(this->set_.config());
  s.allows = this->ok_line_ != nullptr && this->ok_line_->state;
  s.tripped = this->logic_.tripped();
  s.proof_open = this->proof_open_(now);
  s.state = this->last_.status;
  s.has_box = this->box_sensor_ != nullptr;
  s.box_temp = this->box_temp_;
  s.box_cut_off = this->set_.config().box_cut_off;
  for (const WatchEntry &e : this->set_.entries()) {
    WireProbe p{e.probe.address, e.probe.zone, e.probe.cut_off, NAN, -1, e.held};
    if (e.heard) {
      p.temp = e.temp;
      p.age_s = static_cast<int32_t>((now - e.last_ms) / 1000);
    }
    s.probes.push_back(p);
  }
  return s;
}

}  // namespace viv_watcher
}  // namespace esphome
