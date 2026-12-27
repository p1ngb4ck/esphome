#include "sd_storage_spi.h"

#ifdef USE_SD_STORAGE_SPI

#include "esphome/core/log.h"
#include <cinttypes>
#include <cstdio>

extern "C" {
#include "esp_vfs.h"
#include "esp_vfs_fat.h"
}
#include "ff.h"
#include "diskio_sdmmc.h"
#include "sd_protocol_defs.h"
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
#include "diskio_impl.h"
#include "esphome/components/storage/fatfs_select.h"
#endif
#include "esphome/components/storage/storage.h"
#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif
#ifdef USE_SD_STORAGE_SPI_RUNTIME
#include <driver/gpio.h>
#include <esp_private/esp_gpio_reserve.h>
#include "esphome/components/preferences/nvs_slots.h"
#endif

#ifndef VFS_FAT_MOUNT_DEFAULT_CONFIG
#define VFS_FAT_MOUNT_DEFAULT_CONFIG() \
  { .format_if_mount_failed = false, .max_files = 5, .allocation_unit_size = 0, .disk_status_check_enable = false, }
#endif

namespace esphome::sd_storage {

using storage::FileHandle;
using storage::FileStat;
using storage::OpenMode;
using storage::StorageError;
using storage::StorageInfo;

static const char *const TAG_SPI = "sd_storage.spi";

void SdSpi::setup() {
  ESP_LOGD(TAG_SPI, "Initializing SD card in SPI mode");

  auto setup_input_pullup = [](GPIOPin *pin) {
    pin->pin_mode(gpio::FLAG_INPUT | gpio::FLAG_PULLUP);
    pin->setup();
  };
  if (this->data1_pin_ != nullptr)
    setup_input_pullup(this->data1_pin_);
  if (this->data2_pin_ != nullptr)
    setup_input_pullup(this->data2_pin_);
  if (this->cd_pin_ != nullptr)
    setup_input_pullup(this->cd_pin_);

#ifdef USE_SD_STORAGE_SPI_RUNTIME
  if (this->runtime_) {
    this->mount_worker_ok_ = true;
    this->held_ = true;
    this->apply_settings_();
    this->applied_ = true;
    return;
  }
#endif

  this->set_exclusive_bus(true);
  this->spi_setup();
  if (!this->spi_is_ready()) {
    ESP_LOGE(TAG_SPI, "SPI bus not available for the card");
    this->mark_failed();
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
      ESP_LOGE(TAG_SPI, "Storage registration failed");
      this->mark_failed();
    }
  } else {
    // Same contract as StorageWorker::setup(): the registry (BUS priority) is guaranteed to
    // exist by the time this runs. Without it the device is invisible to resolve_path(), so
    // every storage.* action would report "no storage mounted" with no diagnostic at all.
    ESP_LOGE(TAG_SPI, "storage registry unavailable -- device cannot be registered");
    this->mark_failed();
  }

  if (this->cd_pin_ != nullptr) {
    // With a CD pin configured, only mount if a card is actually seen at boot -- otherwise wait
    // for loop()'s polling to pick up an insertion later, rather than logging a spurious "Failed
    // to mount" for a socket that's simply empty right now. No mark_failed() either way, same
    // rationale as above.
    if (this->card_present_()) {
      if (this->mount() != StorageError::STORAGE_ERROR_OK) {
        ESP_LOGE(TAG_SPI, "Failed to mount SD card");
      }
    } else {
      ESP_LOGD(TAG_SPI, "Waiting for card (CD)");
    }
  } else if (this->mount() != StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG_SPI, "Failed to mount SD card");
  }
}

void SdSpi::loop() { this->loop_cd_(); }

void SdSpi::dump_config() {
  ESP_LOGCONFIG(TAG_SPI, "SD Storage (SPI):");
  ESP_LOGCONFIG(TAG_SPI, "  Mounted: %s", this->is_mounted_ ? "YES" : "NO");
  ESP_LOGCONFIG(TAG_SPI, "  Mount path: %s", this->mount_path_);
  ESP_LOGCONFIG(TAG_SPI, "  Mode 1 bit: %s", YESNO(this->mode_1bit_));
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  if (this->runtime_) {
    ESP_LOGCONFIG(TAG_SPI, "  Settings: host %d, CS %d", this->bus_host(), this->cs_number_);
    ESP_LOGCONFIG(TAG_SPI, "  State: %s", this->spi_state_text());
  } else
#endif
    ESP_LOGCONFIG(TAG_SPI, "  CS Pin: %d", spi::Utility::get_pin_no(this->cs_));
  ESP_LOGCONFIG(TAG_SPI, "  Data rate: %" PRIu32 " kHz", this->data_rate_ / 1000);
  log_pin(TAG_SPI, "  CD Pin: ", this->cd_pin_);
  if (this->is_mounted_) {
    ESP_LOGCONFIG(TAG_SPI, "  Card Type: %s", SdStorageBase::card_type_to_string(this->card_type_));
    ESP_LOGCONFIG(TAG_SPI, "  Total bytes: %" PRIu64, this->total_bytes_);
    if (this->update_card_info())
      ESP_LOGCONFIG(TAG_SPI, "  Used bytes: %" PRIu64, this->used_bytes_);
    else
      ESP_LOGCONFIG(TAG_SPI, "  Used bytes: unavailable");
  }
  if (this->is_failed()) {
    ESP_LOGE(TAG_SPI, "Setup failed: %s", SdSpi::error_code_to_str(this->init_error_));
  }
}

const char *SdSpi::error_code_to_str(ErrorCode code) {
  switch (code) {
    case ErrorCode::ERROR_CODE_MOUNT:
      return "Failed to mount card";
    case ErrorCode::ERROR_CODE_NO_CARD:
      return "No card found";
    default:
      return "Unknown error";
  }
}

#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
esp_err_t SdSpi::mount_manual_(sdmmc_host_t &host, sdspi_device_config_t &slot_config, uint32_t max_freq_khz) {
  // Step for step what esp_vfs_fat_sdspi_mount does (all public IDF API), with the probe
  // window between diskio registration and f_mount. The frequency fallback wraps only the
  // card bring-up: everything after it is bus-speed independent.
  esp_err_t err = sdspi_host_init_device(&slot_config, &this->sdspi_handle_);
  if (err != ESP_OK)
    return err;
  host.slot = this->sdspi_handle_;
  auto *card = new sdmmc_card_t{};  // NOLINT(cppcoreguidelines-owning-memory) - freed in unmount_manual_
  err = ESP_FAIL;
  for (const uint32_t freq_khz : {max_freq_khz, static_cast<uint32_t>(SDMMC_FREQ_PROBING)}) {
    host.max_freq_khz = static_cast<int>(freq_khz);
    ESP_LOGD(TAG_SPI, "Initialising card at %" PRIu32 " kHz", freq_khz);
    err = sdmmc_card_init(&host, card);
    if (err == ESP_OK || freq_khz == static_cast<uint32_t>(SDMMC_FREQ_PROBING))
      break;
    // Same reasoning as the wrapper path: only bus-signalling failures improve at 400 kHz.
    if (err != ESP_ERR_TIMEOUT && err != ESP_ERR_INVALID_RESPONSE && err != ESP_ERR_INVALID_CRC)
      break;
    ESP_LOGW(TAG_SPI, "Card init at %" PRIu32 " kHz failed (%s), retrying at %d kHz", freq_khz, esp_err_to_name(err),
             SDMMC_FREQ_PROBING);
  }
  if (err != ESP_OK) {
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
    return err;
  }

  BYTE pdrv = 0xFF;
  if (ff_diskio_get_drive(&pdrv) != ESP_OK || pdrv == 0xFF) {
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
    return ESP_ERR_NO_MEM;
  }
  ff_diskio_register_sdmmc(pdrv, card);
  char drv[3] = {static_cast<char>('0' + pdrv), ':', '\0'};

  if (!storage::ensure_requested_filesystem(TAG_SPI, pdrv, drv, this->requested_file_system_,
                                            this->format_on_mismatch_)) {
    ff_diskio_register(pdrv, nullptr);
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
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
    ff_diskio_register(pdrv, nullptr);
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
    return err;
  }
  FRESULT res = f_mount(fs, drv, 1);
  if (res != FR_OK) {
    ESP_LOGE(TAG_SPI, "f_mount failed: %d", res);
    esp_vfs_fat_unregister_path(this->mount_path_);
    ff_diskio_register(pdrv, nullptr);
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
    delete card;  // NOLINT(cppcoreguidelines-owning-memory)
    return ESP_FAIL;
  }
  this->card_ = card;
  return ESP_OK;
}

storage::StorageError SdSpi::unmount_manual_() {
  StorageError err = StorageError::STORAGE_ERROR_OK;
  BYTE pdrv = ff_diskio_get_pdrv_card(this->card_);
  if (pdrv != 0xFF) {
    char drv[3] = {static_cast<char>('0' + pdrv), ':', '\0'};
    FRESULT res = f_mount(nullptr, drv, 0);
    if (res != FR_OK) {
      ESP_LOGW(TAG_SPI, "f_mount(unmount) failed (FRESULT %d)", res);
      err = fresult_to_storage_error(res, /*for_rmdir=*/false, /*is_write=*/false);
    }
    ff_diskio_register(pdrv, nullptr);
  } else {
    ESP_LOGW(TAG_SPI, "unmount: no diskio binding for card (pdrv lookup failed); FATFS volume not unmounted");
    err = StorageError::STORAGE_ERROR_NOT_READY;
  }
  if (esp_vfs_fat_unregister_path(this->mount_path_) != ESP_OK && err == StorageError::STORAGE_ERROR_OK)
    err = StorageError::STORAGE_ERROR_NOT_READY;
  if (this->sdspi_handle_ >= 0) {
    sdspi_host_remove_device(this->sdspi_handle_);
    this->sdspi_handle_ = -1;
  }
  delete this->card_;  // NOLINT(cppcoreguidelines-owning-memory)
  return err;
}
#endif  // USE_STORAGE_FILE_SYSTEM_SELECT

StorageError SdSpi::mount() {
  if (this->is_mounted_)
    return StorageError::STORAGE_ERROR_OK;
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  if (this->runtime_ ? this->cs_active_ < 0 : !this->spi_is_ready())
    return StorageError::STORAGE_ERROR_NOT_READY;
#else
  if (!this->spi_is_ready())
    return StorageError::STORAGE_ERROR_NOT_READY;
#endif
  ESP_LOGD(TAG_SPI, "Mounting SD card via SPI");

  esp_vfs_fat_sdmmc_mount_config_t mount_config = VFS_FAT_MOUNT_DEFAULT_CONFIG();
  mount_config.format_if_mount_failed = this->format_on_mismatch_;
  mount_config.max_files = 16;
  mount_config.allocation_unit_size = 256 * 1024;

  const auto init_err = sdspi_host_init();
  if (init_err != ESP_OK) {
    ESP_LOGE(TAG_SPI, "Failed to init sdspi host: %s", esp_err_to_name(init_err));
    this->init_error_ = ErrorCode::ERROR_CODE_MOUNT;
    return StorageError::STORAGE_ERROR_NOT_READY;
  }

  sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot_config.host_id = this->spi_interface_;
  slot_config.gpio_cs = static_cast<gpio_num_t>(spi::Utility::get_pin_no(this->cs_));
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  if (this->runtime_)
    slot_config.gpio_cs = static_cast<gpio_num_t>(this->cs_active_);
#endif

  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = this->spi_interface_;

  // The IDF sdspi driver runs the actual transfers, not our SPIDevice delegate, so the
  // configured bus speed has to be handed over here -- otherwise 'data_rate:' is accepted by
  // the schema and silently ignored. Default comes from the SPIDevice declaration (10 MHz).
  uint32_t max_freq_khz = this->data_rate_ / 1000;
  if (max_freq_khz < SDMMC_FREQ_PROBING)
    max_freq_khz = SDMMC_FREQ_PROBING;

  esp_err_t mount_error = ESP_OK;
  bool manual = false;
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // Only an explicit fat32/exfat request needs the hand-rolled mirror; an 'auto' device
  // keeps the IDF wrapper and with it allocation_unit_size, max_files and
  // format_if_mount_failed. See the SDMMC driver for the full reasoning.
  manual = this->requested_file_system_ != storage::FS_SELECT_AUTO;
  if (manual)
    mount_error = this->mount_manual_(host, slot_config, max_freq_khz);
#endif
  if (!manual) {
    for (const uint32_t freq_khz : {max_freq_khz, static_cast<uint32_t>(SDMMC_FREQ_PROBING)}) {
      host.max_freq_khz = static_cast<int>(freq_khz);
      ESP_LOGD(TAG_SPI, "Mounting at %" PRIu32 " kHz", freq_khz);
      mount_error = esp_vfs_fat_sdspi_mount(this->mount_path_, &host, &slot_config, &mount_config, &this->card_);
      if (mount_error == ESP_OK || freq_khz == static_cast<uint32_t>(SDMMC_FREQ_PROBING))
        break;
      // Only bus signalling failures are worth a slower retry: a card that times out,
      // answers garbage or fails CRC at speed frequently enumerates fine at the 400 kHz
      // probing clock (long traces, a bus shared with other devices, weak pull-ups).
      // Anything else (no card, no memory, bad arguments) will not improve by clocking
      // slower.
      if (mount_error != ESP_ERR_TIMEOUT && mount_error != ESP_ERR_INVALID_RESPONSE &&
          mount_error != ESP_ERR_INVALID_CRC)
        break;
      ESP_LOGW(TAG_SPI, "Mount at %" PRIu32 " kHz failed (%s), retrying at %d kHz", freq_khz,
               esp_err_to_name(mount_error), SDMMC_FREQ_PROBING);
    }
  }

#ifdef USE_SD_STORAGE_SPI_RUNTIME
  this->last_err_ = mount_error;
#endif
  if (mount_error != ESP_OK) {
    ESP_LOGE(TAG_SPI, "Failed to mount FAT fs: %s", esp_err_to_name(mount_error));
    // This card's SPI device is already gone on both failure paths (the wrapper's
    // call_host_deinit() is sdspi_host_remove_device(), the manual path removes it itself).
    // sdspi_host_deinit() is not called: it removes every card's device, not only this one.
    this->init_error_ = (mount_error == ESP_FAIL || mount_error == ESP_ERR_INVALID_CRC) ? ErrorCode::ERROR_CODE_MOUNT
                                                                                        : ErrorCode::ERROR_CODE_NO_CARD;
    return StorageError::STORAGE_ERROR_NOT_READY;
  }

  if (this->card_->is_mmc) {
    this->card_type_ = CardType::CARD_TYPE_MMC;
  } else if (this->card_->is_sdio) {
    this->card_type_ = CardType::CARD_TYPE_SDIO;
  } else {
    this->card_type_ = SdStorageBase::memory_card_type_((this->card_->ocr & SD_OCR_SDHC_CAP) != 0,
                                                        (uint64_t) this->card_->csd.capacity * this->card_->csd.sector_size);
  }

  this->is_mounted_ = true;
#ifdef USE_STORAGE_CHANGE_FEED
  // Mount state is part of the roots listing: whoever flipped it (CD pin, hotplug, HTTP,
  // automation), the browser's change poll must see it -- including recovery after an error.
  if (storage::global_storage_registry != nullptr && !this->mount_on_worker_)
    storage::global_storage_registry->note_dir_changed("");
#endif

  BYTE pdrv = ff_diskio_get_pdrv_card(this->card_);
  if (pdrv == 0xFF)
    ESP_LOGE(TAG_SPI, "No diskio binding for card (pdrv lookup failed); direct FATFS path operations will fail");
  this->set_fatfs_drive_(pdrv);
  this->update_card_info();

  ESP_LOGI(TAG_SPI, "SD card mounted at %s (max %" PRIu32 " kHz, real %" PRIu32 " kHz)", this->mount_path_,
           static_cast<uint32_t>(this->card_->max_freq_khz), static_cast<uint32_t>(this->card_->real_freq_khz));

  if (this->mount_on_worker_)
    return StorageError::STORAGE_ERROR_OK;

  if (storage::global_storage_registry != nullptr) {
    if (storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
      // Registry full = codegen/runtime device-count mismatch: the device would be invisible
      // to resolve_path()/consumers. Fatal -- do not run with a silently missing device.
      ESP_LOGE(TAG_SPI, "Storage registration failed");
      this->mark_failed();
    }
  } else {
    // Same contract as StorageWorker::setup(): the registry (BUS priority) is guaranteed to
    // exist by the time this runs. Without it the device is invisible to resolve_path(), so
    // every storage.* action would report "no storage mounted" with no diagnostic at all.
    ESP_LOGE(TAG_SPI, "storage registry unavailable -- device cannot be registered");
    this->mark_failed();
  }

  this->on_mounted_.call(this->mount_path_);

  return StorageError::STORAGE_ERROR_OK;
}

StorageError SdSpi::unmount() {
  if (!this->is_mounted_ || this->card_ == nullptr)
    return StorageError::STORAGE_ERROR_OK;

  // Quiesce before the VFS unmount below -- same drain guarantee as unregister_storage()
  // (no in-flight storage_worker data-plane call against this device remains, handles the
  // worker opened are closed), but the device stays registered: registered-but-unmounted
  // is its normal state, so there is nothing to re-register afterwards.
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->quiesce_storage(this);

  ESP_LOGD(TAG_SPI, "Syncing filesystem before unmount");
  // Closes any handles still open from user/lambda code, while the VFS is still mounted to
  // receive the flush/close calls.
  StorageError flush_err = this->flush_open_handles_();
  if (flush_err == StorageError::STORAGE_ERROR_OK)
    ESP_LOGD(TAG_SPI, "All data flushed");
  else
    ESP_LOGW(TAG_SPI, "Flush before unmount failed: %s", storage::error_to_string(flush_err));

  StorageError unmount_err = StorageError::STORAGE_ERROR_OK;
  bool manual = false;
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // requested_file_system_ is fixed at codegen time, so this is the same decision mount()
  // made -- the teardown has to match the path that brought the volume up.
  manual = this->requested_file_system_ != storage::FS_SELECT_AUTO;
  if (manual)
    unmount_err = this->unmount_manual_();
#endif
  if (!manual && esp_vfs_fat_sdcard_unmount(this->mount_path_, this->card_) != ESP_OK) {
    ESP_LOGW(TAG_SPI, "esp_vfs_fat_sdcard_unmount failed");
    unmount_err = StorageError::STORAGE_ERROR_NOT_READY;
  }
  this->card_ = nullptr;
  this->is_mounted_ = false;
#ifdef USE_STORAGE_CHANGE_FEED
  // Mount state is part of the roots listing: whoever flipped it (CD pin, hotplug, HTTP,
  // automation), the browser's change poll must see it -- including recovery after an error.
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->note_dir_changed("");
#endif

  // The unmount removed this card's SPI device (esp_vfs_fat_sdcard_unmount() through
  // sdspi_host_remove_device(), the manual path itself); sdspi_host_deinit() would remove the
  // other cards' too.

  // Report the flush and teardown results so a failed unmount does not look clean.
  if (flush_err != StorageError::STORAGE_ERROR_OK)
    return flush_err;
  if (unmount_err != StorageError::STORAGE_ERROR_OK)
    return unmount_err;

  ESP_LOGI(TAG_SPI, "SD card unmounted safely");
  return StorageError::STORAGE_ERROR_OK;
}

bool SdSpi::update_card_info() {
  if (!this->is_mounted_ || this->card_ == nullptr)
    return false;

  this->total_bytes_ = (uint64_t) this->card_->csd.capacity * this->card_->csd.sector_size;

  uint64_t total_bytes = 0, free_bytes = 0;
  esp_err_t err = esp_vfs_fat_info(this->mount_path_, &total_bytes, &free_bytes);
  if (err != ESP_OK) {
    ESP_LOGW(TAG_SPI, "esp_vfs_fat_info(%s) failed: %s", this->mount_path_, esp_err_to_name(err));
    return false;
  }
  this->used_bytes_ = total_bytes - free_bytes;
  return true;
}

StorageError SdSpi::get_free_bytes_impl(uint64_t &free_out) const {
  if (!this->is_mounted_)
    return StorageError::STORAGE_ERROR_NOT_READY;

  uint64_t total_bytes = 0, free_bytes = 0;
  esp_err_t err = esp_vfs_fat_info(this->mount_path_, &total_bytes, &free_bytes);
  if (err != ESP_OK) {
    ESP_LOGW(TAG_SPI, "esp_vfs_fat_info(%s) failed: %s", this->mount_path_, esp_err_to_name(err));
    return (err == ESP_ERR_INVALID_STATE) ? StorageError::STORAGE_ERROR_NOT_READY
                                          : StorageError::STORAGE_ERROR_READ_ERROR;
  }
  free_out = free_bytes;
  return StorageError::STORAGE_ERROR_OK;
}

uint32_t SdSpi::get_block_size_impl() const { return (this->card_ != nullptr) ? this->card_->csd.sector_size : 512; }

#ifdef USE_SD_STORAGE_SPI_RUNTIME
void SdSpi::set_spi_parent(spi::SPIComponent *parent) {
  this->parent_ = parent;
  this->settings_changed_();
}

void SdSpi::set_cs_pin_number(int number) {
  this->cs_number_ = number >= 0 && number < GPIO_NUM_MAX ? static_cast<int8_t>(number) : -1;
  this->settings_changed_();
}

void SdSpi::set_mhz(float mhz) {
  const uint32_t khz = static_cast<uint32_t>(mhz * 1000.0f + 0.5f);
  this->khz_ = khz < KHZ_MIN ? KHZ_MIN : khz > KHZ_MAX ? KHZ_MAX : khz;
  this->settings_changed_();
}

void SdSpi::settings_changed_() {
  if (!this->runtime_ || !this->applied_)
    return;
  this->set_timeout("sd_spi_apply", 0, [this]() { this->apply_settings_(); });
}

int SdSpi::bus_host() const { return this->parent_ != nullptr ? static_cast<int>(this->parent_->get_interface()) : -1; }

bool SdSpi::onboard_present_() const { return this->alternative_ != nullptr && this->alternative_->slot_present(); }

bool SdSpi::cards_busy_() const {
  return this->card_busy() || (this->alternative_ != nullptr && this->alternative_->card_busy());
}

bool SdSpi::claims_path() { return this->runtime_ && this->spi_active(); }

spi::SPIComponent *SdSpi::bus_by_host(int host) {
  if (host < 0)
    return nullptr;
  spi::SPIComponent *buses[preferences::NvsSlots::MAX_SLOTS];
  const uint8_t count = spi::SPIComponent::bus_slots(buses, preferences::NvsSlots::MAX_SLOTS);
  for (uint8_t i = 0; i < count; i++) {
    if (static_cast<int>(buses[i]->get_interface()) == host)
      return buses[i];
  }
  return nullptr;
}

bool SdSpi::bus_usable_for_card(spi::SPIComponent *bus, const void *card) {
  return bus != nullptr && bus->device_usable() && bus->bus_refusal(card, true) == nullptr;
}

void SdSpi::release_bus_() {
  if (this->claimed_bus_ == nullptr)
    return;
  this->claimed_bus_->bus_release(this, true);
  this->claimed_bus_ = nullptr;
}

bool SdSpi::cs_allowed(int gpio, spi::SPIComponent *bus) {
  if (gpio < 0 || gpio >= GPIO_NUM_MAX || gpio >= 64 || !GPIO_IS_VALID_OUTPUT_GPIO(gpio))
    return false;
  const uint64_t bit = 1ULL << gpio;
  if ((this->reserved_pins_ & bit) != 0 || esp_gpio_is_reserved(bit))
    return false;
  if (bus != nullptr && (bus->clk_number() == gpio || bus->mosi_number() == gpio || bus->miso_number() == gpio))
    return false;
  if (this->alternative_ != nullptr) {
    int8_t pins[8];
    const uint8_t count = this->alternative_->card_pins(pins, sizeof(pins));
    for (uint8_t i = 0; i < count; i++) {
      if (pins[i] == gpio)
        return false;
    }
  }
  return !preferences::nvs_slots_pin_taken(gpio, this);
}

uint32_t SdSpi::real_khz() const {
  return this->is_mounted_ && this->card_ != nullptr ? static_cast<uint32_t>(this->card_->real_freq_khz) : 0;
}

SdSpi::SpiState SdSpi::spi_state() {
  if (!this->spi_active())
    return SpiState::ONBOARD;
  if (this->deferred_)
    return SpiState::DEFERRED;
  if (this->parent_ == nullptr || this->cs_number_ < 0)
    return SpiState::NOT_CONFIGURED;
  if (this->bus_gone_)
    return SpiState::BUS_GONE;
  if (this->bus_in_use_)
    return SpiState::BUS_IN_USE;
  if (this->pin_in_use_)
    return SpiState::PIN_IN_USE;
  if (this->mount_on_worker_)
    return SpiState::MOUNTING;
  if (this->is_mounted_)
    return SpiState::MOUNTED;
  if (!this->tried_)
    return SpiState::NOT_MOUNTED;
  if (this->last_err_ == ESP_OK)
    return SpiState::NOT_MOUNTED;
  return this->init_error_ == ErrorCode::ERROR_CODE_NO_CARD ? SpiState::NO_CARD : SpiState::FAILED;
}

const char *SdSpi::spi_state_text() {
  switch (this->spi_state()) {
    case SpiState::NOT_CONFIGURED:
      return "Not configured";
    case SpiState::ONBOARD:
      return "Onboard slot in use";
    case SpiState::PIN_IN_USE:
      return "CS pin in use";
    case SpiState::DEFERRED:
      return "Card in use: applied at the next start";
    case SpiState::MOUNTING:
      return "Mounting...";
    case SpiState::MOUNTED:
      return "Mounted";
    case SpiState::NOT_MOUNTED:
      return "Not mounted";
    case SpiState::NO_CARD:
      return "No card";
    case SpiState::FAILED:
      return esp_err_to_name(this->last_err_);
    case SpiState::BUS_GONE:
      return "Bus no longer usable";
    case SpiState::BUS_IN_USE:
      return "Bus in use by another device";
  }
  return "";
}

void SdSpi::mount_result_(storage::StorageError result) {
  this->tried_ = true;
  if (this->apply_pending_) {
    this->apply_pending_ = false;
    this->apply_settings_();
    return;
  }
  this->notify_state_();
}

void SdSpi::apply_settings_() {
  if (this->mount_on_worker_) {
    this->apply_pending_ = true;
    return;
  }
  if (this->applied_ && this->cards_busy_()) {
    ESP_LOGI(TAG_SPI, "Card in use: the changed settings are taken at the next start");
    this->deferred_ = true;
    this->notify_state_();
    return;
  }
  this->deferred_ = false;
  this->bus_gone_ = false;
  this->bus_in_use_ = false;
  this->pin_in_use_ = false;
  this->tried_ = false;
  if (!this->spi_active()) {
    this->hold_card(true);
    this->cs_active_ = -1;
    this->release_bus_();
    if (this->alternative_ != nullptr)
      this->alternative_->hold_card(false);
    this->notify_state_();
    return;
  }
  if (this->alternative_ != nullptr)
    this->alternative_->hold_card(true);
  this->hold_card(true);
  this->cs_active_ = -1;
  this->release_bus_();
  spi::SPIComponent *bus = this->parent_;
  if (bus == nullptr || this->cs_number_ < 0) {
    this->notify_state_();
    return;
  }
  const char *refusal = bus->bus_claim(this, "the SD card has the bus alone", true);
  if (refusal != nullptr) {
    ESP_LOGW(TAG_SPI, "SPI host %d not free for the card: %s", this->bus_host(), refusal);
    this->bus_in_use_ = true;
    this->notify_state_();
    return;
  }
  this->claimed_bus_ = bus;
  if (!bus->device_usable()) {
    ESP_LOGW(TAG_SPI, "SPI host %d not usable for the card (not set up or no MISO)", this->bus_host());
    this->bus_gone_ = true;
    this->notify_state_();
    return;
  }
  if (!this->cs_allowed(this->cs_number_, bus)) {
    ESP_LOGW(TAG_SPI, "CS pin GPIO%d is in use", this->cs_number_);
    this->pin_in_use_ = true;
    this->notify_state_();
    return;
  }
  this->spi_interface_ = bus->get_interface();
  this->data_rate_ = this->khz_ * 1000;
  this->cs_active_ = this->cs_number_;
  this->hold_card(false);
  this->notify_state_();
}

#endif

void SdSpi::on_shutdown() {
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(this);
}

bool SdSpi::teardown() {
  if (this->mount_on_worker_)
    return false;
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker != nullptr && storage::global_storage_worker->is_busy_with(this))
    return false;
#endif
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  this->cancel_timeout("sd_spi_apply");
#endif
  if (this->is_mounted_)
    this->unmount();
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(this);
#ifdef USE_SD_STORAGE_SPI_RUNTIME
  this->release_bus_();
#endif
  if (!this->runtime_ && this->parent_ != nullptr)
    this->spi_teardown();
  return true;
}

}  // namespace esphome::sd_storage

#endif  // USE_SD_STORAGE_SPI
