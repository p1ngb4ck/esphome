#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>

#include <esp_partition.h>

#include "esphome/components/storage/storage.h"
#include "esphome/core/helpers.h"

namespace esphome::package_manager {

enum class SettingsTarget : uint8_t { PREFERENCES };

static constexpr size_t STORE_SECTOR = 0x1000;
static constexpr size_t STORE_BLOCK = 0x10000;
static constexpr uint32_t STORE_MAGIC = 0x50534b36;
static constexpr uint32_t FIRST_REGION_SECTOR = 2;

class StoreText {
 public:
  StoreText() = default;
  StoreText(const StoreText &other) { this->assign(other.text_, other.len_); }
  StoreText(StoreText &&other) noexcept : text_(other.text_), len_(other.len_) {
    other.text_ = nullptr;
    other.len_ = 0;
  }
  StoreText &operator=(const StoreText &other) {
    if (this != &other)
      this->assign(other.text_, other.len_);
    return *this;
  }
  StoreText &operator=(StoreText &&other) noexcept {
    if (this != &other) {
      this->clear();
      this->text_ = other.text_;
      this->len_ = other.len_;
      other.text_ = nullptr;
      other.len_ = 0;
    }
    return *this;
  }
  ~StoreText() { this->clear(); }

  bool assign(const char *text, size_t len) {
    char *copy = nullptr;
    if (len > 0) {
      copy = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(len + 1);
      if (copy == nullptr) {
        this->clear();
        return false;
      }
      std::memcpy(copy, text, len);
      copy[len] = '\0';
    }
    this->clear();
    this->text_ = copy;
    this->len_ = copy != nullptr ? static_cast<uint32_t>(len) : 0;
    return true;
  }
  void clear() {
    if (this->text_ != nullptr)
      RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->text_, this->len_ + 1);
    this->text_ = nullptr;
    this->len_ = 0;
  }
  const char *c_str() const { return this->text_ != nullptr ? this->text_ : ""; }
  size_t size() const { return this->len_; }
  operator const char *() const { return this->c_str(); }

 private:
  char *text_{nullptr};
  uint32_t len_{0};
};

struct StoreEntry {
  char name[40];
  char version[16];
  StoreText depends;
  uint32_t abi;
  uint32_t offset;
  uint32_t size;
  uint32_t length;
  uint32_t psram;
  uint32_t iram;
  uint8_t used;
  uint8_t enabled;
  uint8_t recovery;
  SettingsTarget settings;
};

struct StoreHead {
  uint32_t magic;
  uint32_t sequence;
  uint32_t offset;
  uint32_t length;
  uint32_t crc;
  uint32_t head_crc;
};

struct StoreRegion {
  uint32_t first;
  uint32_t count;
};

struct StoreEntries {
  StoreEntry *items{nullptr};
  uint32_t count{0};
  StoreEntry *begin() const { return this->items; }
  StoreEntry *end() const { return this->items + this->count; }
  StoreEntry &operator[](size_t i) const { return this->items[i]; }
};

struct StoreIndex {
  uint32_t next{0};
  uint32_t sectors{0};
  uint16_t *erases{nullptr};
  StoreEntries entries;
  uint8_t *data{nullptr};
  uint32_t length{0};
  uint32_t offset{0};
  uint32_t stored{0};
  StoreRegion *kept{nullptr};
  uint32_t kept_count{0};

  bool init(uint32_t sector_count);
  bool adopt(uint8_t *blob, uint32_t blob_length);
  bool take(const StoreHead &head, uint8_t *blob);
  uint32_t packed_length() const;
  void pack(uint8_t *out) const;
  StoreRegion *regions(uint32_t *count) const;
  void keep(StoreRegion *regions, uint32_t count);
  int add();
  void release();
  void serialize();
  uint32_t crc() const;
  bool occupies(uint32_t first, uint32_t count, uint32_t skip_offset) const;
  static uint32_t length_for(uint32_t sector_count, uint32_t entry_count);
  static bool head_ok(const StoreHead &head);
  static void seal(StoreHead &head);

 protected:
  void bind_(uint32_t entry_count);
  bool unpack_(const uint8_t *blob, uint32_t blob_length);
};

StoreIndex *new_index();
void delete_index(StoreIndex *index);

class PartitionRaw : public storage::RawStorage {
 public:
  void set_partition(const esp_partition_t *partition) { this->partition_ = partition; }
  storage::StorageError get_info(storage::StorageInfo *info) override;
  uint8_t get_capabilities() const override {
    const void *chip = this->partition_ != nullptr ? this->partition_->flash_chip : nullptr;
    return storage::flash_chip_task_safe(chip) ? storage::StorageCaps::STORAGE_CAP_IO_TASK_SAFE : 0;
  }
  storage::StorageError read(uint64_t offset, uint8_t *buf, size_t len, size_t *bytes_transferred) override;
  storage::StorageError write(uint64_t offset, const uint8_t *buf, size_t len, size_t *bytes_transferred) override;
  storage::StorageError erase(uint64_t offset, size_t len) override;
  void get_raw_geometry(storage::RawGeometry *out) const override;

 protected:
  const esp_partition_t *partition_{nullptr};
};

class PackageStore {
 public:
  using Done = std::function<void(bool)>;

  bool open();
  void format(Done &&done);
  bool is_open() const { return this->partition_ != nullptr; }
  StoreIndex &index() { return *this->index_; }
  const uint8_t *code_base() const { return this->code_; }
  uint32_t size() const { return this->partition_ != nullptr ? this->partition_->size : 0; }
  storage::RawStorage *raw() { return &this->raw_; }

  StoreEntry *find(const char *name);
  StoreEntry *free_entry();
  bool allocate(uint32_t size, uint32_t &offset);
  void write(uint32_t offset, uint32_t position, const uint8_t *data, size_t len, Done &&done);
  void commit(Done &&done);
  void sync_code(uint32_t offset, uint32_t size);
  bool tail_ok(uint32_t size, const uint8_t *sha256) const;
  bool start_empty(uint32_t tail);
  void keep_tail(uint32_t tail) { this->tail_sectors_ = (tail + STORE_SECTOR - 1) / STORE_SECTOR; }

 protected:
  bool region_free_(uint32_t first, uint32_t count, uint32_t skip_offset) const;
  bool find_(uint32_t count, uint32_t &found) const;
  bool load_(const StoreHead &head);
  void write_now_(uint32_t offset, uint32_t position, const uint8_t *data, size_t len, Done &&done);
  bool commit_now_(Done &&done);
  void finish_(bool ok);

  struct PendingWrite {
    uint32_t offset;
    uint32_t position;
    const uint8_t *data;
    size_t len;
    Done done;
  };

  PartitionRaw raw_;
  bool busy_{false};
  Done done_;
  bool commit_queued_{false};
  Done commit_done_;
  bool write_queued_{false};
  PendingWrite pending_write_{};
  StoreHead head_{};
  uint32_t writing_first_{0};
  uint32_t writing_count_{0};
  const esp_partition_t *partition_{nullptr};
  StoreIndex *index_{nullptr};
  uint8_t copy_{0};
  uint32_t sequence_{0};
  uint32_t sectors_{0};
  uint32_t tail_sectors_{0};
  uint32_t pending_first_{0};
  uint32_t pending_count_{0};
  uint32_t erased_through_{0};
  uint32_t erased_offset_{UINT32_MAX};
  const uint8_t *code_{nullptr};
};

}

#endif
