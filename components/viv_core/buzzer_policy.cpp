#include "buzzer_policy.h"

#include "text.h"

namespace esphome::viv_core {

std::string BuzzerPolicy::showing(bool scram, const std::string &alarms) { return scram ? "SCRAM; " + alarms : alarms; }

void BuzzerPolicy::silence(bool scram, const std::string &alarms) {
  this->silenced_ = showing(scram, alarms);
  this->next_ = 0;
}

std::string BuzzerPolicy::update(BuzzerMode mode, bool scram, const std::string &alarms, uint32_t now,
                                 const Timing &t) {
  const std::string now_showing = showing(scram, alarms);
  this->silenced_ = items_in(this->silenced_, now_showing, true);  // one that comes back sounds again
  const bool scram_on = mode >= BuzzerMode::JOBS_SCRAM && scram;
  const bool alarm_on = mode >= BuzzerMode::ALL && !alarms.empty();
  if (!scram_on && !alarm_on) {
    this->next_ = 0;
    this->heard_.clear();
    return "";
  }
  if (!items_in(now_showing, this->heard_, false).empty())
    this->next_ = now;
  this->heard_ = now_showing;
  const bool silenced = items_in(now_showing, this->silenced_, false).empty();
  if (silenced || this->next_ == 0 || !reached(now, this->next_))
    return "";
  this->next_ = now + (scram_on ? t.buzz_scram : t.buzz_alarm);
  if (this->next_ == 0)
    this->next_ = 1;  // 0 means "not due"
  return scram_on ? "scram" : "alert";
}

}  // namespace esphome::viv_core
