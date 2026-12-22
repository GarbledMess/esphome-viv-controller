#include "zone_probes.h"

#include <algorithm>

#include "calibration.h"
#include "text.h"

namespace esphome::viv_core {

namespace {
/// Longer than this between ticks and the time in between isn't counted.
constexpr uint32_t TICK_BREAK_MS = MINUTE_MS;

bool valid(float v) { return !std::isnan(v) && v > PROBE_VALID_MIN && v < PROBE_VALID_MAX; }
}  // namespace

// ---------------------------------------------------------------------------
// StuckProbe
// ---------------------------------------------------------------------------
StuckProbe::Change StuckProbe::update(float temp, float power, uint32_t now, const Timing &t) {
  if (this->stuck_ && std::isnan(temp))
    return Change::NONE;  // silence doesn't show it's working again
  // NAN never equals itself, so a missing reading restarts the watch.
  if (std::isnan(temp) || temp != this->value_) {
    this->value_ = temp;
    this->since_ = now;
    this->power_min_ = this->power_max_ = power;
    if (this->stuck_) {
      this->stuck_ = false;
      return Change::UNSTUCK;
    }
    return Change::NONE;
  }
  this->power_min_ = std::min(this->power_min_, power);
  this->power_max_ = std::max(this->power_max_, power);
  if (this->power_max_ - this->power_min_ <= STUCK_POWER_SWING)
    this->since_ = now;  // timed from the swing: one that was steady all night isn't stuck when the lamp comes on
  if (!this->stuck_ && elapsed(now, this->since_, t.probe_stuck)) {
    this->stuck_ = true;
    return Change::STUCK;
  }
  return Change::NONE;
}

// ---------------------------------------------------------------------------
// DayMax
// ---------------------------------------------------------------------------
void DayMax::tick(uint32_t now) {
  if (!this->started_) {
    this->started_ = true;
    this->hour_since_ = now;
  } else if (now - this->last_ > TICK_BREAK_MS) {
    this->hour_since_ += now - this->last_;
  }
  this->last_ = now;
  if (now - this->hour_since_ < HOUR_MS)
    return;
  this->hour_since_ += HOUR_MS;
  this->at_ = (this->at_ + 1) % HOURS;
  const uint32_t left = this->used_ & ~(1U << this->at_);
  if (left != 0)  // the only hour with a sample is kept, however old
    this->used_ = left;
}

void DayMax::sample(float v) {
  const auto tenths = static_cast<int16_t>(std::lround(v * 10.0f));
  const bool used = ((this->used_ >> this->at_) & 1U) != 0;
  if (!used || tenths > this->hour_[this->at_])
    this->hour_[this->at_] = tenths;
  this->used_ |= 1U << this->at_;
}

float DayMax::max() const {
  float most = NAN;
  for (int h = 0; h < HOURS; h++) {
    if (((this->used_ >> h) & 1U) == 0)
      continue;
    const float v = static_cast<float>(this->hour_[h]) / 10.0f;
    if (std::isnan(most) || v > most)
      most = v;
  }
  return most;
}

void DayMax::shift(float v) {
  const auto tenths = static_cast<int16_t>(std::lround(v * 10.0f));
  for (int16_t &hour : this->hour_)
    hour = static_cast<int16_t>(hour + tenths);
}

void DayMax::seed(float v) {
  if (this->used_ != 0 || std::isnan(v))
    return;
  this->hour_[this->at_] = static_cast<int16_t>(std::lround(v * 10.0f));
  this->used_ = 1U << this->at_;
}

// ---------------------------------------------------------------------------
// ZoneProbes
// ---------------------------------------------------------------------------
namespace {
/// The gaps between the probes of a new list; was[i] is where its probe i was in the old one, or -1.
std::vector<std::vector<DayMax>> gaps_kept(const std::vector<std::vector<DayMax>> &old, const std::vector<int> &was) {
  std::vector<std::vector<DayMax>> gaps(was.size(), std::vector<DayMax>(was.size()));
  for (size_t i = 0; i < was.size(); i++) {
    for (size_t k = 0; k < was.size(); k++) {
      if (was[i] >= 0 && was[k] >= 0)
        gaps[i][k] = old[static_cast<size_t>(was[i])][static_cast<size_t>(was[k])];
    }
  }
  return gaps;
}
}  // namespace

std::vector<uint8_t> ZoneProbes::set(const std::vector<uint8_t> &addresses) {
  std::vector<uint8_t> added;
  const bool same =
      addresses.size() == this->probes_.size() && std::equal(addresses.begin(), addresses.end(), this->probes_.begin(),
                                                             [](uint8_t a, const Probe &p) { return a == p.address; });
  if (same)
    return added;
  std::vector<Probe> next;
  std::vector<int> was;
  for (const uint8_t a : addresses) {
    const auto it =
        std::find_if(this->probes_.begin(), this->probes_.end(), [a](const Probe &p) { return p.address == a; });
    was.push_back(it == this->probes_.end() ? -1 : static_cast<int>(it - this->probes_.begin()));
    next.push_back(it == this->probes_.end() ? Probe{} : *it);
    next.back().address = a;
    if (was.back() < 0)
      added.push_back(a);
  }
  this->probes_ = std::move(next);
  this->gaps_ = gaps_kept(this->gaps_, was);
  this->now_ = ZoneNow{};  // until the next refresh()
  return added;
}

bool ZoneProbes::reading(uint8_t address, float temp, float humidity, uint32_t now) {
  for (Probe &p : this->probes_) {
    if (p.address != address)
      continue;
    if (valid(temp)) {
      p.changed = p.changed || temp != p.temp;
      p.temp = temp;
      p.humidity = humidity;
      p.heard = true;
      p.last_ok = now;
    }
    return true;
  }
  return false;
}

bool ZoneProbes::recalibrate(uint8_t address, float by) {
  for (size_t i = 0; i < this->probes_.size(); i++) {
    Probe &p = this->probes_[i];
    if (p.address != address)
      continue;
    p.temp = to_tenth(p.temp + by);
    p.stuck.recalibrated(p.temp);
    for (size_t k = 0; k < this->probes_.size(); k++) {
      this->gaps_[i][k].shift(by);
      this->gaps_[k][i].shift(-by);
    }
    return true;
  }
  return false;
}

/// The live probes can see what lost probe `lost` would have: one of them is within `gap` of it.
bool ZoneProbes::covered_(size_t lost, float gap) const {
  for (size_t k = 0; k < this->probes_.size(); k++) {
    if (this->live(k) && this->hotter_by(lost, k) <= gap)  // false if it isn't known
      return true;
  }
  return false;
}

/// A probe's gaps are only measured when its reading changes: one frozen at 38 °C while the rest cool
/// down would look far hotter than them, and then nothing could stand in for it.
void ZoneProbes::track_gaps_(uint32_t now) {
  for (size_t i = 0; i < this->probes_.size(); i++) {
    for (size_t k = 0; k < this->probes_.size(); k++) {
      if (i == k || !this->live(i) || !this->live(k))
        continue;
      this->gaps_[i][k].tick(now);
      if (this->probes_[i].changed)
        this->gaps_[i][k].sample(this->probes_[i].temp - this->probes_[k].temp);
    }
  }
  for (Probe &p : this->probes_)
    p.changed = false;
}

/// Forgets what a silent probe said, so it can't look fresh when the clock wraps.
void ZoneProbes::expire_(uint32_t now, const Timing &t) {
  for (Probe &p : this->probes_)
    p.heard = p.heard && now - p.last_ok < t.probe_fresh;
}

void ZoneProbes::refresh(const ProbeRules &rules, uint32_t now, const Timing &t) {
  this->now_ = ZoneNow{};
  this->expire_(now, t);
  for (size_t i = 0; i < this->probes_.size(); i++) {
    const Probe &p = this->probes_[i];
    if (p.heard && !p.stuck.stuck())
      this->now_.live |= 1U << i;
  }
  this->track_gaps_(now);
  this->lost_ = -1;
  bool any_lost = false;
  for (size_t i = 0; i < this->probes_.size(); i++) {
    if (this->live(i))
      continue;
    any_lost = true;
    if (this->lost_ < 0 && (rules.lost == LostOne::STOP || !this->covered_(i, rules.gap)))
      this->lost_ = static_cast<int>(i);
  }
  this->now_.fresh = !this->probes_.empty() && this->lost_ < 0;
  this->now_.standing_in = this->now_.fresh && any_lost;
  this->now_.heat = this->pick_(rules.heat, &Probe::temp);
  // With a probe lost that the rest can't stand in for, its choice can't be trusted: the hottest left.
  this->now_.scram = this->now_.fresh ? this->pick_(rules.scram, &Probe::temp) : this->extreme_(&Probe::temp, true);
  const bool one = rules.heat.pick == ProbePick::ONE;
  this->now_.humidity = one ? this->pick_(rules.heat, &Probe::humidity) : this->average_(&Probe::humidity);
}

float ZoneProbes::average_(float Probe::*value) const {
  float sum = 0.0f;
  int n = 0;
  for (size_t i = 0; i < this->probes_.size(); i++) {
    if (!this->live(i))
      continue;
    sum += this->probes_[i].*value;
    n++;
  }
  return n == 0 ? NAN : sum / static_cast<float>(n);
}

float ZoneProbes::extreme_(float Probe::*value, bool hottest) const {
  float found = NAN;
  for (size_t i = 0; i < this->probes_.size(); i++) {
    const float v = this->probes_[i].*value;
    if (this->live(i) && (std::isnan(found) || (hottest ? v > found : v < found)))
      found = v;
  }
  return found;
}

float ZoneProbes::pick_(const ProbeChoice &c, float Probe::*value) const {
  for (size_t i = 0; c.pick == ProbePick::ONE && i < this->probes_.size(); i++) {
    if (this->probes_[i].address == c.address && this->live(i))
      return this->probes_[i].*value;
  }
  if (c.pick == ProbePick::AVERAGE)
    return this->average_(value);
  return this->extreme_(value, c.pick != ProbePick::COOLEST);
}

std::string ZoneProbes::name(size_t i) const {
  return this->probes_.size() > 1 ? "probe " + std::to_string(this->probes_[i].address) : "probe";
}

std::string ZoneProbes::lost_name() const {
  return this->lost_ < 0 ? "probe" : this->name(static_cast<size_t>(this->lost_));
}

std::vector<uint8_t> ZoneProbes::stood_in() const {
  std::vector<uint8_t> out;
  for (size_t i = 0; i < this->probes_.size(); i++)
    if (this->now_.standing_in && !this->live(i))
      out.push_back(this->probes_[i].address);
  return out;
}

/// Only while it answers: a silent probe is lost, not stuck.
StuckProbe::Change ZoneProbes::check_stuck(size_t i, float power, uint32_t now, const Timing &t) {
  Probe &p = this->probes_[i];
  const bool answering = p.heard && now - p.last_ok < t.probe_fresh;
  return p.stuck.update(answering ? p.temp : NAN, power, now, t);
}

std::string check_probe_rules(const ProbeRules &r, const std::vector<uint8_t> &addresses) {
  for (const ProbeChoice &c : {r.heat, r.scram})
    if (c.pick == ProbePick::ONE && std::find(addresses.begin(), addresses.end(), c.address) == addresses.end())
      return "probe " + std::to_string(c.address) + " isn't one of this zone's";
  if (std::isnan(r.gap) || r.gap < PROBE_GAP_MIN || r.gap > PROBE_GAP_MAX)
    return format("the gap must be %.0f–%.0f °C", PROBE_GAP_MIN, PROBE_GAP_MAX);
  return "";
}

}  // namespace esphome::viv_core
