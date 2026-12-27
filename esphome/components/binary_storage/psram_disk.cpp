#include "psram_disk.h"

#ifdef USE_BINARY_STORAGE_PSRAM

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <cinttypes>
#include <cstring>

namespace esphome::binary_storage {

static const char *const TAG = "binary_storage.psram";

void PsramDisk::dump_config() {
  ESP_LOGCONFIG(TAG, "PSRAM disk: %" PRIu32 " bytes, held only while mounted", this->capacity_);
}

#ifdef USE_BINARY_STORAGE_LITTLEFS
bool PsramDisk::fs_acquire() {
  if (this->data_ != nullptr)
    return true;
  this->data_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(this->capacity_);
  if (this->data_ == nullptr) {
    ESP_LOGE(TAG, "No %" PRIu32 " bytes of PSRAM for the disk", this->capacity_);
    return false;
  }
  std::memset(this->data_, 0, this->capacity_);
  this->blank_ = true;
  return true;
}

void PsramDisk::fs_release() {
  if (this->data_ == nullptr)
    return;
  RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->data_, this->capacity_);
  this->data_ = nullptr;
}
#endif

storage::StorageError PsramDisk::read_physical(uint64_t offset, uint8_t *buf, size_t len, size_t *bytes_transferred) {
  if (this->data_ == nullptr)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  if (!this->is_valid_address_(offset, len))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  std::memcpy(buf, this->data_ + offset, len);
  if (bytes_transferred != nullptr)
    *bytes_transferred = len;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError PsramDisk::write_physical(uint64_t offset, const uint8_t *buf, size_t len,
                                                size_t *bytes_transferred) {
  if (this->data_ == nullptr)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  if (!this->is_valid_address_(offset, len))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  std::memcpy(this->data_ + offset, buf, len);
  this->blank_ = false;
  if (bytes_transferred != nullptr)
    *bytes_transferred = len;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError PsramDisk::erase_physical(uint64_t offset, size_t len) {
  if (this->data_ == nullptr)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  if (!this->is_valid_address_(offset, len))
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
  std::memset(this->data_ + offset, 0, len);
  return storage::StorageError::STORAGE_ERROR_OK;
}

}

#endif
