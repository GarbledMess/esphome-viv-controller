#include "watch_logic.h"

#include <cctype>
#include <cstdio>

namespace esphome::viv_core::watch {

void WatchLogic::trip_(const std::string &why, std::string &first_cut) {
  if (first_cut.empty() && !this->tripped_)
    first_cut = why;
  if (!this->tripped_ || this->reason_.empty())
    this->reason_ = why;
  this->tripped_ = true;
}

namespace {
/// "Zone 2" (watched by its probe), or a named zone such as "Controller box" (by its sensor).
void zone_name(const WatchedZone &z, size_t i, char *out, size_t size) {
  if (z.name != nullptr)
    snprintf(out, size, "%s", z.name);
  else
    snprintf(out, size, "Zone %d", static_cast<int>(i) + 1);
}
}  // namespace

/// Cuts for any watched zone past its cut-off or silent too long. Returns the zones not heard
/// from since start ("" if every watched zone has been heard).
std::string WatchLogic::check_zones_(const std::vector<WatchedZone> &zones, std::string &first_cut) {
  std::string waiting;
  char b[112];
  for (size_t i = 0; i < zones.size(); i++) {
    const WatchedZone &z = zones[i];
    if (!z.watched)
      continue;
    char name[48];
    zone_name(z, i, name, sizeof(name));
    const char *what = z.name != nullptr ? "sensor" : "probe";
    if (z.age_ms == NEVER) {  // not heard since start
      snprintf(b, sizeof(b), "%s%c%s %s", waiting.empty() ? "" : ", ",
               static_cast<char>(tolower(static_cast<unsigned char>(name[0]))), name + 1, what);
      waiting += b;
    } else if (z.age_ms > this->t_.probe_silent) {
      snprintf(b, sizeof(b), "%s %s silent for %u minutes", name, what,
               static_cast<unsigned>(this->t_.probe_silent / 60000));
      this->trip_(b, first_cut);
    } else if (!std::isnan(z.temp) && z.temp >= z.cut_off) {
      snprintf(b, sizeof(b), "%s at %.1f C (watcher cut-off %.1f C)", name, z.temp, z.cut_off);
      this->trip_(b, first_cut);
    }
  }
  return waiting;
}

WatchDecision WatchLogic::update(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, bool test,
                                 std::string *cut) {
  std::string first_cut;
  std::string waiting = this->check_zones_(zones, first_cut);
  bool ready = waiting.empty();
  if (bus_age_ms == NEVER) {
    ready = false;
    if (waiting.empty())
      waiting = "the bus";
  } else if (bus_age_ms > this->t_.bus_quiet) {
    this->trip_("Bus quiet: the main controller has stopped polling", first_cut);
  }
  if (cut != nullptr)
    *cut = first_cut;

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
    d.status = "Allowing heating";
  }
  return d;
}

}  // namespace esphome::viv_core::watch
