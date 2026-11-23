#include "buzzer_policy.h"

#include "text.h"

namespace esphome {
namespace viv_control {

std::string BuzzerPolicy::showing(bool scram, const std::string &alarms) { return scram ? "SCRAM; " + alarms : alarms; }

void BuzzerPolicy::silence(bool scram, const std::string &alarms) {
  this->silenced_ = showing(scram, alarms);
  this->next_ = 0;
}

std::string BuzzerPolicy::update(BuzzerMode mode, bool scram, const std::string &alarms, uint32_t now,
                                 const Timing &t) {
  const std::string now_showing = showing(scram, alarms);
  const bool scram_on = mode >= BuzzerMode::JOBS_SCRAM && scram;
  const bool alarm_on = mode >= BuzzerMode::ALL && !alarms.empty();
  if (!scram_on && !alarm_on) {
    this->next_ = 0;
    this->heard_.clear();
    if (now_showing.empty())
      this->silenced_.clear();
    return "";
  }
  if (has_new_item(now_showing, this->heard_)) {
    this->next_ = now;
    this->heard_ = now_showing;
  }
  const bool silenced = !has_new_item(now_showing, this->silenced_);
  if (silenced || this->next_ == 0 || !reached(now, this->next_))
    return "";
  this->next_ = now + (scram_on ? t.buzz_scram : t.buzz_alarm);
  if (this->next_ == 0)
    this->next_ = 1;  // 0 means "not due"
  return scram_on ? "scram" : "alert";
}

}  // namespace viv_control
}  // namespace esphome
