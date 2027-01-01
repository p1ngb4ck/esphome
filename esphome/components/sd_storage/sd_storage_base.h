#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/gpio.h"
#include "esphome/core/helpers.h"
#include "esphome/components/storage/storage.h"
#include <cstdint>

#ifdef USE_ESP_IDF
#include <esp_vfs.h>
#include <ff.h>
#ifdef USE_SD_STORAGE_POWER_LDO
#include "esphome/components/esp_ldo/esp_ldo.h"
#endif

namespace esphome::sd_storage {

// Map a FatFs FRESULT to a storage::StorageError, shared by the drivers so none reinvents it.
// for_rmdir turns FR_DENIED into NOT_EMPTY (vs PERMISSION_DENIED); writing picks WRITE_ERROR
// vs READ_ERROR for the generic default.
storage::StorageError fresult_to_storage_error(FRESULT res, bool for_rmdir, bool writing);

enum class CardType : uint8_t {
  CARD_TYPE_UNKNOWN = 0,
  CARD_TYPE_SDIO = 1,
  CARD_TYPE_MMC = 2,
  CARD_TYPE_SDHC = 3,
  CARD_TYPE_SDSC = 4,
  CARD_TYPE_SDXC = 5,
};

struct SdFileHandle : public storage::FileHandle {
  char path_buf[(ESP_VFS_PATH_MAX + storage::STORAGE_PATH_MAX + 1)]{};
  // Read handles on a driver that advertises STORAGE_CAP_DMA_STREAM are opened through the native
  // FatFs API instead of stdio, so a whole-sector read lands in the caller's buffer by DMA (f_read's
  // direct-to-application-buffer path). use_fatfs selects which member is live: fil when true (base
  // FileHandle::file stays nullptr), the stdio FILE* otherwise. Write/append/read-write handles, and
  // every handle on a driver without the cap, keep the stdio path.
  FIL fil{};
  bool use_fatfs{false};
  bool fatfs_write{false};
};

template<typename... Ts> class MountCardAction;
template<typename... Ts> class UnmountCardAction;
template<typename... Ts> class ListFilesAction;

// Base class for both SDMMC and SPI implementations.
// Extends FilesystemStorage so both SdMmc and SdSpi satisfy the storage interface.
class SdStorageBase : public storage::FilesystemStorage, public storage::MountableStorage {
 public:
  void set_mount_path(const char *path) { this->set_mount_path_(path); }
  void set_id(const char *id) { this->storage_id_ = id; }
  void set_cd_pin(GPIOPin *pin) { this->cd_pin_ = pin; }
  void set_format_on_mismatch(bool format_on_mismatch) { this->format_on_mismatch_ = format_on_mismatch; }
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  // file_system option (only exists with esp32 enable_exfat): 0 auto, 1 fat32, 2 exfat.
  // Lives here rather than in the drivers because format() needs it too.
  void set_requested_file_system(uint8_t fs) { this->requested_file_system_ = fs; }
#endif
  bool is_mounted() const { return this->is_mounted_; }
  bool is_mounting() const { return this->mount_on_worker_; }
  bool removable_media() const override { return true; }
  void set_alternative(SdStorageBase *other) { this->alternative_ = other; }
  SdStorageBase *alternative() const { return this->alternative_; }
  bool held() const { return this->held_; }
  bool card_busy() const;
  virtual bool slot_present() const { return false; }
  void hold_card(bool held);
  virtual bool claims_path() { return false; }
  virtual uint8_t card_pins(int8_t *out, uint8_t max) const { return 0; }
#ifdef USE_SD_STORAGE_POWER_LDO
  void set_power_ldo(esp_ldo::EspLdo *ldo) { this->power_ldo_ = ldo; }
  void set_power_ldo_channel(int channel) { this->power_ldo_channel_ = channel; }
  void set_power_ldo_voltage(const char *voltage) { this->power_ldo_voltage_ = voltage; }
#endif
#ifdef USE_SD_STORAGE_POWER_PIN
  void set_power_pin(GPIOPin *pin) { this->power_pin_ = pin; }
  void set_power_pin_number(int number) { this->power_pin_number_ = number; }
  void set_power_pin_inverted(bool inverted) { this->power_pin_inverted_ = inverted; }
#endif
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  void set_power_cycle(bool at_boot, uint32_t off_ms, uint32_t settle_ms, uint8_t retries) {
    this->power_at_boot_ = at_boot;
    this->power_off_ms_ = off_ms;
    this->power_settle_ms_ = settle_ms;
    this->power_retries_ = retries;
  }
  bool can_proceed() override { return !this->mount_deferred_ && !this->mount_on_worker_; }
  bool mount_settled() const override { return this->is_ready() && !this->mount_deferred_ && !this->mount_on_worker_; }
#else
  bool can_proceed() override { return !this->mount_on_worker_; }
  bool mount_settled() const override { return this->is_ready() && !this->mount_on_worker_; }
#endif
  // No-RTTI downcast hook -- see PathStorage::as_mountable().
  storage::MountableStorage *as_mountable() override { return this; }

  // Both FilesystemStorage and MountableStorage declare mount()/unmount(); redeclaring them
  // here merges the two inherited slots into one final declaration point, so lookup through a
  // SdStorageBase* (e.g. the driver's own mount/unmount actions) is unambiguous. SdMmc/SdSpi
  // overrides are unchanged and satisfy both bases.
  storage::StorageError mount() override = 0;
  storage::StorageError unmount() override = 0;

  template<typename F> void add_on_mounted_callback(F &&cb) { this->on_mounted_.add(std::forward<F>(cb)); }
  template<typename F> void add_on_removed_callback(F &&cb) { this->on_removed_.add(std::forward<F>(cb)); }
  template<typename F> void add_on_inserted_callback(F &&cb) { this->on_inserted_.add(std::forward<F>(cb)); }

  // Storage base interface
  storage::StorageError get_info(storage::StorageInfo *info) override;

  // FilesystemStorage virtuals -- common POSIX implementations (subclasses provide mount/unmount)
  storage::StorageError format() override;
  storage::StorageError sync() override;
  storage::StorageError open(const char *path, storage::FileHandle *&handle, storage::OpenMode mode) override;
  storage::StorageError close(storage::FileHandle *handle) override;
  storage::StorageError read(storage::FileHandle *handle, uint8_t *buf, size_t len, size_t *bytes_transferred) override;
  storage::StorageError read_dma(storage::FileHandle *handle, uint8_t *buf, size_t len,
                                 size_t *bytes_transferred) override;
  storage::StorageError write(storage::FileHandle *handle, const uint8_t *buf, size_t len,
                              size_t *bytes_transferred) override;
  storage::StorageError seek(storage::FileHandle *handle, int64_t offset, storage::SeekMode mode) override;
  storage::StorageError tell(storage::FileHandle *handle, uint64_t *position) override;
  storage::StorageError stat(const char *path, storage::FileStat *stat) override;
  storage::StorageError list_dir(const char *path, bool (*callback)(const storage::FileStat *entry, void *ctx),
                                 void *ctx) override;
  storage::StorageError mkdir(const char *path) override;
  storage::StorageError rmdir(const char *path) override;
  storage::StorageError remove(const char *path) override;
  storage::StorageError rename(const char *old_path, const char *new_path) override;

 protected:
  static constexpr int MAX_OPEN_FILES = 4;

  // Subclasses provide handle pool and card capacity/space info
  virtual SdFileHandle *get_handle_pool() = 0;
  // Query free space on the mounted filesystem. Writes free_out only on success; returns the
  // real error (never a fabricated figure) so get_info() can propagate a failed query.
  virtual storage::StorageError get_free_bytes_impl(uint64_t &free_out) const = 0;
  virtual uint32_t get_block_size_impl() const = 0;

  // Build absolute VFS path from a relative path into caller-supplied buffer.
  // Returns false if the result would exceed buf_size.
  bool build_full_path_(const char *rel_path, char *buf, size_t buf_size) const;

  // Builds a FATFS-native path ("N:/dir/file") from a path relative to this device's mount
  // point, using fatfs_drive_ (set by the subclass's mount() via set_fatfs_drive_() below).
  // Returns false if the result would exceed buf_size.
  bool build_fatfs_path_(const char *rel_path, char *buf, size_t buf_size) const;

  // Captures the FATFS drive string ("N:") for this card. Called by SdMmc::mount()/SdSpi::mount()
  // after a successful mount, since only the subclass holds the sdmmc_card_t* needed to look it
  // up via ff_diskio_get_pdrv_card() (diskio_sdmmc.h).
  // 0xFF is ff_diskio_get_pdrv_card()'s "not found" marker, not a drive number: storing it
  // would produce "255:" and every FATFS-native op would fail deep inside FatFs with a
  // generic error. Leave the string empty instead -- build_fatfs_path_() and format() both
  // reject that explicitly.
  void set_fatfs_drive_(BYTE pdrv) {
    if (pdrv == 0xFF) {
      this->fatfs_drive_[0] = '\0';
      return;
    }
    snprintf(this->fatfs_drive_, sizeof(this->fatfs_drive_), "%u:", pdrv);
  }

  // Closes every still-open handle before unmount, so nothing is left holding a FILE* into a
  // filesystem that's about to disappear. Best-effort: keeps going even if a flush/close fails
  // partway through, and returns the first error seen (StorageError::STORAGE_ERROR_OK if none did).
  storage::StorageError flush_open_handles_();

  // Debounced card-detect read. Always true if no CD pin is configured (cd_pin_ == nullptr),
  // matching the behavior of a card that's simply always present as far as this feature is
  // concerned. Active-low by convention (a CD switch pulls the pin low when a card is seated);
  // cd_pin_'s own GPIOPin-level inverted: flag (from the pin schema) overrides this for
  // hardware wired the other way -- no separate inversion setting exists on top of that.
  //
  // Must be called every loop() iteration (not just at the ~100ms poll interval -- see CD3):
  // it tracks the raw reading continuously so a debounce window measured from the first
  // observed change is accurate regardless of when the caller last polled.
  bool card_present_();

  // Card-detect handling shared by SdMmc::loop()/SdSpi::loop(). Strictly EDGE-triggered:
  // (re)mount only when the debounced CD state CHANGES to present, unmount only when it
  // changes to absent -- never on levels. A manual unmount with the card still seated
  // therefore stays unmounted until the card is physically re-inserted (or mounted
  // manually). Without a configured CD pin this is a no-op: mount happens once at boot
  // (setup()), afterwards strictly manually via the mount/unmount actions.
  void loop_cd_();

  // True at most once every CD_POLL_MS -- gates how often a driver's loop() acts on
  // card_present_()'s result (auto-mount/unmount), independent of how often loop() itself
  // runs. card_present_() itself must still be called every iteration regardless (see above).
  bool should_poll_cd_();

  void start_mount_();
  void mount_finished_(storage::StorageError result);
  void publish_mount_();
  virtual void begin_mount_() { this->start_mount_(); }
  virtual void mount_result_(storage::StorageError result) {}
  SdStorageBase *alternative_{nullptr};
  bool held_{false};
  bool mount_worker_ok_{false};
  bool mount_on_worker_{false};
  bool mount_from_cd_{false};

  // Friended so automation.h's action templates (separate classes) can call the protected
  // logging helpers below without making them part of the public interface.
  template<typename... Ts> friend class MountCardAction;
  template<typename... Ts> friend class UnmountCardAction;
  template<typename... Ts> friend class ListFilesAction;

#ifdef USE_SD_STORAGE_POWER_LDO
  bool defer_mount_until_powered_();
  void release_power_ldo_();
  esp_ldo::EspLdo *power_ldo_{nullptr};
  int power_ldo_channel_{-1};
  const char *power_ldo_voltage_{"passthrough"};
  bool power_ldo_owned_{false};
#endif
#ifdef USE_SD_STORAGE_POWER_PIN
  void power_pin_off_();
  bool power_pin_cycle_();
  void power_pin_off_on_();
  void release_power_pin_();
  GPIOPin *power_pin_{nullptr};
  int power_pin_number_{-1};
  bool power_pin_inverted_{false};
  bool power_pin_owned_{false};
  bool power_cycle_after_mount_{false};
#endif
#if defined(USE_SD_STORAGE_POWER_LDO) || defined(USE_SD_STORAGE_POWER_PIN)
  void power_cycle_retry_();
  void power_reset_();
  void mount_after_settle_();
  virtual void card_lines_low_() {}
  uint32_t power_off_ms_{300};
  uint32_t power_settle_ms_{0};
  uint8_t power_retries_{1};
  uint8_t power_tries_{0};
  bool power_at_boot_{true};
  bool mount_deferred_{false};
#endif

  void log_mount_result_(storage::StorageError err) const;
  void log_unmount_(storage::StorageError err) const;
  void log_list_dir_start_(const char *path) const;
  void log_list_dir_result_(storage::StorageError err) const;
  // Matches the list_dir() callback signature (bool return = keep enumerating).
  static bool log_list_dir_entry(const storage::FileStat *entry, void *ctx);
  static const char *card_type_to_string(CardType type);
  static CardType memory_card_type_(bool high_capacity, uint64_t total_bytes);

  CardType card_type_{CardType::CARD_TYPE_UNKNOWN};
  bool is_mounted_{false};
  uint64_t total_bytes_{0};
  uint64_t used_bytes_{0};
  const char *storage_id_{nullptr};
  GPIOPin *cd_pin_{nullptr};
  bool format_on_mismatch_{false};
#ifdef USE_STORAGE_FILE_SYSTEM_SELECT
  uint8_t requested_file_system_{0};
#endif
  char fatfs_drive_[5]{};  // "N:" -- set via set_fatfs_drive_() after a successful mount

  LazyCallbackManager<void(const char *)> on_mounted_;
  LazyCallbackManager<void()> on_removed_;
  LazyCallbackManager<void()> on_inserted_;

 private:
  // Debounce state for card_present_(). last_confirmed_ is the last debounced, accepted
  // reading; candidate_ is the raw reading currently under observation, timestamped by when it
  // first differed from last_confirmed_ so the debounce window is wall-clock based rather than
  // counted in loop() iterations (whose frequency varies with the rest of the node's config).
  bool cd_debounce_started_{false};
  // Edge detection for loop_cd_(): last debounced state that was acted upon, and whether
  // it has been seeded yet (the first sample after boot must not count as an edge --
  // setup() already handled the boot-time mount decision).
  bool cd_last_present_{false};
  bool cd_state_seeded_{false};
  bool last_confirmed_present_{true};
  bool candidate_present_{true};
  uint32_t candidate_since_ms_{0};
  static constexpr uint32_t CD_DEBOUNCE_MS = 50;

  // Poll-interval gate for should_poll_cd_() -- separate from the debounce window above, since
  // the debounce tracking itself must run every loop() call regardless of this interval.
  bool cd_poll_started_{false};
  uint32_t last_cd_poll_ms_{0};
  static constexpr uint32_t CD_POLL_MS = 100;
};

}  // namespace esphome::sd_storage

#endif  // USE_ESP_IDF
