#include "package_store_file.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include <algorithm>
#include <cstring>

#include <esp_cache.h>
#include <esp_rom_crc.h>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome::package_manager {

static const char *const TAG = "package_manager.file";
static constexpr size_t CODE_ALIGN = 128;

static void copy_field(char *dst, size_t len, const char *src) {
  std::strncpy(dst, src, len - 1);
  dst[len - 1] = '\0';
}

static RAMAllocator<uint8_t> blob_allocator() { return RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL); }

static uint8_t *code_buffer = nullptr;
static uint32_t code_capacity = 0;
static bool code_in_use = false;

static uint32_t code_rounded(uint32_t length) { return (length + CODE_ALIGN - 1) / CODE_ALIGN * CODE_ALIGN; }

static uint8_t *take_code_buffer(const StoreIndex *index, uint32_t length) {
  const uint32_t need = code_rounded(length);
  if (!code_in_use) {
    if (code_capacity < need) {
      uint32_t capacity = need;
      if (index != nullptr) {
        for (const StoreEntry &entry : index->entries) {
          if (entry.used)
            capacity = std::max(capacity, code_rounded(entry.length));
        }
      }
      if (code_buffer != nullptr)
        heap_caps_free(code_buffer);
      code_buffer = static_cast<uint8_t *>(heap_caps_aligned_alloc(CODE_ALIGN, capacity, MALLOC_CAP_SPIRAM));
      code_capacity = code_buffer != nullptr ? capacity : 0;
    }
    if (code_buffer != nullptr) {
      code_in_use = true;
      return code_buffer;
    }
  }
  return static_cast<uint8_t *>(heap_caps_aligned_alloc(CODE_ALIGN, need, MALLOC_CAP_SPIRAM));
}

void FileStore::finish_(bool ok) {
  this->busy_ = false;
  Done done = std::move(this->done_);
  this->done_ = nullptr;
  if (done)
    done(ok);
  if (this->write_queued_ && !this->busy_ && this->is_open()) {
    this->write_queued_ = false;
    Done queued = std::move(this->write_done_);
    this->write_done_ = nullptr;
    this->write(this->queued_offset_, this->queued_position_, this->queued_data_, this->queued_len_, std::move(queued));
  }
  if (this->commit_queued_ && !this->busy_ && this->is_open()) {
    this->commit_queued_ = false;
    Done queued = std::move(this->commit_done_);
    this->commit_done_ = nullptr;
    Done failed = queued;
    if (!this->commit(std::move(queued)) && failed)
      failed(false);
  }
  if (this->code_queued_ != nullptr && !this->busy_ && this->is_open()) {
    const StoreEntry *entry = this->code_queued_;
    this->code_queued_ = nullptr;
    CodeDone queued = std::move(this->code_done_);
    this->code_done_ = nullptr;
    if (!this->code(*entry, std::move(queued)) && queued)
      queued(nullptr);
  }
}

void FileStore::with_stream_(Done &&then) {
  if (this->stream_open_) {
    then(true);
    return;
  }
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_, &rel);
  if (ps == nullptr || rel == nullptr) {
    this->last_error_ = "no storage for the disk file";
    then(false);
    return;
  }
  auto next = std::make_shared<Done>(std::move(then));
  const storage::StorageError err =
      storage::global_storage_worker->begin_update(ps, rel, &this->stream_, [this, next](storage::StorageError e) {
        this->stream_open_ = e == storage::StorageError::STORAGE_ERROR_OK;
        if (!this->stream_open_)
          this->last_error_ = storage::error_to_string(e);
        (*next)(this->stream_open_);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->last_error_ = storage::error_to_string(err);
    (*next)(false);
  }
}

void FileStore::finish_closed_(bool ok) {
  if (!this->stream_open_) {
    this->finish_(ok);
    return;
  }
  this->stream_open_ = false;
  const storage::StorageError err =
      storage::global_storage_worker->end_update(this->stream_, [this, ok](storage::StorageError) { this->finish_(ok); });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->finish_(ok);
}

void FileStore::release_stream() {
  if (!this->stream_open_ || this->busy_)
    return;
  this->stream_open_ = false;
  storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
}

const esp_partition_t *FileStore::bind_partition_() {
  const esp_partition_t *partition =
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, this->path_);
  if (partition == nullptr || partition->size < (FIRST_REGION_SECTOR + 1) * STORE_SECTOR)
    return nullptr;
  this->partition_raw_.set_partition(partition);
  if (!this->partition_registered_) {
    this->partition_registered_ = true;
    storage::global_storage_registry->register_storage(&this->partition_raw_);
  }
  this->size_ = partition->size;
  this->sectors_ = this->size_ / STORE_SECTOR;
  return partition;
}

void FileStore::partition_io_(bool write, uint64_t at, uint8_t *data, size_t len, Done &&done) {
  auto next = std::make_shared<Done>(std::move(done));
  storage::CompletionCallback finished = [this, next](storage::StorageError e) {
    if (e != storage::StorageError::STORAGE_ERROR_OK)
      this->last_error_ = storage::error_to_string(e);
    (*next)(e == storage::StorageError::STORAGE_ERROR_OK);
  };
  storage::StorageError err;
  if (!write) {
    err = storage::global_storage_worker->async_raw_read_buffer(&this->partition_raw_, at, data, len,
                                                                storage::CompletionCallback(finished));
  } else {
    const size_t head = at % STORE_SECTOR == 0 ? 0 : std::min<size_t>(len, STORE_SECTOR - at % STORE_SECTOR);
    if (head == 0 || head == len) {
      err = storage::global_storage_worker->async_raw_write_buffer(&this->partition_raw_, at, data, len, head == 0,
                                                                   storage::CompletionCallback(finished));
    } else {
      err = storage::global_storage_worker->async_raw_write_buffer(
          &this->partition_raw_, at, data, head, false, [this, at, data, len, head, finished](storage::StorageError e) {
            if (e != storage::StorageError::STORAGE_ERROR_OK) {
              finished(e);
              return;
            }
            const storage::StorageError e2 = storage::global_storage_worker->async_raw_write_buffer(
                &this->partition_raw_, at + head, data + head, len - head, true, storage::CompletionCallback(finished));
            if (e2 != storage::StorageError::STORAGE_ERROR_OK)
              finished(e2);
          });
    }
  }
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->last_error_ = storage::error_to_string(err);
    (*next)(false);
  }
}

void FileStore::write_at_(uint64_t at, const uint8_t *data, size_t len, Done &&done, bool reopened) {
  if (this->partition_mode_()) {
    this->partition_io_(true, at, const_cast<uint8_t *>(data), len, std::move(done));
    return;
  }
  auto next = std::make_shared<Done>(std::move(done));
  const bool was_open = this->stream_open_;
  this->with_stream_([this, at, data, len, next, was_open, reopened](bool open) {
    if (!open) {
      (*next)(false);
      return;
    }
    const storage::StorageError err = storage::global_storage_worker->seek(
        this->stream_, static_cast<int64_t>(at), storage::SeekMode::SEEK_MODE_SET,
        [this, at, data, len, next, was_open, reopened](storage::StorageError e) {
          if (e != storage::StorageError::STORAGE_ERROR_OK) {
            this->stream_open_ = false;
            this->last_error_ = storage::error_to_string(e);
            storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
            if (was_open && !reopened) {
              this->write_at_(at, data, len, [next](bool ok) { (*next)(ok); }, true);
              return;
            }
            (*next)(false);
            return;
          }
          const storage::StorageError w = storage::global_storage_worker->write_chunk(
              this->stream_, data, len, [this, next](storage::StorageError e2) {
                if (e2 != storage::StorageError::STORAGE_ERROR_OK)
                  this->last_error_ = storage::error_to_string(e2);
                (*next)(e2 == storage::StorageError::STORAGE_ERROR_OK);
              });
          if (w != storage::StorageError::STORAGE_ERROR_OK) {
            this->last_error_ = storage::error_to_string(w);
            (*next)(false);
          }
        });
    if (err != storage::StorageError::STORAGE_ERROR_OK) {
      this->stream_open_ = false;
      this->last_error_ = storage::error_to_string(err);
      storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
      if (was_open && !reopened) {
        this->write_at_(at, data, len, [next](bool ok) { (*next)(ok); }, true);
        return;
      }
      (*next)(false);
    }
  });
}

void FileStore::read_at_(uint64_t at, uint8_t *data, size_t len, Done &&done, bool reopened) {
  if (this->partition_mode_()) {
    this->partition_io_(false, at, data, len, std::move(done));
    return;
  }
  auto next = std::make_shared<Done>(std::move(done));
  const bool was_open = this->stream_open_;
  this->with_stream_([this, at, data, len, next, was_open, reopened](bool open) {
    if (!open) {
      (*next)(false);
      return;
    }
    auto got = std::make_shared<size_t>(0);
    const storage::StorageError err = storage::global_storage_worker->seek(
        this->stream_, static_cast<int64_t>(at), storage::SeekMode::SEEK_MODE_SET,
        [this, at, data, len, next, got, was_open, reopened](storage::StorageError e) {
          if (e != storage::StorageError::STORAGE_ERROR_OK) {
            this->stream_open_ = false;
            this->last_error_ = storage::error_to_string(e);
            storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
            if (was_open && !reopened) {
              this->read_at_(at, data, len, [next](bool ok) { (*next)(ok); }, true);
              return;
            }
            (*next)(false);
            return;
          }
          const storage::StorageError r = storage::global_storage_worker->read_chunk(
              this->stream_, data, len, got.get(), [len, next, got](storage::StorageError e2) {
                (*next)(e2 == storage::StorageError::STORAGE_ERROR_OK && *got == len);
              });
          if (r != storage::StorageError::STORAGE_ERROR_OK)
            (*next)(false);
        });
    if (err != storage::StorageError::STORAGE_ERROR_OK) {
      this->stream_open_ = false;
      this->last_error_ = storage::error_to_string(err);
      storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
      if (was_open && !reopened) {
        this->read_at_(at, data, len, [next](bool ok) { (*next)(ok); }, true);
        return;
      }
      (*next)(false);
    }
  });
}

bool FileStore::open(const char *path, Done &&done) {
  if (this->busy_ || this->open_ || std::strlen(path) >= sizeof(this->path_))
    return false;
  copy_field(this->path_, sizeof(this->path_), path);
  if (storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr)
    return false;
  if (this->partition_mode_()) {
    if (this->index_ == nullptr) {
      this->index_ = new_index();
      if (this->index_ == nullptr)
        return false;
    }
    this->busy_ = true;
    if (this->bind_partition_() == nullptr) {
      this->busy_ = false;
      return false;
    }
    this->done_ = std::move(done);
    this->read_heads_();
    return true;
  }
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(path, &rel);
  if (ps == nullptr || rel == nullptr)
    return false;
  if (this->index_ == nullptr) {
    this->index_ = new_index();
    if (this->index_ == nullptr)
      return false;
  }
  this->storage_ = ps;
  this->busy_ = true;
  this->done_ = std::move(done);
  const storage::StorageError err =
      storage::global_storage_worker->begin_update(ps, rel, &this->stream_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          ESP_LOGD(TAG, "%s not opened: %s", this->path_, storage::error_to_string(e));
          this->finish_(false);
          return;
        }
        this->stream_open_ = true;
        auto end = std::make_shared<uint64_t>(0);
        auto told = [this, end](storage::StorageError e3) {
          this->size_ = static_cast<uint32_t>(std::min<uint64_t>(*end, UINT32_MAX));
          this->sectors_ = this->size_ / STORE_SECTOR;
          if (e3 != storage::StorageError::STORAGE_ERROR_OK || this->size_ < (FIRST_REGION_SECTOR + 1) * STORE_SECTOR) {
            this->finish_closed_(false);
            return;
          }
          this->read_heads_();
        };
        const storage::StorageError s = storage::global_storage_worker->seek(
            this->stream_, 0, storage::SeekMode::SEEK_MODE_END, [this, end, told](storage::StorageError e2) {
              if (e2 != storage::StorageError::STORAGE_ERROR_OK ||
                  storage::global_storage_worker->tell(this->stream_, end.get(), told) !=
                      storage::StorageError::STORAGE_ERROR_OK)
                told(storage::StorageError::STORAGE_ERROR_READ_ERROR);
            });
        if (s != storage::StorageError::STORAGE_ERROR_OK)
          told(storage::StorageError::STORAGE_ERROR_READ_ERROR);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->busy_ = false;
    this->done_ = nullptr;
    return false;
  }
  return true;
}

void FileStore::read_heads_() {
  this->read_at_(0, reinterpret_cast<uint8_t *>(&this->heads_[0]), sizeof(StoreHead), [this](bool ok0) {
    if (!ok0 || !StoreIndex::head_ok(this->heads_[0]))
      this->heads_[0].magic = 0;
    this->read_at_(STORE_SECTOR, reinterpret_cast<uint8_t *>(&this->heads_[1]), sizeof(StoreHead), [this](bool ok1) {
      if (!ok1 || !StoreIndex::head_ok(this->heads_[1]))
        this->heads_[1].magic = 0;
      this->load_next_(0);
    });
  });
}

void FileStore::load_next_(uint8_t attempt) {
  const uint8_t newer =
      this->heads_[1].magic != 0 && (this->heads_[0].magic == 0 || this->heads_[1].sequence > this->heads_[0].sequence)
          ? 1
          : 0;
  for (; attempt < 2; attempt++) {
    const uint8_t copy = attempt == 0 ? newer : newer ^ 1;
    const StoreHead &head = this->heads_[copy];
    if (head.magic == 0 || head.offset < FIRST_REGION_SECTOR * STORE_SECTOR || head.offset % STORE_SECTOR != 0 ||
        static_cast<uint64_t>(head.offset) + head.length > this->size_)
      continue;
    uint8_t *blob = blob_allocator().allocate(head.length);
    if (blob == nullptr)
      continue;
    this->read_at_(head.offset, blob, head.length, [this, blob, copy, attempt](bool ok) {
      const StoreHead &found = this->heads_[copy];
      if (!ok)
        blob_allocator().deallocate(blob, found.length);
      if (ok && this->index_->take(found, blob)) {
        this->copy_ = copy;
        this->sequence_ = found.sequence;
        this->open_ = true;
        ESP_LOGI(TAG, "Package disk %s: %" PRIu32 " KB", this->path_, this->size_ / 1024);
        this->finish_closed_(true);
        return;
      }
      this->load_next_(attempt + 1);
    });
    return;
  }
  ESP_LOGD(TAG, "%s is no package disk", this->path_);
  this->finish_closed_(false);
}

bool FileStore::create(const char *path, uint32_t size, Done &&done) {
  if (this->busy_ || this->open_ || storage::global_storage_registry == nullptr ||
      storage::global_storage_worker == nullptr || size < (FIRST_REGION_SECTOR + 1) * STORE_SECTOR ||
      std::strlen(path) >= sizeof(this->path_))
    return false;
  copy_field(this->path_, sizeof(this->path_), path);
  const char *rel = nullptr;
  storage::PathStorage *ps = nullptr;
  if (this->partition_mode_()) {
    this->busy_ = true;
    const bool bound = this->bind_partition_() != nullptr;
    this->busy_ = false;
    if (!bound)
      return false;
  } else {
    ps = storage::global_storage_registry->resolve_path(path, &rel);
    if (ps == nullptr || rel == nullptr)
      return false;
  }
  if (this->index_ == nullptr) {
    this->index_ = new_index();
    if (this->index_ == nullptr)
      return false;
  }
  if (!this->index_->init(0))
    return false;
  this->index_->next = FIRST_REGION_SECTOR * STORE_SECTOR;
  this->index_->serialize();
  this->heads_[0] = StoreHead{STORE_MAGIC, 1, FIRST_REGION_SECTOR * STORE_SECTOR, this->index_->length,
                              this->index_->crc(), 0};
  StoreIndex::seal(this->heads_[0]);
  if (this->partition_mode_()) {
    this->busy_ = true;
    this->done_ = std::move(done);
    this->write_at_(this->heads_[0].offset, this->index_->data, this->index_->length, [this](bool ok) {
      static const StoreHead NO_HEAD{};
      if (!ok) {
        this->finish_(false);
        return;
      }
      this->write_at_(0, reinterpret_cast<const uint8_t *>(&this->heads_[0]), sizeof(StoreHead), [this](bool ok1) {
        if (!ok1) {
          this->finish_(false);
          return;
        }
        this->heads_[1] = NO_HEAD;
        this->write_at_(STORE_SECTOR, reinterpret_cast<const uint8_t *>(&NO_HEAD), sizeof(StoreHead),
                        [this](bool ok2) {
          this->busy_ = false;
          Done done = std::move(this->done_);
          this->done_ = nullptr;
          if (ok2)
            ESP_LOGI(TAG, "Package disk %s created: %" PRIu32 " KB", this->path_, this->size_ / 1024);
          if (!ok2 || !this->open(this->path_, std::move(done)))
            if (done)
              done(false);
        });
      });
    });
    return true;
  }
  this->storage_ = ps;
  this->size_ = size;
  this->busy_ = true;
  this->done_ = std::move(done);
  const storage::StorageError err =
      storage::global_storage_worker->begin_write(ps, rel, &this->stream_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          this->finish_(false);
          return;
        }
        this->stream_open_ = true;
        this->write_at_(this->heads_[0].offset, this->index_->data, this->index_->length, [this](bool ok) {
          if (!ok) {
            this->finish_closed_(false);
            return;
          }
          this->write_at_(0, reinterpret_cast<const uint8_t *>(&this->heads_[0]), sizeof(StoreHead), [this](bool ok1) {
            static const uint8_t ZERO = 0;
            static const StoreHead NO_HEAD{};
            if (!ok1) {
              this->finish_closed_(false);
              return;
            }
            this->heads_[1] = NO_HEAD;
            this->write_at_(STORE_SECTOR, reinterpret_cast<const uint8_t *>(&NO_HEAD), sizeof(StoreHead),
                            [this](bool ok_head) {
              if (!ok_head) {
                this->finish_closed_(false);
                return;
              }
              this->write_at_(this->size_ - 1, &ZERO, 1, [this](bool ok2) {
                this->stream_open_ = false;
                storage::global_storage_worker->end_write(this->stream_, [this, ok2](storage::StorageError e2) {
                  this->busy_ = false;
                  Done done = std::move(this->done_);
                  this->done_ = nullptr;
                  const bool created = ok2 && e2 == storage::StorageError::STORAGE_ERROR_OK;
                  if (created)
                    ESP_LOGI(TAG, "Package disk %s created: %" PRIu32 " KB", this->path_, this->size_ / 1024);
                  if (!created || !this->open(this->path_, std::move(done)))
                    if (done)
                      done(false);
                });
              });
            });
          });
        });
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    this->busy_ = false;
    this->done_ = nullptr;
    return false;
  }
  return true;
}

void FileStore::close() {
  if (this->stream_open_ && storage::global_storage_worker != nullptr)
    storage::global_storage_worker->end_update(this->stream_, [](storage::StorageError) {});
  this->stream_open_ = false;
  this->write_queued_ = false;
  this->commit_queued_ = false;
  Done lost[3] = {std::move(this->done_), std::move(this->write_done_), std::move(this->commit_done_)};
  this->done_ = nullptr;
  this->write_done_ = nullptr;
  this->commit_done_ = nullptr;
  this->open_ = false;
  this->busy_ = false;
  this->storage_ = nullptr;
  if (this->partition_registered_ && storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(&this->partition_raw_);
  this->partition_registered_ = false;
  delete_index(this->index_);
  this->index_ = nullptr;
  for (Done &done : lost) {
    if (done)
      done(false);
  }
}

StoreEntry *FileStore::find(const char *name) {
  for (auto &entry : this->index_->entries) {
    if (entry.used && std::strncmp(entry.name, name, sizeof(entry.name)) == 0)
      return &entry;
  }
  return nullptr;
}

StoreEntry *FileStore::free_entry() {
  const int slot = this->index_->add();
  return slot < 0 ? nullptr : &this->index_->entries[slot];
}

bool FileStore::region_free_(uint32_t first, uint32_t count) const {
  if (first < FIRST_REGION_SECTOR || first + count > this->sectors_)
    return false;
  if (this->pending_count_ != 0 && first < this->pending_first_ + this->pending_count_ &&
      this->pending_first_ < first + count)
    return false;
  if (this->writing_count_ != 0 && first < this->writing_first_ + this->writing_count_ &&
      this->writing_first_ < first + count)
    return false;
  return !this->index_->occupies(first, count, UINT32_MAX);
}

bool FileStore::find_(uint32_t count, uint32_t &found) const {
  if (count == 0 || this->sectors_ <= FIRST_REGION_SECTOR || count > this->sectors_ - FIRST_REGION_SECTOR)
    return false;
  const uint32_t next = this->index_->next / STORE_SECTOR;
  uint32_t after = UINT32_MAX;
  uint32_t lowest = UINT32_MAX;
  auto consider = [&](uint32_t first) {
    if (!this->region_free_(first, count))
      return;
    lowest = std::min<uint32_t>(lowest, first);
    if (first >= next)
      after = std::min<uint32_t>(after, first);
  };
  consider(FIRST_REGION_SECTOR);
  for (const auto &entry : this->index_->entries) {
    if (entry.used)
      consider(entry.offset / STORE_SECTOR + (entry.size + STORE_SECTOR - 1) / STORE_SECTOR);
  }
  for (uint32_t i = 0; i < this->index_->kept_count; i++)
    consider(this->index_->kept[i].first + this->index_->kept[i].count);
  if (this->index_->stored != 0)
    consider(this->index_->offset / STORE_SECTOR + (this->index_->stored + STORE_SECTOR - 1) / STORE_SECTOR);
  if (this->pending_count_ != 0)
    consider(this->pending_first_ + this->pending_count_);
  if (this->writing_count_ != 0)
    consider(this->writing_first_ + this->writing_count_);
  const uint32_t first = after != UINT32_MAX ? after : lowest;
  if (first == UINT32_MAX)
    return false;
  found = first;
  return true;
}

bool FileStore::allocate(uint32_t size, uint32_t &offset) {
  const uint32_t count = (size + STORE_SECTOR - 1) / STORE_SECTOR;
  uint32_t first = 0;
  if (!this->find_(count, first))
    return false;
  offset = first * STORE_SECTOR;
  this->index_->next = offset + count * STORE_SECTOR;
  this->pending_first_ = first;
  this->pending_count_ = count;
  return true;
}

bool FileStore::write(uint32_t offset, uint32_t position, const uint8_t *data, size_t len, Done &&done) {
  if (!this->is_open())
    return false;
  if (this->busy_) {
    if (this->write_queued_)
      return false;
    this->queued_offset_ = offset;
    this->queued_position_ = position;
    this->queued_data_ = data;
    this->queued_len_ = len;
    this->write_done_ = std::move(done);
    this->write_queued_ = true;
    return true;
  }
  this->busy_ = true;
  this->done_ = std::move(done);
  this->write_at_(static_cast<uint64_t>(offset) + position, data, len, [this](bool ok) { this->finish_(ok); });
  return true;
}

bool FileStore::read(uint32_t offset, uint32_t position, uint8_t *data, size_t len, Done &&done) {
  if (!this->is_open() || this->busy_)
    return false;
  this->busy_ = true;
  this->done_ = std::move(done);
  this->read_at_(static_cast<uint64_t>(offset) + position, data, len, [this](bool ok) { this->finish_(ok); });
  return true;
}

bool FileStore::commit(Done &&done) {
  if (!this->is_open())
    return false;
  if (this->busy_) {
    Done before = std::move(this->commit_done_);
    this->commit_done_ = [before, done](bool ok) {
      if (before)
        before(ok);
      if (done)
        done(ok);
    };
    this->commit_queued_ = true;
    return true;
  }
  StoreIndex &index = *this->index_;
  const uint32_t length = index.packed_length();
  const uint32_t count = (length + STORE_SECTOR - 1) / STORE_SECTOR;
  uint32_t first = 0;
  if (!this->find_(count, first))
    return false;
  RAMAllocator<StoreRegion> region_list(RAMAllocator<StoreRegion>::ALLOC_EXTERNAL);
  uint32_t region_count = 0;
  StoreRegion *regions = index.regions(&region_count);
  uint8_t *snapshot = regions != nullptr ? blob_allocator().allocate(length) : nullptr;
  if (snapshot == nullptr) {
    if (regions != nullptr)
      region_list.deallocate(regions, region_count);
    return false;
  }
  index.pack(snapshot);
  const uint8_t target = this->copy_ ^ 1;
  this->heads_[target] =
      StoreHead{STORE_MAGIC, this->sequence_ + 1, first * STORE_SECTOR, length, esp_rom_crc32_le(0, snapshot, length), 0};
  StoreIndex::seal(this->heads_[target]);
  this->writing_first_ = first;
  this->writing_count_ = count;
  this->busy_ = true;
  this->done_ = std::move(done);
  this->write_at_(static_cast<uint64_t>(first) * STORE_SECTOR, snapshot, length,
                  [this, snapshot, length, target, regions, region_count](bool ok) {
                    if (!ok) {
                      RAMAllocator<StoreRegion>(RAMAllocator<StoreRegion>::ALLOC_EXTERNAL)
                          .deallocate(regions, region_count);
                      blob_allocator().deallocate(snapshot, length);
                      this->writing_count_ = 0;
                      this->finish_closed_(false);
                      return;
                    }
                    this->write_at_(static_cast<uint64_t>(target) * STORE_SECTOR,
                                    reinterpret_cast<const uint8_t *>(&this->heads_[target]), sizeof(StoreHead),
                                    [this, snapshot, length, target, regions, region_count](bool ok2) {
                                      blob_allocator().deallocate(snapshot, length);
                                      if (!ok2 || this->index_ == nullptr) {
                                        RAMAllocator<StoreRegion>(RAMAllocator<StoreRegion>::ALLOC_EXTERNAL)
                                            .deallocate(regions, region_count);
                                      } else {
                                        this->copy_ = target;
                                        this->sequence_ = this->heads_[target].sequence;
                                        this->index_->offset = this->heads_[target].offset;
                                        this->index_->stored = length;
                                        this->index_->keep(regions, region_count);
                                      }
                                      this->writing_count_ = 0;
                                      this->finish_closed_(ok2);
                                    });
                  });
  return true;
}

bool FileStore::code(const StoreEntry &entry, CodeDone &&done) {
  if (!this->is_open() || entry.length == 0)
    return false;
  if (this->busy_) {
    if (this->code_queued_ != nullptr)
      return false;
    this->code_queued_ = &entry;
    this->code_done_ = std::move(done);
    return true;
  }
  uint8_t *code = take_code_buffer(this->index_, entry.length);
  if (code == nullptr) {
    ESP_LOGE(TAG, "%s: no PSRAM for %" PRIu32 " bytes of code", entry.name, entry.length);
    return false;
  }
  this->busy_ = true;
  auto next = std::make_shared<CodeDone>(std::move(done));
  const uint32_t length = entry.length;
  this->read_at_(entry.offset, code, length, [this, code, length, next](bool ok) {
    if (!ok) {
      FileStore::free_code(code, length);
      (*next)(nullptr);
      this->finish_closed_(false);
      return;
    }
    esp_cache_msync(code, (length + CODE_ALIGN - 1) / CODE_ALIGN * CODE_ALIGN,
                    ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_TYPE_DATA);
    esp_cache_msync(code, (length + CODE_ALIGN - 1) / CODE_ALIGN * CODE_ALIGN,
                    ESP_CACHE_MSYNC_FLAG_DIR_M2C | ESP_CACHE_MSYNC_FLAG_TYPE_INST | ESP_CACHE_MSYNC_FLAG_INVALIDATE);
    (*next)(code);
    this->finish_closed_(true);
  });
  return true;
}

void FileStore::free_code(uint8_t *code, uint32_t length) {
  if (code == nullptr)
    return;
  if (code == code_buffer) {
    code_in_use = false;
    return;
  }
  heap_caps_free(code);
}

void FileStore::release_code_buffer() {
  if (code_in_use || code_buffer == nullptr)
    return;
  heap_caps_free(code_buffer);
  code_buffer = nullptr;
  code_capacity = 0;
}

}

#endif
