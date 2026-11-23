#include "watch_logic.h"

#include <cstdio>

namespace esphome {
namespace rs485_watch {

WatchDecision WatchLogic::update(const std::vector<WatchedZone> &zones, uint32_t bus_age_ms, bool test,
                                 std::string *cut) {
  std::string first_cut;
  auto trip = [&](const std::string &why) {
    if (first_cut.empty() && !this->tripped_)
      first_cut = why;
    if (!this->tripped_ || this->reason_.empty())
      this->reason_ = why;
    this->tripped_ = true;
  };

  bool ready = true;
  std::string waiting;
  char b[96];
  for (size_t i = 0; i < zones.size(); i++) {
    const WatchedZone &z = zones[i];
    const int n = static_cast<int>(i) + 1;
    if (!z.watched)
      continue;
    if (z.age_ms == NEVER) {  // not heard since start
      ready = false;
      snprintf(b, sizeof(b), "zone %d probe", n);
      waiting += (waiting.empty() ? "" : ", ") + std::string(b);
      continue;
    }
    if (z.age_ms > this->t_.probe_silent) {
      snprintf(b, sizeof(b), "Zone %d probe silent for %u minutes", n,
               static_cast<unsigned>(this->t_.probe_silent / 60000));
      trip(b);
    } else if (!std::isnan(z.temp) && z.temp >= z.cut_off) {
      snprintf(b, sizeof(b), "Zone %d at %.1f C (watcher cut-off %.1f C)", n, z.temp, z.cut_off);
      trip(b);
    }
  }
  if (bus_age_ms == NEVER) {
    ready = false;
    if (waiting.empty())
      waiting = "the bus";
  } else if (bus_age_ms > this->t_.bus_quiet) {
    trip("Bus quiet: the main controller has stopped polling");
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

}  // namespace rs485_watch
}  // namespace esphome
