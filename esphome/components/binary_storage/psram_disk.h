#pragma once

#include "esphome/core/defines.h"

#ifdef USE_BINARY_STORAGE_PSRAM

#include "binary_storage.h"

namespace esphome::binary_storage {

class PsramDisk : public BinaryStorage {
 public:
  void dump_config() override;

  void set_capacity(uint32_t capacity) { this->capacity_ = capacity; }

  uint32_t get_capacity() const override { return this->capacity_; }
  const char *get_device_name() const override { return "PSRAM disk"; }
  const char *get_device_type() const override { return "psram"; }
  bool is_ready() override { return this->data_ != nullptr; }
  uint8_t get_capabilities() const override {
#if defined(USE_ESP32) && defined(USE_STORAGE_WORKER_TASK)
    return storage::StorageCaps::STORAGE_CAP_IO_TASK_SAFE;
#else
    return 0;
#endif
  }

#ifdef USE_BINARY_STORAGE_LITTLEFS
  bool fs_mount_at_setup() const override { return false; }
  bool fs_acquire() override;
  void fs_release() override;
  bool fs_blank() const override { return this->blank_; }
#endif

 protected:
  storage::StorageError read_physical(uint64_t offset, uint8_t *buf, size_t len, size_t *bytes_transferred) override;
  storage::StorageError write_physical(uint64_t offset, const uint8_t *buf, size_t len,
                                       size_t *bytes_transferred) override;
  storage::StorageError erase_physical(uint64_t offset, size_t len) override;

  uint32_t capacity_{0};
  uint8_t *data_{nullptr};
  bool blank_{false};
};

}

#endif
