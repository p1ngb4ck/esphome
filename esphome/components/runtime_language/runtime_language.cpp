#include "runtime_language.h"

#ifdef USE_RUNTIME_LANGUAGE

#include "esphome/core/log.h"
#include "esphome/components/json/json_util.h"
#ifdef USE_STORAGE_TRANSFER_BUFFER
#include "esphome/components/storage/transfer_buffer.h"
#endif
#ifdef USE_ESP32_PREFERENCES_STORAGE
#include "esphome/components/preferences/preferences_store.h"
#else
#include "esphome/components/binary_storage/nvs_store.h"
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <esp_heap_caps.h>
#include <esp_rom_crc.h>

namespace esphome::runtime_language {

static const char *const TAG = "runtime_language";
static constexpr size_t TEMPLATE_CHUNK = 16 * 1024;
static const char *const LANGUAGE_SUFFIX = ".yaml";
static const char *const COMMAND_LOAD = "language_load";
static const char *const COMMAND_LOAD_ARG = "path";
static const char *const COMMAND_LOAD_NVS = "nvs";
static const char *const NEW_SUFFIX = ".new";
static const char *const NOT_KEPT = "not kept for the next start";
static const char *const NO_FOLDER = "the storage of the language folder is not there";

// Two of these texts with their end marks fill one NVS page.
static constexpr size_t PART_TEXT = 1983;
static constexpr size_t PART_SLOT = PART_TEXT + 1;
static constexpr size_t PART_KEY = 8;
static const char *const KEPT_NS = "language";
static const char *const KEPT_META = "meta";
static constexpr char KEPT_SLOT_A = 'a';
static constexpr char KEPT_SLOT_B = 'b';

using storage::StorageError;

RuntimeLanguage *global_runtime_language = nullptr;

struct SavedPath {
  char path[PATH_MAX_LEN];
};

#ifdef USE_LVGL
struct Binding {
  lv_obj_t *label;
  uint16_t key;
  bool copy;
};

static std::vector<Binding, RAMAllocator<Binding>> &bindings() {
  static std::vector<Binding, RAMAllocator<Binding>> list{RAMAllocator<Binding>(RAMAllocator<Binding>::ALLOC_EXTERNAL)};
  return list;
}

static void unbind_label(void *, void *label, void *) {
  auto &list = bindings();
  list.erase(std::remove_if(list.begin(), list.end(), [label](const Binding &b) { return b.label == label; }), list.end());
}

static const char *loaded_text(uint16_t key) {
  return global_runtime_language != nullptr ? global_runtime_language->loaded_text(key) : nullptr;
}

void bind_label(lv_obj_t *label, uint16_t key) {
  bindings().push_back(Binding{label, key, false});
  note_registration(unbind_label, nullptr, label, nullptr);
  if (const char *text = loaded_text(key))
    lv_label_set_text_static(label, text);
}

void bind_label_copy(lv_obj_t *label, uint16_t key) {
  bindings().push_back(Binding{label, key, true});
  note_registration(unbind_label, nullptr, label, nullptr);
  if (const char *text = loaded_text(key))
    lv_label_set_text(label, text);
}

void label_deleted(lv_event_t *event) {
  void *label = lv_event_get_current_target(event);
  undo_registration_scope(label);
  unbind_label(nullptr, label, nullptr);
}

static bool shows(const char *now, const char *text) {
  const size_t n = strlen(now);
  if (n >= 3 && strcmp(now + n - 3, "...") == 0 && strncmp(now, text, n - 3) == 0)
    return true;
  return strcmp(now, text) == 0;
}
#endif

static size_t parts_of(size_t size) { return (size + PART_TEXT - 1) / PART_TEXT; }

static size_t part_size(size_t size, size_t part) { return std::min(PART_TEXT, size - part * PART_TEXT); }

static size_t block_size(size_t size) { return size + parts_of(size) + 1; }

static void spread_parts(char *block, size_t size) {
  for (size_t i = parts_of(size); i-- > 0;) {
    const size_t len = part_size(size, i);
    memmove(block + i * PART_SLOT, block + i * PART_TEXT, len);
    block[i * PART_SLOT + len] = '\0';
  }
}

static void join_parts(char *block, size_t size) {
  for (size_t i = 1; i < parts_of(size); i++)
    memmove(block + i * PART_TEXT, block + i * PART_SLOT, part_size(size, i));
}

static void part_key(char *out, char slot, size_t part) {
  snprintf(out, PART_KEY, "%c%u", slot, static_cast<uint16_t>(part));
}

static storage::KeyValueStorage *kept_store() {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  return preferences::settings_store();
#else
  static binary_storage::NVSStore store;
  return &store;
#endif
}

static void name_of(const char *path, char *out, size_t size) {
  const char *base = strrchr(path, '/');
  base = base != nullptr ? base + 1 : path;
  size_t len = strlen(base);
  const size_t suffix = strlen(LANGUAGE_SUFFIX);
  if (len > suffix && strcasecmp(base + len - suffix, LANGUAGE_SUFFIX) == 0)
    len -= suffix;
  len = std::min(len, size - 1);
  memcpy(out, base, len);
  out[len] = '\0';
}

RuntimeLanguage::RuntimeLanguage() { global_runtime_language = this; }

void RuntimeLanguage::set_keys(const char *const *keys, const uint16_t *sorted, uint16_t count) {
  this->keys_ = keys;
  this->sorted_ = sorted;
  this->count_ = count;
}

void RuntimeLanguage::setup() {
  this->names_ = static_cast<Names *>(heap_caps_calloc(1, sizeof(Names), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->names_ == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for its state");
    this->mark_failed();
    return;
  }
  strncpy(this->names_->dir, this->dir_, PATH_MAX_LEN - 1);
  global_commands.add_provider(this);
  if (this->list_pending_) {
    this->list_pending_ = false;
    this->list_fetch();
  }
  this->pref_ = global_preferences->make_preference<SavedPath>(fnv1_hash("i18n_language"));
  SavedPath saved{};
  if (this->pref_.load(&saved)) {
    saved.path[PATH_MAX_LEN - 1] = '\0';
    strncpy(this->names_->saved, saved.path, PATH_MAX_LEN - 1);
  }
  if (this->names_->saved[0] != '\0' && storage::global_storage_registry != nullptr) {
    storage::global_storage_registry->add_on_registered_callback([this](storage::Storage *) {
      this->defer([this]() { this->retry_saved_(); });
    });
  }
  if (!this->kept_read_())
    this->retry_saved_();
}

bool RuntimeLanguage::teardown() {
  if (!package_stopping)
    return true;
  if (this->kv_busy_ || this->file_jobs_ != 0)
    return false;
  if (this->rtl_switch_ != nullptr)
    this->rtl_switch_(false);
  return true;
}

void RuntimeLanguage::dump_config() {
  ESP_LOGCONFIG(TAG,
                "runtime_language:\n"
                "  Texts: %u\n"
                "  Max file size: %u bytes\n"
                "  Language file: %s",
                this->count_, static_cast<unsigned>(this->max_file_size_),
                this->get_path()[0] != '\0' ? this->get_path() : "(English)");
}

void RuntimeLanguage::load_saved(std::function<void()> &&done) {
  this->saved_held_ = false;
  this->retry_saved_();
  if (this->busy_ != BUSY_LOAD && !this->kept_reading_) {
    done();
    return;
  }
  this->saved_done_ = std::move(done);
}

void RuntimeLanguage::saved_finished_() {
  if (this->saved_done_ == nullptr)
    return;
  std::function<void()> done = std::move(this->saved_done_);
  this->saved_done_ = nullptr;
  done();
}

void RuntimeLanguage::retry_saved_() {
  if (this->saved_held_ || this->names_ == nullptr || this->names_->saved[0] == '\0' || this->is_busy() ||
      this->kept_reading_ || strcmp(this->names_->saved, this->names_->path) == 0)
    return;
  if (strcmp(this->names_->saved, this->names_->kept) == 0) {
    this->load_kept_();
    return;
  }
  if (strchr(this->names_->saved, '/') == nullptr) {
    char name[PATH_MAX_LEN];
    strncpy(name, this->names_->saved, PATH_MAX_LEN);
    this->load_name_now_(name);
    return;
  }
  const char *rel = nullptr;
  if (storage::global_storage_registry == nullptr ||
      storage::global_storage_registry->resolve_path(this->names_->saved, &rel) == nullptr)
    return;
  char path[PATH_MAX_LEN];
  strncpy(path, this->names_->saved, PATH_MAX_LEN);
  this->load_now_(path);
}

int RuntimeLanguage::find_(const char *key) const {
  int lo = 0;
  int hi = static_cast<int>(this->count_) - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const uint16_t k = this->sorted_[mid];
    const int c = strcmp(this->keys_[k], key);
    if (c == 0)
      return k;
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  return -1;
}

const char *RuntimeLanguage::text_in_(const Language &lang, uint16_t key) const {
  if (lang.block == nullptr || key >= this->count_)
    return this->english(key);
  const uint32_t off = lang.offsets[key];
  if (off == NO_TEXT || lang.block[off] == '\0')
    return this->english(key);
  return lang.block + off;
}

const char *RuntimeLanguage::text(uint16_t key) const {
  return this->text_in_(this->next_set_ ? this->next_ : this->shown_, key);
}

const char *RuntimeLanguage::tr(const char *english) const {
  if (english == nullptr || this->keys_ == nullptr)
    return english;
  const Language &lang = this->next_set_ ? this->next_ : this->shown_;
  if (lang.block == nullptr)
    return english;
  const int key = this->find_(english);
  return key < 0 ? english : this->text_in_(lang, static_cast<uint16_t>(key));
}

void RuntimeLanguage::free_(Language &lang) {
  heap_caps_free(lang.block);
  heap_caps_free(lang.offsets);
  lang = Language{};
}

void RuntimeLanguage::fail_(const char *why) {
  ESP_LOGW(TAG, "%s not loaded: %s", this->names_->loading, why);
  strncpy(this->names_->error, why, sizeof(this->names_->error) - 1);
  this->names_->error[sizeof(this->names_->error) - 1] = '\0';
  this->not_kept_ = false;
  heap_caps_free(this->buf_);
  this->buf_ = nullptr;
  this->busy_ = BUSY_NONE;
  this->change_callbacks_.call();
  this->answer_(false, this->names_->error);
  this->saved_finished_();
}

void RuntimeLanguage::answer_(bool success, const char *error) {
  const uint32_t call_id = this->call_;
  this->call_ = 0;
  this->nvs_allowed_ = false;
  if (call_id != 0)
    global_commands.respond(call_id, success, error);
}

bool RuntimeLanguage::wait_kept_(const char *what) {
  if (!this->kept_reading_)
    return false;
  strncpy(this->names_->wanted, what, PATH_MAX_LEN - 1);
  this->names_->wanted[PATH_MAX_LEN - 1] = '\0';
  return true;
}

bool RuntimeLanguage::request_(const char *what, bool lost) {
  return strchr(what, '/') != nullptr ? this->load_now_(what) : this->load_name_now_(what, lost);
}

bool RuntimeLanguage::kept_read_() {
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker == nullptr)
    return false;
  this->names_->meta_read = storage::KvRead{KEPT_META, this->names_->meta, sizeof(this->names_->meta), 0, 's'};
  this->kv_busy_ = storage::global_storage_worker->async_kv_read(
                       kept_store(), KEPT_NS, &this->names_->meta_read, 1, [this](StorageError) {
                         this->kv_busy_ = false;
                         this->kept_known_();
                       }) == StorageError::STORAGE_ERROR_OK;
  this->kept_reading_ = this->kv_busy_;
#endif
  return this->kept_reading_;
}

void RuntimeLanguage::kept_known_() {
  this->kept_reading_ = false;
  char *rest = nullptr;
  const uint32_t size = strtoul(this->names_->meta, &rest, 10);
  const uint32_t crc = strtoul(rest, &rest, 10);
  if (size != 0 && size <= this->max_file_size_ && rest[0] == ' ' &&
      (rest[1] == KEPT_SLOT_A || rest[1] == KEPT_SLOT_B) && rest[2] == ' ' && rest[3] != '\0') {
    this->names_->kept_size = size;
    this->names_->kept_crc = crc;
    this->names_->kept_slot = rest[1];
    strncpy(this->names_->kept, rest + 3, PATH_MAX_LEN - 1);
  }
  if (this->list_pending_) {
    this->list_pending_ = false;
    this->list_now_();
  }
  if (this->names_->wanted[0] != '\0') {
    char wanted[PATH_MAX_LEN];
    strncpy(wanted, this->names_->wanted, PATH_MAX_LEN);
    this->names_->wanted[0] = '\0';
    if (!this->request_(wanted))
      this->answer_(false, this->names_->error[0] != '\0' ? this->names_->error : "failed");
  } else {
    this->retry_saved_();
  }
  if (this->busy_ != BUSY_LOAD)
    this->saved_finished_();
}

bool RuntimeLanguage::load_kept_() {
#ifdef USE_STORAGE_WORKER
  if (this->is_busy()) {
    strncpy(this->names_->error, "busy", sizeof(this->names_->error));
    this->change_callbacks_.call();
    return false;
  }
  const size_t size = this->names_->kept_size;
  const size_t parts = parts_of(size);
  strncpy(this->names_->loading, this->names_->kept, PATH_MAX_LEN);
  this->names_->error[0] = '\0';
  this->not_kept_ = false;
  this->origin_ = ORIGIN_KEPT;
  this->busy_ = BUSY_LOAD;
  this->buf_ = static_cast<char *>(heap_caps_malloc(block_size(size), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  auto *reads = static_cast<storage::KvRead *>(
      heap_caps_malloc(parts * (sizeof(storage::KvRead) + PART_KEY), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->buf_ == nullptr || reads == nullptr) {
    heap_caps_free(reads);
    this->fail_("no PSRAM for the file");
    return false;
  }
  char *keys = reinterpret_cast<char *>(reads + parts);
  for (size_t i = 0; i < parts; i++) {
    char *key = keys + i * PART_KEY;
    part_key(key, this->names_->kept_slot, i);
    reads[i] = storage::KvRead{key, this->buf_ + i * PART_SLOT, part_size(size, i) + 1, 0, 's'};
  }
  this->kv_block_ = reads;
  this->kv_busy_ = true;
  const StorageError err =
      storage::global_storage_worker->async_kv_read(kept_store(), KEPT_NS, reads, parts, [this](StorageError) {
        this->kv_busy_ = false;
        this->kept_fetched_();
      });
  if (err == StorageError::STORAGE_ERROR_OK)
    return true;
  this->kv_busy_ = false;
  heap_caps_free(this->kv_block_);
  this->kv_block_ = nullptr;
  this->fail_(storage::error_to_string(err));
#endif
  return false;
}

void RuntimeLanguage::kept_fetched_() {
  const size_t size = this->names_->kept_size;
  const auto *reads = static_cast<const storage::KvRead *>(this->kv_block_);
  bool whole = true;
  for (size_t i = 0; i < parts_of(size); i++)
    whole = whole && reads[i].len == part_size(size, i);
  heap_caps_free(this->kv_block_);
  this->kv_block_ = nullptr;
  if (!whole) {
    this->kept_lost_();
    return;
  }
  join_parts(this->buf_, size);
  this->buf_len_ = size;
  this->crc_ = this->names_->kept_crc;
  this->loaded_();
}

void RuntimeLanguage::kept_lost_() {
  ESP_LOGW(TAG, "The kept copy of %s cannot be read", this->names_->loading);
  heap_caps_free(this->buf_);
  this->buf_ = nullptr;
  this->busy_ = BUSY_NONE;
  this->kept_clear_();
  char wanted[PATH_MAX_LEN];
  strncpy(wanted, this->names_->loading, PATH_MAX_LEN);
  if (!this->request_(wanted, true) && this->names_->error[0] == '\0')
    this->fail_("not found");
}

void RuntimeLanguage::kept_clear_() {
  this->names_->kept[0] = '\0';
  this->names_->kept_size = 0;
  this->names_->kept_crc = 0;
}

void RuntimeLanguage::loaded_() {
  if (!this->check_())
    return;
  if (this->origin_ == ORIGIN_KEPT) {
    this->show_();
  } else if (this->origin_ == ORIGIN_FILE) {
    this->show_file_();
  } else if (this->names_->dir[0] != '\0') {
    this->place_();
  } else if (!this->keep_()) {
    this->show_();
  }
}

void RuntimeLanguage::show_file_() {
  const size_t parts = parts_of(this->names_->kept_size);
  if (parts == 0 || !this->kept_erase_(this->names_->kept_slot, parts, true))
    this->show_();
}

void RuntimeLanguage::place_() {
  char name[PATH_MAX_LEN];
  name_of(this->names_->loading, name, sizeof(name));
  if (strlen(name) >= sizeof(Entry::name)) {
    this->fail_("the file name is longer than 31 characters");
    return;
  }
  const int len = snprintf(this->names_->target, sizeof(this->names_->target), "%s/%s%s", this->names_->dir, name,
                           LANGUAGE_SUFFIX);
  if (len < 0 || static_cast<size_t>(len) + strlen(NEW_SUFFIX) >= PATH_MAX_LEN) {
    this->fail_("the path in the language folder is too long");
  } else if (strcmp(this->names_->target, this->names_->loading) == 0) {
    this->show_file_();
  } else {
    this->place_mounted_();
  }
}

void RuntimeLanguage::place_mounted_() {
#ifdef USE_STORAGE_WORKER
  char path[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = this->place_path_(path, "", &rel);
  if (ps == nullptr || storage::global_storage_worker == nullptr) {
    this->place_missing_();
    return;
  }
  // stat, not get_info: a network storage connects at a file operation only
  const StorageError err =
      storage::global_storage_worker->async_stat(ps, "/", &this->names_->folder_stat, [this](StorageError e) {
        if (e == StorageError::STORAGE_ERROR_NOT_READY) {
          this->place_missing_();
        } else {
          this->place_open_(false);
        }
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->fail_(storage::error_to_string(err));
#endif
}

void RuntimeLanguage::place_missing_() {
  if (!this->nvs_allowed_) {
    this->fail_(NO_FOLDER);
  } else if (!this->keep_()) {
    this->show_();
  }
}

storage::PathStorage *RuntimeLanguage::place_path_(char *path, const char *suffix, const char **rel) const {
  snprintf(path, PATH_MAX_LEN, "%s%s", this->names_->target, suffix);
  return storage::global_storage_registry != nullptr ? storage::global_storage_registry->resolve_path(path, rel)
                                                     : nullptr;
}

void RuntimeLanguage::place_open_(bool made) {
#ifdef USE_STORAGE_WORKER
  char path[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = this->place_path_(path, NEW_SUFFIX, &rel);
  if (ps == nullptr || storage::global_storage_worker == nullptr) {
    this->fail_(NO_FOLDER);
    return;
  }
  const StorageError err =
      storage::global_storage_worker->begin_write(ps, rel, &this->handle_, [this, made](StorageError e) {
        if (e == StorageError::STORAGE_ERROR_OK) {
          this->place_write_();
        } else if (!made) {
          this->place_folder_(1);
        } else {
          this->fail_(storage::error_to_string(e));
        }
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->fail_(storage::error_to_string(err));
#endif
}

void RuntimeLanguage::place_folder_(size_t from) {
#ifdef USE_STORAGE_WORKER
  char path[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = this->place_path_(path, "", &rel);
  if (ps == nullptr) {
    this->fail_(NO_FOLDER);
    return;
  }
  const char *slash = strchr(rel + from, '/');
  if (slash == nullptr) {
    this->place_open_(true);
    return;
  }
  path[slash - path] = '\0';
  const size_t next = slash - rel + 1;
  // A level that is there already answers with an error, the open decides.
  const StorageError err = storage::global_storage_worker->async_mkdir(
      ps, rel, [this, next](StorageError) { this->place_folder_(next); });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->fail_(storage::error_to_string(err));
#endif
}

void RuntimeLanguage::place_write_() {
#ifdef USE_STORAGE_WORKER
  const StorageError err = storage::global_storage_worker->write_chunk(
      this->handle_, reinterpret_cast<const uint8_t *>(this->buf_), this->buf_len_,
      [this](StorageError e) { this->place_end_(e); });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->place_end_(err);
#endif
}

void RuntimeLanguage::place_end_(StorageError written) {
#ifdef USE_STORAGE_WORKER
  const StorageError err = storage::global_storage_worker->end_write(this->handle_, [this, written](StorageError e) {
    const StorageError result = written != StorageError::STORAGE_ERROR_OK ? written : e;
    if (result == StorageError::STORAGE_ERROR_OK) {
      this->place_move_();
    } else {
      this->place_failed_(result);
    }
  });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->place_failed_(written != StorageError::STORAGE_ERROR_OK ? written : err);
#endif
}

void RuntimeLanguage::place_move_() {
#ifdef USE_STORAGE_WORKER
  char from[PATH_MAX_LEN];
  char to[PATH_MAX_LEN];
  const char *from_rel = nullptr;
  const char *to_rel = nullptr;
  storage::PathStorage *ps = this->place_path_(from, NEW_SUFFIX, &from_rel);
  if (ps == nullptr || this->place_path_(to, "", &to_rel) != ps) {
    this->fail_(NO_FOLDER);
    return;
  }
  const StorageError err = storage::global_storage_worker->async_move(
      ps, from_rel, ps, to_rel,
      [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->place_failed_(e);
          return;
        }
        strncpy(this->names_->loading, this->names_->target, PATH_MAX_LEN);
        this->show_file_();
      },
      nullptr, true);
  if (err != StorageError::STORAGE_ERROR_OK)
    this->place_failed_(err);
#endif
}

void RuntimeLanguage::place_failed_(StorageError err) {
#ifdef USE_STORAGE_WORKER
  char path[PATH_MAX_LEN];
  const char *rel = nullptr;
  storage::PathStorage *ps = this->place_path_(path, NEW_SUFFIX, &rel);
  if (ps != nullptr)
    storage::global_storage_worker->async_remove(ps, rel, [](StorageError) {});
  this->fail_(storage::error_to_string(err));
#endif
}

bool RuntimeLanguage::keep_() {
#ifdef USE_STORAGE_WORKER
  const bool same = this->names_->kept_size == this->buf_len_ && this->names_->kept_crc == this->crc_;
  if (same && strcmp(this->names_->kept, this->names_->loading) == 0)
    return false;
  const size_t parts = same ? 0 : parts_of(this->buf_len_);
  const size_t old_parts = same ? 0 : parts_of(this->max_file_size_);
  const size_t room = old_parts + parts + 1;
  auto *items = static_cast<storage::KvItem *>(heap_caps_malloc(
      room * sizeof(storage::KvItem) + old_parts * PART_KEY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (items == nullptr || storage::global_storage_worker == nullptr) {
    heap_caps_free(items);
    this->keep_failed_(items == nullptr ? "no PSRAM" : "no storage worker");
    return false;
  }
  const char slot = this->names_->kept_slot;
  this->keep_slot_ = same ? slot : slot == KEPT_SLOT_A ? KEPT_SLOT_B : KEPT_SLOT_A;
  char *keys = reinterpret_cast<char *>(items + room);
  size_t count = 0;
  // An unfinished copy may have left texts under these keys.
  for (size_t i = 0; i < old_parts; i++) {
    char *key = keys + i * PART_KEY;
    part_key(key, this->keep_slot_, i);
    items[count++] = storage::KvItem{key, nullptr, 's'};
  }
  if (!same)
    spread_parts(this->buf_, this->buf_len_);
  for (size_t i = 0; i < parts; i++)
    items[count++] = storage::KvItem{keys + i * PART_KEY, this->buf_ + i * PART_SLOT, 's'};
  snprintf(this->names_->meta, sizeof(this->names_->meta), "%lu %lu %c %s", static_cast<unsigned long>(this->buf_len_),
           static_cast<unsigned long>(this->crc_), this->keep_slot_, this->names_->loading);
  items[count++] = storage::KvItem{KEPT_META, this->names_->meta, 's'};
  this->kv_block_ = items;
  this->kv_busy_ = true;
  const StorageError err = storage::global_storage_worker->async_kv_batch(
      kept_store(), KEPT_NS, items, count, [this](StorageError e) { this->keep_done_(e); });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->keep_done_(err);
  return true;
#else
  return false;
#endif
}

void RuntimeLanguage::keep_done_(StorageError err) {
#ifdef USE_STORAGE_WORKER
  this->kv_busy_ = false;
  heap_caps_free(this->kv_block_);
  this->kv_block_ = nullptr;
  const char old_slot = this->names_->kept_slot;
  const bool moved = this->keep_slot_ != old_slot;
  if (moved)
    join_parts(this->buf_, this->buf_len_);
  char unused = this->keep_slot_;
  size_t parts = parts_of(this->buf_len_);
  if (err == StorageError::STORAGE_ERROR_OK) {
    unused = old_slot;
    parts = parts_of(this->names_->kept_size);
    this->names_->kept_slot = this->keep_slot_;
    strncpy(this->names_->kept, this->names_->loading, PATH_MAX_LEN);
    this->names_->kept_size = this->buf_len_;
    this->names_->kept_crc = this->crc_;
  } else {
    this->keep_failed_(err == StorageError::STORAGE_ERROR_WRITE_ERROR ? "no room in NVS"
                                                                      : storage::error_to_string(err));
  }
  if (!moved || !this->kept_erase_(unused, parts, false))
    this->show_();
#endif
}

bool RuntimeLanguage::kept_erase_(char slot, size_t parts, bool meta) {
#ifdef USE_STORAGE_WORKER
  if (parts == 0)
    return false;
  auto *items = static_cast<storage::KvItem *>(heap_caps_malloc(
      (parts + 1) * sizeof(storage::KvItem) + parts * PART_KEY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (items == nullptr)
    return false;
  char *keys = reinterpret_cast<char *>(items + parts + 1);
  size_t count = 0;
  if (meta)
    items[count++] = storage::KvItem{KEPT_META, nullptr, 's'};
  for (size_t i = 0; i < parts; i++) {
    char *key = keys + i * PART_KEY;
    part_key(key, slot, i);
    items[count++] = storage::KvItem{key, nullptr, 's'};
  }
  this->kv_block_ = items;
  this->kv_busy_ = true;
  if (storage::global_storage_worker->async_kv_batch(kept_store(), KEPT_NS, items, count, [this, meta](StorageError) {
        this->kv_busy_ = false;
        heap_caps_free(this->kv_block_);
        this->kv_block_ = nullptr;
        if (meta)
          this->kept_clear_();
        this->show_();
      }) == StorageError::STORAGE_ERROR_OK)
    return true;
  this->kv_busy_ = false;
  heap_caps_free(this->kv_block_);
  this->kv_block_ = nullptr;
#endif
  return false;
}

void RuntimeLanguage::keep_failed_(const char *why) {
  strncpy(this->names_->error, why, sizeof(this->names_->error) - 1);
  this->not_kept_ = true;
  ESP_LOGW(TAG, "%s %s: %s", this->names_->loading, NOT_KEPT, why);
}

void RuntimeLanguage::show_() {
  if (!this->parse_())
    return;
  strncpy(this->names_->path, this->names_->loading, PATH_MAX_LEN);
  name_of(this->names_->path, this->names_->name, sizeof(this->names_->name));
  if (this->origin_ == ORIGIN_NEW && this->listed_ && this->list_ != nullptr)
    this->list_add_(this->names_->name, "");
  this->save_path_();
  this->busy_ = BUSY_NONE;
  ESP_LOGI(TAG, "Language %s", this->names_->path);
  this->apply();
  this->change_callbacks_.call();
  char note[sizeof(Names::error) + 32] = "";
  if (this->not_kept_)
    snprintf(note, sizeof(note), "%s: %s", NOT_KEPT, this->names_->error);
  this->answer_(true, note);
  this->saved_finished_();
}

bool RuntimeLanguage::load_now_(const char *path, Lookup lookup) {
#ifdef USE_STORAGE_WORKER
  if (this->names_ == nullptr || this->keys_ == nullptr)
    return false;
  if (this->wait_kept_(path))
    return true;
  if (this->is_busy()) {
    strncpy(this->names_->error, "busy", sizeof(this->names_->error));
    this->change_callbacks_.call();
    return false;
  }
  strncpy(this->names_->loading, path, PATH_MAX_LEN - 1);
  this->names_->loading[PATH_MAX_LEN - 1] = '\0';
  this->names_->error[0] = '\0';
  this->not_kept_ = false;
  this->crc_ = 0;
  this->lookup_ = lookup;
  this->origin_ = this->call_ != 0 ? ORIGIN_NEW : ORIGIN_FILE;
  this->busy_ = BUSY_LOAD;
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                 ? storage::global_storage_registry->resolve_path(this->names_->loading, &rel)
                                 : nullptr;
  if (ps == nullptr || storage::global_storage_worker == nullptr) {
    this->fail_("no storage for this path");
    return false;
  }
  this->buf_ = static_cast<char *>(
      heap_caps_malloc(block_size(this->max_file_size_), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->buf_ == nullptr) {
    this->fail_("no PSRAM for the file");
    return false;
  }
  this->buf_len_ = 0;
  this->buf_cap_ = this->max_file_size_;
  this->open_();
  return this->busy_ == BUSY_LOAD;
#else
  return false;
#endif
}

void RuntimeLanguage::open_() {
#ifdef USE_STORAGE_WORKER
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                 ? storage::global_storage_registry->resolve_path(this->names_->loading, &rel)
                                 : nullptr;
  if (ps == nullptr || storage::global_storage_worker->is_failed()) {
    this->open_failed_("no storage for this path");
    return;
  }
  const StorageError err = storage::global_storage_worker->begin_read(ps, rel, &this->handle_, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->open_failed_(storage::error_to_string(e));
      return;
    }
    this->defer([this]() { this->read_next_(); });
  });
  if (err == StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->open_(); });
  } else if (err != StorageError::STORAGE_ERROR_OK) {
    this->fail_(storage::error_to_string(err));
  }
#endif
}

void RuntimeLanguage::read_next_() {
#ifdef USE_STORAGE_WORKER
  const size_t room = this->buf_cap_ - this->buf_len_;
  if (room == 0) {
    this->read_done_(StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE);
    return;
  }
  const StorageError err = storage::global_storage_worker->read_chunk(
      this->handle_, reinterpret_cast<uint8_t *>(this->buf_ + this->buf_len_), room, &this->got_,
      [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK || this->got_ == 0) {
          this->defer([this, e]() { this->read_done_(e); });
          return;
        }
        this->crc_ = esp_rom_crc32_le(this->crc_, reinterpret_cast<const uint8_t *>(this->buf_ + this->buf_len_),
                                      static_cast<uint32_t>(this->got_));
        this->buf_len_ += this->got_;
        this->defer([this]() { this->read_next_(); });
      });
  if (err == StorageError::STORAGE_ERROR_NOT_READY) {
    this->defer([this]() { this->read_next_(); });
  } else if (err != StorageError::STORAGE_ERROR_OK) {
    this->read_done_(err);
  }
#endif
}

void RuntimeLanguage::read_done_(StorageError err) {
#ifdef USE_STORAGE_WORKER
  const StorageError closed = storage::global_storage_worker->end_read(this->handle_, [this, err](StorageError) {
    if (err == StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE) {
      this->fail_("file larger than max_file_size");
      return;
    }
    // A network storage names a missing file at the first read only
    if (err != StorageError::STORAGE_ERROR_OK && this->buf_len_ == 0) {
      this->open_failed_(storage::error_to_string(err));
      return;
    }
    if (err != StorageError::STORAGE_ERROR_OK) {
      this->fail_(storage::error_to_string(err));
      return;
    }
    this->loaded_();
  });
  if (closed != StorageError::STORAGE_ERROR_OK)
    this->fail_(storage::error_to_string(closed));
#endif
}

static char *unquote(char *p, const char *end) {
  char *w = p;
  while (p < end && *p != '"') {
    if (*p == '\n')
      return nullptr;
    if (*p == '\\' && p + 1 < end) {
      const char c = p[1];
      if (c == 'n') {
        *w++ = '\n';
      } else if (c == 't') {
        *w++ = '\t';
      } else if (c == 'r') {
        *w++ = '\r';
      } else if (c == '"' || c == '\\' || c == '\'') {
        *w++ = c;
      } else {
        *w++ = '\\';
        *w++ = c;
      }
      p += 2;
      continue;
    }
    *w++ = *p++;
  }
  if (p >= end)
    return nullptr;
  *w = '\0';
  return p + 1;
}

static const char *skip_blank(const char *p, const char *end) {
  while (p < end && (*p == ' ' || *p == '\t'))
    p++;
  return p;
}

static const char *skip_bom(const char *p, const char *end) {
  return end - p >= 3 && memcmp(p, "\xEF\xBB\xBF", 3) == 0 ? p + 3 : p;
}

static const char *quoted_end(const char *p, const char *end) {
  while (p < end && *p != '"')
    p += *p == '\\' && p + 1 < end ? 2 : 1;
  return p < end ? p + 1 : nullptr;
}

static const char *line_fault(const char *p, const char *eol) {
  if (*p != '"')
    return "a quoted text expected";
  p = quoted_end(p + 1, eol);
  if (p != nullptr)
    p = skip_blank(p, eol);
  if (p != nullptr && p < eol && *p == ':')
    p = skip_blank(p + 1, eol);
  if (p == nullptr || p == eol || *p != '"' || quoted_end(p + 1, eol) == nullptr)
    return "\"text\": \"translation\" expected";
  return nullptr;
}

static bool has_rtl(const char *text) {
  for (const auto *p = reinterpret_cast<const uint8_t *>(text); *p != 0; p++) {
    uint32_t code = 0;
    if ((p[0] & 0xE0) == 0xC0) {
      code = (p[0] & 0x1Fu) << 6 | (p[1] & 0x3Fu);
    } else if ((p[0] & 0xF0) == 0xE0 && p[1] != 0) {
      code = (p[0] & 0x0Fu) << 12 | (p[1] & 0x3Fu) << 6 | (p[2] & 0x3Fu);
    }
    if ((code >= 0x0590 && code <= 0x08FF) || (code >= 0xFB1D && code <= 0xFDFF) || (code >= 0xFE70 && code <= 0xFEFF))
      return true;
  }
  return false;
}

// Before the file replaces the kept copy.
bool RuntimeLanguage::check_() {
  const char *p = this->buf_;
  const char *const end = p + this->buf_len_;
  if (this->buf_len_ == 0) {
    this->fail_("the file is empty");
    return false;
  }
  if (memchr(p, '\0', this->buf_len_) != nullptr) {
    this->fail_("not a text file");
    return false;
  }
  p = skip_bom(p, end);
  for (unsigned line = 1; p < end; line++) {
    const char *eol = static_cast<const char *>(memchr(p, '\n', end - p));
    if (eol == nullptr)
      eol = end;
    const char *q = skip_blank(p, eol);
    const bool blank = q == eol || *q == '#' || (*q == '\r' && q + 1 == eol);
    const char *fault = blank ? nullptr : line_fault(q, eol);
    if (fault != nullptr) {
      char why[64];
      snprintf(why, sizeof(why), "line %u: %s", line, fault);
      this->fail_(why);
      return false;
    }
    p = eol + 1;
  }
  return true;
}

bool RuntimeLanguage::parse_() {
  char *const start = this->buf_;
  char *const end = start + this->buf_len_;
  *end = '\0';
  Language lang{};
  lang.offsets = static_cast<uint32_t *>(heap_caps_malloc(sizeof(uint32_t) * this->count_, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (lang.offsets == nullptr) {
    this->fail_("no PSRAM for the index");
    return false;
  }
  for (uint16_t k = 0; k < this->count_; k++)
    lang.offsets[k] = NO_TEXT;
  char *p = const_cast<char *>(skip_bom(start, end));
  unsigned unknown = 0;
  bool rtl = false;
  while (p < end) {
    char *eol = static_cast<char *>(memchr(p, '\n', end - p));
    if (eol == nullptr)
      eol = end;
    const char *q = skip_blank(p, eol);
    if (q < eol && *q == '\r' && q + 1 == eol)
      q = eol;
    if (q == eol || *q == '#') {
      p = eol + 1;
      continue;
    }
    char *key = const_cast<char *>(q) + 1;
    const char *v = skip_blank(unquote(key, eol), eol);
    if (*v == ':')
      v = skip_blank(v + 1, eol);
    char *value = const_cast<char *>(v) + 1;
    unquote(value, eol);
    const int k = this->find_(key);
    if (k < 0) {
      unknown++;
    } else {
      lang.offsets[k] = static_cast<uint32_t>(value - start);
      rtl = rtl || has_rtl(value);
    }
    p = eol + 1;
  }
  unsigned missing = 0;
  int first = -1;
  for (uint16_t k = 0; k < this->count_; k++) {
    if (lang.offsets[k] == NO_TEXT) {
      missing++;
      if (first < 0)
        first = k;
    }
  }
  if (missing != 0)
    ESP_LOGW(TAG, "%u texts missing, shown in English, the first: \"%s\"", missing,
             this->english(static_cast<uint16_t>(first)));
  if (unknown != 0)
    ESP_LOGI(TAG, "%u texts of the file are not used by this build", unknown);
  char *shrunk = static_cast<char *>(heap_caps_realloc(start, this->buf_len_ + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  lang.block = shrunk != nullptr ? shrunk : start;
  this->buf_ = nullptr;
  if (this->next_set_)
    this->free_(this->next_);
  this->next_ = lang;
  this->next_set_ = true;
  this->loads_++;
  if (this->rtl_switch_ != nullptr)
    this->rtl_switch_(rtl);
  return true;
}

void RuntimeLanguage::unload_now_() {
  if (this->names_ == nullptr || this->busy_ == BUSY_LOAD)
    return;
  if (this->next_set_)
    this->free_(this->next_);
  this->next_ = Language{};
  this->next_set_ = true;
  this->loads_++;
  if (this->rtl_switch_ != nullptr)
    this->rtl_switch_(false);
  this->names_->path[0] = '\0';
  this->names_->name[0] = '\0';
  this->names_->error[0] = '\0';
  this->names_->wanted[0] = '\0';
  this->not_kept_ = false;
  this->answer_(false, "failed: English was chosen meanwhile");
  this->save_path_();
  this->apply();
  this->change_callbacks_.call();
}

void RuntimeLanguage::apply() {
  if (!this->next_set_)
    return;
#ifdef USE_LVGL
  if (this->lvgl_ != nullptr && this->lvgl_->is_paused())
    return;
  for (const Binding &b : bindings()) {
    const char *now = lv_label_get_text(b.label);
    const char *old = this->text_in_(this->shown_, b.key);
    if (!b.copy) {
      if (now == old)
        lv_label_set_text_static(b.label, this->text_in_(this->next_, b.key));
    } else if (now != nullptr && shows(now, old)) {
      lv_label_set_text(b.label, this->text_in_(this->next_, b.key));
    }
  }
#endif
  this->free_(this->shown_);
  this->shown_ = this->next_;
  this->next_ = Language{};
  this->next_set_ = false;
}

void RuntimeLanguage::save_path_() {
  SavedPath saved{};
  strncpy(saved.path, this->names_->path, PATH_MAX_LEN - 1);
  strncpy(this->names_->saved, this->names_->path, PATH_MAX_LEN);
  this->pref_.save(&saved);
}

static size_t escaped(char *out, const char *text) {
  size_t n = 0;
  for (const char *p = text; *p != '\0'; p++) {
    const char c = *p;
    if (c == '"' || c == '\\') {
      out[n++] = '\\';
      out[n++] = c;
    } else if (c == '\n') {
      out[n++] = '\\';
      out[n++] = 'n';
    } else if (c == '\t') {
      out[n++] = '\\';
      out[n++] = 't';
    } else if (c == '\r') {
      out[n++] = '\\';
      out[n++] = 'r';
    } else {
      out[n++] = c;
    }
  }
  return n;
}

bool RuntimeLanguage::write_template_now_(const char *path) {
#if defined(USE_STORAGE_WORKER) && defined(USE_STORAGE_TRANSFER_BUFFER)
  if (this->names_ == nullptr || this->keys_ == nullptr || this->is_busy())
    return false;
  strncpy(this->names_->loading, path, PATH_MAX_LEN - 1);
  this->names_->loading[PATH_MAX_LEN - 1] = '\0';
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                 ? storage::global_storage_registry->resolve_path(this->names_->loading, &rel)
                                 : nullptr;
  if (ps == nullptr || storage::global_storage_worker == nullptr || storage::global_transfer_buffer == nullptr)
    return false;
  uint8_t *buf = storage::global_transfer_buffer->try_acquire(TEMPLATE_CHUNK);
  if (buf == nullptr) {
    strncpy(this->names_->error, "transfer buffer busy", sizeof(this->names_->error));
    this->change_callbacks_.call();
    return false;
  }
  this->buf_ = reinterpret_cast<char *>(buf);
  this->buf_cap_ = TEMPLATE_CHUNK;
  this->template_key_ = 0;
  this->busy_ = BUSY_TEMPLATE;
  const StorageError err = storage::global_storage_worker->begin_write(ps, rel, &this->handle_, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      storage::global_transfer_buffer->release();
      this->buf_ = nullptr;
      this->busy_ = BUSY_NONE;
      strncpy(this->names_->error, storage::error_to_string(e), sizeof(this->names_->error) - 1);
      this->change_callbacks_.call();
      return;
    }
    this->defer([this]() { this->template_next_(); });
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    storage::global_transfer_buffer->release();
    this->buf_ = nullptr;
    this->busy_ = BUSY_NONE;
    return false;
  }
  return true;
#else
  return false;
#endif
}

void RuntimeLanguage::template_next_() {
#if defined(USE_STORAGE_WORKER) && defined(USE_STORAGE_TRANSFER_BUFFER)
  size_t n = 0;
  while (this->template_key_ < this->count_) {
    const char *key = this->english(this->template_key_);
    const char *now = this->text(this->template_key_);
    const char *value = now == key ? "" : now;
    const size_t need = 2 * (strlen(key) + strlen(value)) + 8;
    if (need > this->buf_cap_) {
      this->template_key_++;
      continue;
    }
    if (n + need > this->buf_cap_)
      break;
    this->buf_[n++] = '"';
    n += escaped(this->buf_ + n, key);
    memcpy(this->buf_ + n, "\": \"", 4);
    n += 4;
    n += escaped(this->buf_ + n, value);
    this->buf_[n++] = '"';
    this->buf_[n++] = '\n';
    this->template_key_++;
  }
  if (n == 0) {
    this->template_done_(StorageError::STORAGE_ERROR_OK);
    return;
  }
  const StorageError err = storage::global_storage_worker->write_chunk(
      this->handle_, reinterpret_cast<const uint8_t *>(this->buf_), n, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->defer([this, e]() { this->template_done_(e); });
          return;
        }
        this->defer([this]() { this->template_next_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->template_done_(err);
#endif
}

void RuntimeLanguage::template_done_(StorageError err) {
#if defined(USE_STORAGE_WORKER) && defined(USE_STORAGE_TRANSFER_BUFFER)
  const StorageError closed = storage::global_storage_worker->end_write(this->handle_, [this, err](StorageError e) {
    storage::global_transfer_buffer->release();
    this->buf_ = nullptr;
    this->busy_ = BUSY_NONE;
    const StorageError result = err != StorageError::STORAGE_ERROR_OK ? err : e;
    if (result != StorageError::STORAGE_ERROR_OK) {
      strncpy(this->names_->error, storage::error_to_string(result), sizeof(this->names_->error) - 1);
      ESP_LOGW(TAG, "Template %s not written: %s", this->names_->loading, storage::error_to_string(result));
    } else {
      this->names_->error[0] = '\0';
      ESP_LOGI(TAG, "Template %s written (%u texts)", this->names_->loading, this->count_);
    }
    this->change_callbacks_.call();
  });
  if (closed != StorageError::STORAGE_ERROR_OK) {
    storage::global_transfer_buffer->release();
    this->buf_ = nullptr;
    this->busy_ = BUSY_NONE;
    this->change_callbacks_.call();
  }
#endif
}

void RuntimeLanguage::loop() {
#ifdef USE_RUNTIME_LANGUAGE_LINK
  if (this->list_done_flag_.exchange(false)) {
    if (this->list_ok_) {
      char *text = this->list_buf_;
      text[this->list_got_] = '\0';
      for (char *line = text; *line != '\0';) {
        char *end = strchr(line, '\n');
        if (end != nullptr)
          *end = '\0';
        char *tab = strchr(line, '\t');
        if (tab != nullptr)
          *tab = '\0';
        if (*line != '\0')
          this->list_add_(line, tab != nullptr ? tab + 1 : "");
        if (end == nullptr)
          break;
        line = end + 1;
      }
    }
    const uint8_t next = this->next_source_(this->list_source_ + 1);
    if (next != NO_SOURCE && this->link_->submit(&RuntimeLanguage::list_job_, this, 0)) {
      this->list_source_ = next;
    } else {
      heap_caps_free(this->list_buf_);
      this->list_buf_ = nullptr;
      this->list_local_();
    }
  }
  if (this->get_done_flag_.exchange(false))
    this->remote_load_done_();
#endif
  this->disable_loop();
}

void RuntimeLanguage::list_add_(const char *name, const char *description) {
  if (this->list_count_ >= LIST_MAX)
    return;
  for (size_t i = 0; i < this->list_count_; i++) {
    if (strcmp(this->list_[i].name, name) == 0)
      return;
  }
  Entry &entry = this->list_[this->list_count_++];
  strncpy(entry.name, name, sizeof(entry.name) - 1);
  entry.name[sizeof(entry.name) - 1] = '\0';
  strncpy(entry.description, description, sizeof(entry.description) - 1);
  entry.description[sizeof(entry.description) - 1] = '\0';
}

void RuntimeLanguage::list_now_() {
  if (this->names_ == nullptr || this->kept_reading_) {
    this->list_pending_ = true;
    return;
  }
  if (this->list_busy_)
    return;
  if (this->list_ == nullptr)
    this->list_ = static_cast<Entry *>(heap_caps_calloc(LIST_MAX, sizeof(Entry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->list_ == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for the language list");
    return;
  }
  this->list_count_ = 0;
  this->listed_ = false;
  this->list_busy_ = true;
#ifdef USE_RUNTIME_LANGUAGE_LINK
  this->list_source_ = this->next_source_(0);
  if (this->list_source_ != NO_SOURCE) {
    this->list_buf_ = static_cast<char *>(heap_caps_malloc(LIST_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (this->list_buf_ != nullptr && this->link_->submit(&RuntimeLanguage::list_job_, this, 0))
      return;
    heap_caps_free(this->list_buf_);
    this->list_buf_ = nullptr;
  }
#endif
  this->list_local_();
}

void RuntimeLanguage::list_local_() {
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry != nullptr && this->names_->dir[0] != '\0'
                                 ? storage::global_storage_registry->resolve_path(this->names_->dir, &rel)
                                 : nullptr;
  if (ps != nullptr && storage::global_storage_worker != nullptr &&
      storage::global_storage_worker->async_list_dir(
          ps, (rel == nullptr || rel[0] == '\0') ? "/" : rel,
          [](const storage::FileStat *entry, void *ctx) -> bool {
            auto *self = static_cast<RuntimeLanguage *>(ctx);
            const size_t len = strlen(entry->name);
            const size_t suffix = strlen(LANGUAGE_SUFFIX);
            if (entry->is_dir || len <= suffix || len - suffix >= sizeof(Entry::name) ||
                strcasecmp(entry->name + len - suffix, LANGUAGE_SUFFIX) != 0)
              return true;
            char name[sizeof(Entry::name)];
            memcpy(name, entry->name, len - suffix);
            name[len - suffix] = '\0';
            self->list_add_(name, "");
            return true;
          },
          this,
          [this](StorageError) {
            this->file_jobs_--;
            this->list_kept_();
          }) == StorageError::STORAGE_ERROR_OK) {
    this->file_jobs_++;
    return;
  }
  this->list_kept_();
}

void RuntimeLanguage::list_kept_() {
  if (this->names_->kept[0] != '\0') {
    char name[sizeof(Entry::name)];
    name_of(this->names_->kept, name, sizeof(name));
    this->list_add_(name, "");
  }
  this->list_done_();
}

void RuntimeLanguage::list_done_() {
  this->listed_ = true;
  this->list_busy_ = false;
  this->change_callbacks_.call();
}

bool RuntimeLanguage::load_name_now_(const char *name, bool lost) {
  if (this->names_ == nullptr || this->keys_ == nullptr || name == nullptr || name[0] == '\0' ||
      strlen(name) >= sizeof(Entry::name))
    return false;
  if (this->wait_kept_(name))
    return true;
  if (this->is_busy()) {
    strncpy(this->names_->error, "busy", sizeof(this->names_->error));
    this->change_callbacks_.call();
    return false;
  }
  if (this->names_->dir[0] != '\0' &&
      snprintf(this->names_->target, sizeof(this->names_->target), "%s/%s%s", this->names_->dir, name,
               LANGUAGE_SUFFIX) < static_cast<int>(sizeof(this->names_->target))) {
    const char *rel = nullptr;
    storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                   ? storage::global_storage_registry->resolve_path(this->names_->target, &rel)
                                   : nullptr;
    if (ps != nullptr && storage::global_storage_worker != nullptr)
      return this->load_now_(this->names_->target, lost ? LOOKUP_LOST : LOOKUP_NAME);
  }
  return this->load_elsewhere_(name);
}

void RuntimeLanguage::open_failed_(const char *why) {
  if (this->lookup_ == LOOKUP_NONE) {
    this->fail_(why);
    return;
  }
  const bool lost = this->lookup_ == LOOKUP_LOST;
  this->lookup_ = LOOKUP_NONE;
  heap_caps_free(this->buf_);
  this->buf_ = nullptr;
  this->busy_ = BUSY_NONE;
  char name[sizeof(Entry::name)];
  name_of(this->names_->loading, name, sizeof(name));
  if (this->load_elsewhere_(name) || this->is_busy())
    return;
  if (lost && this->names_->error[0] == '\0') {
    this->fail_("not found");
    return;
  }
  this->answer_(false, this->names_->error[0] != '\0' ? this->names_->error : "failed");
  this->saved_finished_();
}

bool RuntimeLanguage::load_elsewhere_(const char *name) {
  char kept[sizeof(Entry::name)];
  name_of(this->names_->kept, kept, sizeof(kept));
  if (strcmp(kept, name) == 0)
    return this->load_kept_();
#ifdef USE_RUNTIME_LANGUAGE_LINK
  if (this->is_busy()) {
    strncpy(this->names_->error, "busy", sizeof(this->names_->error));
    this->change_callbacks_.call();
    return false;
  }
  this->get_source_ = this->next_source_(0);
  if (this->get_source_ == NO_SOURCE)
    return false;
  strncpy(this->names_->loading, name, PATH_MAX_LEN - 1);
  this->names_->loading[PATH_MAX_LEN - 1] = '\0';
  this->names_->error[0] = '\0';
  this->not_kept_ = false;
  this->buf_ = static_cast<char *>(
      heap_caps_malloc(block_size(this->max_file_size_), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
  if (this->buf_ == nullptr) {
    this->fail_("no PSRAM for the file");
    return false;
  }
  this->origin_ = ORIGIN_NEW;
  this->busy_ = BUSY_LOAD;
  if (!this->link_->submit(&RuntimeLanguage::get_job_, this, 0)) {
    this->fail_("relay link busy");
    return false;
  }
  return true;
#else
  return false;
#endif
}

void RuntimeLanguage::remote_load_done_() {
#ifdef USE_RUNTIME_LANGUAGE_LINK
  if (!this->get_ok_) {
    const uint8_t next = this->next_source_(this->get_source_ + 1);
    if (next != NO_SOURCE && this->link_->submit(&RuntimeLanguage::get_job_, this, 0)) {
      this->get_source_ = next;
      return;
    }
    this->fail_("not found");
    return;
  }
  this->buf_len_ = this->get_len_;
  this->loaded_();
#endif
}

#ifdef USE_RUNTIME_LANGUAGE_LINK
uint8_t RuntimeLanguage::next_source_(uint8_t from) const {
  if (this->link_ == nullptr)
    return NO_SOURCE;
  for (uint8_t s = from; s <= this->http_count_; s++) {
    if (s != 0 || (this->relay_source_ && this->link_->has_url()))
      return s;
  }
  return NO_SOURCE;
}

bool RuntimeLanguage::source_http_(uint8_t source, const char *path, uint8_t *into, size_t cap, size_t *len) {
  if (source == 0)
    return this->link_->http(path, nullptr, nullptr, len, into, cap);
  return this->link_->http_at(this->http_sources_[source - 1], nullptr, path, nullptr, nullptr, len, into, cap);
}

void RuntimeLanguage::list_job_(void *ctx, uint16_t index) {
  auto *self = static_cast<RuntimeLanguage *>(ctx);
  size_t len = 0;
  self->list_ok_ = self->source_http_(self->list_source_, "/language", reinterpret_cast<uint8_t *>(self->list_buf_),
                                      LIST_BYTES - 1, &len);
  self->list_got_ = self->list_ok_ ? len : 0;
  self->list_done_flag_.store(true);
  self->enable_loop_soon_any_context();
}

void RuntimeLanguage::get_job_(void *ctx, uint16_t index) {
  auto *self = static_cast<RuntimeLanguage *>(ctx);
  const std::string path = "/language?name=" + relay_link::RelayLink::url_encoded(self->names_->loading);
  size_t len = 0;
  self->get_ok_ = self->source_http_(self->get_source_, path.c_str(), reinterpret_cast<uint8_t *>(self->buf_),
                                     self->max_file_size_, &len);
  self->get_len_ = self->get_ok_ ? len : 0;
  self->crc_ = esp_rom_crc32_le(0, reinterpret_cast<const uint8_t *>(self->buf_), static_cast<uint32_t>(self->get_len_));
  self->get_done_flag_.store(true);
  self->enable_loop_soon_any_context();
}
#endif

static size_t copy_text(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min(strlen(text), size - 1);
  memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

size_t RuntimeLanguage::command_name(uint16_t index, char *buffer, size_t size) const {
  return copy_text(index == 0 ? COMMAND_LOAD : "", buffer, size);
}

size_t RuntimeLanguage::command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const {
  const bool known = index == 0 && arg < 2;
  return copy_text(!known ? "" : arg == 0 ? COMMAND_LOAD_ARG : COMMAND_LOAD_NVS, buffer, size);
}

bool RuntimeLanguage::run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                                  const char **problem) {
  if (strcmp(name, COMMAND_LOAD) != 0)
    return false;
  JsonDocument document;
  if (args != nullptr && length != 0)
    document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
  const JsonObjectConst root = document.as<JsonObjectConst>();
  const char *path = root[COMMAND_LOAD_ARG].as<const char *>();
  if (path == nullptr || path[0] == '\0') {
    *problem = "missing argument";
    return false;
  }
  if (path[0] != '/' || strlen(path) >= PATH_MAX_LEN) {
    *problem = "not a file path";
    return false;
  }
  if (this->call_ != 0 || this->is_busy() || this->names_->wanted[0] != '\0') {
    *problem = "busy";
    return false;
  }
  const JsonVariantConst flag = root[COMMAND_LOAD_NVS];
  const char *flag_text = flag.as<const char *>();
  const bool nvs = flag_text != nullptr ? strcmp(flag_text, "true") == 0 || strcmp(flag_text, "1") == 0
                                        : flag.as<bool>();
  const char *rel = nullptr;
  if (!nvs && this->names_->dir[0] != '\0' &&
      (storage::global_storage_registry == nullptr ||
       storage::global_storage_registry->resolve_path(this->names_->dir, &rel) == nullptr)) {
    *problem = NO_FOLDER;
    return false;
  }
  this->call_ = call_id;
  this->nvs_allowed_ = nvs;
  if (!this->request_(path))
    this->answer_(false, this->names_->error[0] != '\0' ? this->names_->error : "failed");
  return true;
}

void RuntimeLanguage::set_directory(const std::string &dir) {
  if (this->names_ == nullptr || dir == this->names_->dir)
    return;
  strncpy(this->names_->dir, dir.c_str(), PATH_MAX_LEN - 1);
  this->names_->dir[PATH_MAX_LEN - 1] = '\0';
  this->listed_ = false;
  this->change_callbacks_.call();
}

void RuntimeLanguage::save_directory(const std::string &dir) {
  if (this->names_ == nullptr || dir == this->names_->dir)
    return;
  if (dir.size() >= PATH_MAX_LEN || (!dir.empty() && (dir.front() != '/' || dir.back() == '/'))) {
    strncpy(this->names_->error, "the language folder must begin with / and not end with it",
            sizeof(this->names_->error) - 1);
    this->not_kept_ = false;
    this->change_callbacks_.call();
    return;
  }
  this->names_->error[0] = '\0';
  this->not_kept_ = false;
  if (this->directory_saver_ != nullptr)
    this->directory_saver_(dir.c_str());
  this->set_directory(dir);
}

void RuntimeLanguage::load(const std::string &path) {
  this->defer([this, path]() { this->load_now_(path.c_str()); });
}

void RuntimeLanguage::load_name(const std::string &name) {
  this->defer([this, name]() { this->load_name_now_(name.c_str()); });
}

void RuntimeLanguage::list_fetch() {
  this->defer([this]() { this->list_now_(); });
}

void RuntimeLanguage::unload() {
  this->defer([this]() { this->unload_now_(); });
}

void RuntimeLanguage::write_template(const std::string &path) {
  this->defer([this, path]() { this->write_template_now_(path.c_str()); });
}

}

#endif
