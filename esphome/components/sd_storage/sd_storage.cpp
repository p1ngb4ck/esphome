#include "sd_storage.h"
#include "esphome/components/storage/fatfs_select.h"

#ifdef USE_SD_STORAGE_SDMMC

#include "esphome/core/log.h"
#include <sys/stat.h>
#include <errno.h>
#include <cstdio>
#include "esp_vfs.h"
#include "esp_vfs_fat.h"
#include "ff.h"
#include "diskio_sdmmc.h"
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
#include "diskio_impl.h"
#endif
#include "sdmmc_cmd.h"
// SD_OCR_SDHC_CAP lives here; sdmmc_cmd.h only pulls in sd_protocol_types.h, so relying on it
// reaching us through another header is what broke once the include chain changed.
#include "sd_protocol_defs.h"
#include "driver/sdmmc_host.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_idf_version.h"
#include "esp_heap_caps.h"
#include "esphome/components/storage/storage.h"
#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif

namespace esphome::sd_storage {

static const char *const TAG = "sd_storage";

void SdMmc::setup() {
  ESP_LOGD(TAG, "Initializing SD/MMC card");
  ESP_LOGD(TAG, "  CLK pin: %d, CMD pin: %d, DATA0 pin: %d", this->clk_pin_, this->cmd_pin_, this->data0_pin_);
  if (!this->mode_1bit_) {
    ESP_LOGD(TAG, "  DATA1 pin: %d, DATA2 pin: %d, DATA3 pin: %d", this->data1_pin_, this->data2_pin_,
             this->data3_pin_);
  } else {
    ESP_LOGD(TAG, "  Operating in 1-bit mode");
  }
  ESP_LOGD(TAG, "  Mount path: %s, Slot: %d", this->mount_path_, this->slot_);
  if (this->clk_pin_ < 0 || this->cmd_pin_ < 0 || this->data0_pin_ < 0 ||
      (!this->mode_1bit_ && (this->data1_pin_ < 0 || this->data2_pin_ < 0 || this->data3_pin_ < 0))) {
    ESP_LOGW(TAG, "No pins set: not set up");
    this->mark_failed();
    return;
  }

  if (this->cs_pin_ != nullptr) {
    this->cs_pin_->setup();
  }
  this->mount_worker_ok_ = true;

  if (this->alternative_ != nullptr && this->alternative_->claims_path()) {
    ESP_LOGI(TAG, "Onboard slot idle: %s is taken by the SPI adapter", this->mount_path_);
    this->held_ = true;
#ifdef USE_SD_STORAGE_POWER_PIN
    this->power_pin_off_();
#endif
    return;
  }

  // Register before attempting to mount, not only on success -- get_info() reports is_mounted
  // correctly either way, and this lets the device (and its mount/unmount/list_files actions)
  // show up in the registry even if the initial mount fails, instead of only existing once a
  // card happens to be present. No mark_failed() here: a failed mount is not a broken
  // component, and this lets sd_storage.mount retry later without a reboot.
  if (storage::global_storage_registry != nullptr) {
    if (storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
      // Registry full = codegen/runtime device-count mismatch: the device would be invisible
      // to resolve_path()/consumers. Fatal -- do not run with a silently missing device.
      ESP_LOGE(TAG, "Storage registration failed");
      this->mark_failed();
    }
  } else {
    // Same contract as StorageWorker::setup(): the registry (BUS priority) is guaranteed to
    // exist by the time this runs. Without it the device is invisible to resolve_path(), so
    // every storage.* action would report "no storage mounted" with no diagnostic at all.
    ESP_LOGE(TAG, "storage registry unavailable -- device cannot be registered");
    this->mark_failed();
  }
  this->begin_mount_();
}

void SdMmc::begin_mount_() {
#ifdef USE_SD_STORAGE_POWER_PIN
  this->power_pin_off_();
#endif
#ifdef USE_SD_STORAGE_POWER_LDO
  if (this->defer_mount_until_powered_()) {
    if (this->cd_pin_ != nullptr)
      this->cd_pin_->setup();
    return;
  }
#endif
#ifdef USE_SD_STORAGE_POWER_PIN
  if (this->power_pin_cycle_()) {
    if (this->cd_pin_ != nullptr)
      this->cd_pin_->setup();
    return;
  }
#endif
  if (this->cd_pin_ != nullptr) {
    this->cd_pin_->setup();
    // With a CD pin configured, only mount if a card is actually seen at boot -- otherwise wait
    // for loop()'s polling to pick up an insertion later, rather than logging a spurious "Failed
    // to mount" for a socket that's simply empty right now. No mark_failed() either way, same
    // rationale as above.
    if (this->card_present_()) {
      this->start_mount_();
    } else {
      ESP_LOGD(TAG, "Waiting for card (CD)");
    }
  } else {
    this->start_mount_();
  }
}

void SdMmc::loop() { this->loop_cd_(); }

#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
void SdMmc::card_lines_low_() {
  if (this->is_mounted_)
    return;
  if (this->mount_running_.load()) {
    this->card_lines_wanted_ = true;
    if (this->mount_running_.load() || !this->card_lines_wanted_.exchange(false))
      return;
  }
  for (int8_t pin : {this->clk_pin_, this->cmd_pin_, this->data0_pin_, this->data1_pin_, this->data2_pin_,
                     this->data3_pin_}) {
    if (pin < 0)
      continue;
    const auto line = static_cast<gpio_num_t>(pin);
    gpio_reset_pin(line);
    gpio_pullup_dis(line);
    gpio_set_level(line, 0);
    gpio_set_direction(line, GPIO_MODE_OUTPUT);
  }
  this->card_lines_held_ = true;
}

void SdMmc::card_lines_free_() {
  if (!this->card_lines_held_)
    return;
  this->card_lines_held_ = false;
  for (int8_t pin : {this->clk_pin_, this->cmd_pin_, this->data0_pin_, this->data1_pin_, this->data2_pin_,
                     this->data3_pin_}) {
    if (pin < 0)
      continue;
    const auto line = static_cast<gpio_num_t>(pin);
    gpio_reset_pin(line);
    gpio_pullup_dis(line);
  }
}
#endif

void SdMmc::on_shutdown() {
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(this);
}

bool SdMmc::teardown() {
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker != nullptr && storage::global_storage_worker->is_busy_with(this))
    return false;
#endif
  if (this->is_mounted_)
    this->unmount();
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  this->cancel_timeout("sd_power");
  this->cancel_timeout("sd_settle");
  this->mount_deferred_ = false;
#endif
#ifdef USE_SD_STORAGE_POWER_LDO
  this->release_power_ldo_();
#endif
#ifdef USE_SD_STORAGE_POWER_PIN
  this->release_power_pin_();
#endif
  return true;
}

void SdMmc::dump_config() {
  ESP_LOGCONFIG(TAG, "SD/MMC Card:");
  ESP_LOGCONFIG(TAG, "  Mounted: %s", this->is_mounted_ ? "YES" : "NO");
  ESP_LOGCONFIG(TAG, "  Mount path: %s", this->mount_path_);
  LOG_PIN("  CD Pin: ", this->cd_pin_);
  ESP_LOGCONFIG(TAG, "  Data rate: %" PRIu32 " kHz", this->data_rate_khz_);
  if (this->is_mounted_) {
    ESP_LOGCONFIG(TAG, "  Card Type: %s", SdStorageBase::card_type_to_string(this->card_type_));
    ESP_LOGCONFIG(TAG, "  Total bytes: %" PRIu64, this->total_bytes_);
  }
}

#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
esp_err_t SdMmc::mount_manual_(sdmmc_host_t &host, sdmmc_slot_config_t &slot_config) {
  if (this->is_mounted_)
    return ESP_OK;
  // Step for step what esp_vfs_fat_sdmmc_mount does (all public IDF API), with the probe
  // window inserted between diskio registration and f_mount.
  auto *card = new sdmmc_card_t{};  // NOLINT(cppcoreguidelines-owning-memory) - freed in unmount_manual_
  // Undo state in reverse order of acquisition on every failure. esp_vfs_fat_sdmmc_mount()
  // does the same via call_host_deinit(): without the sdmmc_host_deinit() the peripheral
  // stays initialised and the slot clocked, and unmount() cannot recover it because it
  // early-returns while is_mounted_ is false -- so a card that is absent or unreadable at
  // boot would keep the host powered for the rest of the process.
  bool host_up = false;
  bool vfs_registered = false;
  BYTE pdrv = 0xFF;
  auto cleanup = [&]() {
    if (vfs_registered)
      esp_vfs_fat_unregister_path(this->mount_path_);
    if (pdrv != 0xFF)
      ff_diskio_register(pdrv, nullptr);
    if (host_up)
      sdmmc_host_deinit_slot(host.slot);  // this slot only; the host goes down with its last slot
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
  };

  esp_err_t err = host.init != nullptr ? host.init() : ESP_OK;
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {  // INVALID_STATE: host already up
    cleanup();
    return err;
  }
  host_up = true;
  // Unconditional: this path does not go through esp_vfs_fat_sdmmc_mount(), so nothing
  // else initialises the slot. sdmmc_card_init() below drives the bus and needs the slot's
  // pins and width configured first.
  err = sdmmc_host_init_slot(host.slot, &slot_config);
  if (err != ESP_OK) {
    cleanup();
    return err;
  }
  err = ESP_FAIL;
  for (int attempt = 1; attempt <= 3; attempt++) {
    ESP_LOGD(TAG, "Initialising SD card slot %d (attempt %d/3)", this->slot_, attempt);
    err = sdmmc_card_init(&host, card);
    if (err == ESP_OK)
      break;
    ESP_LOGW(TAG, "Card init attempt %d failed: %s", attempt, esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  if (err != ESP_OK) {
    cleanup();
    return err;
  }

  if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == 0xFF) {
    pdrv = 0xFF;  // nothing to unregister
    cleanup();
    return ESP_ERR_NO_MEM;
  }
  ff_diskio_register_sdmmc(pdrv, card);
  char drv[3] = {static_cast<char>('0' + pdrv), ':', '\0'};

  // The point of this path: the requested filesystem is enforced BEFORE the mount.
  if (!storage::ensure_requested_filesystem(TAG, pdrv, drv, this->requested_file_system_, this->format_on_mismatch_)) {
    cleanup();
    return ESP_FAIL;
  }

  FATFS *fs = nullptr;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
  esp_vfs_fat_conf_t vfs_conf = {
      .base_path = this->mount_path_,
      .fat_drive = drv,
      .max_files = 16,
  };
  err = esp_vfs_fat_register_cfg(&vfs_conf, &fs);
#else
  err = esp_vfs_fat_register(this->mount_path_, drv, 16, &fs);
#endif
  if (err != ESP_OK) {
    cleanup();
    return err;
  }
  vfs_registered = true;
  FRESULT res = f_mount(fs, drv, 1);
  if (res != FR_OK) {
    ESP_LOGE(TAG, "f_mount failed: %d", res);
    cleanup();
    return ESP_FAIL;
  }
  this->card_ = card;
  return ESP_OK;
}

storage::StorageError SdMmc::unmount_manual_() {
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  BYTE pdrv = ff_diskio_get_pdrv_card(this->card_);
  if (pdrv != 0xFF) {
    char drv[3] = {static_cast<char>('0' + pdrv), ':', '\0'};
    FRESULT res = f_mount(nullptr, drv, 0);
    if (res != FR_OK) {
      ESP_LOGW(TAG, "f_mount(unmount) failed (FRESULT %d)", res);
      err = fresult_to_storage_error(res, /*for_rmdir=*/false, /*is_write=*/false);
    }
    ff_diskio_register(pdrv, nullptr);
  } else {
    ESP_LOGW(TAG, "unmount: no diskio binding for card (pdrv lookup failed); FATFS volume not unmounted");
    err = storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
  if (esp_vfs_fat_unregister_path(this->mount_path_) != ESP_OK && err == storage::StorageError::STORAGE_ERROR_OK)
    err = storage::StorageError::STORAGE_ERROR_NOT_READY;
  // Last step of esp_vfs_fat_sdcard_unmount(), which this mirrors (its deinit_p): this slot
  // released, the SDMMC peripheral with the last one, so a card in the other slot stays up.
  if (sdmmc_host_deinit_slot(this->slot_) != ESP_OK && err == storage::StorageError::STORAGE_ERROR_OK)
    err = storage::StorageError::STORAGE_ERROR_NOT_READY;
  delete this->card_;  // NOLINT(cppcoreguidelines-owning-memory)
  return err;
}
#endif  // USE_STORAGE_FILE_SYSTEM_SELECT

storage::StorageError SdMmc::mount() {
  if (this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_OK;
#ifdef USE_SD_STORAGE_POWER_LDO
  if (this->power_ldo_ != nullptr && !this->power_ldo_->is_on()) {
    ESP_LOGW(TAG, "No power: LDO off, card not mounted");
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
#endif
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  this->mount_running_ = true;
  this->card_lines_wanted_ = false;
  struct MountEnd {
    SdMmc *card;
    ~MountEnd() {
      card->mount_running_ = false;
      if (!card->is_mounted_ && card->card_lines_wanted_.exchange(false))
        card->card_lines_low_();
    }
  } mount_end{this};
  this->card_lines_free_();
#endif
  if (this->data3_pin_ >= 0)
    gpio_reset_pin(static_cast<gpio_num_t>(this->data3_pin_));
  sdmmc_host_t host = SDMMC_HOST_DEFAULT();
  host.max_freq_khz = static_cast<int>(this->data_rate_khz_);
  host.flags =
      (host.flags & SDMMC_HOST_FLAG_DEINIT_ARG) | (this->mode_1bit_ ? SDMMC_HOST_FLAG_1BIT : SDMMC_HOST_FLAG_4BIT);
  host.slot = this->slot_;
#if defined(SOC_SDMMC_PSRAM_DMA_CAPABLE) && SOC_SDMMC_PSRAM_DMA_CAPABLE
  // Unaligned transfers go through this one PSRAM buffer (sdmmc_write_sectors / _read_sectors use
  // host.dma_aligned_buffer before allocating a temporary internal DMA buffer).
  // Aligned to 128 bytes: the largest PSRAM cache line (the P4's L2 line is 64 or 128 bytes; the
  // driver's check wants the line's alignment, esp_cache_get_alignment() is private in IDF 6.1).
  // 32 sectors (16 KB of PSRAM): an unaligned transfer goes through it in 16 KB steps. One sector (1b0b1afa4)
  // made every unaligned read a command per 512 B: the player's SD reads and AVI index 4x slower, USB audio
  // starved meanwhile (2026-10-19).
  static constexpr size_t BOUNCE_BLOCKS = 32;
  static constexpr size_t BOUNCE_ALIGN = 128;
  if (this->dma_bounce_ == nullptr) {
    this->dma_bounce_ = heap_caps_aligned_alloc(BOUNCE_ALIGN, BOUNCE_BLOCKS * 512, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (this->dma_bounce_ == nullptr)
      ESP_LOGW(TAG, "No PSRAM bounce buffer: unaligned transfers take internal DMA RAM");
  }
  if (this->dma_bounce_ != nullptr) {
    host.dma_aligned_buffer = this->dma_bounce_;
    host.unaligned_multi_block_rw_max_chunk_size = BOUNCE_BLOCKS;
  }
#endif

  sdmmc_slot_config_t slot_config = SDMMC_SLOT_CONFIG_DEFAULT();
  slot_config.width = this->mode_1bit_ ? 1 : 4;

#ifdef SOC_SDMMC_USE_GPIO_MATRIX
  slot_config.clk = static_cast<gpio_num_t>(this->clk_pin_);
  slot_config.cmd = static_cast<gpio_num_t>(this->cmd_pin_);
  slot_config.d0 = static_cast<gpio_num_t>(this->data0_pin_);
  if (!this->mode_1bit_) {
    slot_config.d1 = static_cast<gpio_num_t>(this->data1_pin_);
    slot_config.d2 = static_cast<gpio_num_t>(this->data2_pin_);
    slot_config.d3 = static_cast<gpio_num_t>(this->data3_pin_);
  }
#endif
  slot_config.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

  const esp_vfs_fat_mount_config_t mount_config = {
      .format_if_mount_failed = this->format_on_mismatch_,
      .max_files = 16,
      .allocation_unit_size = 256 * 1024,
  };

  esp_err_t ret = ESP_FAIL;
  bool manual = false;
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // Only an explicit fat32/exfat request needs the hand-rolled mirror, which exists solely
  // to open a probe/reformat window before f_mount(). USE_STORAGE_FILE_SYSTEM_SELECT is
  // build-wide, so without this check one exFAT device in the config would drag every
  // other device onto that path -- including an 'auto' one, where
  // ensure_requested_filesystem() returns true without touching the medium and the only
  // effect is losing allocation_unit_size, max_files and format_if_mount_failed.
  manual = this->requested_file_system_ != storage::FS_SELECT_AUTO;
  if (manual)
    ret = this->mount_manual_(host, slot_config);
#endif
  if (!manual) {
    for (int attempt = 1; attempt <= 3; attempt++) {
      ESP_LOGD(TAG, "Mounting SD card slot %d to '%s' (attempt %d/3)", this->slot_, this->mount_path_, attempt);
      ret = esp_vfs_fat_sdmmc_mount(this->mount_path_, &host, &slot_config, &mount_config, &this->card_);
      if (ret == ESP_OK)
        break;
      ESP_LOGW(TAG, "Mount attempt %d failed: %s", attempt, esp_err_to_name(ret));
      if (this->data3_pin_ >= 0)
        gpio_reset_pin(static_cast<gpio_num_t>(this->data3_pin_));
      vTaskDelay(pdMS_TO_TICKS(100));
    }
  }

  if (ret != ESP_OK) {
    ESP_LOGE(TAG, "Failed to mount SD card: %s", esp_err_to_name(ret));
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }

  const bool wrong_type = !this->card_->is_mmc && !this->card_->is_sdio &&
                          (this->card_->ocr & SD_OCR_SDHC_CAP) == 0 && this->card_->csd.csd_ver != SD_CSD_CSDVER_1_0;
#ifdef USE_SD_STORAGE_POWER_PIN
  bool can_reset = this->power_pin_ != nullptr;
#ifdef USE_SD_STORAGE_POWER_LDO
  can_reset = can_reset || this->power_ldo_ != nullptr;
#endif
  if (wrong_type && can_reset && this->power_tries_ < this->power_retries_) {
    ESP_LOGW(TAG, "Card answers as standard capacity with a high capacity register, power-cycling it");
    this->power_tries_++;
    esp_vfs_fat_sdcard_unmount(this->mount_path_, this->card_);
    this->card_ = nullptr;
    if (this->mount_on_worker_) {
      this->power_cycle_after_mount_ = true;
    } else {
      this->power_reset_();
    }
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
  if (!wrong_type)
    this->power_tries_ = 0;
#endif
  if (wrong_type) {
    ESP_LOGE(TAG, "Card answers as standard capacity with a high capacity register: not mounted");
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
    if (manual) {
      this->unmount_manual_();
    } else {
      esp_vfs_fat_sdcard_unmount(this->mount_path_, this->card_);
    }
#else
    esp_vfs_fat_sdcard_unmount(this->mount_path_, this->card_);
#endif
    this->card_ = nullptr;
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }

  if (this->card_->is_mmc) {
    this->card_type_ = CardType::CARD_TYPE_MMC;
  } else if (this->card_->is_sdio) {
    this->card_type_ = CardType::CARD_TYPE_SDIO;
  } else {
    this->card_type_ = SdStorageBase::memory_card_type_((this->card_->ocr & SD_OCR_SDHC_CAP) != 0,
                                                        (uint64_t) this->card_->csd.capacity * this->card_->csd.sector_size);
  }
  this->block_size_ = this->card_->csd.sector_size;
  this->is_mounted_ = true;
#ifdef USE_STORAGE_CHANGE_FEED
  // Mount state is part of the roots listing: whoever flipped it (CD pin, hotplug, HTTP,
  // automation), the browser's change poll must see it -- including recovery after an error.
  if (storage::global_storage_registry != nullptr && !this->mount_on_worker_)
    storage::global_storage_registry->note_dir_changed("");
#endif

  BYTE pdrv = ff_diskio_get_pdrv_card(this->card_);
  if (pdrv == 0xFF)
    ESP_LOGE(TAG, "No diskio binding for card (pdrv lookup failed); direct FATFS path operations will fail");
  this->set_fatfs_drive_(pdrv);
  this->update_card_info();

  ESP_LOGI(TAG, "SD/MMC card mounted at %s: %s '%s', mfg 0x%02X, %.1f GB, %s, %d kHz (limit %" PRIu32 "), %d-bit",
           this->mount_path_, SdStorageBase::card_type_to_string(this->card_type_), this->card_->cid.name,
           static_cast<unsigned>(this->card_->cid.mfg_id),
           static_cast<double>(this->card_->csd.capacity) * this->card_->csd.sector_size / 1e9,
           this->card_->is_ddr             ? "DDR"
           : this->card_->is_uhs1          ? "UHS-I"
           : this->card_->real_freq_khz > SDMMC_FREQ_DEFAULT ? "high speed"
                                                             : "default speed",
           this->card_->real_freq_khz, static_cast<uint32_t>(this->card_->max_freq_khz),
           1 << this->card_->log_bus_width);

  if (!this->mount_on_worker_)
    this->publish_mount_();

  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdMmc::unmount() {
  if (!this->is_mounted_ || this->card_ == nullptr)
    return storage::StorageError::STORAGE_ERROR_OK;

  // Quiesce before the VFS unmount below -- same drain guarantee as unregister_storage()
  // (no in-flight storage_worker data-plane call against this device remains, handles the
  // worker opened are closed), but the device stays registered: registered-but-unmounted
  // is its normal state, so there is nothing to re-register afterwards.
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->quiesce_storage(this);

  ESP_LOGD(TAG, "Syncing filesystem before unmount");
  // Closes any handles still open from user/lambda code, while the VFS is still mounted to
  // receive the flush/close calls.
  storage::StorageError flush_err = this->flush_open_handles_();
  if (flush_err == storage::StorageError::STORAGE_ERROR_OK)
    ESP_LOGD(TAG, "All data flushed");
  else
    ESP_LOGW(TAG, "Flush before unmount failed: %s", storage::error_to_string(flush_err));

  storage::StorageError unmount_err = storage::StorageError::STORAGE_ERROR_OK;
  bool manual = false;
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // requested_file_system_ is fixed at codegen time, so this is the same decision mount()
  // made -- the teardown has to match the path that brought the volume up.
  manual = this->requested_file_system_ != storage::FS_SELECT_AUTO;
  if (manual)
    unmount_err = this->unmount_manual_();
#endif
  if (!manual && esp_vfs_fat_sdcard_unmount(this->mount_path_, this->card_) != ESP_OK) {
    ESP_LOGW(TAG, "esp_vfs_fat_sdcard_unmount failed");
    unmount_err = storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
  this->card_ = nullptr;
  this->is_mounted_ = false;
#ifdef USE_STORAGE_CHANGE_FEED
  // Mount state is part of the roots listing: whoever flipped it (CD pin, hotplug, HTTP,
  // automation), the browser's change poll must see it -- including recovery after an error.
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->note_dir_changed("");
#endif

  // Report the flush and teardown results so a failed unmount does not look clean.
  if (flush_err != storage::StorageError::STORAGE_ERROR_OK)
    return flush_err;
  if (unmount_err != storage::StorageError::STORAGE_ERROR_OK)
    return unmount_err;

  ESP_LOGI(TAG, "SD/MMC card unmounted safely");
  return storage::StorageError::STORAGE_ERROR_OK;
}

bool SdMmc::update_card_info() {
  if (!this->is_mounted_ || this->card_ == nullptr)
    return false;

  this->total_bytes_ = (uint64_t) this->card_->csd.capacity * this->card_->csd.sector_size;

  uint64_t total_bytes = 0, free_bytes = 0;
  esp_err_t err = esp_vfs_fat_info(this->mount_path_, &total_bytes, &free_bytes);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_vfs_fat_info(%s) failed: %s", this->mount_path_, esp_err_to_name(err));
    return false;
  }
  this->used_bytes_ = total_bytes - free_bytes;
  return true;
}

storage::StorageError SdMmc::get_free_bytes_impl(uint64_t &free_out) const {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  uint64_t total_bytes = 0, free_bytes = 0;
  esp_err_t err = esp_vfs_fat_info(this->mount_path_, &total_bytes, &free_bytes);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "esp_vfs_fat_info(%s) failed: %s", this->mount_path_, esp_err_to_name(err));
    return (err == ESP_ERR_INVALID_STATE) ? storage::StorageError::STORAGE_ERROR_NOT_READY
                                          : storage::StorageError::STORAGE_ERROR_READ_ERROR;
  }
  free_out = free_bytes;
  return storage::StorageError::STORAGE_ERROR_OK;
}

}  // namespace esphome::sd_storage

#endif  // USE_SD_STORAGE_SDMMC
