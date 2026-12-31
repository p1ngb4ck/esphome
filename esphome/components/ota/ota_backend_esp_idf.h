#pragma once
#ifdef USE_ESP32
#include "ota_backend.h"

#include "esphome/components/md5/md5.h"
#include "esphome/core/defines.h"

#include <esp_ota_ops.h>

#include <memory>
#include <string>

namespace esphome::ota {

#if defined(USE_OTA_SELF_UPDATE) && defined(USE_OTA_PARTITIONS)
struct PsramFree {
  void operator()(uint8_t *data) const;
};
using PsramBlock = std::unique_ptr<uint8_t[], PsramFree>;

inline constexpr const char *NOT_UPDATE_FILE = "Not an update file: create one with the web flasher";

/// Takes every firmware from here on, a plain app image is refused then
class UpdateFileHandler {
 public:
  /// The whole file, received and MD5 checked; OK: the handler writes it
  virtual OTAResponseTypes update_stream(PsramBlock &&file, size_t size) = 0;
  virtual bool update_path(const std::string &path) = 0;
  virtual const char *update_error() const = 0;

 protected:
  ~UpdateFileHandler() = default;
};
void set_update_file_handler(UpdateFileHandler *handler);
UpdateFileHandler *get_update_file_handler();

bool is_app_image(const uint8_t *head, size_t len);
/// Over the running app, then verified; may run in an own task
OTAResponseTypes write_running_app(const uint8_t *image, size_t size, void (*progress)(void *context, float percent),
                                   void *context);
/// Any place of the flash, erased first; for a move to another partition table
bool write_flash(uint32_t address, const uint8_t *data, size_t size, size_t erase_size);
#endif

#ifdef USE_OTA_PARTITIONS
// Staging buffer holds the entire partition table for verification before any flash op.
static constexpr size_t PARTITION_TABLE_BUFFER_SIZE = ESP_PARTITION_TABLE_MAX_LEN;  // 0xC00

void get_running_app_position(uint32_t &offset, size_t &size);
#endif

class IDFOTABackend final {
 public:
  OTAResponseTypes begin(size_t image_size, ota::OTAType ota_type = ota::OTA_TYPE_UPDATE_APP);

  void set_update_md5(const char *md5);
  OTAResponseTypes write(uint8_t *data, size_t len);
  OTAResponseTypes end();
  void abort();
  static constexpr bool supports_compression() { return false; }
#if defined(USE_OTA_SELF_UPDATE) && defined(USE_OTA_PARTITIONS)
  void set_write_progress(void (*callback)(void *context, float percent), void *context) {
    this->write_progress_ = callback;
    this->write_progress_context_ = context;
  }
#endif

 protected:
  // Used by every app update, header-routed or plain -- deliberately outside the
  // USE_OTA_PARTITIONS guard: builds without partition access run the plain begin() path
  // through it too (its original guarded placement broke exactly those builds, since both
  // the call site and the definition in ota_backend_esp_idf.cpp are unguarded).
  OTAResponseTypes app_slot_begin_(size_t image_size);
  UpdateLock lock_;
  OTAResponseTypes hold_lock_if_ok_(OTAResponseTypes result) {
    if (result == OTA_RESPONSE_OK)
      this->lock_.hold_until_reboot();
    return result;
  }
#ifdef USE_OTA_PARTITIONS
  // copy_dest_part non-null means the running app must be copied INTO this slot of the current
  // table before the new partition table is committed. The destination is in the current table
  // because that's where esp_partition_copy can write; once the new table replaces it, the same
  // flash region becomes target_app_index in the new table.
  struct PartitionTablePlan {
    int target_app_index{-1};
    const esp_partition_t *copy_dest_part{nullptr};
  };

  OTAResponseTypes validate_new_partition_table_(uint32_t running_app_offset, size_t running_app_size,
                                                 PartitionTablePlan &plan);
  OTAResponseTypes update_partition_table_();
  OTAResponseTypes register_and_validate_partition_table_part_();
  // Defined in ota_bootloader_esp_idf.cpp:
  OTAResponseTypes register_and_validate_bootloader_part_();
  OTAResponseTypes prepare_bootloader_update_(size_t image_size);
  OTAResponseTypes setup_bootloader_staging_();
  OTAResponseTypes finalize_bootloader_update_(esp_err_t ota_end_err);

  // The OTA types that flow through esp_ota_begin/write/end. Partition-table updates take a
  // separate code path that buffers the table in RAM and never touches the OTA handle.
  bool is_app_or_bootloader_update_() const {
    return this->ota_type_ == ota::OTA_TYPE_UPDATE_APP || this->ota_type_ == ota::OTA_TYPE_UPDATE_BOOTLOADER;
  }

  // In-band pre-fill support ([64-byte header][app][littlefs image], streamed by a
  // completely stock sender — see esphome_esp_littlefs tools/make_prefill_ota.py). begin()
  // defers the slot for plain app updates until the first 64 bytes reveal whether a header
  // leads them; decide_stream_head_() then sizes the slot for the app alone, prepares the
  // named data partition (listener unmounts first) and route_stream_() splits every chunk
  // at the seam in a single pass. finish_data_partition_() hands the filesystem back —
  // success only after the boot switch, so old app never meets new data.
  OTAResponseTypes write_app_(const uint8_t *data, size_t len);
  OTAResponseTypes decide_stream_head_();
  OTAResponseTypes route_stream_(const uint8_t *data, size_t len);
#ifdef USE_OTA_SELF_UPDATE
  OTAResponseTypes self_image_begin_();
  OTAResponseTypes self_store_(const uint8_t *data, size_t len);
  OTAResponseTypes self_image_finish_();
#endif
  void finish_data_partition_(bool success);
#endif

 private:
  // Erases the partition 64 KiB ahead of the write cursor; esp_ota_resume() gives a handle that never erases.
  OTAResponseTypes erase_ahead_(size_t len);
#ifdef USE_OTA_SIGNED_VERIFICATION_MULTI_KEY
  // Accept an image signed by any key the running app trusts (up to 3 blocks),
  // so rotation and backup keys work. Fails closed. Covers app and bootloader.
  bool verify_signed_image_(const esp_partition_t *incoming);
#endif
  // Keep md5_ first since its digest_ is alignas(32) on DMA-SHA variants; md5_set_ stays last so buf_ packs tightly.
  md5::MD5Digest md5_{};
  esp_ota_handle_t update_handle_{0};
  const esp_partition_t *partition_{nullptr};
  size_t written_{0};     // Bytes handed to esp_ota_write()
  size_t erased_end_{0};  // Erased up to this partition offset; must stay >= written_
  char expected_bin_md5_[32];
  bool md5_set_{false};
#ifdef USE_OTA_PARTITIONS
  // Buffer first so it packs tightly after the preceding `bool md5_set_` with no alignment
  // padding. Only resident during an active OTA: the backend is constructed per connection and
  // destroyed on cleanup_connection_().
  uint8_t buf_[PARTITION_TABLE_BUFFER_SIZE];
  size_t buf_written_{0};
  size_t image_size_{0};
  const esp_partition_t *partition_table_part_{nullptr};
  const esp_partition_t *bootloader_part_{nullptr};
  ota::OTAType ota_type_{ota::OTA_TYPE_UPDATE_APP};
  uint8_t head_buf_[64]{};
  size_t head_have_{0};
  bool head_decided_{false};
  size_t pending_total_{0};
  const esp_partition_t *data_partition_{nullptr};
  OTADataPartitionListener *data_listener_{nullptr};
  size_t data_app_size_{0};
  size_t data_image_size_{0};
  size_t data_stream_pos_{0};
  bool data_active_{false};
#ifdef USE_OTA_SELF_UPDATE
  PsramBlock self_image_;
  size_t self_have_{0};
  void (*write_progress_)(void *context, float percent){nullptr};
  void *write_progress_context_{nullptr};
#endif
#endif
};

std::unique_ptr<IDFOTABackend> make_ota_backend();

}  // namespace esphome::ota
#endif  // USE_ESP32
