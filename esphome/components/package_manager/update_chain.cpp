#include "update_chain.h"

#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN

#include "package_manager.h"

#include "esphome/components/json/json_util.h"
#include "esphome/components/ota/ota_backend_esp_idf.h"
#include "esphome/components/safe_mode/safe_mode.h"
#include "esphome/components/sha256/sha256.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/core/application.h"
#include "esphome/core/log.h"

#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_flash_partitions.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs_flash.h>

#include <algorithm>
#include <cinttypes>
#include <cstdarg>
#include <cstring>
#include <utility>

namespace esphome::package_manager {

static const char *const TAG = "package_manager.update";
static const char *const IMAGE_FILE = "build/firmware.ota.bin";
static const char *const TREE_FILE = "build/packages/packages.tree";
static const char *const TABLE_FILE = "build/partition_table/partition-table.bin";
static const char *const PACKAGES_DIR = "build/packages/";
static constexpr size_t INFO_MAX = 1024 * 1024;
static constexpr size_t READ_PART = 64 * 1024;
static constexpr size_t READ_CHUNK = 4096;
static constexpr uint8_t FETCH_TRIES = 3;
static constexpr uint8_t WRITE_TRIES = 3;
static constexpr uint32_t ENTRY_HEAD = sizeof(StoreEntry::name) + sizeof(uint32_t);
static constexpr uint32_t RAMDISK_BLOCK = 4096;

static RAMAllocator<uint8_t> psram() { return RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL); }

static constexpr uint32_t whole_sectors(uint32_t size) {
  return (size + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
}

static bool sha256_is(const uint8_t *data, size_t size, const uint8_t *expected) {
  sha256::SHA256 sha;
  sha.init();
  sha.add(data, size);
  sha.calculate();
  return sha.equals_bytes(expected);
}

static bool file_read(JsonObject files, const char *path, uint32_t &size, uint8_t *sha256) {
  JsonObject file = files[path];
  const char *hex = file["sha256"] | "";
  size = file["size"] | 0U;
  return size != 0 && std::strlen(hex) == 64 && parse_hex(hex, sha256, 32);
}

template<typename F> static void each_part(std::string_view text, char mark, F &&fn) {
  while (!text.empty()) {
    const size_t at = text.find(mark);
    const std::string_view part = text.substr(0, at);
    if (!part.empty())
      fn(part);
    text = at != std::string_view::npos ? text.substr(at + 1) : std::string_view{};
  }
}

static bool chip_fits(uint32_t min, uint32_t max) {
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  return chip.revision >= min && chip.revision <= max;
}

static bool table_is(const uint8_t *sha256) {
  uint8_t *table = psram().allocate(ESP_PARTITION_TABLE_MAX_LEN);
  if (table == nullptr)
    return false;
  const bool same =
      esp_flash_read(nullptr, table, ESP_PARTITION_TABLE_OFFSET, ESP_PARTITION_TABLE_MAX_LEN) == ESP_OK &&
      sha256_is(table, ESP_PARTITION_TABLE_MAX_LEN, sha256);
  psram().deallocate(table, ESP_PARTITION_TABLE_MAX_LEN);
  return same;
}

/// Up to and with the appended hash, 0: no complete app image
static size_t image_length(const uint8_t *image, size_t size, uint8_t *checksum = nullptr) {
  esp_image_header_t head;
  if (size < sizeof(head) || !ota::is_app_image(image, size))
    return 0;
  std::memcpy(&head, image, sizeof(head));
  size_t at = sizeof(head);
  for (uint8_t i = 0; i < head.segment_count; i++) {
    esp_image_segment_header_t segment;
    if (size - at < sizeof(segment))
      return 0;
    std::memcpy(&segment, image + at, sizeof(segment));
    at += sizeof(segment);
    if (segment.data_len > size - at)
      return 0;
    if (checksum != nullptr) {
      for (const uint8_t *p = image + at, *end = p + segment.data_len; p < end; p++)
        *checksum ^= *p;
    }
    at += segment.data_len;
  }
  const size_t end = ((at + 16) & ~static_cast<size_t>(15)) + (head.hash_appended != 0 ? 32 : 0);
  return end <= size ? end : 0;
}

static bool safe_ready() {
  const auto *safe = safe_mode::global_safe_mode_component;
  return safe != nullptr && safe->tiers_ready() && safe->is_safe_ready();
}

bool UpdateChain::fail_(const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(this->error_, sizeof(this->error_), format, args);
  va_end(args);
  return false;
}

bool UpdateChain::begin_() {
  if (this->step_ != ChainStep::IDLE)
    return this->manager_->refuse_("The firmware update runs already");
  if (this->checked_)
    return this->manager_->refuse_("Firmware update refused: an update file is being read");
#ifndef CONFIG_SPIRAM_XIP_FROM_PSRAM
  return this->manager_->refuse_("Firmware update refused: it needs execute_from_psram");
#endif
  this->error_[0] = '\0';
  this->write_tries_ = 0;
  this->switched_ = false;
  return true;
}

void UpdateChain::roots_read_() {
  this->roots_.clear();
  this->manager_->core_roots_([this](const char *name, const char *selected) {
    this->roots_.push_back(Root{name, selected});
  });
}

bool UpdateChain::start(const FirmwareOffer &offer) {
  if (!this->begin_())
    return false;
  if (this->image_touched_) {
    this->enter_safe_mode_();
    return true;
  }
  const size_t tail = std::strlen(IMAGE_FILE);
  if (offer.url.size() <= tail || offer.url.compare(offer.url.size() - tail, tail, IMAGE_FILE) != 0)
    return this->manager_->refuse_("Firmware update refused: unknown address of the build");
  if (!this->lock_.try_acquire())
    return this->manager_->refuse_("Firmware update refused: another update is being written");
  this->source_ = Source::ONLINE;
  this->offer_ = offer;
  this->base_ = offer.url.substr(0, offer.url.size() - tail);
  this->roots_read_();
  if (this->task_start_(ChainStep::CHECK))
    return true;
  this->lock_.release();
  return this->manager_->refuse_("Firmware update refused: no memory for its task");
}

bool UpdateChain::start_file(const std::string &path) {
  if (!this->begin_())
    return false;
  if (this->image_touched_) {
    this->enter_safe_mode_();
    return true;
  }
  if (!this->lock_.try_acquire())
    return this->manager_->refuse_("Firmware update refused: another update is being written");
  this->source_ = Source::FILE;
  this->path_ = path;
  this->roots_read_();
  this->step_ = ChainStep::CHECK;
  if (this->file_stat_()) {
    if (this->listener_)
      this->listener_(this->step_, 0, nullptr);
    return true;
  }
  this->step_ = ChainStep::IDLE;
  this->free_();
  this->lock_.release();
  return this->manager_->refuse_("%s", this->error_);
}

bool UpdateChain::check_file(const std::string &path, FileChecked &&done) {
  if (this->running() || this->checked_)
    return this->manager_->refuse_("%s", this->checked_ ? "An update file is being read"
                                                        : "The firmware update runs already");
  this->error_[0] = '\0';
  this->path_ = path;
  this->roots_read_();
  this->checked_ = std::move(done);
  if (this->file_stat_())
    return true;
  this->checked_ = nullptr;
  this->free_();
  return this->manager_->refuse_("%s", this->error_);
}

bool UpdateChain::task_start_(ChainStep step) {
  const ChainStep before = this->step_;
  this->step_ = step;
  this->reported_ = -1;
  this->loaded_ = 0;
  if (!this->task_run_()) {
    this->step_ = before;
    return false;
  }
  if (this->listener_)
    this->listener_(step, 0, nullptr);
  return true;
}

bool UpdateChain::task_run_() {
  return xTaskCreatePinnedToCore(UpdateChain::run_, "fw_update", 8192, this, 1, nullptr, LOOP_TASK_CORE) == pdPASS ||
         this->fail_("No memory for the update task");
}

void UpdateChain::run_(void *arg) {
  auto *chain = static_cast<UpdateChain *>(arg);
  const bool online = chain->source_ == Source::ONLINE;
  bool ok = false;
  if (chain->step_ == ChainStep::CHECK) {
    ok = online ? chain->check_() : chain->verify_();
  } else if (chain->step_ == ChainStep::LOAD) {
    ok = online ? chain->load_() : chain->verify_();
  } else {
    ok = chain->write_image_();
  }
  if (chain->http_ != nullptr)
    chain->http_->end();
  chain->http_.reset();
  PackageManager *self = chain->manager_;
  self->defer([self, chain, ok]() { chain->task_done_(ok); });
  vTaskDelete(nullptr);
}

void UpdateChain::task_done_(bool ok) {
  if (this->step_ == ChainStep::WRITE) {
    if (ok) {
      this->write_tries_ = 0;
      this->bundle_write_();
    } else if (++this->write_tries_ >= WRITE_TRIES || !this->task_start_(ChainStep::WRITE)) {
      this->finish_(false);
    }
  } else if (!ok) {
    this->finish_(false);
  } else if (this->step_ == ChainStep::CHECK) {
    if (this->lock_.try_acquire()) {
      this->enter_safe_mode_();
    } else {
      this->fail_("Another update is being written");
      this->finish_(false);
    }
  } else {
    this->write_start_();
  }
}

void UpdateChain::report_(float percent) {
  const auto whole = static_cast<int8_t>(percent);
  if (whole == this->reported_)
    return;
  this->reported_ = whole;
  PackageManager *self = this->manager_;
  self->defer([self, this, whole]() {
    if (this->listener_ && this->running())
      this->listener_(this->step_, whole, nullptr);
  });
}

bool UpdateChain::fetch_(const std::string &url, uint8_t *out, size_t size, const uint8_t *sha256) {
  const uint32_t before = this->loaded_;
  const float total = static_cast<float>(this->offer_.size) + this->tail_size_;
  for (uint8_t attempt = 0; attempt < FETCH_TRIES; attempt++) {
    this->loaded_ = before;
    if (this->http_ == nullptr || !this->http_->reopen(url.c_str()) || this->http_->status_code != 200) {
      if (this->http_ != nullptr)
        this->http_->end();
      this->http_ = this->manager_->http_->get(url);
    }
    bool ok = this->http_ != nullptr && this->http_->status_code == 200 && this->http_->content_length == size;
    for (size_t at = 0; ok && at < size; at += READ_PART) {
      const size_t part = std::min(READ_PART, size - at);
      ok = http_request::http_read_fully(this->http_.get(), out + at, part, READ_CHUNK,
                                         this->manager_->http_->get_timeout())
               .status == http_request::HttpReadStatus::OK;
      this->loaded_ += part;
      if (ok && this->step_ == ChainStep::LOAD)
        this->report_(this->loaded_ * 100.0f / total);
    }
    if (ok && sha256_is(out, size, sha256))
      return true;
    if (this->http_ != nullptr)
      this->http_->end();
    this->http_.reset();
  }
  return this->fail_("Not loaded: %s", url.c_str() + std::min(this->base_.size(), url.size()));
}

bool UpdateChain::plan_(const char *tree, size_t len, std::vector<uint16_t> &wanted,
                        std::vector<std::string_view> &names) {
  std::vector<std::string_view> depends;
  each_part(std::string_view(tree, len), '\n', [&](std::string_view line) {
    const size_t tab = line.find('\t');
    if (tab == 0)
      return;
    names.push_back(line.substr(0, tab));
    depends.push_back(tab != std::string_view::npos ? line.substr(tab + 1) : std::string_view{});
  });
  auto find = [&names](std::string_view name) {
    const auto at = std::find(names.begin(), names.end(), name);
    return at != names.end() ? static_cast<int>(at - names.begin()) : -1;
  };
  std::vector<uint8_t> need(names.size(), 0);
  std::vector<uint16_t> queue;
  auto take = [&need, &queue](int index) {
    if (index < 0 || need[index] != 0)
      return;
    need[index] = 1;
    queue.push_back(static_cast<uint16_t>(index));
  };
  for (const Root &root : this->roots_) {
    const int index = find(root.name);
    if (index < 0)
      return this->fail_("%s is not in the new build: install it from the install page", root.name.c_str());
    take(index);
  }
  auto take_group = [&](std::string_view group) {
    int first = -1;
    bool covered = false;
    each_part(group, '|', [&](std::string_view name) {
      const int index = find(name);
      covered = covered || (index >= 0 && need[index] != 0);
      first = first < 0 ? index : first;
    });
    if (!covered)
      take(first);
  };
  while (!queue.empty()) {
    const uint16_t index = queue.back();
    queue.pop_back();
    const size_t mark = depends[index].find(';');
    each_part(depends[index].substr(0, mark), ',', take_group);
    const auto root = std::find_if(this->roots_.begin(), this->roots_.end(),
                                   [&](const Root &r) { return names[index] == r.name; });
    if (root == this->roots_.end() || mark == std::string_view::npos)
      continue;
    const std::string_view soft = depends[index].substr(mark + 1);
    each_part(soft.substr(0, soft.find(';')), ',', [&](std::string_view group) {
      bool on = false;
      each_part(root->selected, ',', [&](std::string_view known) {
        each_part(known, '|', [&](std::string_view chosen) {
          each_part(group, '|', [&](std::string_view name) { on = on || name == chosen; });
        });
      });
      if (on)
        take_group(group);
    });
  }
  for (size_t i = 0; i < names.size(); i++) {
    if (need[i] != 0)
      wanted.push_back(static_cast<uint16_t>(i));
  }
  return true;
}

bool UpdateChain::check_() {
  this->http_ = this->manager_->http_->get(this->base_ + "build-info.json");
  const size_t size = this->http_ != nullptr && this->http_->status_code == 200 ? this->http_->content_length : 0;
  uint8_t *info = size > 0 && size <= INFO_MAX ? psram().allocate(size) : nullptr;
  if (info == nullptr)
    return this->fail_("The build's file list is not available");
  bool ok = http_request::http_read_fully(this->http_.get(), info, size, READ_CHUNK,
                                          this->manager_->http_->get_timeout())
                .status == http_request::HttpReadStatus::OK;
  ok = ok && json::parse_json(info, size, [this](JsonObject root) -> bool { return this->files_plan_(root); });
  psram().deallocate(info, size);
  if (!ok)
    return this->error_[0] != '\0' ? false : this->fail_("The build's file list is not readable");
  this->tail_size_ =
      this->file_count_ != 0 ? whole_sectors(this->tree_size_) + whole_sectors(this->bundle_size_) : 0;
  if (this->tail_size_ != 0 && this->tail_size_ + FIRST_REGION_SECTOR * STORE_SECTOR > this->manager_->store_.size())
    return this->fail_("The new corepackages do not fit the packages partition");
  ESP_LOGI(TAG, "Firmware %08" PRIx32 ": %u corepackages, %" PRIu32 " KB to load", this->offer_.id,
           static_cast<unsigned>(this->file_count_), (this->offer_.size + this->tail_size_) / 1024);
  return true;
}

bool UpdateChain::files_plan_(JsonObject root) {
  JsonObject range = root["chip_revision"];
  if (!chip_fits(range["min"] | UINT16_MAX, range["max"] | 0))
    return this->fail_("The build is for another chip revision");
  JsonObject files = root["files"];
  uint32_t bytes = 0;
  uint8_t sha[32];
  if (!file_read(files, IMAGE_FILE, bytes, sha) || bytes != this->offer_.size ||
      std::memcmp(sha, this->offer_.sha256, sizeof(sha)) != 0)
    return this->fail_("The build's files do not match the offer");
  if (bytes > esp_ota_get_running_partition()->size)
    return this->fail_("The new firmware does not fit its partition");
  if (!file_read(files, TABLE_FILE, bytes, sha) || bytes != ESP_PARTITION_TABLE_MAX_LEN || !table_is(sha))
    return this->fail_("The new firmware has another partition table: install it from the install page");
  this->names_.clear();
  this->file_count_ = 0;
  if (this->roots_.empty())
    return true;
  if (!file_read(files, TREE_FILE, this->tree_size_, this->tree_sha256_))
    return this->fail_("The build has no dependency tree");
  uint8_t *tree = psram().allocate(this->tree_size_);
  if (tree == nullptr)
    return this->fail_("No PSRAM for the dependency tree");
  std::vector<uint16_t> wanted;
  std::vector<std::string_view> names;
  bool ok = this->fetch_(this->base_ + TREE_FILE, tree, this->tree_size_, this->tree_sha256_) &&
            this->plan_(reinterpret_cast<const char *>(tree), this->tree_size_, wanted, names);
  if (ok) {
    this->files_ = RAMAllocator<File>(RAMAllocator<File>::ALLOC_EXTERNAL).allocate(wanted.size());
    ok = this->files_ != nullptr || this->fail_("No PSRAM for the file list");
  }
  for (size_t i = 0; ok && i < wanted.size(); i++) {
    File &file = this->files_[this->file_count_++];
    file = File{};
    const std::string_view name = names[wanted[i]];
    std::memcpy(file.name, name.data(), std::min(name.size(), sizeof(file.name) - 1));
    this->names_.append(i > 0 ? "," : "").append(file.name);
  }
  psram().deallocate(tree, this->tree_size_);
  return ok && this->files_find_(files);
}

bool UpdateChain::files_find_(JsonObject files) {
  const size_t dir = std::strlen(PACKAGES_DIR);
  for (JsonPair pair : files) {
    const std::string_view path = pair.key().c_str();
    const size_t mark = path.find('_', dir);
    if (!path.starts_with(PACKAGES_DIR) || !path.ends_with(".ipk") || mark == std::string_view::npos ||
        mark - dir >= sizeof(File::name) || path.size() >= sizeof(File::path))
      continue;
    char name[sizeof(File::name)]{};
    path.copy(name, mark - dir, dir);
    std::replace(name, name + (mark - dir), '-', '_');
    for (uint16_t i = 0; i < this->file_count_; i++) {
      File &file = this->files_[i];
      if (file.size != 0 || std::strcmp(file.name, name) != 0)
        continue;
      if (file_read(files, pair.key().c_str(), file.size, file.sha256))
        path.copy(file.path, path.size());
      break;
    }
  }
  this->bundle_size_ = 0;
  this->disk_size_ = 0;
  for (uint16_t i = 0; i < this->file_count_; i++) {
    const File &file = this->files_[i];
    if (file.path[0] == '\0')
      return this->fail_("%s: the new build has no package file", file.name);
    this->bundle_size_ += ENTRY_HEAD + file.size;
    this->disk_size_ += (file.size + RAMDISK_BLOCK - 1) / RAMDISK_BLOCK * RAMDISK_BLOCK + RAMDISK_BLOCK;
  }
  return true;
}

void UpdateChain::enter_safe_mode_() {
  auto *safe = safe_mode::global_safe_mode_component;
  this->step_ = ChainStep::SAFE_MODE;
  if (this->listener_)
    this->listener_(this->step_, 0, nullptr);
  if (safe == nullptr) {
    this->fail_("No safe mode");
    this->finish_(false);
    return;
  }
  if (!this->safe_hooked_) {
    this->safe_hooked_ = true;
    safe->add_on_safe_ready_callback([this]() {
      if (this->step_ == ChainStep::SAFE_MODE)
        this->load_start_();
    });
  }
  this->switched_ = safe->get_target_level() == safe_mode::LEVEL_NORMAL;
  if (!safe_ready() && !safe->switch_to_safe_mode()) {
    this->switched_ = false;
    this->fail_("%s", safe->get_refusal());
    this->finish_(false);
  } else if (this->step_ == ChainStep::SAFE_MODE && safe_ready()) {
    this->load_start_();
  }
}

void UpdateChain::load_start_() {
  if (!this->image_touched_ && this->source_ == Source::FILE) {
    this->file_load_();
  } else if (!this->image_touched_ && this->source_ == Source::STREAM) {
    this->step_ = ChainStep::LOAD;
    this->write_start_();
  } else if (!this->task_start_(this->image_touched_ ? ChainStep::WRITE : ChainStep::LOAD)) {
    this->finish_(false);
  }
}

void UpdateChain::tier_started() {
  if (this->step_ != ChainStep::SAFE_MODE)
    return;
  if (safe_ready()) {
    this->load_start_();
  } else if (!safe_mode::global_safe_mode_active) {
    this->fail_("Safe mode was left");
    this->finish_(false);
  }
}

bool UpdateChain::image_ok_() const {
  const uint8_t *image = this->image_;
  uint8_t checksum = 0xEF;
  const size_t length = image_length(image, this->offer_.size, &checksum);
  esp_image_header_t head;
  esp_image_header_t own;
  if (length == 0 || esp_partition_read(esp_ota_get_running_partition(), 0, &own, sizeof(own)) != ESP_OK)
    return false;
  std::memcpy(&head, image, sizeof(head));
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  if (head.chip_id != own.chip_id || head.min_chip_rev_full > chip.revision)
    return false;
  const size_t end = head.hash_appended != 0 ? length - 32 : length;
  if (image[end - 1] != checksum)
    return false;
  return head.hash_appended == 0 || sha256_is(image, end, image + end);
}

bool UpdateChain::blocks_alloc_() {
  this->image_ = psram().allocate(this->offer_.size);
  if (this->tail_size_ != 0)
    this->tail_ = psram().allocate(this->tail_size_);
  if (this->image_ == nullptr || (this->tail_size_ != 0 && this->tail_ == nullptr))
    return this->fail_("Not enough free PSRAM for the update");
  return true;
}

bool UpdateChain::verify_() {
  if (!sha256_is(this->image_, this->offer_.size, this->offer_.sha256) ||
      (this->tail_size_ != 0 && !sha256_is(this->tail_, this->tail_size_, this->tail_sha256_)))
    return this->fail_("The update file is damaged");
  if (image_length(this->image_, this->offer_.size) != this->offer_.size || !this->image_ok_())
    return this->fail_("The new firmware image is damaged or for another chip");
  std::vector<uint16_t> wanted;
  std::vector<std::string_view> names;
  std::vector<std::string_view> listed;
  if (this->tail_size_ != 0 &&
      !this->plan_(reinterpret_cast<const char *>(this->tail_), this->tree_size_, wanted, names))
    return false;
  each_part(this->names_, ',', [&listed](std::string_view name) { listed.push_back(name); });
  bool same = listed.size() == wanted.size();
  for (size_t i = 0; same && i < wanted.size(); i++)
    same = std::find(listed.begin(), listed.end(), names[wanted[i]]) != listed.end();
  return same || this->fail_("The corepackages in the file are not the ones this board needs: create a new file");
}

bool UpdateChain::file_stat_() {
  this->head_ = UpdateFileHead{};
  this->names_.clear();
  this->file_size_ = 0;
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                 ? storage::global_storage_registry->resolve_path(this->path_.c_str(), &rel)
                                 : nullptr;
  if (ps == nullptr || rel == nullptr || storage::global_storage_worker == nullptr)
    return this->fail_("The storage of the file is not available");
  RAMAllocator<storage::FileStat> stats(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL);
  storage::FileStat *stat = stats.allocate(1);
  if (stat == nullptr)
    return this->fail_("No PSRAM to read the file");
  *stat = storage::FileStat{};
  const std::string name = rel;
  const storage::StorageError err = storage::global_storage_worker->async_stat(
      ps, name.c_str(), stat, [this, stat](storage::StorageError e) {
        const uint64_t size = e == storage::StorageError::STORAGE_ERROR_OK && !stat->is_dir ? stat->size : 0;
        RAMAllocator<storage::FileStat>(RAMAllocator<storage::FileStat>::ALLOC_EXTERNAL).deallocate(stat, 1);
        this->file_size_ = size <= UINT32_MAX ? static_cast<uint32_t>(size) : 0;
        if (size == 0) {
          this->file_failed_();
        } else if (this->file_size_ <= sizeof(UpdateFileHead) + sizeof(UpdateFileFooter)) {
          this->fail_("%s", ota::NOT_UPDATE_FILE);
          this->file_checked_(false);
        } else if (!this->file_open_()) {
          this->file_checked_(false);
        }
      });
  if (err == storage::StorageError::STORAGE_ERROR_OK)
    return true;
  stats.deallocate(stat, 1);
  return this->fail_("The file is not readable: %s", storage::error_to_string(err));
}

bool UpdateChain::file_open_() {
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->path_.c_str(), &rel);
  if (ps == nullptr || rel == nullptr)
    return this->fail_("The storage of the file is not available");
  const storage::StorageError err =
      storage::global_storage_worker->begin_read(ps, rel, &this->file_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          this->file_failed_();
        } else if (this->step_ != ChainStep::LOAD) {
          this->file_head_();
        } else {
          this->file_part_(0, this->image_, this->offer_.size, [this]() { this->file_tail_(); });
        }
      });
  this->file_opened_ = err == storage::StorageError::STORAGE_ERROR_OK;
  return this->file_opened_ || this->fail_("The file is not readable: %s", storage::error_to_string(err));
}

void UpdateChain::file_tail_() {
  auto loaded = [this]() {
    this->file_close_([this]() {
      if (!this->task_run_())
        this->finish_(false);
    });
  };
  if (this->tail_size_ == 0) {
    loaded();
  } else {
    this->file_part_(this->offer_.size + static_cast<uint32_t>(update_file_front(this->head_)), this->tail_,
                     this->tail_size_, loaded);
  }
}

void UpdateChain::file_part_(uint32_t at, uint8_t *out, size_t size, std::function<void()> &&next) {
  this->read_out_ = out;
  this->read_left_ = size;
  this->read_next_ = std::move(next);
  const storage::StorageError err = storage::global_storage_worker->seek(
      this->file_, at, storage::SeekMode::SEEK_MODE_SET, [this](storage::StorageError e) {
        if (e == storage::StorageError::STORAGE_ERROR_OK) {
          this->file_read_();
        } else {
          this->file_failed_();
        }
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->file_failed_();
}

void UpdateChain::file_read_() {
  this->read_got_ = 0;
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->file_, this->read_out_, this->read_left_, &this->read_got_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK || this->read_got_ == 0) {
          this->file_failed_();
          return;
        }
        this->read_out_ += this->read_got_;
        this->read_left_ -= this->read_got_;
        if (this->step_ == ChainStep::LOAD) {
          this->loaded_ += this->read_got_;
          this->report_(this->loaded_ * 100.0f / (static_cast<float>(this->offer_.size) + this->tail_size_));
        }
        // A network storage may give less than asked for
        if (this->read_left_ != 0) {
          this->file_read_();
          return;
        }
        const std::function<void()> next = std::exchange(this->read_next_, nullptr);
        next();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->file_failed_();
}

void UpdateChain::file_head_() {
  const uint32_t end = this->file_size_ - sizeof(UpdateFileFooter);
  this->file_part_(end, reinterpret_cast<uint8_t *>(&this->footer_), sizeof(this->footer_), [this, end]() {
    if (this->footer_.magic != UPDATE_FILE_END_MAGIC || this->footer_.head > end - sizeof(UpdateFileHead)) {
      this->fail_("%s", ota::NOT_UPDATE_FILE);
      this->file_checked_(false);
      return;
    }
    this->file_part_(this->footer_.head, reinterpret_cast<uint8_t *>(&this->head_), sizeof(this->head_), [this]() {
      if (!this->head_ok_(this->file_size_ - this->footer_.head)) {
        this->file_checked_(false);
      } else if (this->head_.names_size == 0) {
        this->file_checked_(this->file_ok_());
      } else {
        this->names_.resize(this->head_.names_size);
        this->file_part_(this->footer_.head + sizeof(UpdateFileHead), reinterpret_cast<uint8_t *>(this->names_.data()),
                         this->names_.size(), [this]() { this->file_checked_(this->file_ok_()); });
      }
    });
  });
}

void UpdateChain::file_failed_() {
  this->fail_("The file is not readable");
  if (this->step_ == ChainStep::LOAD) {
    this->file_close_([this]() { this->finish_(false); });
  } else {
    this->head_ = UpdateFileHead{};
    this->file_checked_(false);
  }
}

void UpdateChain::file_close_(std::function<void()> &&next) {
  auto done = std::make_shared<std::function<void()>>(std::move(next));
  if (!std::exchange(this->file_opened_, false) ||
      storage::global_storage_worker->end_read(this->file_, [done](storage::StorageError) { (*done)(); }) !=
          storage::StorageError::STORAGE_ERROR_OK)
    (*done)();
}

void UpdateChain::file_checked_(bool ok) {
  this->file_close_([this, ok]() {
    if (!this->checked_) {
      if (ok) {
        this->head_take_();
        this->enter_safe_mode_();
      } else {
        this->finish_(false);
      }
      return;
    }
    FirmwareFile file;
    file.path = this->path_;
    file.size = this->file_size_;
    if (this->head_.magic == UPDATE_FILE_MAGIC) {
      file.id = this->head_.firmware_id;
      file.revision_min = this->head_.revision_min;
      file.revision_max = this->head_.revision_max;
      each_part(this->names_, ',', [&file](std::string_view) { file.packages++; });
    }
    if (!ok)
      file.problem = this->error_;
    const FileChecked done = std::exchange(this->checked_, nullptr);
    this->free_();
    done(std::move(file));
  });
}

void UpdateChain::file_load_() {
  this->step_ = ChainStep::LOAD;
  this->reported_ = -1;
  this->loaded_ = 0;
  if (this->listener_)
    this->listener_(this->step_, 0, nullptr);
  if (!this->blocks_alloc_() || !this->file_open_())
    this->finish_(false);
}

bool UpdateChain::head_ok_(uint64_t block_size) {
  if (this->head_.magic == UPDATE_FILE_MAGIC && this->head_.version != UPDATE_FILE_VERSION) {
    this->fail_("The update file has another format: create a new one with the web flasher");
  } else if (!update_file_fits(this->head_, block_size) || this->head_.image_size != this->footer_.head) {
    this->fail_("%s", ota::NOT_UPDATE_FILE);
  } else if (this->head_.names_size > CORE_NAMES_MAX) {
    this->fail_("The update file names too many corepackages");
  } else {
    return true;
  }
  this->head_ = UpdateFileHead{};
  return false;
}

bool UpdateChain::file_ok_() {
  if (!chip_fits(this->head_.revision_min, this->head_.revision_max))
    return this->fail_("The file is for another chip revision");
  if (this->head_.image_size > esp_ota_get_running_partition()->size)
    return this->fail_("The new firmware does not fit its partition");
  if (!table_is(this->head_.table_sha256))
    return this->fail_("The new firmware has another partition table: install it from the install page");
  const uint64_t tail = update_file_tail(this->head_);
  if (tail != 0 && tail + FIRST_REGION_SECTOR * STORE_SECTOR > this->manager_->store_.size())
    return this->fail_("The new corepackages do not fit the packages partition");
  for (const Root &root : this->roots_) {
    bool found = false;
    each_part(this->names_, ',', [&](std::string_view name) { found = found || name == root.name; });
    if (!found)
      return this->fail_("The file is for another board or display: %s is missing", root.name.c_str());
  }
  return true;
}

void UpdateChain::head_take_() {
  this->offer_ = FirmwareOffer{};
  this->offer_.id = this->head_.firmware_id;
  this->offer_.revision_min = this->head_.revision_min;
  this->offer_.revision_max = this->head_.revision_max;
  this->offer_.size = this->head_.image_size;
  std::memcpy(this->offer_.sha256, this->head_.image_sha256, sizeof(this->offer_.sha256));
  this->tree_size_ = this->head_.tree_size;
  this->bundle_size_ = this->head_.bundle_size;
  this->disk_size_ = this->head_.disk_size;
  this->tail_size_ = static_cast<uint32_t>(update_file_tail(this->head_));
  std::memcpy(this->tail_sha256_, this->head_.tail_sha256, sizeof(this->tail_sha256_));
}

bool UpdateChain::move_start() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  if (running == nullptr || running->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN ||
      running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MAX ||
      esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "packages") != nullptr)
    return false;
  ESP_LOGI(TAG, "Foreign partition table: moving to the own one");
  this->step_ = ChainStep::LOAD;
  if (xTaskCreatePinnedToCore(UpdateChain::move_, "fw_move", 8192, this, 1, nullptr, LOOP_TASK_CORE) == pdPASS)
    return true;
  this->step_ = ChainStep::IDLE;
  return false;
}

void UpdateChain::move_(void *arg) {
  auto *chain = static_cast<UpdateChain *>(arg);
  if (!chain->move_read_()) {
    ESP_LOGE(TAG, "Not moved: %s", chain->error_);
    const esp_partition_t *before = esp_ota_get_next_update_partition(nullptr);
    if (before != nullptr && before != esp_ota_get_running_partition() &&
        esp_ota_set_boot_partition(before) == ESP_OK) {
      ESP_LOGW(TAG, "Back to the firmware that was here before");
      esp_restart();
    }
  } else {
    for (uint8_t attempt = 0; attempt < WRITE_TRIES; attempt++) {
      if (chain->move_write_()) {
        ESP_LOGI(TAG, "Moved, restarting");
        esp_restart();
      }
      ESP_LOGE(TAG, "Moving: %s", chain->error_);
    }
  }
  chain->free_();
  chain->step_ = ChainStep::IDLE;
  vTaskDelete(nullptr);
}

bool UpdateChain::move_read_() {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_pos_t position = {.offset = running->address, .size = running->size};
  esp_image_metadata_t own{};
  if (esp_image_get_metadata(&position, &own) != ESP_OK || own.image_len > running->size ||
      running->size - own.image_len < sizeof(this->head_) ||
      esp_partition_read(running, own.image_len, &this->head_, sizeof(this->head_)) != ESP_OK)
    return this->fail_("The own image is not readable");
  this->footer_.head = own.image_len;
  const uint64_t block = update_file_block(this->head_);
  if (this->head_.magic != UPDATE_FILE_MAGIC || block > running->size - own.image_len)
    return this->fail_("%s", ota::NOT_UPDATE_FILE);
  if (!this->head_ok_(block))
    return false;
  if (this->head_.names_size == 0)
    return this->fail_("The file has no corepackages");
  if (!chip_fits(this->head_.revision_min, this->head_.revision_max))
    return this->fail_("The file is for another chip revision");
  const size_t size = own.image_len + static_cast<size_t>(block);
  uint8_t *file = psram().allocate(size);
  if (file == nullptr)
    return this->fail_("Not enough free PSRAM for the move");
  this->stream_ = file;
  this->file_size_ = size;
  this->image_ = file;
  this->tail_ = file + own.image_len + update_file_front(this->head_);
  if (esp_partition_read(running, 0, file, size) != ESP_OK)
    return this->fail_("The own partition is not readable");
  std::memcpy(&this->footer_, file + size - sizeof(this->footer_), sizeof(this->footer_));
  if (this->footer_.magic != UPDATE_FILE_END_MAGIC || this->footer_.head != own.image_len)
    return this->fail_("%s", ota::NOT_UPDATE_FILE);
  this->head_take_();
  const uint8_t *names = file + own.image_len + sizeof(UpdateFileHead);
  this->names_.assign(reinterpret_cast<const char *>(names), this->head_.names_size);
  each_part(this->names_, ',', [this](std::string_view name) { this->roots_.push_back(Root{std::string(name), ""}); });
  this->setup_ = names + this->head_.names_size;
  if (!sha256_is(this->setup_, this->head_.setup_size, this->head_.setup_sha256) || !this->verify_())
    return this->error_[0] != '\0' ? false : this->fail_("The settings in the file are damaged");
  return this->table_read_(this->setup_ + this->head_.setup_size);
}

bool UpdateChain::table_read_(const uint8_t *table) {
  int count = 0;
  this->table_ = reinterpret_cast<esp_partition_info_t *>(psram().allocate(UPDATE_FILE_TABLE));
  if (this->table_ == nullptr)
    return this->fail_("Not enough free PSRAM for the move");
  std::memcpy(this->table_, table, UPDATE_FILE_TABLE);
  if (!sha256_is(table, UPDATE_FILE_TABLE, this->head_.table_sha256) ||
      esp_partition_table_verify(this->table_, true, &count) != ESP_OK)
    return this->fail_("The partition table in the file is not usable here");
  for (int i = 0; i < count; i++) {
    const esp_partition_info_t &part = this->table_[i];
    if (part.type == ESP_PARTITION_TYPE_APP && part.subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) {
      this->parts_.app = part.pos;
    } else if (part.type == ESP_PARTITION_TYPE_DATA && part.subtype == ESP_PARTITION_SUBTYPE_DATA_NVS) {
      this->parts_.nvs = part.pos;
    } else if (part.type == ESP_PARTITION_TYPE_DATA && part.subtype == ESP_PARTITION_SUBTYPE_DATA_COREDUMP) {
      this->parts_.coredump = part.pos;
    } else if (std::strncmp(reinterpret_cast<const char *>(part.label), "packages", sizeof(part.label)) == 0) {
      this->parts_.packages = part.pos;
    }
  }
  if (this->parts_.app.size < this->offer_.size || this->parts_.nvs.size == 0 ||
      this->parts_.packages.size < this->tail_size_ + FIRST_REGION_SECTOR * STORE_SECTOR)
    return this->fail_("The file does not fit its partition table");
  return true;
}

bool UpdateChain::move_write_() {
  const Parts &parts = this->parts_;
  if (!this->table_written_) {
    esp_image_metadata_t written{};
    ESP_LOGW(TAG, "Writing firmware, corepackages and partition table");
    const uint32_t tail = parts.packages.offset + parts.packages.size - this->tail_size_;
    const bool in_place = esp_ota_get_running_partition()->address == parts.app.offset;
    if ((!in_place && !ota::write_flash(parts.app.offset, this->image_, this->offer_.size, this->offer_.size)) ||
        !ota::write_flash(parts.nvs.offset, nullptr, 0, parts.nvs.size) ||
        !ota::write_flash(parts.packages.offset, nullptr, 0, FIRST_REGION_SECTOR * STORE_SECTOR) ||
        !ota::write_flash(tail, this->tail_, this->tail_size_, this->tail_size_) ||
        !ota::write_flash(parts.coredump.offset, nullptr, 0, parts.coredump.size) ||
        esp_image_verify(ESP_IMAGE_VERIFY, &parts.app, &written) != ESP_OK)
      return this->fail_("Writing the flash failed");
    if (!ota::write_flash(ESP_PARTITION_TABLE_OFFSET, reinterpret_cast<const uint8_t *>(this->table_),
                          UPDATE_FILE_TABLE, UPDATE_FILE_TABLE) ||
        !table_is(this->head_.table_sha256))
      return this->fail_("Writing the partition table failed");
    this->table_written_ = true;
  }
  nvs_flash_deinit();
  esp_partition_unload_all();
  if (nvs_flash_init() != ESP_OK ||
      !this->manager_->setup_save_(reinterpret_cast<const char *>(this->setup_), this->head_.setup_size) ||
      !this->note_write_())
    return this->fail_("Writing the settings failed");
  return true;
}

bool UpdateChain::update_path(const std::string &path) { return this->manager_->firmware_update_file(path); }

const char *UpdateChain::update_error() const { return this->manager_->last_error(); }

ota::OTAResponseTypes UpdateChain::update_stream(ota::PsramBlock &&file, size_t size) {
  if (this->image_touched_ || !this->manager_->update_ready_() || !this->begin_())
    return ota::OTA_RESPONSE_ERROR_UPDATE_BUSY;
  const size_t image = image_length(file.get(), size);
  bool ok = image != 0 && size - image >= sizeof(UpdateFileHead) + sizeof(UpdateFileFooter);
  if (ok) {
    std::memcpy(&this->head_, file.get() + image, sizeof(this->head_));
    std::memcpy(&this->footer_, file.get() + size - sizeof(this->footer_), sizeof(this->footer_));
    ok = this->footer_.magic == UPDATE_FILE_END_MAGIC && this->footer_.head == image && this->head_ok_(size - image);
  }
  if (!ok) {
    this->manager_->refuse_("%s", this->error_[0] != '\0' ? this->error_ : ota::NOT_UPDATE_FILE);
    return ota::OTA_RESPONSE_ERROR_UPDATE_FILE;
  }
  uint8_t *names = file.get() + image + sizeof(UpdateFileHead);
  this->names_.assign(reinterpret_cast<const char *>(names), this->head_.names_size);
  this->roots_read_();
  if (this->file_ok_()) {
    this->source_ = Source::STREAM;
    this->file_size_ = size;
    this->head_take_();
    this->stream_ = file.release();
    this->image_ = this->stream_;
    this->tail_ = this->tail_size_ != 0 ? this->stream_ + image + update_file_front(this->head_) : nullptr;
    // The caller holds the update lock until it is done, task_done_() takes it
    if (this->task_start_(ChainStep::CHECK)) {
      App.set_reboot_locked(true);
      return ota::OTA_RESPONSE_OK;
    }
  }
  this->free_();
  this->manager_->refuse_("%s", this->error_);
  return ota::OTA_RESPONSE_ERROR_UPDATE_FILE;
}

bool UpdateChain::load_() {
  if (!this->blocks_alloc_())
    return false;
  if (!this->fetch_(this->offer_.url, this->image_, this->offer_.size, this->offer_.sha256))
    return false;
  if (!this->image_ok_())
    return this->fail_("The new firmware image is damaged or for another chip");
  if (this->tail_size_ == 0)
    return true;
  std::memset(this->tail_, 0xFF, this->tail_size_);
  if (!this->fetch_(this->base_ + TREE_FILE, this->tail_, this->tree_size_, this->tree_sha256_))
    return false;
  uint8_t *out = this->tail_ + whole_sectors(this->tree_size_);
  for (uint16_t i = 0; i < this->file_count_; i++) {
    const File &file = this->files_[i];
    std::memcpy(out, file.name, sizeof(file.name));
    std::memcpy(out + sizeof(file.name), &file.size, sizeof(file.size));
    out += ENTRY_HEAD;
    if (!this->fetch_(this->base_ + file.path, out, file.size, file.sha256))
      return false;
    out += file.size;
  }
  sha256::SHA256 sha;
  sha.init();
  sha.add(this->tail_, this->tail_size_);
  sha.calculate();
  sha.get_bytes(this->tail_sha256_);
  return true;
}

void UpdateChain::write_start_() {
  if (!safe_ready() || this->manager_->busy_()) {
    this->fail_("%s", safe_ready() ? "The package manager is busy" : "Safe mode was left");
    this->finish_(false);
    return;
  }
  App.set_reboot_locked(true);
  this->manager_->store_.keep_tail(this->tail_size_);
  this->manager_->restore_for_update_([this](bool ok) {
    if (ok && !safe_ready()) {
      this->fail_("Safe mode was left");
    } else if (ok && this->note_write_() && this->task_start_(ChainStep::WRITE)) {
      return;
    }
    if (this->error_[0] == '\0')
      this->fail_("The update's note was not saved");
    this->manager_->restore_update_undo_();
    this->manager_->store_.keep_tail(0);
    App.set_reboot_locked(false);
    this->finish_(false);
  });
}

bool UpdateChain::note_write_() {
  if (this->names_.empty())
    return true;
  FirstStartNote note{FIRST_START_MAGIC, this->offer_.id, this->tree_size_, this->bundle_size_, this->disk_size_, {}};
  std::memcpy(note.sha256, this->tail_sha256_, sizeof(note.sha256));
  return this->manager_->first_start_note_(note, this->names_);
}

bool UpdateChain::write_image_() {
  this->image_touched_ = true;
  const ota::OTAResponseTypes result = ota::write_running_app(
      this->image_, this->offer_.size,
      [](void *context, float percent) { static_cast<UpdateChain *>(context)->report_(percent * 0.6f); }, this);
  return result == ota::OTA_RESPONSE_OK || this->fail_("Writing the firmware failed (0x%02X)", result);
}

void UpdateChain::bundle_write_() {
  if (this->tail_size_ == 0) {
    this->finish_(true);
    return;
  }
  storage::RawStorage *raw = this->manager_->store_.raw();
  const uint64_t at = this->manager_->store_.size() - this->tail_size_;
  const storage::StorageError err = storage::global_storage_worker->async_raw_erase(
      raw, at, this->tail_size_, [this, raw, at](storage::StorageError e) {
        this->report_(80);
        if (e == storage::StorageError::STORAGE_ERROR_OK)
          e = storage::global_storage_worker->async_raw_write_buffer(
              raw, at, this->tail_, this->tail_size_, false,
              [this](storage::StorageError w) { this->bundle_written_(w == storage::StorageError::STORAGE_ERROR_OK); });
        if (e != storage::StorageError::STORAGE_ERROR_OK)
          this->bundle_written_(false);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->bundle_written_(false);
}

void UpdateChain::bundle_written_(bool ok) {
  if (ok) {
    this->finish_(true);
  } else if (++this->write_tries_ < WRITE_TRIES) {
    this->bundle_write_();
  } else {
    this->fail_("Writing the corepackages failed");
    this->finish_(false);
  }
}

void UpdateChain::finish_(bool ok) {
  if (ok) {
    this->step_ = ChainStep::RESTART;
    ESP_LOGI(TAG, "Firmware %08" PRIx32 " written, restarting", this->offer_.id);
    if (this->listener_)
      this->listener_(this->step_, 100, nullptr);
    App.set_reboot_locked(false);
    App.safe_reboot();
    return;
  }
  const bool leave =
      this->switched_ && (this->step_ == ChainStep::SAFE_MODE || this->step_ == ChainStep::LOAD);
  this->switched_ = false;
  if (this->error_[0] == '\0')
    this->fail_("No memory for the update");
  this->step_ = ChainStep::IDLE;
  this->manager_->refuse_("Firmware update stopped: %s", this->error_);
  // Both blocks stay for the next try, the old firmware is gone
  if (!this->image_touched_) {
    this->free_();
    if (this->lock_.is_held() || !ota::UpdateLock::any_held())
      App.set_reboot_locked(false);
    this->lock_.release();
  }
  if (this->listener_)
    this->listener_(ChainStep::IDLE, 0, this->error_);
  if (leave)
    safe_mode::global_safe_mode_component->go_normal();
}

void UpdateChain::free_() {
  if (this->stream_ != nullptr) {
    psram().deallocate(this->stream_, this->file_size_);
    this->stream_ = nullptr;
    this->image_ = nullptr;
    this->tail_ = nullptr;
  }
  if (this->image_ != nullptr)
    psram().deallocate(this->image_, this->offer_.size);
  if (this->tail_ != nullptr)
    psram().deallocate(this->tail_, this->tail_size_);
  if (this->files_ != nullptr)
    RAMAllocator<File>(RAMAllocator<File>::ALLOC_EXTERNAL).deallocate(this->files_, this->file_count_);
  if (this->table_ != nullptr)
    psram().deallocate(reinterpret_cast<uint8_t *>(this->table_), UPDATE_FILE_TABLE);
  this->table_ = nullptr;
  this->setup_ = nullptr;
  this->image_ = nullptr;
  this->tail_ = nullptr;
  this->files_ = nullptr;
  this->file_count_ = 0;
  this->roots_ = {};
  this->names_ = {};
  this->path_ = {};
}

}

#endif
