#include "audio_storage_stream.h"

#if defined(USE_ESP32) && defined(USE_STORAGE_WORKER)

#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::audio {

using storage::StorageError;

static constexpr uint32_t OPEN_TIMEOUT_MS = 5000;

StorageError AudioStorageStream::open(const std::string &path) {
  this->close();
  this->path_ = path;
  const StorageError err = this->call_(Op::OPEN);
  this->open_ = err == StorageError::STORAGE_ERROR_OK;
  return err;
}

StorageError AudioStorageStream::read(uint8_t *buffer, size_t length, size_t *bytes_read) {
  *bytes_read = 0;
#ifdef USE_STORAGE_WORKER_TASK
  StorageError err = StorageError::STORAGE_ERROR_OK;
  if (storage::global_storage_worker->read_chunk_direct(this->handle_, buffer, length, bytes_read, &err,
                                                        xTaskGetCurrentTaskHandle()) ==
      StorageError::STORAGE_ERROR_OK) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    return err;
  }
#endif
  this->read_buffer_ = buffer;
  this->read_length_ = length;
  this->bytes_read_ = bytes_read;
  return this->call_(Op::READ);
}

StorageError AudioStorageStream::pause() {
  const StorageError err = this->call_(Op::TELL);
  this->close();
  return err;
}

StorageError AudioStorageStream::resume() {
  StorageError err = this->call_(Op::OPEN);
  if (err != StorageError::STORAGE_ERROR_OK)
    return err;
  this->open_ = true;
  err = this->call_(Op::SEEK);
  if (err != StorageError::STORAGE_ERROR_OK)
    this->close();
  return err;
}

void AudioStorageStream::close() {
  if (!this->open_)
    return;
  this->open_ = false;
  this->close_due_.store(true, std::memory_order_release);
  App.wake_loop_threadsafe();
}

StorageError AudioStorageStream::call_(Op op) {
  this->task_ = xTaskGetCurrentTaskHandle();
  this->asked_ms_ = millis();
  this->done_.store(false, std::memory_order_relaxed);
  this->op_.store(op, std::memory_order_release);
  App.wake_loop_threadsafe();
  do {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  } while (!this->done_.load(std::memory_order_acquire));
  return this->result_;
}

void AudioStorageStream::service() {
  // The next open() waits behind it: both use handle_
  if (this->close_due_.load(std::memory_order_acquire)) {
    storage::global_storage_worker->end_read(this->handle_, [](StorageError) {});
    this->close_due_.store(false, std::memory_order_release);
  }
  const Op op = this->op_.load(std::memory_order_acquire);
  if (op == Op::NONE)
    return;
  const StorageError err = this->submit_(op);
  // Every stream in use; for an open one NOT_READY means it is gone
  if (op == Op::OPEN && err == StorageError::STORAGE_ERROR_NOT_READY && millis() - this->asked_ms_ < OPEN_TIMEOUT_MS)
    return;
  this->op_.store(Op::NONE, std::memory_order_relaxed);
  if (err != StorageError::STORAGE_ERROR_OK)
    this->finish_(err);
}

StorageError AudioStorageStream::submit_(Op op) {
  storage::StorageWorker *worker = storage::global_storage_worker;
  if (worker == nullptr || storage::global_storage_registry == nullptr)
    return StorageError::STORAGE_ERROR_NOT_SUPPORTED;
  auto done = [this](StorageError err) { this->finish_(err); };
  switch (op) {
    case Op::OPEN: {
      const char *rel = nullptr;
      storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_.c_str(), &rel);
      if (ps == nullptr || rel == nullptr)
        return StorageError::STORAGE_ERROR_NOT_FOUND;
      return worker->begin_read(ps, rel, &this->handle_, done);
    }
    case Op::SEEK:
      return worker->seek(this->handle_, static_cast<int64_t>(this->pause_pos_), storage::SeekMode::SEEK_MODE_SET,
                          done);
    case Op::READ:
      return worker->read_chunk(this->handle_, this->read_buffer_, this->read_length_, this->bytes_read_, done);
    case Op::TELL:
      return worker->tell(this->handle_, &this->pause_pos_, done);
    default:
      return StorageError::STORAGE_ERROR_INVALID_ARGS;
  }
}

void AudioStorageStream::finish_(StorageError err) {
  const TaskHandle_t task = this->task_;
  this->result_ = err;
  this->done_.store(true, std::memory_order_release);
  xTaskNotifyGive(task);
}

}  // namespace esphome::audio

#endif
