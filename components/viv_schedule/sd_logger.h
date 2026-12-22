#pragma once
// microSD logger running on its own FreeRTOS task, so card access (which can
// stall for hundreds of milliseconds) never blocks the control loop.
//
// - Detects the card automatically: tries to mount every 15 s while absent,
//   checks it every 30 s while mounted, and unmounts on any write failure.
// - The main loop only ever does a non-blocking queue send; if the card is
//   missing or slow, records are dropped (and counted), control carries on.
// - Data: RLOG v1 fixed-slot binary day files (see rlog.h), batched in RAM and
//   written every BATCH_RECORDS minutes:
//     /sd/logs/YYYYMMDD.rlg (UTC day), /sd/logs/undated.rlg (clock not set)
// - Events (rare): text lines appended straight away to /sd/logs/events-YYYYMM.txt
//   (events.txt while the clock is not set).

#include "esphome/core/defines.h"

#ifdef VIV_SD

#include <atomic>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/sdspi_host.h"
#include "driver/spi_common.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"

#include "esphome/components/viv_core/rlog.h"
#include "esphome/components/viv_core/timing.h"

namespace esphome {
namespace viv_schedule {

namespace rlog = viv_core::rlog;

static constexpr const char *SD_MOUNT = "/sd";
static constexpr const char *SD_LOG_DIR = "/sd/logs";
static constexpr size_t SD_EVENT_MAX = 192;  // longest event line
static constexpr int BATCH_RECORDS = 5;      // write to the card every 5 minutes
static constexpr uint32_t UNDATED = 0xFFFFFFFFu;

static constexpr uint8_t KIND_RECORD = 0;
static constexpr uint8_t KIND_EVENT = 1;

/// What goes through the queue: this header, then the payload (a record, or an event's text).
/// The queue's items are sized at start() for the layout's record size, so a record of any
/// size fits.
struct SdMessage {
  uint8_t kind;   // KIND_RECORD or KIND_EVENT
  uint16_t len;   // payload length
  uint16_t slot;  // data: minute of the UTC day, or rlog::NO_SLOT (undated)
  uint32_t day;   // data: UTC day number, or UNDATED
  char file[20];  // event: file name
};

class SdLogger {
 public:
  void configure(int cs, int clk, int mosi, int miso) {
    this->cs_ = cs;
    this->clk_ = clk;
    this->mosi_ = mosi;
    this->miso_ = miso;
  }
  void set_layout(const rlog::Layout &l) { this->layout_ = l; }
  const rlog::Layout &layout() const { return this->layout_; }
  void start();

  /// Non-blocking. rec must be layout().record_size bytes. day = UNDATED for no clock.
  bool enqueue_record(uint32_t day, uint16_t slot, const uint8_t *rec);
  bool enqueue_event(const char *file, const std::string &line);

  bool present() const { return this->mounted_.load(); }
  float free_mb() const { return this->free_mb_.load(); }
  float total_mb() const { return this->total_mb_.load(); }
  uint32_t dropped() const { return this->dropped_.load(); }

  // For the web handler (HTTP task). All file access happens under the mutex;
  // hold it briefly (open, read a chunk, close) so logging is never starved.
  bool lock(TickType_t wait = pdMS_TO_TICKS(2000)) {
    return this->mutex_ != nullptr && xSemaphoreTake(this->mutex_, wait) == pdTRUE;
  }
  void unlock() { xSemaphoreGive(this->mutex_); }

 protected:
  enum Flush : uint8_t { FLUSH_OK, FLUSH_BUSY, FLUSH_FAIL };
  static void task_trampoline_(void *arg);
  void task_();
  void wait_for_card_();
  void fail_(const char *why);
  const char *handle_(const std::vector<uint8_t> &item);
  const char *add_record_(const SdMessage &m, const uint8_t *record);
  bool send_(const SdMessage &m, const uint8_t *payload);
  void check_card_();
  void set_aside_(const std::string &path);
  bool append_undated_();
  FILE *open_day_file_(const std::string &path);
  bool write_day_();
  bool try_mount_();
  void unmount_();
  Flush flush_batch_();
  Flush write_event_(const SdMessage &m, const uint8_t *text);
  void refresh_space_();

  int cs_{-1}, clk_{-1}, mosi_{-1}, miso_{-1};
  rlog::Layout layout_;
  QueueHandle_t queue_{nullptr};
  SemaphoreHandle_t mutex_{nullptr};
  sdmmc_card_t *card_{nullptr};
  bool bus_ok_{false};

  // Batch buffer (task-owned)
  std::vector<uint8_t> batch_;  // BATCH_RECORDS records, sized at start()
  size_t item_size_{0};         // queue item: SdMessage + the largest payload
  uint16_t batch_slots_[BATCH_RECORDS];
  int batch_n_{0};
  uint32_t batch_day_{UNDATED};

  // When the task next tries a mount, checks the card, and reads its free space (task-owned)
  TickType_t next_mount_try_{0};
  TickType_t next_check_{0};
  TickType_t next_space_{0};

  std::atomic<bool> mounted_{false};
  std::atomic<float> free_mb_{NAN};
  std::atomic<float> total_mb_{NAN};
  std::atomic<uint32_t> dropped_{0};
};

}  // namespace viv_schedule
}  // namespace esphome

#endif  // VIV_SD
