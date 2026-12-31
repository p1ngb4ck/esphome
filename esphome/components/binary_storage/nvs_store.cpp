#include "nvs_store.h"

#if defined(USE_BINARY_STORAGE_NVS) || defined(USE_ESP32_PREFERENCES_STORAGE) || defined(USE_PREFERENCES_BACKUP)

#include "esphome/core/log.h"

#include <nvs_flash.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace esphome {
namespace binary_storage {

static const char *const TAG = "binary_storage.nvs";

// uint32 key -> NVS string key: decimal, matching esp32 preferences (uint32_to_str) so a future
// preferences adoption can share this namespace. An NVS key is at most 15 chars; a uint32 is <= 10.
static void key_to_str(uint32_t key, char *out, size_t len) { snprintf(out, len, "%u", (unsigned int) key); }

// Same integer form as esp32/preferences.cpp (FORMAT_V2)
static constexpr unsigned I64_LENGTH_SHIFT = 56;

static esp_err_t read_value(nvs_handle_t handle, const char *key, void *out, size_t cap, size_t *len) {
  esp_err_t err = nvs_get_blob(handle, key, nullptr, len);
  if (err == ESP_OK) {
    if (out == nullptr)
      return ESP_OK;
    return *len > cap ? ESP_ERR_NVS_INVALID_LENGTH : nvs_get_blob(handle, key, out, len);
  }
  if (err != ESP_ERR_NVS_NOT_FOUND && err != ESP_ERR_NVS_TYPE_MISMATCH)
    return err;
  uint64_t value = 0;
  err = nvs_get_u64(handle, key, &value);
  if (err == ESP_OK) {
    *len = sizeof(value);
  } else {
    int64_t stored = 0;
    err = nvs_get_i64(handle, key, &stored);
    if (err != ESP_OK)
      return err == ESP_ERR_NVS_TYPE_MISMATCH ? ESP_ERR_NVS_NOT_FOUND : err;
    value = static_cast<uint64_t>(stored);
    *len = static_cast<size_t>(value >> I64_LENGTH_SHIFT);
    if (*len == 0 || *len >= sizeof(value))
      return ESP_ERR_NVS_NOT_FOUND;
  }
  if (out == nullptr)
    return ESP_OK;
  if (*len > cap)
    return ESP_ERR_NVS_INVALID_LENGTH;
  memcpy(out, &value, *len);
  return ESP_OK;
}

// A null partition_label means the system default NVS partition (nvs_flash_init / nvs_open); a label
// selects a dedicated one (..._partition variants). This lets one class serve both a YAML-configured
// dedicated store and, from C++, the system "nvs" partition (e.g. for preferences).
static esp_err_t nvs_init_for(const char *label) {
  return label != nullptr ? nvs_flash_init_partition(label) : nvs_flash_init();
}
static esp_err_t nvs_erase_for(const char *label) {
  return label != nullptr ? nvs_flash_erase_partition(label) : nvs_flash_erase();
}
static const char *label_str(const char *label) { return label != nullptr ? label : "nvs"; }

void NVSStore::setup() {
  if (this->ensure_initialized() != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "NVS init failed for partition '%s'", this->partition_label_);
    this->mark_failed();
    return;
  }
  if (storage::global_storage_registry != nullptr) {
    if (storage::global_storage_registry->register_storage(this) != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Storage registration failed");
      this->mark_failed();
    }
  }
}

storage::StorageError NVSStore::ensure_initialized() {
  if (this->initialized_)
    return storage::StorageError::STORAGE_ERROR_OK;
  esp_err_t err = nvs_init_for(this->partition_label_);
  if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    // Empty or version-bumped medium: erase and re-init. This is the detect-and-format path an
    // external device hits on first boot; an internal partition already laid out is the fast case.
    ESP_LOGW(TAG, "NVS partition '%s' empty/outdated, formatting", label_str(this->partition_label_));
    err = nvs_erase_for(this->partition_label_);
    if (err == ESP_OK)
      err = nvs_init_for(this->partition_label_);
  }
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs init('%s'): %s", label_str(this->partition_label_), esp_err_to_name(err));
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  }
  this->initialized_ = true;
  return storage::StorageError::STORAGE_ERROR_OK;
}

bool NVSStore::open_() {
  if (this->opened_)
    return true;
  if (!this->initialized_ && this->ensure_initialized() != storage::StorageError::STORAGE_ERROR_OK)
    return false;
  esp_err_t err = this->partition_label_ != nullptr
                      ? nvs_open_from_partition(this->partition_label_, this->namespace_, NVS_READWRITE, &this->handle_)
                      : nvs_open(this->namespace_, NVS_READWRITE, &this->handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "nvs_open('%s','%s'): %s", label_str(this->partition_label_), this->namespace_, esp_err_to_name(err));
    return false;
  }
  this->opened_ = true;
  return true;
}

storage::StorageError NVSStore::get(uint32_t key, uint8_t *buf, size_t len, size_t *got) {
  *got = 0;
  if (!this->open_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  char k[16];
  key_to_str(key, k, sizeof(k));
  size_t need = 0;
  const esp_err_t err = read_value(this->handle_, k, buf, len, &need);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
  if (err == ESP_ERR_NVS_INVALID_LENGTH)
    return storage::StorageError::STORAGE_ERROR_INVALID_ARGS;  // caller should query get_size() first
  if (err != ESP_OK)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  *got = need;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError NVSStore::set(uint32_t key, const uint8_t *data, size_t len) {
  if (!this->open_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  char k[16];
  key_to_str(key, k, sizeof(k));
  esp_err_t err = nvs_set_blob(this->handle_, k, data, len);
  if (err == ESP_OK)
    err = nvs_commit(this->handle_);
  return err == ESP_OK ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError NVSStore::set_batch(const char *ns, const storage::KvItem *items, size_t count) {
  if (!this->initialized_ && this->ensure_initialized() != storage::StorageError::STORAGE_ERROR_OK)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  nvs_handle_t handle = 0;
  esp_err_t err = this->partition_label_ != nullptr
                      ? nvs_open_from_partition(this->partition_label_, ns, NVS_READWRITE, &handle)
                      : nvs_open(ns, NVS_READWRITE, &handle);
  if (err != ESP_OK)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  bool changed = false;
  for (size_t i = 0; i < count && err == ESP_OK; i++) {
    if (items[i].type == 'e') {
      err = nvs_erase_all(handle);
      changed = changed || err == ESP_OK;
      continue;
    }
    if (items[i].key == nullptr)
      continue;
    if (items[i].value == nullptr) {
      err = nvs_erase_key(handle, items[i].key);
    } else if (items[i].type == 'b') {
      err = nvs_set_i8(handle, items[i].key, static_cast<int8_t>(std::strtol(items[i].value, nullptr, 0)));
    } else if (items[i].type == 'u') {
      err = nvs_set_u32(handle, items[i].key, static_cast<uint32_t>(std::strtoul(items[i].value, nullptr, 0)));
    } else if (items[i].type == storage::KV_BLOB) {
      err = nvs_set_blob(handle, items[i].key, items[i].value, items[i].len);
      if (err != ESP_OK)
        ESP_LOGE(TAG, "storing key %s failed (%s)", items[i].key, esp_err_to_name(err));
    } else {
      err = nvs_set_str(handle, items[i].key, items[i].value);
    }
    if (items[i].value == nullptr && err == ESP_ERR_NVS_NOT_FOUND)
      err = ESP_OK;
    else if (err == ESP_OK)
      changed = true;
  }
  if (err == ESP_OK && changed)
    err = nvs_commit(handle);
  nvs_close(handle);
  return err == ESP_OK ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

storage::StorageError NVSStore::get_batch(const char *ns, storage::KvRead *items, size_t count) {
  for (size_t i = 0; i < count; i++) {
    items[i].len = 0;
    if (items[i].type == storage::KV_BLOB)
      items[i].err = storage::StorageError::STORAGE_ERROR_NOT_FOUND;
    if (items[i].out != nullptr && items[i].cap > 0)
      items[i].out[0] = '\0';
  }
  if (!this->initialized_ && this->ensure_initialized() != storage::StorageError::STORAGE_ERROR_OK)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  nvs_handle_t handle = 0;
  esp_err_t err = this->partition_label_ != nullptr
                      ? nvs_open_from_partition(this->partition_label_, ns, NVS_READONLY, &handle)
                      : nvs_open(ns, NVS_READONLY, &handle);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return storage::StorageError::STORAGE_ERROR_OK;
  if (err != ESP_OK)
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  for (size_t i = 0; i < count; i++) {
    if (items[i].key == nullptr || items[i].out == nullptr || items[i].cap == 0)
      continue;
    if (items[i].type == 'b' || items[i].type == 'u') {
      int8_t small = 0;
      uint32_t number = 0;
      const bool found = items[i].type == 'b' ? nvs_get_i8(handle, items[i].key, &small) == ESP_OK
                                              : nvs_get_u32(handle, items[i].key, &number) == ESP_OK;
      const int written = !found ? -1
                          : items[i].type == 'b' ? snprintf(items[i].out, items[i].cap, "%d", small)
                                                 : snprintf(items[i].out, items[i].cap, "%lu", static_cast<unsigned long>(number));
      items[i].len = written > 0 && static_cast<size_t>(written) < items[i].cap ? static_cast<size_t>(written) : 0;
      if (items[i].len == 0)
        items[i].out[0] = '\0';
      continue;
    }
    if (items[i].type == storage::KV_BLOB) {
      size_t need = 0;
      const esp_err_t rerr = read_value(handle, items[i].key, items[i].out, items[i].cap, &need);
      if (rerr == ESP_ERR_NVS_NOT_FOUND)
        continue;
      if (rerr == ESP_ERR_NVS_INVALID_LENGTH) {
        items[i].len = need;
        items[i].err = storage::StorageError::STORAGE_ERROR_INVALID_ARGS;
        continue;
      }
      items[i].len = rerr == ESP_OK ? need : 0;
      items[i].err =
          rerr == ESP_OK ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_READ_ERROR;
      continue;
    }
    size_t len = items[i].cap;
    if (nvs_get_str(handle, items[i].key, items[i].out, &len) == ESP_OK && len > 0) {
      items[i].len = len - 1;
    } else {
      items[i].out[0] = '\0';
    }
  }
  nvs_close(handle);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError NVSStore::erase(uint32_t key) {
  if (!this->open_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  char k[16];
  key_to_str(key, k, sizeof(k));
  esp_err_t err = nvs_erase_key(this->handle_, k);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return storage::StorageError::STORAGE_ERROR_OK;  // idempotent: erasing an absent key is success
  if (err == ESP_OK)
    err = nvs_commit(this->handle_);
  return err == ESP_OK ? storage::StorageError::STORAGE_ERROR_OK : storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
}

bool NVSStore::has(uint32_t key) {
  if (!this->open_())
    return false;
  char k[16];
  key_to_str(key, k, sizeof(k));
  size_t need = 0;
  return read_value(this->handle_, k, nullptr, 0, &need) == ESP_OK;
}

storage::StorageError NVSStore::get_size(uint32_t key, size_t *out) {
  *out = 0;
  if (!this->open_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  char k[16];
  key_to_str(key, k, sizeof(k));
  size_t need = 0;
  const esp_err_t err = read_value(this->handle_, k, nullptr, 0, &need);
  if (err == ESP_ERR_NVS_NOT_FOUND)
    return storage::StorageError::STORAGE_ERROR_NOT_FOUND;
  if (err != ESP_OK)
    return storage::StorageError::STORAGE_ERROR_READ_ERROR;
  *out = need;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError NVSStore::list_keys(bool (*callback)(uint32_t key, size_t size, void *ctx), void *ctx) {
  if (!this->open_())
    return storage::StorageError::STORAGE_ERROR_NOT_READY;
  // A null partition_label means the system default partition; nvs_entry_find needs its real name.
  const char *part = this->partition_label_ != nullptr ? this->partition_label_ : NVS_DEFAULT_PART_NAME;
  nvs_iterator_t it = nullptr;
  esp_err_t err = nvs_entry_find(part, this->namespace_, NVS_TYPE_ANY, &it);
  while (err == ESP_OK && it != nullptr) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    // Keys are decimal (key_to_str's "%u"); skip anything that does not round-trip to a uint32.
    char *end = nullptr;
    unsigned long parsed = strtoul(info.key, &end, 10);
    if (end != nullptr && *end == '\0') {
      size_t need = 0;
      if (read_value(this->handle_, info.key, nullptr, 0, &need) == ESP_OK &&
          !callback(static_cast<uint32_t>(parsed), need, ctx)) {
        nvs_release_iterator(it);
        return storage::StorageError::STORAGE_ERROR_OK;  // callback asked to stop
      }
    }
    err = nvs_entry_next(&it);
  }
  nvs_release_iterator(it);
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError NVSStore::format() {
  // Destructive: drop the handle, erase the whole partition, re-init empty.
  if (this->opened_) {
    nvs_close(this->handle_);
    this->opened_ = false;
  }
  this->initialized_ = false;
  esp_err_t err = nvs_erase_for(this->partition_label_);
  if (err == ESP_OK)
    err = nvs_init_for(this->partition_label_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "format('%s'): %s", label_str(this->partition_label_), esp_err_to_name(err));
    return storage::StorageError::STORAGE_ERROR_WRITE_ERROR;
  }
  this->initialized_ = true;
  return storage::StorageError::STORAGE_ERROR_OK;
}

storage::StorageError NVSStore::get_info(storage::StorageInfo *info) {
  info->id = this->storage_id_;
  info->name = this->storage_name_ != nullptr ? this->storage_name_ : label_str(this->partition_label_);
  info->kind = "nvs";
  info->total_bytes = 0;  // NVS does not expose a simple byte total
  info->free_bytes = 0;
  info->block_size = 0;
  info->is_mounted = this->initialized_;
  info->is_removable = false;
  info->is_read_only = false;
  return storage::StorageError::STORAGE_ERROR_OK;
}

void NVSStore::dump_config() {
  ESP_LOGCONFIG(TAG, "NVS key-value store:");
  ESP_LOGCONFIG(TAG, "  Partition: %s", label_str(this->partition_label_));
  ESP_LOGCONFIG(TAG, "  Namespace: %s", this->namespace_);
}

}  // namespace binary_storage
}  // namespace esphome

#endif  // USE_BINARY_STORAGE_NVS || USE_ESP32_PREFERENCES_STORAGE || USE_PREFERENCES_BACKUP
