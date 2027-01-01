#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include "package_store.h"
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"

#include <functional>

namespace esphome::package_manager {

class FileStore {
 public:
  using Done = std::function<void(bool)>;
  using CodeDone = std::function<void(uint8_t *code)>;

  bool open(const char *path, Done &&done);
  bool create(const char *path, uint32_t size, Done &&done);
  void close();
  bool is_open() const { return this->index_ != nullptr && this->open_; }
  bool busy() const { return this->busy_; }
  const char *path() const { return this->path_; }
  uint32_t size() const { return this->size_; }
  StoreIndex &index() { return *this->index_; }

  StoreEntry *find(const char *name);
  StoreEntry *free_entry();
  bool allocate(uint32_t size, uint32_t &offset);
  bool write(uint32_t offset, uint32_t position, const uint8_t *data, size_t len, Done &&done);
  bool read(uint32_t offset, uint32_t position, uint8_t *data, size_t len, Done &&done);
  bool commit(Done &&done);
  bool code(const StoreEntry &entry, CodeDone &&done);
  static void free_code(uint8_t *code, uint32_t length);
  static void release_code_buffer();
  void release_stream();
  bool on_partition() const { return this->partition_mode_(); }
  const storage::StreamHandle &hold_stream() {
    this->busy_ = true;
    return this->stream_;
  }
  void let_stream_go() { this->finish_(true); }
  const char *last_error() const { return this->last_error_; }

 protected:
  bool region_free_(uint32_t first, uint32_t count) const;
  bool find_(uint32_t count, uint32_t &found) const;
  void with_stream_(Done &&then);
  void finish_closed_(bool ok);
  void finish_(bool ok);
  void read_heads_();
  void load_next_(uint8_t attempt);
  void write_at_(uint64_t at, const uint8_t *data, size_t len, Done &&done, bool reopened = false);
  void read_at_(uint64_t at, uint8_t *data, size_t len, Done &&done, bool reopened = false);
  void fill_(uint64_t at, uint32_t left, Done &&done);
  bool partition_mode_() const { return this->path_[0] != '\0' && this->path_[0] != '/'; }
  const esp_partition_t *bind_partition_();
  void partition_io_(bool write, uint64_t at, uint8_t *data, size_t len, Done &&done);

  char path_[64]{};
  PartitionRaw partition_raw_;
  bool partition_registered_{false};
  storage::PathStorage *storage_{nullptr};
  storage::StreamHandle stream_{};
  StoreIndex *index_{nullptr};
  StoreHead heads_[2]{};
  uint8_t *zero_{nullptr};
  uint32_t size_{0};
  uint32_t sectors_{0};
  uint32_t sequence_{0};
  uint32_t pending_first_{0};
  uint32_t pending_count_{0};
  uint32_t writing_first_{0};
  uint32_t writing_count_{0};
  uint8_t copy_{0};
  bool open_{false};
  bool stream_open_{false};
  bool busy_{false};
  bool commit_queued_{false};
  bool write_queued_{false};
  uint32_t queued_offset_{0};
  uint32_t queued_position_{0};
  const uint8_t *queued_data_{nullptr};
  size_t queued_len_{0};
  Done write_done_;
  const StoreEntry *code_queued_{nullptr};
  Done done_;
  Done commit_done_;
  CodeDone code_done_;
  const char *last_error_{""};
};

}

#endif
