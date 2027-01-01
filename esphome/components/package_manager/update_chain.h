#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER_UPDATE) && defined(USE_PACKAGE_MANAGER_HTTP) && \
    defined(USE_OTA_SELF_UPDATE) && defined(USE_OTA_PARTITIONS) && defined(USE_SAFE_MODE_SPLIT)
#define USE_PACKAGE_MANAGER_UPDATE_CHAIN

#include "esphome/components/http_request/http_request.h"
#include "esphome/components/json/json_util.h"
#include "esphome/components/ota/ota_backend.h"
#include "esphome/components/ota/ota_backend_esp_idf.h"
#include "esphome/components/storage/storage_worker.h"
#include "firmware_offer.h"
#include "package_store.h"
#include "update_file.h"

#include <esp_flash_partitions.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace esphome::package_manager {

class PackageManager;

enum class ChainStep : uint8_t { IDLE, CHECK, SAFE_MODE, LOAD, WRITE, RESTART };

class UpdateChain final : public ota::UpdateFileHandler {
 public:
  using Listener = std::function<void(ChainStep step, float percent, const char *error)>;
  using FileChecked = std::function<void(FirmwareFile &&file)>;

  explicit UpdateChain(PackageManager *manager) : manager_(manager) {}
  void set_listener(Listener &&listener) { this->listener_ = std::move(listener); }
  bool start(const FirmwareOffer &offer);
  bool start_file(const std::string &path);
  /// Reads only the head of the file, nothing changes on the device
  bool check_file(const std::string &path, FileChecked &&done);
  ChainStep step() const { return this->step_; }
  /// Firmware id of the running update, 0 until a file's head is read
  uint32_t target() const { return this->source_ == Source::ONLINE ? this->offer_.id : this->head_.firmware_id; }
  bool running() const {
    return this->step_ != ChainStep::IDLE || this->image_touched_;
  }
  void tier_started();
  /// Started from an OTA slot of a foreign partition table
  bool move_start();

  ota::OTAResponseTypes update_stream(ota::PsramBlock &&file, size_t size) override;
  bool update_path(const std::string &path) override;
  const char *update_error() const override;

 protected:
  enum class Source : uint8_t { ONLINE, FILE, STREAM };
  struct Root {
    std::string name;
    std::string selected;
  };
  struct File {
    char name[sizeof(StoreEntry::name)];
    char path[120];
    uint32_t size;
    uint8_t sha256[32];
  };

  static void run_(void *arg);
  bool begin_();
  void roots_read_();
  bool task_start_(ChainStep step);
  bool task_run_();
  void task_done_(bool ok);

  bool check_();
  bool load_();
  bool verify_();
  bool write_image_();
  bool blocks_alloc_();
  bool files_plan_(JsonObject root);
  bool files_find_(JsonObject files);
  bool plan_(const char *tree, size_t len, std::vector<uint16_t> &wanted, std::vector<std::string_view> &names);
  bool fetch_(const std::string &url, uint8_t *out, size_t size, const uint8_t *sha256);
  bool image_ok_() const;
  bool fail_(const char *format, ...) __attribute__((format(printf, 2, 3)));

  bool file_stat_();
  bool file_open_();
  void file_part_(uint32_t at, uint8_t *out, size_t size, std::function<void()> &&next);
  void file_read_();
  void file_head_();
  void file_tail_();
  void file_failed_();
  void file_checked_(bool ok);
  void file_close_(std::function<void()> &&next);
  void file_load_();
  bool head_ok_(uint64_t block_size);
  bool file_ok_();
  void head_take_();

  struct Parts {
    esp_partition_pos_t app;
    esp_partition_pos_t nvs;
    esp_partition_pos_t packages;
    esp_partition_pos_t coredump;
  };
  static void move_(void *arg);
  bool move_read_();
  bool table_read_(const uint8_t *table);
  bool move_write_();

  void enter_safe_mode_();
  void load_start_();
  void write_start_();
  bool note_write_();
  void bundle_write_();
  void bundle_written_(bool ok);
  void finish_(bool ok);
  void report_(float percent);
  void free_();

  PackageManager *manager_;
  Listener listener_;
  FileChecked checked_;
  FirmwareOffer offer_;
  std::string base_;
  std::string path_;
  std::string names_;
  std::vector<Root> roots_;
  std::shared_ptr<http_request::HttpContainer> http_;
  ota::UpdateLock lock_;
  File *files_{nullptr};
  uint16_t file_count_{0};
  // Owns image_ and tail_ of a stream
  uint8_t *stream_{nullptr};
  uint8_t *image_{nullptr};
  uint8_t *tail_{nullptr};
  const uint8_t *setup_{nullptr};
  esp_partition_info_t *table_{nullptr};
  Parts parts_{};
  bool table_written_{false};
  uint32_t tail_size_{0};
  uint32_t tree_size_{0};
  uint32_t bundle_size_{0};
  uint32_t disk_size_{0};
  uint8_t tail_sha256_[32]{};
  uint8_t tree_sha256_[32]{};
  UpdateFileHead head_{};
  UpdateFileFooter footer_{};
  storage::StreamHandle file_{};
  std::function<void()> read_next_;
  uint8_t *read_out_{nullptr};
  size_t read_left_{0};
  size_t read_got_{0};
  uint32_t file_size_{0};
  uint32_t loaded_{0};
  int8_t reported_{-1};
  uint8_t write_tries_{0};
  ChainStep step_{ChainStep::IDLE};
  Source source_{Source::ONLINE};
  bool file_opened_{false};
  bool safe_hooked_{false};
  bool switched_{false};
  bool image_touched_{false};
  char error_[160]{};
};

}

#endif
