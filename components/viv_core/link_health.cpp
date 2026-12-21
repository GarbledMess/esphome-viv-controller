#include "link_health.h"

namespace esphome::viv_core::watch {

void LinkHealth::begin(uint32_t now) {
  *this = LinkHealth();
  this->start_.mark(now);
}

void LinkHealth::update(uint32_t now) {
  if (this->wire_down(now))
    this->down_.mark(now);
  this->warn_ = this->down_.within(now, WARN_HOLD);
  if (!this->warn_)
    this->down_.any = false;  // so it can't come back when the clock wraps
}

WireState LinkHealth::wire(uint32_t now) const {
  if (this->answered_.within(now, DOWN_AFTER))
    return WireState::OK;
  if (!this->start_.any || this->start_.within(now, DOWN_AFTER))
    return WireState::STARTING;
  if (this->unasked_.within(now, DOWN_AFTER))
    return WireState::DEAF;
  return this->bytes_.within(now, DOWN_AFTER) ? WireState::GARBLED : WireState::SILENT;
}

bool LinkHealth::wire_down(uint32_t now) const {
  const WireState s = this->wire(now);
  return s != WireState::OK && s != WireState::STARTING;
}

bool LinkHealth::lost(uint32_t now) const {
  return this->wire_down(now) && !this->start_.within(now, LOST_AFTER) && !this->answered_.within(now, LOST_AFTER) &&
         !this->wifi_.within(now, LOST_AFTER);
}

}  // namespace esphome::viv_core::watch
