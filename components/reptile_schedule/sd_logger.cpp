#include "sd_logger.h"

#ifdef REPTILE_SD

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>

#include "esphome/core/log.h"

namespace esphome {
namespace reptile_schedule {

static const char *const TAG = "reptile_sd";

void SdLogger::start() {
  this->queue_ = xQueueCreate(12, sizeof(SdMessage));
  this->mutex_ = xSemaphoreCreateMutex();
  if (this->queue_ == nullptr || this->mutex_ == nullptr) {
    ESP_LOGE(TAG, "Could not create logger queue");
    return;
  }
  if (this->layout_.record_size == 0 || this->layout_.record_size > rlog::RECORD_MAX) {
    ESP_LOGE(TAG, "Invalid log layout");
    return;
  }
  // Low priority, on the core that does not run the ESPHome main loop.
  xTaskCreatePinnedToCore(task_trampoline_, "sd_logger", 6144, this, 1, nullptr, 0);
}

bool SdLogger::enqueue_record(uint32_t day, uint16_t slot, const uint8_t *rec) {
  if (this->queue_ == nullptr || !this->mounted_.load())
    return false;  // no card: nothing to do, not counted as a drop
  SdMessage m;
  m.kind = 0;
  m.len = (uint8_t) this->layout_.record_size;
  m.slot = slot;
  m.day = day;
  m.file[0] = 0;
  memcpy(m.payload, rec, m.len);
  if (xQueueSend(this->queue_, &m, 0) != pdTRUE) {
    this->dropped_++;
    return false;
  }
  return true;
}

bool SdLogger::enqueue_event(const char *file, const std::string &line) {
  if (this->queue_ == nullptr || !this->mounted_.load())
    return false;
  SdMessage m;
  m.kind = 1;
  const size_t n = std::min(line.size(), SD_PAYLOAD_MAX);
  m.len = (uint8_t) n;
  m.slot = rlog::NO_SLOT;
  m.day = UNDATED;
  snprintf(m.file, sizeof(m.file), "%s", file);
  memcpy(m.payload, line.data(), n);
  if (xQueueSend(this->queue_, &m, 0) != pdTRUE) {
    this->dropped_++;
    return false;
  }
  return true;
}

void SdLogger::task_trampoline_(void *arg) { static_cast<SdLogger *>(arg)->task_(); }

void SdLogger::task_() {
  TickType_t next_mount_try = 0;
  TickType_t next_check = 0;
  TickType_t next_space = 0;
  SdMessage m;
  auto fail = [&](const char *why) {
    ESP_LOGW(TAG, "%s: card removed or faulty, unmounting", why);
    this->unmount_();
    next_mount_try = xTaskGetTickCount() + pdMS_TO_TICKS(15000);
  };

  while (true) {
    const TickType_t now = xTaskGetTickCount();

    if (!this->mounted_.load()) {
      while (xQueueReceive(this->queue_, &m, 0) == pdTRUE) {
      }
      this->batch_n_ = 0;
      if (now >= next_mount_try) {
        if (this->try_mount_()) {
          next_check = now + pdMS_TO_TICKS(30000);
          next_space = now;
        } else {
          next_mount_try = now + pdMS_TO_TICKS(15000);
        }
      }
      vTaskDelay(pdMS_TO_TICKS(500));
      continue;
    }

    if (xQueueReceive(this->queue_, &m, pdMS_TO_TICKS(1000)) == pdTRUE) {
      if (m.kind == 1) {
        if (this->write_event_(m) == FLUSH_FAIL) {
          fail("Event write failed");
          continue;
        }
      } else {
        // New day or full batch: write the batch out first.
        if (this->batch_n_ > 0 && (m.day != this->batch_day_ || this->batch_n_ >= BATCH_RECORDS)) {
          const Flush r = this->flush_batch_();
          if (r == FLUSH_FAIL) {
            fail("Data write failed");
            continue;
          }
          if (r == FLUSH_BUSY && this->batch_n_ >= BATCH_RECORDS) {
            this->dropped_++;  // card held by a download for minutes: lose this record
            continue;
          }
          if (r == FLUSH_BUSY && m.day != this->batch_day_) {
            this->dropped_ += this->batch_n_;  // can't mix days in one batch; give up the old one
            this->batch_n_ = 0;
          }
        }
        if (this->batch_n_ == 0)
          this->batch_day_ = m.day;
        memcpy(this->batch_ + (size_t) this->batch_n_ * this->layout_.record_size, m.payload,
               this->layout_.record_size);
        this->batch_slots_[this->batch_n_++] = m.slot;
        if (this->batch_n_ >= BATCH_RECORDS && this->flush_batch_() == FLUSH_FAIL) {
          fail("Data write failed");
          continue;
        }
      }
    }

    const TickType_t t = xTaskGetTickCount();
    if (t >= next_check) {
      next_check = t + pdMS_TO_TICKS(30000);
      bool ok = false;
      if (this->lock()) {
        ok = this->card_ != nullptr && sdmmc_get_status(this->card_) == ESP_OK;
        this->unlock();
      }
      if (!ok) {
        fail("Card not responding");
        continue;
      }
    }
    if (t >= next_space) {
      next_space = t + pdMS_TO_TICKS(300000);
      this->refresh_space_();
    }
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
  slot.gpio_cs = (gpio_num_t) this->cs_;
  slot.host_id = SPI2_HOST;

  esp_vfs_fat_sdmmc_mount_config_t mount{};
  mount.format_if_mount_failed = false;  // never wipe a card automatically
  mount.max_files = 4;
  mount.allocation_unit_size = 16 * 1024;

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
  if (mkdir(SD_LOG_DIR, 0775) != 0 && errno != EEXIST)
    ESP_LOGW(TAG, "Could not create %s", SD_LOG_DIR);
  this->unlock();

  this->mounted_ = true;
  ESP_LOGI(TAG, "SD card mounted: %s, %llu MB", card->cid.name,
           (unsigned long long) (((uint64_t) card->csd.capacity) * card->csd.sector_size / (1024 * 1024)));
  return true;
}

void SdLogger::unmount_() {
  this->mounted_ = false;
  if (this->lock()) {
    if (this->card_ != nullptr)
      esp_vfs_fat_sdcard_unmount(SD_MOUNT, this->card_);
    this->card_ = nullptr;
    this->unlock();
  }
  this->batch_n_ = 0;
  this->free_mb_ = NAN;
  this->total_mb_ = NAN;
}

SdLogger::Flush SdLogger::flush_batch_() {
  if (this->batch_n_ == 0)
    return FLUSH_OK;
  if (!this->lock())
    return FLUSH_BUSY;  // a download holds the card; keep the batch and retry later
  const auto &l = this->layout_;
  bool ok = false;

  if (this->batch_day_ == UNDATED) {
    // Append-only file while the clock is not set.
    char path[48];
    snprintf(path, sizeof(path), "%s/undated.rlg", SD_LOG_DIR);
    FILE *f = fopen(path, "ab");
    if (f != nullptr) {
      ok = true;
      if (ftell(f) == 0) {
        const auto h = rlog::build_header(l, false, 0);
        ok = fwrite(h.data(), 1, h.size(), f) == h.size();
      }
      const size_t len = (size_t) this->batch_n_ * l.record_size;
      ok = ok && fwrite(this->batch_, 1, len, f) == len;
      ok = (fclose(f) == 0) && ok;
    }
  } else {
    const std::string name = rlog::day_file(this->batch_day_);
    const std::string path = std::string(SD_LOG_DIR) + "/" + name;
    FILE *f = fopen(path.c_str(), "r+b");
    if (f != nullptr) {
      rlog::Info info;
      if (!rlog::read_info(f, info, false) || !rlog::matches(info, l)) {
        // Configuration changed today: keep the old file under a new name.
        fclose(f);
        f = nullptr;
        for (int i = 1; i < 10; i++) {
          const std::string alt = path.substr(0, path.size() - 4) + "-" + std::to_string(i) + ".rlg";
          struct stat st {};
          if (stat(alt.c_str(), &st) != 0) {
            rename(path.c_str(), alt.c_str());
            ESP_LOGW(TAG, "Log layout changed; kept old %s as %s", name.c_str(), alt.c_str());
            break;
          }
        }
      }
    }
    if (f == nullptr) {
      // New day: create the full-size file once (47 kB for the default setup).
      const float free_mb = this->free_mb_.load();
      if (!std::isnan(free_mb) && free_mb < 0.25f) {
        this->unlock();
        ESP_LOGW(TAG, "SD card full: data not logged");
        this->dropped_ += this->batch_n_;
        this->batch_n_ = 0;
        return FLUSH_OK;
      }
      f = fopen(path.c_str(), "w+b");
      if (f != nullptr && !rlog::create_slotted(f, l, this->batch_day_)) {
        fclose(f);
        f = nullptr;
      }
    }
    if (f != nullptr) {
      ok = rlog::write_slots(f, l, this->batch_slots_, this->batch_, this->batch_n_);
      ok = (fclose(f) == 0) && ok;
    }
  }
  this->unlock();
  this->batch_n_ = 0;
  return ok ? FLUSH_OK : FLUSH_FAIL;
}

SdLogger::Flush SdLogger::write_event_(const SdMessage &m) {
  char path[48];
  snprintf(path, sizeof(path), "%s/%s", SD_LOG_DIR, m.file);
  if (!this->lock()) {
    this->dropped_++;
    return FLUSH_BUSY;
  }
  bool ok = false;
  FILE *f = fopen(path, "a");
  if (f != nullptr) {
    ok = fwrite(m.payload, 1, m.len, f) == m.len && fputc('\n', f) != EOF;
    ok = (fclose(f) == 0) && ok;
  }
  this->unlock();
  return ok ? FLUSH_OK : FLUSH_FAIL;
}

void SdLogger::refresh_space_() {
  uint64_t total = 0, free = 0;
  if (!this->lock())
    return;
  const esp_err_t err = esp_vfs_fat_info(SD_MOUNT, &total, &free);
  this->unlock();
  if (err == ESP_OK) {
    this->total_mb_ = total / 1048576.0f;
    this->free_mb_ = free / 1048576.0f;
  }
}

}  // namespace reptile_schedule
}  // namespace esphome

#endif  // REPTILE_SD
