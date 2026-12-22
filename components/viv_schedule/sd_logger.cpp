#include "sd_logger.h"
#include "esphome/core/defines.h"

#ifdef VIV_SD

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "esphome/core/log.h"

namespace esphome {
namespace viv_schedule {

static const char *const TAG = "viv_schedule.sd";
static constexpr uint32_t MOUNT_RETRY_MS = 15000;   // try to mount a card this often while there's none
static constexpr uint32_t CHECK_EVERY_MS = 30000;   // check a mounted card answers this often
static constexpr uint32_t SPACE_EVERY_MS = 300000;  // free space read this often
static constexpr uint32_t QUEUE_WAIT_MS = 1000;
static constexpr uint32_t IDLE_DELAY_MS = 500;
static constexpr float MIN_FREE_MB = 0.25f;  // a new day file needs ~47 kB; stop short of a full card
static constexpr int MAX_RENAMES = 10;       // old-layout copies kept per day
static constexpr int QUEUE_LENGTH = 12;      // minutes and events waiting for the card
static constexpr uint32_t TASK_STACK = 6144;

void SdLogger::start() {
  if (this->layout_.record_size == 0) {
    ESP_LOGE(TAG, "Invalid log layout");
    return;
  }
  this->item_size_ = sizeof(SdMessage) + std::max<size_t>(this->layout_.record_size, SD_EVENT_MAX);
  this->batch_.assign(static_cast<size_t>(BATCH_RECORDS) * this->layout_.record_size, 0);
  this->queue_ = xQueueCreate(QUEUE_LENGTH, this->item_size_);
  this->mutex_ = xSemaphoreCreateMutex();
  if (this->queue_ == nullptr || this->mutex_ == nullptr) {
    ESP_LOGE(TAG, "Could not create logger queue");
    return;
  }
  // Low priority, on the core that does not run the ESPHome main loop.
  xTaskCreatePinnedToCore(task_trampoline_, "sd_logger", TASK_STACK, this, 1, nullptr, 0);
}

/// Queues the header and payload as one item. Non-blocking: a full queue drops it.
bool SdLogger::send_(const SdMessage &m, const uint8_t *payload) {
  std::vector<uint8_t> item(this->item_size_, 0);
  memcpy(item.data(), &m, sizeof(m));
  memcpy(item.data() + sizeof(m), payload, m.len);
  if (xQueueSend(this->queue_, item.data(), 0) != pdTRUE) {
    this->dropped_++;
    return false;
  }
  return true;
}

bool SdLogger::enqueue_record(uint32_t day, uint16_t slot, const uint8_t *rec) {
  if (this->queue_ == nullptr || !this->mounted_.load())
    return false;  // no card: nothing to do, not counted as a drop
  SdMessage m{};
  m.kind = KIND_RECORD;
  m.len = this->layout_.record_size;
  m.slot = slot;
  m.day = day;
  return this->send_(m, rec);
}

bool SdLogger::enqueue_event(const char *file, const std::string &line) {
  if (this->queue_ == nullptr || !this->mounted_.load())
    return false;
  SdMessage m{};
  m.kind = KIND_EVENT;
  m.len = static_cast<uint16_t>(std::min(line.size(), SD_EVENT_MAX));
  m.slot = rlog::NO_SLOT;
  m.day = UNDATED;
  snprintf(m.file, sizeof(m.file), "%s", file);
  return this->send_(m, reinterpret_cast<const uint8_t *>(line.data()));
}

void SdLogger::task_trampoline_(void *arg) { static_cast<SdLogger *>(arg)->task_(); }

void SdLogger::task_() {
  std::vector<uint8_t> item(this->item_size_);
  while (true) {
    if (!this->mounted_.load()) {
      this->wait_for_card_();
      continue;
    }
    if (xQueueReceive(this->queue_, item.data(), pdMS_TO_TICKS(QUEUE_WAIT_MS)) == pdTRUE) {
      const char *failed = this->handle_(item);
      if (failed != nullptr) {
        this->fail_(failed);
        continue;
      }
    }
    this->check_card_();
  }
}

/// One queued item: an event line, or a minute record. Returns why the card failed, or nullptr.
const char *SdLogger::handle_(const std::vector<uint8_t> &item) {
  SdMessage m;
  memcpy(&m, item.data(), sizeof(m));
  const uint8_t *payload = item.data() + sizeof(m);
  if (m.kind == KIND_EVENT)
    return this->write_event_(m, payload) == FLUSH_FAIL ? "Event write failed" : nullptr;
  return this->add_record_(m, payload);
}

/// No card: drop what's queued and try to mount now and then.
void SdLogger::wait_for_card_() {
  std::vector<uint8_t> item(this->item_size_);
  while (xQueueReceive(this->queue_, item.data(), 0) == pdTRUE) {
  }
  this->batch_n_ = 0;
  const TickType_t now = xTaskGetTickCount();
  if (viv_core::reached(now, this->next_mount_try_)) {
    if (this->try_mount_()) {
      this->next_check_ = now + pdMS_TO_TICKS(CHECK_EVERY_MS);
      this->next_space_ = now;
    } else {
      this->next_mount_try_ = now + pdMS_TO_TICKS(MOUNT_RETRY_MS);
    }
  }
  vTaskDelay(pdMS_TO_TICKS(IDLE_DELAY_MS));
}

void SdLogger::fail_(const char *why) {
  ESP_LOGW(TAG, "%s: card removed or faulty, unmounting", why);
  this->unmount_();
  this->next_mount_try_ = xTaskGetTickCount() + pdMS_TO_TICKS(MOUNT_RETRY_MS);
}

/// Adds a minute record to the batch, writing the batch first on a new day or when it's full.
/// Returns why the card failed, or nullptr.
const char *SdLogger::add_record_(const SdMessage &m, const uint8_t *record) {
  if (this->batch_n_ > 0 && (m.day != this->batch_day_ || this->batch_n_ >= BATCH_RECORDS)) {
    const Flush r = this->flush_batch_();
    if (r == FLUSH_FAIL)
      return "Data write failed";
    if (r == FLUSH_BUSY && this->batch_n_ >= BATCH_RECORDS) {
      this->dropped_++;  // card held by a download for minutes: lose this record
      return nullptr;
    }
    if (r == FLUSH_BUSY && m.day != this->batch_day_) {
      this->dropped_ += this->batch_n_;  // can't mix days in one batch; give up the old one
      this->batch_n_ = 0;
    }
  }
  if (this->batch_n_ == 0)
    this->batch_day_ = m.day;
  memcpy(this->batch_.data() + static_cast<size_t>(this->batch_n_) * this->layout_.record_size, record,
         this->layout_.record_size);
  this->batch_slots_[this->batch_n_++] = m.slot;
  if (this->batch_n_ >= BATCH_RECORDS && this->flush_batch_() == FLUSH_FAIL)
    return "Data write failed";
  return nullptr;
}

/// Now and then: is the card still answering, and how much room is left?
void SdLogger::check_card_() {
  const TickType_t t = xTaskGetTickCount();
  if (viv_core::reached(t, this->next_check_)) {
    this->next_check_ = t + pdMS_TO_TICKS(CHECK_EVERY_MS);
    bool ok = true;  // if a download holds the card, it's answering
    if (this->lock()) {
      ok = this->card_ != nullptr && sdmmc_get_status(this->card_) == ESP_OK;
      this->unlock();
    }
    if (!ok) {
      this->fail_("Card not responding");
      return;
    }
  }
  if (viv_core::reached(t, this->next_space_)) {
    this->next_space_ = t + pdMS_TO_TICKS(SPACE_EVERY_MS);
    this->refresh_space_();
  }
}

bool SdLogger::try_mount_() {
  if (!this->bus_ok_) {
    spi_bus_config_t bus{};
    bus.mosi_io_num = this->mosi_;
    bus.miso_io_num = this->miso_;
    bus.sclk_io_num = this->clk_;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = 4096;
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
      ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
      return false;
    }
    this->bus_ok_ = true;
  }

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPI2_HOST;
  host.max_freq_khz = SDMMC_FREQ_DEFAULT;  // 20 MHz

  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.gpio_cs = static_cast<gpio_num_t>(this->cs_);
  slot.host_id = SPI2_HOST;

  esp_vfs_fat_sdmmc_mount_config_t mount{};
  mount.format_if_mount_failed = false;  // never wipe a card automatically
  mount.max_files = 4;
  mount.allocation_unit_size = static_cast<size_t>(16) * 1024;

  if (!this->lock())
    return false;
  sdmmc_card_t *card = nullptr;
  esp_err_t err = esp_vfs_fat_sdspi_mount(SD_MOUNT, &host, &slot, &mount, &card);
  if (err != ESP_OK) {
    this->unlock();
    ESP_LOGD(TAG, "No card mounted (%s)", esp_err_to_name(err));
    return false;
  }
  this->card_ = card;
  if (mkdir(SD_LOG_DIR, 0775) != 0 && errno != EEXIST) {
    ESP_LOGW(TAG, "Could not create %s", SD_LOG_DIR);
  }
  this->unlock();

  this->mounted_ = true;
  ESP_LOGI(TAG, "SD card mounted: %s, %llu MB", card->cid.name,
           (unsigned long long) (((uint64_t) card->csd.capacity) * card->csd.sector_size / (1024 * 1024)));
  return true;
}

void SdLogger::unmount_() {
  this->mounted_ = false;
  if (this->lock(portMAX_DELAY)) {  // after any download
    if (this->card_ != nullptr)
      esp_vfs_fat_sdcard_unmount(SD_MOUNT, this->card_);
    this->card_ = nullptr;
    this->unlock();
  }
  this->batch_n_ = 0;
  this->free_mb_ = NAN;
  this->total_mb_ = NAN;
}

/// Keeps a file whose columns (or their names) aren't today's under another name.
void SdLogger::set_aside_(const std::string &path) {
  for (int i = 1; i < MAX_RENAMES; i++) {
    const std::string alt = path.substr(0, path.size() - 4) + "-" + std::to_string(i) + ".rlg";
    struct stat st{};
    if (stat(alt.c_str(), &st) != 0) {
      rename(path.c_str(), alt.c_str());
      ESP_LOGW(TAG, "Log layout changed; kept the old file as %s", alt.c_str());
      return;
    }
  }
}

/// Appends the batch to undated.rlg (the clock isn't set). Card lock held.
bool SdLogger::append_undated_() {
  const std::string path = std::string(SD_LOG_DIR) + "/undated.rlg";
  FILE *f = fopen(path.c_str(), "rb");
  if (f != nullptr) {
    rlog::Info info;
    const bool same = rlog::read_info(f, info, true) && rlog::same_columns(info, this->layout_);
    fclose(f);
    if (!same)
      this->set_aside_(path);
  }
  f = fopen(path.c_str(), "ab");
  if (f == nullptr)
    return false;
  bool ok = true;
  if (ftell(f) == 0) {
    const auto h = rlog::build_header(this->layout_, false, 0);
    ok = fwrite(h.data(), 1, h.size(), f) == h.size();
  }
  const size_t len = static_cast<size_t>(this->batch_n_) * this->layout_.record_size;
  ok = ok && fwrite(this->batch_.data(), 1, len, f) == len;
  return (fclose(f) == 0) && ok;
}

/// Opens today's file for writing slots: the existing one if its layout matches (else it's kept
/// under another name), or a new full-size one. nullptr if it can't. Card lock held.
FILE *SdLogger::open_day_file_(const std::string &path) {
  FILE *f = fopen(path.c_str(), "r+b");
  if (f != nullptr) {
    rlog::Info info;
    if (rlog::read_info(f, info, true) && rlog::matches(info, this->layout_))
      return f;
    fclose(f);
    this->set_aside_(path);
  }
  // New day: create the full-size file once (47 kB for the default setup).
  f = fopen(path.c_str(), "w+b");
  if (f != nullptr && !rlog::create_slotted(f, this->layout_, this->batch_day_)) {
    fclose(f);
    f = nullptr;
  }
  return f;
}

/// Writes the batch into today's file. Card lock held.
bool SdLogger::write_day_() {
  const std::string path = std::string(SD_LOG_DIR) + "/" + rlog::day_file(this->batch_day_);
  struct stat st{};
  const float free_mb = this->free_mb_.load();
  if (stat(path.c_str(), &st) != 0 && !std::isnan(free_mb) && free_mb < MIN_FREE_MB) {
    ESP_LOGW(TAG, "SD card full: data not logged");
    this->dropped_ += this->batch_n_;
    return true;  // nothing wrong with the card itself
  }
  FILE *f = this->open_day_file_(path);
  if (f == nullptr)
    return false;
  const bool ok = rlog::write_slots(f, this->layout_, this->batch_slots_, this->batch_.data(), this->batch_n_);
  return (fclose(f) == 0) && ok;
}

SdLogger::Flush SdLogger::flush_batch_() {
  if (this->batch_n_ == 0)
    return FLUSH_OK;
  if (!this->lock())
    return FLUSH_BUSY;  // a download holds the card; keep the batch and retry later
  const bool ok = this->batch_day_ == UNDATED ? this->append_undated_() : this->write_day_();
  this->unlock();
  this->batch_n_ = 0;
  return ok ? FLUSH_OK : FLUSH_FAIL;
}

SdLogger::Flush SdLogger::write_event_(const SdMessage &m, const uint8_t *text) {
  char path[48];
  snprintf(path, sizeof(path), "%s/%s", SD_LOG_DIR, m.file);
  if (!this->lock()) {
    this->dropped_++;
    return FLUSH_BUSY;
  }
  bool ok = false;
  FILE *f = fopen(path, "a");
  if (f != nullptr) {
    ok = fwrite(text, 1, m.len, f) == m.len && fputc('\n', f) != EOF;
    ok = (fclose(f) == 0) && ok;
  }
  this->unlock();
  return ok ? FLUSH_OK : FLUSH_FAIL;
}

void SdLogger::refresh_space_() {
  uint64_t total = 0;
  uint64_t free = 0;
  if (!this->lock())
    return;
  const esp_err_t err = esp_vfs_fat_info(SD_MOUNT, &total, &free);
  this->unlock();
  if (err == ESP_OK) {
    this->total_mb_ = total / 1048576.0f;
    this->free_mb_ = free / 1048576.0f;
  }
}

}  // namespace viv_schedule
}  // namespace esphome

#endif  // VIV_SD
