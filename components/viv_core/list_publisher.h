#pragma once
// Something that wants to hear when a zone or a job is added, changed or removed: the hook a
// per-item Home Assistant publisher (MQTT discovery, say) bolts on to. The zone and job lists
// (zone_list.h, job_list.h) tell every publisher added to them, after the change is made.

#include <cstdint>

namespace esphome::viv_core {

class ListPublisher {
 public:
  virtual ~ListPublisher() = default;
  virtual void added(uint16_t id) = 0;
  virtual void changed(uint16_t id) = 0;
  virtual void removed(uint16_t id) = 0;
};

}  // namespace esphome::viv_core
