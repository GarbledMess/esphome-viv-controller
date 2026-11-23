#include "rs485_watch.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

namespace esphome {
namespace rs485_watch {

static const char *const TAG = "rs485_watch";

void RS485Watch::loop() {
  const uint32_t now = millis();
  uint8_t b;
  ModbusSniffer::Reply r;
  int budget = 256;  // never hog the loop
  while (budget-- > 0 && this->available() && this->read_byte(&b)) {
    if (this->sniff_.feed(b, r)) {
      // XY-MD0x: input registers 1 and 2 = temperature x10 (signed), humidity x10
      if (r.count != 4) continue;
      for (auto &z : this->zones_) {
        if (z.address != r.addr) continue;
        const float t = (int16_t) ((r.data[0] << 8) | r.data[1]) / 10.0f;
        const float h = (uint16_t) ((r.data[2] << 8) | r.data[3]) / 10.0f;
        if (t < -40.0f || t > 90.0f) break;  // out of the probe's range: not a real reading
        z.temp = t;
        z.rh = h;
        z.last_ms = now == 0 ? 1 : now;
        if (now - z.published_ms > 10000 || z.published_ms == 0) {
          z.published_ms = now;
          if (z.temperature != nullptr) z.temperature->publish_state(t);
          if (z.humidity != nullptr) z.humidity->publish_state(h);
        }
        break;
      }
    }
  }
  if (this->sniff_.frames() != this->frames_seen_) {
    this->frames_seen_ = this->sniff_.frames();
    this->bus_last_ms_ = now == 0 ? 1 : now;
  }
}

uint32_t RS485Watch::age_ms(int i) const {
  if (i >= (int) this->zones_.size() || this->zones_[i].last_ms == 0) return UINT32_MAX;
  return millis() - this->zones_[i].last_ms;
}

uint32_t RS485Watch::bus_age_ms() const {
  if (this->bus_last_ms_ == 0) return UINT32_MAX;
  return millis() - this->bus_last_ms_;
}

void RS485Watch::dump_config() {
  ESP_LOGCONFIG(TAG, "RS485 watcher (receive only): %d probes", (int) this->zones_.size());
  for (auto &z : this->zones_) ESP_LOGCONFIG(TAG, "  probe address %u", z.address);
}

}  // namespace rs485_watch
}  // namespace esphome
