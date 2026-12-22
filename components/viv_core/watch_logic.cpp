#include "watch_logic.h"

#include <algorithm>
#include <cstdio>

namespace esphome::viv_core::watch {

void WatchLogic::trip_(const std::string &why, std::string &first_cut) {
  if (first_cut.empty() && !this->tripped_)
    first_cut = why;
  if (!this->tripped_ || this->reason_.empty())
    this->reason_ = why;
  this->tripped_ = true;
}

/// One watched zone: cuts if it's past its cut-off or silent too long; adds it to `waiting` if it
/// hasn't been heard since start-up. A held probe (dropped from the settings, and likely no longer
/// polled) and the optional box sensor count only for their cut-off.
void WatchLogic::check_zone_(const WatchedZone &z, std::string &waiting, std::string &first_cut) {
  const bool must_answer = z.probe && !z.held;
  char b[112];
  const bool silent = z.age_ms != NEVER && z.age_ms > this->t_.probe_silent;
  if (z.age_ms == NEVER) {
    if (must_answer)
      waiting += (waiting.empty() ? "" : ", ") + z.name + " probe";
  } else if (silent && must_answer) {
    snprintf(b, sizeof(b), "%s probe silent for %u minutes", z.name.c_str(),
             static_cast<unsigned>(this->t_.probe_silent / 60000));
    this->trip_(b, first_cut);
  } else if (!silent && !std::isnan(z.temp) && z.temp >= z.cut_off) {
    snprintf(b, sizeof(b), "%s at %.1f C (watcher cut-off %.1f C)", z.name.c_str(), z.temp, z.cut_off);
    this->trip_(b, first_cut);
  }
}

/// Checks every watched zone. Returns the ones not heard from since start ("" if none).
std::string WatchLogic::check_zones_(const std::vector<WatchedZone> &zones, std::string &first_cut) {
  std::string waiting;
  for (const WatchedZone &z : zones)
    this->check_zone_(z, waiting, first_cut);
  return waiting;
}

/// For the state, while heating goes on: the box's temperature comes from the controller's sensor, or
/// the sensor set up here isn't answering and nothing stands in for it.
std::string WatchLogic::box_note_(const std::vector<WatchedZone> &zones) const {
  const auto box = std::find_if(zones.begin(), zones.end(), [](const WatchedZone &z) { return !z.probe; });
  if (box == zones.end())
    return "";
  if (box->age_ms > this->t_.probe_silent)  // NEVER is past it too
    return " (no box sensor reading)";
  return box->borrowed ? " (box reading from the controller)" : "";
}

/// The bus: while a probe must answer, it must have been heard (start-up) and keep going. With none
/// (no heater linked anywhere, or all Off) there's nothing on it to protect, so heating isn't held up waiting
/// for it. Returns false while it's still awaited.
bool WatchLogic::check_bus_(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, std::string &waiting,
                            std::string &first_cut) {
  const bool needs_bus =
      std::any_of(zones.begin(), zones.end(), [](const WatchedZone &z) { return z.probe && !z.held; });
  if (bus_age_ms == NEVER) {
    if (needs_bus && waiting.empty())
      waiting = "the bus";
    return !needs_bus;
  }
  if (bus_age_ms > this->t_.bus_quiet && needs_bus)
    this->trip_("Bus quiet: no probe has answered", first_cut);
  return true;
}

WatchDecision WatchLogic::update(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, bool test,
                                 std::string *cut) {
  std::string first_cut;
  std::string waiting = this->check_zones_(zones, first_cut);
  const bool bus_ready = this->check_bus_(zones, bus_age_ms, waiting, first_cut);
  const bool ready = waiting.empty() && bus_ready;
  if (cut != nullptr)
    *cut = first_cut;
  this->running_ = this->running_ || ready;

  WatchDecision d;
  d.allow = !this->tripped_ && ready && !test;
  if (this->tripped_) {
    d.status = "Cut: " + (this->reason_.empty() ? std::string("latched before a restart") : this->reason_) +
               " (press Reset watcher)";
  } else if (test) {
    d.status = "Open for the proof test";
  } else if (!ready) {
    d.status = "Waiting for " + waiting;
  } else {
    d.status = "Allowing heating" + this->box_note_(zones);
  }
  return d;
}

// ---------------------------------------------------------------------------
// WatchSet
// ---------------------------------------------------------------------------
WatchEntry *WatchSet::find_(uint8_t address) {
  const auto it = std::find_if(this->entries_.begin(), this->entries_.end(),
                               [address](const WatchEntry &e) { return e.probe.address == address; });
  return it == this->entries_.end() ? nullptr : &*it;
}

bool WatchSet::recently_heard_(const WatchEntry &e, uint32_t now) const {
  return e.heard && now - e.last_ms <= this->t_.probe_silent;
}

/// It's silent, and until now that didn't matter.
bool WatchSet::silent_unminded_(const WatchEntry &e, uint32_t now) const {
  return (e.held || e.probe.may_be_silent) && !this->recently_heard_(e, now);
}

void WatchSet::load(const WatchConfig &c) {
  this->config_ = sanitised(c);
  this->entries_.clear();
  for (const WatchProbe &p : this->config_.probes) {
    WatchEntry e;
    e.probe = p;
    this->entries_.push_back(e);
  }
}

void WatchSet::apply(const WatchConfig &c, uint32_t now, bool running) {
  this->config_ = sanitised(c);
  std::vector<WatchEntry> next;
  for (const WatchProbe &p : this->config_.probes) {
    const WatchEntry *had = this->find_(p.address);
    if (had != nullptr && !p.may_be_silent && this->silent_unminded_(*had, now))
      had = nullptr;  // its silence matters again: as if it had just joined
    WatchEntry e = had != nullptr ? *had : WatchEntry{};
    e.probe = p;
    e.held = false;
    if (had == nullptr && running) {
      e.counting = true;
      e.last_ms = now;
    }
    next.push_back(e);
  }
  // Probes no longer in the settings: one heard recently stays watched for the hold-off (one
  // already held keeps its original end), the rest are dropped.
  for (WatchEntry e : this->entries_) {
    const bool listed =
        std::any_of(next.begin(), next.end(), [&e](const WatchEntry &n) { return n.probe.address == e.probe.address; });
    if (listed || !(e.held || this->recently_heard_(e, now)))
      continue;
    if (!e.held)
      e.held_until = now + this->t_.hold_off;
    e.held = true;
    next.push_back(e);
  }
  this->entries_ = std::move(next);
}

bool WatchSet::heard(uint8_t address, float temp, float humidity, uint32_t now) {
  WatchEntry *e = this->find_(address);
  if (e == nullptr)
    return false;
  e->heard = true;
  e->counting = true;
  e->last_ms = now;
  e->temp = temp;
  e->humidity = humidity;
  return true;
}

void WatchSet::expire(uint32_t now) {
  this->entries_.erase(
      std::remove_if(this->entries_.begin(), this->entries_.end(),
                     [now](const WatchEntry &e) { return e.held && static_cast<int32_t>(now - e.held_until) >= 0; }),
      this->entries_.end());
}

std::vector<WatchedZone> WatchSet::zones(uint32_t now) const {
  std::vector<WatchedZone> out;
  out.reserve(this->entries_.size());
  for (const WatchEntry &e : this->entries_) {
    WatchedZone z;
    z.name = e.probe.zone;
    z.held = e.held || e.probe.may_be_silent;
    z.age_ms = e.counting ? now - e.last_ms : NEVER;
    z.temp = e.temp;
    z.cut_off = e.probe.cut_off;
    out.push_back(z);
  }
  return out;
}

}  // namespace esphome::viv_core::watch
