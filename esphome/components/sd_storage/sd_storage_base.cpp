#include "sd_storage_base.h"

#include "esphome/core/log.h"
#include "esphome/core/string_ref.h"
#include <cerrno>
#include <cstring>
#include <cstdio>
#include <memory>
#include <esp_heap_caps.h>
#include "esphome/components/storage/fatfs_select.h"
#include "esphome/components/storage/storage.h"
#ifdef USE_STORAGE_WORKER
#include "esphome/components/storage/storage_worker.h"
#endif

// FATFS_MAX_LFN is "depends on !FATFS_LFN_NONE" in the IDF's fatfs Kconfig, so with
// CONFIG_FATFS_LFN_NONE=y -- a configuration the storage codegen explicitly supports --
// the symbol is not written to sdkconfig.h at all. It is used below in array bounds, not
// in preprocessor conditionals, so its absence is a compile error rather than a silent 0.
// With long filenames off FatFs hands back 8.3 names (12 chars), which is also where
// Kconfig's own range for this symbol starts.
#ifndef CONFIG_FATFS_MAX_LFN
static constexpr uint8_t CONFIG_FATFS_MAX_LFN = 12;
#endif

namespace esphome::sd_storage {

using storage::FileHandle;
using storage::FileStat;
using storage::OpenMode;
using storage::StorageError;
using storage::StorageInfo;

static const char *const TAG_BASE = "sd_storage";
static constexpr uint64_t SDHC_MAX_BYTES = 32ULL * 1024 * 1024 * 1024;

// Maps a FATFS FRESULT to the closest StorageError. `for_rmdir` selects FR_DENIED's mapping:
// f_unlink() (used for rmdir -- see rmdir() below, FATFS has no dedicated f_rmdir) returns
// FR_DENIED both for "directory not empty" and for genuine permission/read-only failures, so the
// caller must tell us which context applies.
StorageError fresult_to_storage_error(FRESULT res, bool for_rmdir, bool writing) {
  switch (res) {
    case FR_OK:
      return StorageError::STORAGE_ERROR_OK;
    case FR_NO_FILE:
    case FR_NO_PATH:
      return StorageError::STORAGE_ERROR_NOT_FOUND;
    case FR_EXIST:
      return StorageError::STORAGE_ERROR_ALREADY_EXISTS;
    case FR_DENIED:
      return for_rmdir ? StorageError::STORAGE_ERROR_NOT_EMPTY : StorageError::STORAGE_ERROR_PERMISSION_DENIED;
    case FR_INVALID_NAME:
      return StorageError::STORAGE_ERROR_INVALID_ARGS;
    case FR_NOT_READY:
      return StorageError::STORAGE_ERROR_NOT_READY;
    case FR_WRITE_PROTECTED:
      return StorageError::STORAGE_ERROR_PERMISSION_DENIED;
    default:
      ESP_LOGE(TAG_BASE, "FatFs result %d", static_cast<int>(res));
      return writing ? StorageError::STORAGE_ERROR_WRITE_ERROR : StorageError::STORAGE_ERROR_READ_ERROR;
  }
}

#if !FF_FS_TINY && FF_USE_DYN_BUFFER
// Largest PSRAM cache line, as for the SDMMC bounce buffer
static constexpr size_t FIL_BUF_ALIGN = 128;
#endif

// Newer ESP-IDF FatFs leaves FIL::buf to the caller; older ones own it.
static FRESULT fatfs_open(FIL *fp, const TCHAR *path, BYTE mode) {
#if !FF_FS_TINY && FF_USE_DYN_BUFFER
  fp->buf = static_cast<BYTE *>(heap_caps_aligned_alloc(FIL_BUF_ALIGN, FF_MAX_SS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (fp->buf == nullptr)
    return FR_NOT_ENOUGH_CORE;
  const FRESULT res = f_open(fp, path, mode);
  if (res != FR_OK && fp->buf != nullptr) {
    heap_caps_free(fp->buf);
    fp->buf = nullptr;
  }
  return res;
#else
  return f_open(fp, path, mode);
#endif
}

static FRESULT fatfs_close(FIL *fp) {
  const FRESULT res = f_close(fp);
#if !FF_FS_TINY && FF_USE_DYN_BUFFER
  if (fp->buf != nullptr) {
    heap_caps_free(fp->buf);
    fp->buf = nullptr;
  }
#endif
  return res;
}

bool SdStorageBase::build_full_path_(const char *rel_path, char *buf, size_t buf_size) const {
  size_t mount_len = strlen(this->mount_path_);
  bool needs_sep = (rel_path[0] != '/');
  size_t total = mount_len + (needs_sep ? 1 : 0) + strlen(rel_path) + 1;
  if (total > buf_size)
    return false;
  memcpy(buf, this->mount_path_, mount_len);
  size_t pos = mount_len;
  if (needs_sep)
    buf[pos++] = '/';
  strlcpy(buf + pos, rel_path, buf_size - pos);
  return true;
}

bool SdStorageBase::build_fatfs_path_(const char *rel_path, char *buf, size_t buf_size) const {
  // No drive string means the pdrv lookup failed at mount time. An empty prefix would not
  // fail here -- FatFs reads "/dir/file" as the DEFAULT volume, i.e. silently another card.
  if (this->fatfs_drive_[0] == '\0')
    return false;
  StringRef drive_ref(this->fatfs_drive_);
  StringRef rel_ref(rel_path);
  bool needs_sep = rel_ref.empty() || rel_ref[0] != '/';

  size_t total = drive_ref.size() + (needs_sep ? 1 : 0) + rel_ref.size() + 1;
  if (total > buf_size)
    return false;

  size_t pos = drive_ref.copy(buf, drive_ref.size());
  if (needs_sep)
    buf[pos++] = '/';
  pos += rel_ref.copy(buf + pos, rel_ref.size());
  buf[pos] = '\0';
  return true;
}

storage::StorageError SdStorageBase::get_info(storage::StorageInfo *info) {
  info->id = this->storage_id_ != nullptr ? this->storage_id_ : this->mount_path_;
  info->name = "SD Card";
  info->kind = "sd";
  info->total_bytes = this->total_bytes_;
  info->free_bytes = 0;
  info->block_size = this->get_block_size_impl();
  info->is_mounted = this->is_mounted_;
  info->is_removable = true;
  info->is_read_only = false;
  // Contract: an unmounted-but-registered device reports OK with is_mounted = false, not an error.
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_OK;
  // Mounted: a failed free-space query is a real error -- surface it instead of reporting 0.
  uint64_t free_bytes = 0;
  storage::StorageError err = this->get_free_bytes_impl(free_bytes);
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    return err;
  info->free_bytes = free_bytes;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::format() {
  if (this->fatfs_drive_[0] == '\0') {
    ESP_LOGE(TAG_BASE, "Cannot format: card not mounted (no FATFS drive)");
    return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
  }
  // Detach the mounted FATFS volume but keep the diskio drive registered so f_mkfs can reach the
  // medium; then re-register the VFS via mount() to expose the fresh, empty filesystem.
  bool want_exfat = false;
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // Honour the configured file_system: formatting to FAT here would immediately contradict an
  // explicit 'file_system: exfat', and the next mount() would find a mismatch it just created.
  want_exfat = this->requested_file_system_ == storage::FS_SELECT_EXFAT ||
               (this->requested_file_system_ == storage::FS_SELECT_AUTO && this->total_bytes_ > SDHC_MAX_BYTES);
#endif
  f_mount(nullptr, this->fatfs_drive_, 0);
  auto work = std::make_unique<uint8_t[]>(FF_MAX_SS);
  MKFS_PARM parm{};
  // FAT side deliberately FM_FAT | FM_FAT32: FatFs picks the width the medium allows (forcing
  // FAT32 on tiny media fails).
  parm.fmt = want_exfat ? FM_EXFAT : (FM_FAT | FM_FAT32);
  ESP_LOGI(TAG_BASE, "Formatting '%s' as %s...", this->fatfs_drive_, want_exfat ? "exFAT" : "FAT");
  FRESULT res = f_mkfs(this->fatfs_drive_, &parm, work.get(), FF_MAX_SS);
  if (res != FR_OK) {
    ESP_LOGE(TAG_BASE, "f_mkfs failed (%d)", static_cast<int>(res));
    this->unmount();
    this->mount();
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  }
  this->unmount();
  this->mount();
  return storage::StorageError::STORAGE_ERROR_OK;
}

void SdStorageBase::loop_cd_() {
  if (this->held_)
    return;
  // No CD pin: card management is boot mount + manual actions only. In particular this
  // must NOT auto-remount after a manual unmount (card_present_() reports always-present
  // without a pin, so any level-based logic would remount on the next poll).
  if (this->cd_pin_ == nullptr)
    return;

  // Debounce tracking must run every loop() iteration (see card_present_()), the
  // mount/unmount reaction only at the poll interval.
  bool present = this->card_present_();
  if (!this->should_poll_cd_())
    return;

  if (!this->cd_state_seeded_) {
    // Seed with the current state -- the boot-time mount decision was setup()'s.
    this->cd_last_present_ = present;
    this->cd_state_seeded_ = true;
    return;
  }
  if (present == this->cd_last_present_)
    return;  // level unchanged -- edges only
  this->cd_last_present_ = present;

  if (present) {
    ESP_LOGI(TAG_BASE, "Card inserted (CD edge)");
    this->mount_from_cd_ = true;
    this->start_mount_();
  } else if (this->is_mounted_) {
    ESP_LOGI(TAG_BASE, "Card removed (CD edge)");
    this->log_unmount_(this->unmount());
    this->on_removed_.call();
  }
}

#ifdef USE_SD_STORAGE_POWER_LDO
bool SdStorageBase::defer_mount_until_powered_() {
  if (this->power_ldo_ == nullptr && this->power_ldo_channel_ >= 0) {
    this->power_ldo_ = new esp_ldo::EspLdo(this->power_ldo_channel_);
    this->power_ldo_->set_voltage(this->power_ldo_voltage_);
    this->power_ldo_->setup();
    this->power_ldo_owned_ = true;
    if (!this->power_ldo_->is_on())
      return true;
#ifdef USE_SD_STORAGE_POWER_PIN
    if (this->power_pin_ != nullptr)
      return false;
#endif
    if (this->power_at_boot_)
      this->power_reset_();
    return this->mount_deferred_;
  }
  if (this->power_ldo_ == nullptr)
    return false;
  this->power_ldo_->add_on_turn_on_callback([this]() {
#ifdef USE_SD_STORAGE_POWER_PIN
    if (this->power_pin_ != nullptr)
      this->power_pin_->digital_write(true);
#endif
    if (this->mount_deferred_)
      this->mount_after_settle_();
  });
#ifdef USE_SD_STORAGE_POWER_PIN
  this->power_ldo_->add_on_turn_off_callback([this]() {
    if (this->power_pin_ != nullptr)
      this->power_pin_->digital_write(false);
    this->card_lines_low_();
  });
#endif
  if (this->power_ldo_->is_on())
    return false;
  ESP_LOGD(TAG_BASE, "Waiting for the card's power");
  this->mount_deferred_ = true;
  return true;
}

void SdStorageBase::release_power_ldo_() {
  if (!this->power_ldo_owned_)
    return;
#ifdef USE_SD_STORAGE_POWER_PIN
  if (this->power_pin_ != nullptr)
    this->power_pin_->digital_write(false);
#endif
  this->card_lines_low_();
  this->power_ldo_->turn_off();
  delete this->power_ldo_;
  this->power_ldo_ = nullptr;
  this->power_ldo_owned_ = false;
}
#endif

#ifdef USE_SD_STORAGE_POWER_PIN
void SdStorageBase::power_pin_off_() {
  if (this->power_pin_ == nullptr) {
    this->power_pin_ = internal_pin_from_number(this->power_pin_number_, gpio::FLAG_OUTPUT, this->power_pin_inverted_);
    this->power_pin_owned_ = this->power_pin_ != nullptr;
  }
  if (this->power_pin_ == nullptr)
    return;
  this->power_pin_->digital_write(false);
  this->power_pin_->setup();
  this->power_pin_->digital_write(false);
  this->card_lines_low_();
}

bool SdStorageBase::power_pin_cycle_() {
  if (this->power_pin_ == nullptr)
    return false;
  if (!this->power_at_boot_) {
    this->power_pin_->digital_write(true);
    return false;
  }
  this->power_pin_off_on_();
  return true;
}

void SdStorageBase::release_power_pin_() {
  if (this->power_pin_ != nullptr) {
    this->power_pin_->digital_write(false);
    this->card_lines_low_();
  }
  if (!this->power_pin_owned_)
    return;
  delete this->power_pin_;
  this->power_pin_ = nullptr;
  this->power_pin_owned_ = false;
}

void SdStorageBase::power_pin_off_on_() {
  this->power_pin_->digital_write(false);
  this->card_lines_low_();
  this->mount_deferred_ = true;
  this->set_timeout("sd_power", this->power_off_ms_, [this]() {
    this->power_pin_->digital_write(true);
    this->mount_after_settle_();
  });
}
#endif

#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
void SdStorageBase::mount_after_settle_() {
  const auto mount_now = [this]() {
    this->mount_deferred_ = false;
    if (!this->card_present_())
      return;
    this->start_mount_();
  };
  if (this->power_settle_ms_ == 0) {
    mount_now();
  } else {
    this->set_timeout("sd_settle", this->power_settle_ms_, mount_now);
  }
}

void SdStorageBase::power_cycle_retry_() {
  if (this->power_tries_ >= this->power_retries_)
    return;
  this->power_tries_++;
  ESP_LOGW(TAG_BASE, "Mount failed, power-cycling the card");
  this->power_reset_();
}

void SdStorageBase::power_reset_() {
#ifdef USE_SD_STORAGE_POWER_LDO
#ifdef USE_SD_STORAGE_POWER_PIN
  const bool pin_only = this->power_pin_ != nullptr && !this->power_ldo_owned_;
#else
  const bool pin_only = false;
#endif
  if (this->power_ldo_ != nullptr && !pin_only) {
#ifdef USE_SD_STORAGE_POWER_PIN
    if (this->power_pin_ != nullptr)
      this->power_pin_->digital_write(false);
#endif
    this->card_lines_low_();
    this->power_ldo_->turn_off();
    if (!this->power_ldo_->is_on()) {
      this->mount_deferred_ = true;
      this->set_timeout("sd_power", this->power_off_ms_, [this]() {
        this->power_ldo_->turn_on();
        if (!this->power_ldo_->is_on()) {
          this->mount_deferred_ = false;
          return;
        }
#ifdef USE_SD_STORAGE_POWER_PIN
        if (this->power_pin_ != nullptr)
          this->power_pin_->digital_write(true);
#endif
        if (this->power_ldo_owned_)
          this->mount_after_settle_();
      });
      return;
    }
  }
#endif
#ifdef USE_SD_STORAGE_POWER_PIN
  if (this->power_pin_ != nullptr)
    this->power_pin_off_on_();
#endif
}
#endif

void SdStorageBase::start_mount_() {
  if (this->held_ || this->mount_on_worker_ || this->is_mounted_)
    return;
#ifdef USE_STORAGE_WORKER
  if (this->mount_worker_ok_ && storage::global_storage_worker != nullptr) {
    this->mount_on_worker_ = true;
    const storage::StorageError submitted =
        storage::global_storage_worker->async_mount(this, [this](storage::StorageError result) {
          this->mount_on_worker_ = false;
          if (this->held_) {
            if (this->is_mounted_)
              this->log_unmount_(this->unmount());
            this->mount_result_(result);
            return;
          }
          if (result == storage::StorageError::STORAGE_ERROR_OK)
            this->publish_mount_();
          this->mount_finished_(result);
        });
    if (submitted == storage::StorageError::STORAGE_ERROR_OK)
      return;
    this->mount_on_worker_ = false;
  }
#endif
  this->mount_finished_(this->mount());
}

void SdStorageBase::publish_mount_() {
  if (storage::global_storage_registry == nullptr ||
      storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG_BASE, "Storage registration failed");
    this->mark_failed();
  }
  this->on_mounted_.call(this->mount_path_);
}

bool SdStorageBase::card_busy() const {
  if (this->mount_on_worker_)
    return true;
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  if (this->mount_deferred_)
    return true;
#endif
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker != nullptr && storage::global_storage_worker->is_busy_with(this))
    return true;
#endif
  return false;
}

void SdStorageBase::hold_card(bool held) {
  if (held == this->held_)
    return;
  this->held_ = held;
  if (held) {
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
    this->cancel_timeout("sd_settle");
    const bool power_pending = this->cancel_timeout("sd_power");
    this->mount_deferred_ = false;
#ifdef USE_SD_STORAGE_POWER_LDO
    if (power_pending && this->power_ldo_ != nullptr && !this->power_ldo_->is_on())
      this->power_ldo_->turn_on();
#endif
#endif
    if (storage::global_storage_registry != nullptr)
      storage::global_storage_registry->unregister_storage(this);
    this->mount_on_worker_ = false;
    if (this->is_mounted_)
      this->log_unmount_(this->unmount());
#ifdef USE_SD_STORAGE_POWER_PIN
    if (this->power_pin_ != nullptr) {
      this->power_pin_->digital_write(false);
      this->card_lines_low_();
    }
#endif
    return;
  }
  if (this->is_failed())
    return;
  if (storage::global_storage_registry == nullptr ||
      storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG_BASE, "Storage registration failed");
    this->mark_failed();
    return;
  }
  this->begin_mount_();
}

void SdStorageBase::mount_finished_(storage::StorageError result) {
  const bool from_cd = this->mount_from_cd_;
  this->mount_from_cd_ = false;
  this->log_mount_result_(result);
  this->mount_result_(result);
#ifdef USE_SD_STORAGE_POWER_PIN
  if (this->power_cycle_after_mount_) {
    this->power_cycle_after_mount_ = false;
    this->power_reset_();
    return;
  }
#endif
  if (result == storage::StorageError::STORAGE_ERROR_OK) {
    if (from_cd)
      this->on_inserted_.call();
    return;
  }
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  if (!this->is_mounted() && !this->mount_deferred_)
    this->power_cycle_retry_();
#endif
}

bool SdStorageBase::card_present_() {
  if (this->cd_pin_ == nullptr)
    return true;

  // Active-low: the switch pulls the pin low when a card is seated. digital_read() already
  // applies the pin's own inverted: flag, so this is the only place that convention is baked
  // in -- hardware wired the other way is handled by setting inverted: true on cd_pin, not by
  // a second inversion setting here.
  bool raw_present = !this->cd_pin_->digital_read();
  uint32_t now = millis();

  if (!this->cd_debounce_started_) {
    // First call: seed both the confirmed and candidate state from the current reading so an
    // already-present card at boot doesn't look like a spurious insertion.
    this->cd_debounce_started_ = true;
    this->last_confirmed_present_ = raw_present;
    this->candidate_present_ = raw_present;
    this->candidate_since_ms_ = now;
    return this->last_confirmed_present_;
  }

  if (raw_present != this->candidate_present_) {
    // Raw reading changed -- restart the debounce window from here.
    this->candidate_present_ = raw_present;
    this->candidate_since_ms_ = now;
  } else if (raw_present != this->last_confirmed_present_ && now - this->candidate_since_ms_ >= CD_DEBOUNCE_MS) {
    // Candidate has held steady for the full window -- accept it.
    this->last_confirmed_present_ = raw_present;
  }

  return this->last_confirmed_present_;
}

bool SdStorageBase::should_poll_cd_() {
  uint32_t now = millis();
  if (!this->cd_poll_started_) {
    this->cd_poll_started_ = true;
    this->last_cd_poll_ms_ = now;
    return true;
  }
  if (now - this->last_cd_poll_ms_ < CD_POLL_MS)
    return false;
  this->last_cd_poll_ms_ = now;
  return true;
}

storage::StorageError SdStorageBase::sync() {
  SdFileHandle *pool = this->get_handle_pool();
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  for (int i = 0; i < MAX_OPEN_FILES; i++) {
    if (!pool[i].in_use)
      continue;
    if (pool[i].use_fatfs) {
      if (pool[i].fatfs_write && f_sync(&pool[i].fil) != FR_OK)
        err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
      continue;
    }
    if (pool[i].file == nullptr)
      continue;
    if (fflush(pool[i].file) != 0 || fsync(fileno(pool[i].file)) != 0)
      err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  }
  return err;
}

storage::StorageError SdStorageBase::flush_open_handles_() {
  SdFileHandle *pool = this->get_handle_pool();
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  for (int i = 0; i < MAX_OPEN_FILES; i++) {
    if (!pool[i].in_use)
      continue;
    if (pool[i].use_fatfs) {
      ESP_LOGW(TAG_BASE, "File still open at unmount, closing: %s", pool[i].path);
      if (fatfs_close(&pool[i].fil) != FR_OK)
        err = pool[i].fatfs_write ? storage::StorageError::STORAGE_ERROR_WRITE_ERROR
                                  : storage::StorageError::STORAGE_ERROR_READ_ERROR;
      pool[i].use_fatfs = false;
      pool[i].fatfs_write = false;
    } else if (pool[i].file != nullptr) {
      ESP_LOGW(TAG_BASE, "File still open at unmount, flushing and closing: %s", pool[i].path);
      if (fflush(pool[i].file) != 0 || fsync(fileno(pool[i].file)) != 0)
        err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
      if (fclose(pool[i].file) != 0)
        err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
      pool[i].file = nullptr;
    }
    pool[i].in_use = false;
    pool[i].path = nullptr;
    pool[i].storage = nullptr;
  }
  return err;
}

storage::StorageError SdStorageBase::open(const char *path, storage::FileHandle *&handle, storage::OpenMode mode) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  SdFileHandle *pool = this->get_handle_pool();
  SdFileHandle *h = nullptr;
  for (int i = 0; i < MAX_OPEN_FILES; i++) {
    if (!pool[i].in_use) {
      h = &pool[i];
      break;
    }
  }
  if (h == nullptr)
    return storage::StorageError::STORAGE_ERROR_TOO_MANY_OPEN_FILES;

  if (!this->build_full_path_(path, h->path_buf, sizeof(h->path_buf)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  // DMA read path: on a driver advertising STORAGE_CAP_DMA_STREAM, open read-only files through the
  // native FatFs API so f_read lands whole sectors directly in the caller's (DMA-capable) buffer
  // (ff.c f_read: contiguous sectors go to disk_read(rbuff) with no fs->win bounce). Falls through to
  // the stdio path if the FATFS-native path cannot be built or f_open fails, which keeps error mapping
  // identical to the untouched read path.
  if (mode == storage::OpenMode::OPEN_MODE_READ &&
      (this->get_capabilities() & storage::StorageCaps::STORAGE_CAP_DMA_STREAM) != 0) {
    char fatfs_path[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
    if (this->build_fatfs_path_(path, fatfs_path, sizeof(fatfs_path)) &&
        fatfs_open(&h->fil, fatfs_path, FA_READ | FA_OPEN_EXISTING) == FR_OK) {
      h->use_fatfs = true;
      h->fatfs_write = false;
      h->in_use = true;
      h->path = h->path_buf;
      h->storage = this;
      h->file = nullptr;
      handle = h;
      return storage::StorageError::STORAGE_ERROR_OK;
    }
  }

  if (mode == storage::OpenMode::OPEN_MODE_WRITE &&
      (this->get_capabilities() & storage::StorageCaps::STORAGE_CAP_DMA_STREAM) != 0) {
    char fatfs_path[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
    if (!this->build_fatfs_path_(path, fatfs_path, sizeof(fatfs_path)))
      return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
    const FRESULT res = fatfs_open(&h->fil, fatfs_path, FA_WRITE | FA_CREATE_ALWAYS);
    if (res != FR_OK) {
      ESP_LOGE(TAG_BASE, "f_open %s: FatFs result %d", fatfs_path, static_cast<int>(res));
      return fresult_to_storage_error(res, false, true);
    }
    h->use_fatfs = true;
    h->fatfs_write = true;
    h->in_use = true;
    h->path = h->path_buf;
    h->storage = this;
    h->file = nullptr;
    handle = h;
    return storage::StorageError::STORAGE_ERROR_OK;
  }

  const char *fmode = nullptr;
  switch (mode) {
    case storage::OpenMode::OPEN_MODE_READ:
      fmode = "rb";
      break;
    case storage::OpenMode::OPEN_MODE_WRITE:
      fmode = "wb";
      break;
    case storage::OpenMode::OPEN_MODE_APPEND:
      fmode = "ab";
      break;
    case storage::OpenMode::OPEN_MODE_READ_WRITE:
      fmode = "r+b";
      break;
  }

  FILE *f = fopen(h->path_buf, fmode);
  if (f == nullptr) {
    if (errno == ENOENT) {
      ESP_LOGD(TAG_BASE, "fopen %s: not there", h->path_buf);
    } else {
      ESP_LOGE(TAG_BASE, "fopen %s: errno %d", h->path_buf, errno);
    }
    return storage::error_from_errno(errno, mode != storage::OpenMode::OPEN_MODE_READ);
  }

  h->use_fatfs = false;
  h->in_use = true;
  h->path = h->path_buf;
  h->storage = this;
  h->file = f;
  handle = h;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::close(storage::FileHandle *handle) {
  if (handle == nullptr || !handle->in_use)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  auto *h = static_cast<SdFileHandle *>(handle);
  storage::StorageError err = storage::StorageError::STORAGE_ERROR_OK;
  if (h->use_fatfs) {
    const FRESULT res = fatfs_close(&h->fil);
    if (res != FR_OK && h->fatfs_write) {
      ESP_LOGE(TAG_BASE, "f_close: FatFs result %d", static_cast<int>(res));
      err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
    } else if (res != FR_OK) {
      err = storage::StorageError::STORAGE_ERROR_READ_ERROR;
    }
    h->use_fatfs = false;
    h->fatfs_write = false;
  } else if (h->file != nullptr) {
    // FATFS flushes on close (see the dst-close-error propagation in storage.cpp's copy()) --
    // a failed close here can mean a silently truncated/corrupt file.
    if (fclose(h->file) != 0) {
      ESP_LOGE(TAG_BASE, "fclose: errno %d", errno);
      err = storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
    }
    h->file = nullptr;
  }
  h->in_use = false;
  h->path = nullptr;
  h->storage = nullptr;
  return err;
}

storage::StorageError SdStorageBase::read(storage::FileHandle *handle, uint8_t *buf, size_t len,
                                          size_t *bytes_transferred) {
  if (handle == nullptr || !handle->in_use)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  auto *h = static_cast<SdFileHandle *>(handle);
  if (h->use_fatfs) {
    UINT br = 0;
    FRESULT res = f_read(&h->fil, buf, static_cast<UINT>(len), &br);
    if (res != FR_OK)
      return fresult_to_storage_error(res, /*for_rmdir=*/false, /*writing=*/false);
    // br < len means EOF -- not an error, per the partial-read contract in storage.h.
    if (bytes_transferred != nullptr)
      *bytes_transferred = br;
    return storage::StorageError::STORAGE_ERROR_OK;
  }
  if (h->file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  size_t n = fread(buf, 1, len, h->file);
  if (bytes_transferred != nullptr)
    *bytes_transferred = n;
  // fread() returning less than requested means either EOF (not an error, per the
  // partial-read contract in storage.h) or a real I/O error -- ferror() disambiguates.
  if (n < len && ferror(h->file)) {
    clearerr(h->file);
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  }
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::read_dma(storage::FileHandle *handle, uint8_t *buf, size_t len,
                                              size_t *bytes_transferred) {
  // A FatFs-backed read handle (opened on a cap-advertising driver) already takes the DMA-capable
  // f_read path through read(); any other handle returns NOT_SUPPORTED so the worker's router falls
  // back to the plain read().
  if (handle != nullptr && handle->in_use && static_cast<SdFileHandle *>(handle)->use_fatfs)
    return this->read(handle, buf, len, bytes_transferred);
  return storage::StorageError::STORAGE_ERROR_NOT_SUPPORTED;
}

storage::StorageError SdStorageBase::write(storage::FileHandle *handle, const uint8_t *buf, size_t len,
                                           size_t *bytes_transferred) {
  if (handle == nullptr || !handle->in_use)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  auto *h = static_cast<SdFileHandle *>(handle);
  if (h->use_fatfs) {
    if (!h->fatfs_write)
      return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
    UINT bw = 0;
    const FRESULT res = f_write(&h->fil, buf, static_cast<UINT>(len), &bw);
    if (bytes_transferred != nullptr)
      *bytes_transferred = bw;
    if (res != FR_OK || bw != len) {
      ESP_LOGE(TAG_BASE, "f_write %u of %u: FatFs result %d", static_cast<unsigned>(bw), static_cast<unsigned>(len),
               static_cast<int>(res));
      return res != FR_OK ? fresult_to_storage_error(res, false, true) : storage::StorageError::STORAGE_ERROR_NO_SPACE;
    }
    return storage::StorageError::STORAGE_ERROR_OK;
  }
  if (handle->file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  size_t n = fwrite(buf, 1, len, handle->file);
  if (bytes_transferred != nullptr)
    *bytes_transferred = n;
  if (n != len)
    ESP_LOGE(TAG_BASE, "fwrite %u of %u: errno %d", static_cast<unsigned>(n), static_cast<unsigned>(len), errno);
  return (n == len) ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError SdStorageBase::seek(storage::FileHandle *handle, int64_t offset, storage::SeekMode mode) {
  if (handle == nullptr || !handle->in_use)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  auto *h = static_cast<SdFileHandle *>(handle);
  if (h->use_fatfs) {
    // f_lseek() is absolute; fold SET/CUR/END into one target off the FIL's own cursor/size.
    int64_t base;
    switch (mode) {
      case storage::SeekMode::SEEK_MODE_SET:
        base = 0;
        break;
      case storage::SeekMode::SEEK_MODE_CUR:
        base = static_cast<int64_t>(h->fil.fptr);
        break;
      case storage::SeekMode::SEEK_MODE_END:
        base = static_cast<int64_t>(h->fil.obj.objsize);
        break;
      default:
        return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
    }
    const int64_t target = base + offset;
    if (target < 0)
      return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
    FRESULT res = f_lseek(&h->fil, static_cast<FSIZE_t>(target));
    return res == FR_OK ? storage::StorageError::STORAGE_ERROR_OK
                        : fresult_to_storage_error(res, /*for_rmdir=*/false, /*writing=*/false);
  }
  if (h->file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  // ESP-IDF's newlib fseek() takes a 32-bit `long` offset -- FATFS/POSIX on this platform can't
  // address beyond that anyway (files >4GB aren't representable here), so reject rather than
  // silently truncating a caller-supplied 64-bit offset (the interface allows >4GB elsewhere,
  // e.g. NetworkStorage).
  if (offset > INT32_MAX || offset < INT32_MIN)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  int whence;
  switch (mode) {
    case storage::SeekMode::SEEK_MODE_SET:
      whence = SEEK_SET;
      break;
    case storage::SeekMode::SEEK_MODE_CUR:
      whence = SEEK_CUR;
      break;
    case storage::SeekMode::SEEK_MODE_END:
      whence = SEEK_END;
      break;
    default:
      return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  }
  return fseek(h->file, static_cast<int32_t>(offset), whence) == 0 ? storage::StorageError::STORAGE_ERROR_OK
                                                                   : storage::StorageError::STORAGE_ERROR_READ_ERROR;
}

storage::StorageError SdStorageBase::tell(storage::FileHandle *handle, uint64_t *position) {
  if (handle == nullptr || !handle->in_use)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  auto *h = static_cast<SdFileHandle *>(handle);
  if (h->use_fatfs) {
    *position = static_cast<uint64_t>(h->fil.fptr);
    return storage::StorageError::STORAGE_ERROR_OK;
  }
  if (h->file == nullptr)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  int32_t pos = ftell(h->file);
  if (pos < 0)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  *position = static_cast<uint64_t>(pos);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::stat(const char *path, storage::FileStat *st) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  // f_stat() on the drive root ("N:/") fails by FATFS design -- synthesize the result instead of
  // calling it. path is "" or "/" exactly when the caller asked to stat the mount point itself.
  if (path[0] == '\0' || (path[0] == '/' && path[1] == '\0')) {
    st->name[0] = '\0';
    st->size = 0;
    st->is_dir = true;
    st->mtime = 0;
    return storage::StorageError::STORAGE_ERROR_OK;
  }

  char full[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_fatfs_path_(path, full, sizeof(full)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  FILINFO fno;
  FRESULT res = f_stat(full, &fno);
  if (res != FR_OK)
    return fresult_to_storage_error(res, /*for_rmdir=*/false, /*writing=*/false);

  // FileStat::name is the basename only (see the contract on the struct in storage.h) --
  // consistent with what list_dir() puts there, regardless of how many path segments the
  // caller passed in.
  StringRef path_ref(path);
  size_t base_pos = 0;
  for (size_t i = path_ref.size(); i > 0; i--) {
    if (path_ref[i - 1] == '/') {
      base_pos = i;
      break;
    }
  }
  StringRef base_ref(path + base_pos, path_ref.size() - base_pos);
  size_t name_len = base_ref.copy(st->name, sizeof(st->name) - 1);
  st->name[name_len] = '\0';
  st->is_dir = (fno.fattrib & AM_DIR) != 0;
  st->size = st->is_dir ? 0 : static_cast<uint64_t>(fno.fsize);
  st->mtime = 0;  // FatFs FILINFO exposes fdate/ftime (DOS format), not a Unix timestamp.
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::list_dir(const char *path,
                                              bool (*callback)(const storage::FileStat *entry, void *ctx), void *ctx) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  char full[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_fatfs_path_(path, full, sizeof(full)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  FF_DIR fat_dir;
  FRESULT res = f_opendir(&fat_dir, full);
  if (res != FR_OK)
    return fresult_to_storage_error(res, /*for_rmdir=*/false, /*writing=*/false);

  FILINFO fno;
  storage::StorageError result = storage::StorageError::STORAGE_ERROR_OK;
  for (;;) {
    FRESULT rd = f_readdir(&fat_dir, &fno);
    if (rd != FR_OK) {
      result = fresult_to_storage_error(rd, /*for_rmdir=*/false, /*writing=*/false);
      break;
    }
    if (fno.fname[0] == '\0')
      break;
    StringRef fname_ref(fno.fname);
    if (fname_ref == "." || fname_ref == "..")
      continue;

    storage::FileStat entry{};
    size_t name_len = fname_ref.copy(entry.name, sizeof(entry.name) - 1);
    entry.name[name_len] = '\0';
    entry.is_dir = (fno.fattrib & AM_DIR) != 0;
    entry.size = entry.is_dir ? 0 : static_cast<uint64_t>(fno.fsize);
    entry.mtime = 0;  // FatFs FILINFO exposes fdate/ftime (DOS format), not a Unix timestamp.

    // callback returns false to stop enumeration early -- that is not an error, so we still
    // return OK below regardless of how the loop exits.
    if (!callback(&entry, ctx))
      break;
  }

  FRESULT cl = f_closedir(&fat_dir);
  if (result == storage::StorageError::STORAGE_ERROR_OK && cl != FR_OK)
    result = fresult_to_storage_error(cl, /*for_rmdir=*/false, /*writing=*/false);
  return result;
}

storage::StorageError SdStorageBase::mkdir(const char *path) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  char full[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_fatfs_path_(path, full, sizeof(full)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  FRESULT res = f_mkdir(full);
  return fresult_to_storage_error(res, /*for_rmdir=*/false, /*writing=*/true);
}

storage::StorageError SdStorageBase::rmdir(const char *path) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  char full[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_fatfs_path_(path, full, sizeof(full)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  // Non-recursive per the storage:: contract: must fail with NOT_EMPTY if the directory has
  // contents. Recursive delete is the free storage::remove_recursive() helper, built on top
  // of list_dir()/remove()/this rmdir() -- no need to duplicate that tree-walk here.
  FF_DIR fat_dir;
  FRESULT res = f_opendir(&fat_dir, full);
  if (res != FR_OK)
    return fresult_to_storage_error(res, /*for_rmdir=*/true, /*writing=*/false);

  bool has_entries = false;
  FILINFO fno;
  FRESULT rd = FR_OK;
  while ((rd = f_readdir(&fat_dir, &fno)) == FR_OK && fno.fname[0] != '\0') {
    StringRef fname_ref(fno.fname);
    if (fname_ref == "." || fname_ref == "..")
      continue;
    has_entries = true;
    break;
  }
  // Same as list_dir(): a close failure is a real error, and only the first error is kept.
  FRESULT cl = f_closedir(&fat_dir);
  if (rd != FR_OK)
    return fresult_to_storage_error(rd, /*for_rmdir=*/true, /*writing=*/false);
  if (cl != FR_OK)
    return fresult_to_storage_error(cl, /*for_rmdir=*/true, /*writing=*/false);
  if (has_entries)
    return storage::StorageError::STORAGE_ERROR_NOT_EMPTY;

  // FATFS removes empty directories via f_unlink() -- there is no dedicated f_rmdir().
  res = f_unlink(full);
  return fresult_to_storage_error(res, /*for_rmdir=*/true, /*writing=*/true);
}

storage::StorageError SdStorageBase::remove(const char *path) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  char full[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_full_path_(path, full, sizeof(full)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  errno = 0;
  if (::remove(full) != 0)
    return storage::error_from_errno(errno, /*writing=*/true);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError SdStorageBase::rename(const char *old_path, const char *new_path) {
  if (!this->is_mounted_)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;

  char full_old[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  char full_new[(ESP_VFS_PATH_MAX + CONFIG_FATFS_MAX_LFN + 1)];
  if (!this->build_full_path_(old_path, full_old, sizeof(full_old)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  if (!this->build_full_path_(new_path, full_new, sizeof(full_new)))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;

  // Report why it failed: FatFs refuses an existing destination (FR_EXIST -> EEXIST), and a
  // caller that cannot tell that apart from an I/O error cannot offer to overwrite.
  errno = 0;
  if (::rename(full_old, full_new) != 0) {
    ESP_LOGE(TAG_BASE, "rename %s: errno %d", full_old, errno);
    return storage::error_from_errno(errno, true);
  }
  return storage::StorageError::STORAGE_ERROR_OK;
}

void SdStorageBase::log_mount_result_(storage::StorageError err) const {
  if (err == storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGI(TAG_BASE, "Card mounted via automation");
  } else {
    ESP_LOGE(TAG_BASE, "%s", storage::error_to_string(err));
  }
}

void SdStorageBase::log_unmount_(storage::StorageError err) const {
  if (err == storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGI(TAG_BASE, "Card unmounted via automation");
  } else {
    ESP_LOGE(TAG_BASE, "%s", storage::error_to_string(err));
  }
}

void SdStorageBase::log_list_dir_start_(const char *path) const { ESP_LOGD(TAG_BASE, "Listing files in: %s", path); }

void SdStorageBase::log_list_dir_result_(storage::StorageError err) const {
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGW(TAG_BASE, "%s", storage::error_to_string(err));
  }
}

bool SdStorageBase::log_list_dir_entry(const storage::FileStat *entry, void *ctx) {
  if (entry->is_dir) {
    ESP_LOGD(TAG_BASE, "  [DIR]  %s", entry->name);
  } else {
    ESP_LOGD(TAG_BASE, "  [FILE] %s (%llu bytes)", entry->name, static_cast<unsigned long long>(entry->size));
  }
  return true;  // keep enumerating -- this is a "list everything" action
}

const char *SdStorageBase::card_type_to_string(CardType type) {
  switch (type) {
    case CardType::CARD_TYPE_SDIO:
      return "SDIO";
    case CardType::CARD_TYPE_MMC:
      return "MMC";
    case CardType::CARD_TYPE_SDHC:
      return "SDHC";
    case CardType::CARD_TYPE_SDXC:
      return "SDXC";
    case CardType::CARD_TYPE_SDSC:
      return "SDSC";
    case CardType::CARD_TYPE_UNKNOWN:
    default:
      return "UNKNOWN";
  }
}

CardType SdStorageBase::memory_card_type_(bool high_capacity, uint64_t total_bytes) {
  if (!high_capacity)
    return CardType::CARD_TYPE_SDSC;
  return total_bytes > SDHC_MAX_BYTES ? CardType::CARD_TYPE_SDXC : CardType::CARD_TYPE_SDHC;
}

}  // namespace esphome::sd_storage
