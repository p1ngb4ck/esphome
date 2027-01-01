#pragma once

#include "esphome/core/defines.h"

#ifdef USE_SD_STORAGE_SDMMC

#include "sd_storage_base.h"
#include "esphome/core/gpio.h"
#include <atomic>
#include "sdmmc_cmd.h"
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
// mount_manual_() takes sdmmc_slot_config_t by reference; the type is an anonymous-struct
// typedef and cannot be forward-declared.
#include "driver/sdmmc_host.h"
#endif

namespace esphome::sd_storage {

class SdMmc : public SdStorageBase {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  void on_shutdown() override;
  bool teardown() override;
  float get_setup_priority() const override { return setup_priority::HARDWARE; }

  // Pin configuration
  void set_clk_pin(int8_t pin) { this->clk_pin_ = pin; }
  void set_cmd_pin(int8_t pin) { this->cmd_pin_ = pin; }
  void set_data0_pin(int8_t pin) { this->data0_pin_ = pin; }
  void set_data1_pin(int8_t pin) { this->data1_pin_ = pin; }
  void set_data2_pin(int8_t pin) { this->data2_pin_ = pin; }
  void set_data3_pin(int8_t pin) { this->data3_pin_ = pin; }
  void set_mode_1bit(bool mode_1bit) { this->mode_1bit_ = mode_1bit; }
  void set_cs_pin(GPIOPin *pin) { this->cs_pin_ = pin; }
  void set_slot(uint8_t slot) { this->slot_ = slot; }
  // Bus speed handed to the IDF sdmmc host; codegen supplies the platform default
  // (40 MHz high speed on ESP32-P4, 20 MHz elsewhere) unless 'data_rate:' overrides it.
  void set_data_rate_khz(uint32_t data_rate_khz) { this->data_rate_khz_ = data_rate_khz; }

  storage::StorageError mount() override;
  storage::StorageError unmount() override;

  // SDMMC has a dedicated hardware controller (SDIO), not a bus shared with other
  // main-loop-driven components (unlike SdSpi, which sits on a shared SPI bus) -- safe for a
  // future async worker to drive from a background task.
  // DMA_STREAM: read handles open through the native FatFs API (SdStorageBase::open), so a
  // whole-sector f_read lands straight in the caller's buffer and the SDMMC host DMAs into it
  // (sdmmc_read_sectors direct path; a PSRAM destination is allowed on P4). The worker routes
  // its reads to read_dma() accordingly; unaligned head/tail bytes still bounce inside FatFs/SDMMC.
  uint8_t get_capabilities() const override {
    return storage::StorageCaps::STORAGE_CAP_IO_TASK_SAFE | storage::StorageCaps::STORAGE_CAP_DMA_STREAM |
           storage::StorageCaps::STORAGE_CAP_RENAME;
  }

  int8_t clk_pin() const { return this->clk_pin_; }
  int8_t cmd_pin() const { return this->cmd_pin_; }
  int8_t data0_pin() const { return this->data0_pin_; }
  int8_t data3_pin() const { return this->data3_pin_; }
  bool mode_1bit() const { return this->mode_1bit_; }
  uint32_t data_rate_khz() const { return this->data_rate_khz_; }
  bool slot_present() const override {
    return this->clk_pin_ >= 0 && this->cmd_pin_ >= 0 && this->data0_pin_ >= 0 && !this->is_failed();
  }
  uint8_t card_pins(int8_t *out, uint8_t max) const override {
    uint8_t count = 0;
    for (int8_t pin : {this->clk_pin_, this->cmd_pin_, this->data0_pin_, this->data1_pin_, this->data2_pin_,
                       this->data3_pin_}) {
      if (pin >= 0 && count < max)
        out[count++] = pin;
    }
#ifdef USE_SD_STORAGE_POWER_PIN
    if (this->power_pin_number_ >= 0 && count < max)
      out[count++] = static_cast<int8_t>(this->power_pin_number_);
#endif
    return count;
  }

 protected:
  void begin_mount_() override;
  SdFileHandle *get_handle_pool() override { return this->handle_pool_; }
  storage::StorageError get_free_bytes_impl(uint64_t &free_out) const override;
  uint32_t get_block_size_impl() const override { return this->block_size_; }

  bool update_card_info();
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  void card_lines_low_() override;
  void card_lines_free_();
  bool card_lines_held_{false};
  std::atomic<bool> mount_running_{false};
  std::atomic<bool> card_lines_wanted_{false};
#endif

  int8_t clk_pin_{-1};
  int8_t cmd_pin_{-1};
  int8_t data0_pin_{-1};
  int8_t data1_pin_{-1};
  int8_t data2_pin_{-1};
  int8_t data3_pin_{-1};
  GPIOPin *cs_pin_{nullptr};
  bool mode_1bit_{false};
  uint8_t slot_{0};
  uint32_t data_rate_khz_{SDMMC_FREQ_DEFAULT};
  uint32_t block_size_{512};
  sdmmc_card_t *card_{nullptr};
  // The driver's bounce buffer for transfers from / to buffers it cannot DMA directly (not cache
  // aligned: FATFS's sector window, partial chunks). Without it every such transfer allocates an
  // internal DMA buffer, which fails while internal RAM is short (audio playing). 16 KB of
  // PSRAM (the P4's SDMMC DMAs from it when cache aligned); taken at the first mount, kept.
  void *dma_bounce_{nullptr};
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // Manual mirror of esp_vfs_fat_sdmmc_mount: same public-API steps, but with a probe
  // window between diskio registration and f_mount so a requested filesystem can be
  // enforced BEFORE the one mount that happens. Wrapper-based builds are untouched.
  esp_err_t mount_manual_(sdmmc_host_t &host, sdmmc_slot_config_t &slot_config);
  storage::StorageError unmount_manual_();
#endif

  SdFileHandle handle_pool_[MAX_OPEN_FILES]{};
};

}  // namespace esphome::sd_storage

#endif  // USE_SD_STORAGE_SDMMC
