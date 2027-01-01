#include "firmware_update.h"

#include "esphome/components/json/json_util.h"
#include "esphome/components/md5/md5.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

#ifdef USE_ESP32
#include <esp_app_desc.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#endif

namespace esphome::firmware_update {

static const char *const TAG = "firmware_update";

// Firmware read chunk size. One reused buffer on the stack -- never the whole image in RAM.
static constexpr size_t CHUNK_SIZE = 1024;
#ifdef USE_FIRMWARE_UPDATE_ASYNC
static constexpr size_t ASYNC_CHUNK_SIZE = 65536;
static constexpr uint32_t ASYNC_PROGRESS_MS = 250;
#endif

void FirmwareUpdateComponent::dump_config() {
  ESP_LOGCONFIG(TAG, "Firmware Update (from storage):");
  ESP_LOGCONFIG(TAG, "  Path: %s", this->path_.c_str());
}

void FirmwareUpdateComponent::fail_(const char *error) {
  ESP_LOGW(TAG, "%s", error);
  this->last_error_ = error;
}

bool FirmwareUpdateComponent::is_running() const {
#ifdef USE_FIRMWARE_UPDATE_ASYNC
  return this->running_;
#else
  return false;
#endif
}

std::string FirmwareUpdateComponent::installed_version() const {
#ifdef USE_ESP32
  const esp_partition_t *slot = esp_ota_get_running_partition();
  if (slot == nullptr)
    return {};
  esp_app_desc_t desc{};
  if (esp_ota_get_partition_description(slot, &desc) != ESP_OK)
    return {};
  std::string text = desc.project_name;
  text += ' ';
  text += desc.version;
  text += " (";
  text += desc.date;
  text += ' ';
  text += desc.time;
  text += ')';
  return text;
#else
  return {};
#endif
}

bool FirmwareUpdateComponent::check_head_(const uint8_t *data, size_t len) {
#ifdef USE_ESP32
  if (this->project_name_.empty())
    return true;
  const size_t offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  if (len < offset + sizeof(esp_app_desc_t) || data[0] != ESP_IMAGE_HEADER_MAGIC) {
    this->fail_("Not an app image");
    return false;
  }
  esp_app_desc_t desc;
  memcpy(&desc, data + offset, sizeof(desc));
  if (desc.magic_word != ESP_APP_DESC_MAGIC_WORD) {
    this->fail_("No app description in the image");
    return false;
  }
  desc.project_name[sizeof(desc.project_name) - 1] = '\0';
  if (this->project_name_ != desc.project_name) {
    ESP_LOGW(TAG, "Image is '%s', expected '%s'", desc.project_name, this->project_name_.c_str());
    this->fail_("The image is another firmware");
    return false;
  }
#endif
  return true;
}

void FirmwareUpdateComponent::load_manifest(const std::string &path, std::function<void(bool)> &&on_done) {
  this->last_error_ = "";
  this->manifest_version_.clear();
  this->manifest_name_.clear();
  this->manifest_summary_.clear();
#ifdef USE_FIRMWARE_UPDATE_ASYNC
  if (this->running_) {
    this->fail_("Busy");
    on_done(false);
    return;
  }
  auto done = std::make_shared<std::function<void(bool)>>(std::move(on_done));
  const storage::StorageError err =
      storage::text::load(path, [this, path, done](storage::StorageError e, const char *text, size_t len) {
        const bool ok = e == storage::StorageError::STORAGE_ERROR_OK && this->parse_manifest_(path, text, len);
        if (e != storage::StorageError::STORAGE_ERROR_OK)
          this->fail_("Manifest not readable");
        (*done)(ok);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->fail_("Manifest not readable");
    (*done)(false);
  }
#else
  this->fail_("No storage worker in this build");
  on_done(false);
#endif
}

#ifdef USE_FIRMWARE_UPDATE_ASYNC
bool FirmwareUpdateComponent::parse_manifest_(const std::string &path, const char *text, size_t len) {
  std::string firmware;
  std::string md5;
  const bool valid = json::parse_json(reinterpret_cast<const uint8_t *>(text), len,
                                      [this, &firmware, &md5](JsonObject root) -> bool {
    if (!root["name"].is<const char *>() || !root["version"].is<const char *>() || !root["builds"].is<JsonArray>())
      return false;
    this->manifest_name_ = root["name"].as<std::string>();
    this->manifest_version_ = root["version"].as<std::string>();
    JsonArray builds = root["builds"].as<JsonArray>();
    for (JsonObject build : builds) {
      if (build["chipFamily"] != ESPHOME_VARIANT || !build["ota"].is<JsonObject>())
        continue;
      JsonObject ota = build["ota"].as<JsonObject>();
      if (!ota["path"].is<const char *>() || !ota["md5"].is<const char *>())
        return false;
      firmware = ota["path"].as<std::string>();
      md5 = ota["md5"].as<std::string>();
      if (ota["summary"].is<const char *>())
        this->manifest_summary_ = ota["summary"].as<std::string>();
      return true;
    }
    return false;
  });
  if (!valid || firmware.empty() || md5.size() != 32) {
    this->fail_("Manifest without a build for this chip or without its MD5");
    return false;
  }
  if (firmware[0] != '/') {
    const size_t slash = path.rfind('/');
    firmware = path.substr(0, slash + 1) + firmware;
  }
  this->path_ = firmware;
  this->md5_expected_ = md5;
  return true;
}
#endif

void FirmwareUpdateComponent::flash() {
  this->last_error_ = "";
  if (this->path_.empty()) {
    ESP_LOGE(TAG, "Path not set; cannot start update");
    this->fail_("No firmware selected");
    return;
  }
#if defined(USE_ESP32) && defined(USE_OTA_SELF_UPDATE) && defined(USE_OTA_PARTITIONS)
  if (auto *handler = ota::get_update_file_handler(); handler != nullptr) {
    if (!handler->update_path(this->path_)) {
      this->fail_(handler->update_error());
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_ERROR, 0.0f, ota::OTA_RESPONSE_ERROR_UPDATE_FILE);
#endif
    }
    return;
  }
#endif
#ifdef USE_FIRMWARE_UPDATE_ASYNC
  if (this->running_) {
    ESP_LOGW(TAG, "An update is already running");
    return;
  }
#endif

  ESP_LOGI(TAG, "Starting firmware update from '%s'", this->path_.c_str());
#ifdef USE_OTA_STATE_LISTENER
  this->notify_state_(ota::OTA_STARTED, 0.0f, 0);
#endif
#ifdef USE_FIRMWARE_UPDATE_ASYNC
  if (this->start_async_())
    return;
#endif

#ifdef USE_STORAGE
  auto backend = ota::make_ota_backend();
  uint8_t ota_status = this->stream_from_storage_(backend);
#else
  uint8_t ota_status = ota::OTA_RESPONSE_ERROR_UNKNOWN;
  ESP_LOGE(TAG, "Storage support is not enabled in this build");
#endif

  switch (ota_status) {
    case ota::OTA_RESPONSE_OK:
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_COMPLETED, 100.0f, ota_status);
#endif
      ESP_LOGI(TAG, "Update complete; rebooting");
      delay(10);
      App.safe_reboot();
      break;

    default:
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_ERROR, 0.0f, ota_status);
#endif
      ESP_LOGE(TAG, "Update failed (code 0x%02X)", ota_status);
      break;
  }
}

#ifdef USE_STORAGE
uint8_t FirmwareUpdateComponent::stream_from_storage_(ota::OTABackendPtr &backend) {
  if (storage::global_storage_registry == nullptr) {
    ESP_LOGE(TAG, "Storage registry not available");
    return ota::OTA_RESPONSE_ERROR_UNKNOWN;
  }

  // Resolve the configured path to a mounted PathStorage (filesystem or network) and its
  // storage-relative remainder. resolve_path returns a pointer into resolver scratch, so the
  // relative path is copied for the streaming loop.
  const char *rel_raw = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_.c_str(), &rel_raw);
  if (ps == nullptr || rel_raw == nullptr) {
    ESP_LOGE(TAG, "'%s' does not resolve to a mounted storage", this->path_.c_str());
    return ota::OTA_RESPONSE_ERROR_UNKNOWN;
  }
  std::string rel(rel_raw);

  // Stat for the total size (also an early existence/type check).
  storage::FileStat st{};
  storage::StorageError serr = ps->stat(rel.c_str(), &st);
  if (serr != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Cannot stat '%s' (%s)", this->path_.c_str(), storage::error_to_string(serr));
    return ota::OTA_RESPONSE_ERROR_UNKNOWN;
  }
  if (st.is_dir || st.size == 0) {
    ESP_LOGE(TAG, "'%s' is not a readable firmware file", this->path_.c_str());
    return ota::OTA_RESPONSE_ERROR_UNKNOWN;
  }
  const uint64_t total_size = st.size;
  ESP_LOGI(TAG, "Firmware size: %llu bytes", static_cast<unsigned long long>(total_size));

  // FILESYSTEM storages stream through a DATA-PLANE handle; NETWORK (NFS) is stateless and reads
  // by path+offset. get_storage_type() is the no-RTTI discrimination hook the API provides.
  const bool is_fs = ps->get_storage_type() == storage::StorageType::STORAGE_TYPE_FILESYSTEM;
  storage::FileHandle *handle = nullptr;
  if (is_fs) {
    serr = static_cast<storage::FilesystemStorage *>(ps)->open(rel.c_str(), handle, storage::OpenMode::OPEN_MODE_READ);
    if (serr != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Opening '%s' failed (%s)", this->path_.c_str(), storage::error_to_string(serr));
      return ota::OTA_RESPONSE_ERROR_UNKNOWN;
    }
  } else if (ps->get_storage_type() != storage::StorageType::STORAGE_TYPE_NETWORK) {
    ESP_LOGE(TAG, "Storage type of '%s' does not support streaming reads", this->path_.c_str());
    return ota::OTA_RESPONSE_ERROR_UNKNOWN;
  }

  // Begin the OTA slot for the whole image. The backend inspects the stream head itself: a plain
  // app image sizes the app slot; a combined pre-fill image (EPF2 header) sizes the app slot and
  // prepares the named data partition, routing each chunk at the app/image seam.
  auto begin_result = backend->begin(static_cast<size_t>(total_size));
  if (begin_result != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "backend->begin error: %d", begin_result);
    if (is_fs)
      static_cast<storage::FilesystemStorage *>(ps)->close(handle);
    return begin_result;
  }

  // Stream while computing MD5, exactly as the HTTP path does -- the backend verifies this digest
  // against the image at end(), on top of the app image's own intrinsic (esp_ota) validation.
  md5::MD5Digest md5{};
  md5.init();

  uint8_t buffer[CHUNK_SIZE];
  uint64_t offset = 0;
  uint32_t last_progress = 0;
  uint8_t result = ota::OTA_RESPONSE_OK;
  while (offset < total_size) {
    size_t want = static_cast<size_t>(std::min<uint64_t>(sizeof(buffer), total_size - offset));
    size_t got = 0;
    if (is_fs) {
      serr = static_cast<storage::FilesystemStorage *>(ps)->read(handle, buffer, want, &got);
    } else {
      serr = static_cast<storage::NetworkStorage *>(ps)->read_chunk(rel.c_str(), buffer, offset, want, &got);
    }
    App.feed_wdt();
    yield();
    if (serr != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Read failed at %llu (%s)", static_cast<unsigned long long>(offset),
               storage::error_to_string(serr));
      result = ota::OTA_RESPONSE_ERROR_UNKNOWN;
      break;
    }
    if (got == 0) {  // unexpected short read before total_size
      ESP_LOGE(TAG, "Firmware truncated at %llu", static_cast<unsigned long long>(offset));
      result = ota::OTA_RESPONSE_ERROR_UNKNOWN;
      break;
    }

    if (offset == 0 && !this->check_head_(buffer, got)) {
      result = ota::OTA_RESPONSE_ERROR_UNKNOWN;
      break;
    }
    md5.add(buffer, got);
    this->update_started_ = true;
    result = backend->write(buffer, got);
    if (result != ota::OTA_RESPONSE_OK) {
      ESP_LOGE(TAG, "Writing to flash failed at %llu (code 0x%02X)", static_cast<unsigned long long>(offset), result);
      break;
    }
    offset += got;

    uint32_t now = millis();
    if (now - last_progress > 1000 || offset == total_size) {
      last_progress = now;
      float percentage = offset * 100.0f / total_size;
      ESP_LOGD(TAG, "Progress: %0.1f%%", percentage);
#ifdef USE_OTA_STATE_LISTENER
      this->notify_state_(ota::OTA_IN_PROGRESS, percentage, 0);
#endif
    }
  }

  if (is_fs)
    static_cast<storage::FilesystemStorage *>(ps)->close(handle);

  if (result != ota::OTA_RESPONSE_OK || offset != total_size) {
    if (this->update_started_)
      backend->abort();
    return result != ota::OTA_RESPONSE_OK ? result : static_cast<uint8_t>(ota::OTA_RESPONSE_ERROR_UNKNOWN);
  }

  // Hand the computed digest to the backend and finalize. end() checks the digest, lets the app
  // image validate itself (esp_ota_end) and only then switches the boot slot -- a mismatch or an
  // invalid image aborts without activating anything.
  char md5_str[33];
  md5.calculate();
  md5.get_hex(md5_str);
  backend->set_update_md5(this->md5_expected_.empty() ? md5_str : this->md5_expected_.c_str());

  App.feed_wdt();
  yield();

  result = backend->end();
  if (result != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "backend->end error: 0x%02X", result);
    return result;
  }
  return ota::OTA_RESPONSE_OK;
}
#endif  // USE_STORAGE

#ifdef USE_FIRMWARE_UPDATE_ASYNC
bool FirmwareUpdateComponent::start_async_() {
  if (storage::global_storage_worker == nullptr || storage::global_storage_registry == nullptr)
    return false;
  const char *rel_raw = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_.c_str(), &rel_raw);
  if (ps == nullptr || rel_raw == nullptr)
    return false;
  const std::string rel(rel_raw);
  this->running_ = true;
  this->update_started_ = false;
  auto *stat = RAMAllocator<storage::FileStat>().allocate(1);
  if (stat == nullptr) {
    this->fail_("Not enough free memory");
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
    return true;
  }
  *stat = storage::FileStat{};
  const storage::StorageError err = storage::global_storage_worker->async_stat(
      ps, rel.c_str(), stat, [this, ps, rel, stat](storage::StorageError e) {
        const uint64_t size = stat->is_dir ? 0 : stat->size;
        RAMAllocator<storage::FileStat>().deallocate(stat, 1);
        if (e != storage::StorageError::STORAGE_ERROR_OK || size == 0) {
          ESP_LOGE(TAG, "'%s' is not a readable firmware file (%s)", this->path_.c_str(), storage::error_to_string(e));
          this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
          return;
        }
        this->begin_async_(ps, rel, size);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Cannot stat '%s' (%s)", this->path_.c_str(), storage::error_to_string(err));
    RAMAllocator<storage::FileStat>().deallocate(stat, 1);
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
  }
  return true;
}

void FirmwareUpdateComponent::begin_async_(storage::PathStorage *ps, const std::string &rel, uint64_t size) {
  storage::TransferBuffer *tb = storage::global_transfer_buffer;
  this->buf_size_ = tb != nullptr ? std::min(ASYNC_CHUNK_SIZE, tb->capacity()) : 0;
  this->buf_ = this->buf_size_ != 0 ? tb->try_acquire(this->buf_size_) : nullptr;
  this->buf_own_ = this->buf_ == nullptr;
  if (this->buf_own_) {
    this->buf_size_ = ASYNC_CHUNK_SIZE;
    this->buf_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(this->buf_size_);
  }
  if (this->buf_ == nullptr) {
    this->fail_("Not enough free PSRAM");
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
    return;
  }

  ESP_LOGI(TAG, "Firmware size: %llu bytes", static_cast<unsigned long long>(size));
  this->total_ = size;
  this->offset_ = 0;
  this->last_progress_ = millis();
  this->md5_.init();
  this->backend_ = ota::make_ota_backend();
  const auto begin_result = this->backend_->begin(static_cast<size_t>(size));
  if (begin_result != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "backend->begin error: %d", begin_result);
    this->finish_async_(begin_result);
    return;
  }
  this->stream_open_ = true;
  const storage::StorageError err =
      storage::global_storage_worker->begin_read(ps, rel.c_str(), &this->stream_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          ESP_LOGE(TAG, "Opening '%s' failed (%s)", this->path_.c_str(), storage::error_to_string(e));
          this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
          return;
        }
        this->read_next_();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Opening '%s' failed (%s)", this->path_.c_str(), storage::error_to_string(err));
    this->stream_open_ = false;
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
  }
}

void FirmwareUpdateComponent::read_next_() {
  const size_t want = static_cast<size_t>(std::min<uint64_t>(this->buf_size_, this->total_ - this->offset_));
  this->got_ = 0;
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->stream_, this->buf_, want, &this->got_, [this](storage::StorageError e) { this->on_chunk_(e); });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Read failed at %llu (%s)", static_cast<unsigned long long>(this->offset_),
             storage::error_to_string(err));
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
  }
}

void FirmwareUpdateComponent::on_chunk_(storage::StorageError err) {
  if (err != storage::StorageError::STORAGE_ERROR_OK || this->got_ == 0) {
    ESP_LOGE(TAG, "Read failed at %llu (%s)", static_cast<unsigned long long>(this->offset_),
             err != storage::StorageError::STORAGE_ERROR_OK ? storage::error_to_string(err) : "truncated");
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
    return;
  }
  if (this->offset_ == 0 && !this->check_head_(this->buf_, this->got_)) {
    this->finish_async_(ota::OTA_RESPONSE_ERROR_UNKNOWN);
    return;
  }
  this->md5_.add(this->buf_, this->got_);
  this->update_started_ = true;
  const uint8_t result = this->backend_->write(this->buf_, this->got_);
  if (result != ota::OTA_RESPONSE_OK) {
    ESP_LOGE(TAG, "Writing to flash failed at %llu (code 0x%02X)", static_cast<unsigned long long>(this->offset_),
             result);
    this->finish_async_(result);
    return;
  }
  this->offset_ += this->got_;
  const uint32_t now = millis();
  if (now - this->last_progress_ >= ASYNC_PROGRESS_MS || this->offset_ == this->total_) {
    this->last_progress_ = now;
#ifdef USE_OTA_STATE_LISTENER
    this->notify_state_(ota::OTA_IN_PROGRESS, this->offset_ * 100.0f / this->total_, 0);
#endif
  }
  if (this->offset_ < this->total_) {
    this->read_next_();
    return;
  }
  this->defer([this]() {
    char md5_str[33];
    this->md5_.calculate();
    this->md5_.get_hex(md5_str);
    this->backend_->set_update_md5(this->md5_expected_.empty() ? md5_str : this->md5_expected_.c_str());
    const uint8_t end_result = this->backend_->end();
    if (end_result != ota::OTA_RESPONSE_OK) {
      ESP_LOGE(TAG, "backend->end error: 0x%02X", end_result);
      if (!this->md5_expected_.empty() && this->md5_expected_ != md5_str)
        this->fail_("MD5 mismatch");
    }
    this->finish_async_(end_result);
  });
}

void FirmwareUpdateComponent::finish_async_(uint8_t status) {
  if (this->stream_open_) {
    storage::global_storage_worker->end_read(this->stream_, [](storage::StorageError) {});
    this->stream_open_ = false;
  }
  if (this->buf_ != nullptr) {
    if (this->buf_own_) {
      RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->buf_, this->buf_size_);
    } else {
      storage::global_transfer_buffer->release();
    }
    this->buf_ = nullptr;
  }
  this->running_ = false;
  if (status == ota::OTA_RESPONSE_OK) {
    this->backend_.reset();
#ifdef USE_OTA_STATE_LISTENER
    this->notify_state_(ota::OTA_COMPLETED, 100.0f, status);
#endif
    ESP_LOGI(TAG, "Update complete; rebooting");
    App.safe_reboot();
    return;
  }
  if (this->last_error_[0] == '\0')
    this->last_error_ = "Flashing failed";
  if (this->update_started_ && this->backend_ != nullptr)
    this->backend_->abort();
  this->backend_.reset();
#ifdef USE_OTA_STATE_LISTENER
  this->notify_state_(ota::OTA_ERROR, 0.0f, status);
#endif
  ESP_LOGE(TAG, "Update failed (code 0x%02X)", status);
}
#endif

}  // namespace esphome::firmware_update
