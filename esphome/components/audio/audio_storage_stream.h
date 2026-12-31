#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP32) && defined(USE_STORAGE_WORKER)

#include "esphome/components/storage/storage_worker.h"

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <string>

namespace esphome::audio {

/// A file on a storage, read by a reader task through the storage worker.
class AudioStorageStream {
 public:
  // Reader task only; all but close() return after their completion
  storage::StorageError open(const std::string &path);
  storage::StorageError read(uint8_t *buffer, size_t length, size_t *bytes_read);
  /// Keeps the position and closes the file
  storage::StorageError pause();
  /// Opens the file at the position kept by pause()
  storage::StorageError resume();
  void close();
  bool is_open() const { return this->open_; }

  /// Main loop, every pass
  void service();
  /// A file still has to be closed by service()
  bool is_closing() const { return this->close_due_.load(std::memory_order_acquire); }

 protected:
  enum class Op : uint8_t { NONE, OPEN, SEEK, READ, TELL };

  storage::StorageError call_(Op op);
  storage::StorageError submit_(Op op);
  void finish_(storage::StorageError err);

  std::string path_;
  storage::StreamHandle handle_{};
  uint64_t pause_pos_{0};
  uint8_t *read_buffer_{nullptr};
  size_t read_length_{0};
  size_t *bytes_read_{nullptr};
  TaskHandle_t task_{nullptr};
  uint32_t asked_ms_{0};
  std::atomic<bool> close_due_{false};
  std::atomic<Op> op_{Op::NONE};
  std::atomic<bool> done_{false};
  storage::StorageError result_{storage::StorageError::STORAGE_ERROR_OK};
  bool open_{false};
};

}  // namespace esphome::audio

#endif
