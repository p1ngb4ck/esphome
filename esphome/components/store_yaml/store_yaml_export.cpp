#include "store_yaml.h"

#if defined(USE_STORE_YAML) && defined(USE_STORE_YAML_EXPORT)

#include <cstdlib>
#include <cstring>
#include <new>

#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

#ifdef USE_ESP32
#include <esp_heap_caps.h>
#endif

// Minimal prototypes for the two symbols we use from the vendored
// zstddeclib.c amalgamation (its full header is internal to that file).
extern "C" {
size_t ZSTD_decompress(void *dst, size_t dst_capacity, const void *src, size_t src_size);
unsigned ZSTD_isError(size_t code);
}

namespace esphome::store_yaml {

static const char *const TAG = "store_yaml";

static constexpr uint8_t ENVELOPE_MAGIC[4] = {'E', 'H', 'Y', '1'};
static constexpr size_t MAX_EXPORT_PATH = 512;

// Little-endian readers — the envelope is packed with struct.pack("<...").
static uint16_t read_u16_le(const uint8_t *p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }
static uint32_t read_u32_le(const uint8_t *p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

struct StoreYamlComponent::Export {
  storage::PathStorage *ps{nullptr};
  ExportCallback on_done;
  // The decompressed envelope; nullptr for a raw export
  uint8_t *out{nullptr};
  size_t out_size{0};
  size_t off{0};
  uint32_t left{0};
  size_t written_files{0};
  const uint8_t *content{nullptr};
  size_t content_len{0};
  size_t dir_pos{1};
  storage::StreamHandle stream{};
  storage::StorageError error{storage::StorageError::STORAGE_ERROR_OK};
  char norm[MAX_EXPORT_PATH]{};
  char base[MAX_EXPORT_PATH]{};
  char path[MAX_EXPORT_PATH]{};
};

void StoreYamlComponent::export_dirs_() {
  Export &e = *this->export_;
  const size_t len = strlen(e.path);
  while (e.dir_pos < len) {
    const size_t i = e.dir_pos++;
    if (e.path[i] != '/' || e.path[i - 1] == '/')
      continue;
    e.path[i] = '\0';
    const storage::StorageError err =
        storage::global_storage_worker->async_mkdir(e.ps, e.path, [this, i](storage::StorageError result) {
          if (result != storage::StorageError::STORAGE_ERROR_OK &&
              result != storage::StorageError::STORAGE_ERROR_ALREADY_EXISTS) {
            ESP_LOGE(TAG, "mkdir '%.*s' failed (%s)", static_cast<int>(i), this->export_->path,
                     storage::error_to_string(result));
            this->export_end_(false);
            return;
          }
          this->export_dirs_();
        });
    e.path[i] = '/';
    if (err != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "mkdir for '%s' failed (%s)", e.path, storage::error_to_string(err));
      this->export_end_(false);
    }
    return;
  }
  this->export_write_();
}

void StoreYamlComponent::export_write_() {
  Export &e = *this->export_;
  const storage::StorageError err =
      storage::global_storage_worker->begin_write(e.ps, e.path, &e.stream, [this](storage::StorageError opened) {
        Export &e = *this->export_;
        if (opened != storage::StorageError::STORAGE_ERROR_OK) {
          ESP_LOGE(TAG, "Writing '%s' failed (%s)", e.path, storage::error_to_string(opened));
          this->export_end_(false);
          return;
        }
        if (e.content_len == 0) {
          this->export_close_();
          return;
        }
        e.error = storage::global_storage_worker->write_chunk(e.stream, e.content, e.content_len,
                                                              [this](storage::StorageError written) {
                                                                this->export_->error = written;
                                                                this->export_close_();
                                                              });
        if (e.error != storage::StorageError::STORAGE_ERROR_OK)
          this->export_close_();
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK) {
    ESP_LOGE(TAG, "Writing '%s' failed (%s)", e.path, storage::error_to_string(err));
    this->export_end_(false);
  }
}

void StoreYamlComponent::export_close_() {
  auto closed = [this](storage::StorageError result) {
    Export &e = *this->export_;
    if (e.error == storage::StorageError::STORAGE_ERROR_OK)
      e.error = result;
    if (e.error != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Writing '%s' failed (%s)", e.path, storage::error_to_string(e.error));
      this->export_end_(false);
      return;
    }
    e.written_files++;
    this->export_file_();
  };
  const storage::StorageError err = storage::global_storage_worker->end_write(this->export_->stream, closed);
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    closed(err);
}

void StoreYamlComponent::export_end_(bool ok) {
  Export *e = this->export_;
  this->export_ = nullptr;
  if (!ok) {
    ESP_LOGE(TAG, "YAML export to '%s' failed after %zu file(s)", e->norm, e->written_files);
  } else if (e->out == nullptr) {
    ESP_LOGI(TAG, "Exported compressed YAML envelope (%zu bytes) to '%s'", e->content_len, e->norm);
  } else {
    ESP_LOGI(TAG, "Exported %zu YAML file(s) below '%s'", e->written_files, e->norm);
  }
  const ExportCallback on_done = std::move(e->on_done);
  free(e->out);  // NOLINT
  e->~Export();
  RAMAllocator<Export>().deallocate(e, 1);
  if (on_done)
    on_done(ok);
}

bool StoreYamlComponent::export_to_storage(const char *path, bool raw, ExportCallback &&on_done) {
  return this->export_blob_to_storage(this->data_, this->size_, this->uncompressed_size_, path, raw,
                                      std::move(on_done));
}

bool StoreYamlComponent::export_blob_to_storage(const uint8_t *data, size_t size, size_t uncompressed_size,
                                                const char *path, bool raw, ExportCallback &&on_done) {
  if (this->export_ != nullptr) {
    ESP_LOGE(TAG, "An export is already running");
    return false;
  }
  if (data == nullptr || size == 0) {
    ESP_LOGE(TAG, "No embedded YAML available");
    return false;
  }
  if (path == nullptr || path[0] != '/' || strlen(path) >= MAX_EXPORT_PATH) {
    ESP_LOGE(TAG, "Export path must be absolute and shorter than %u chars", (unsigned) MAX_EXPORT_PATH);
    return false;
  }
  if (storage::global_storage_registry == nullptr || storage::global_storage_worker == nullptr) {
    ESP_LOGE(TAG, "Storage registry not available (is the storage component configured?)");
    return false;
  }

  // Normalize: strip trailing slashes ("/nfs/" == "/nfs", "/nfs/config/" ==
  // "/nfs/config") so the base/relative join below never produces empty path
  // segments — a trailing slash otherwise turns into a bogus mkdir of an
  // empty-named directory.
  char norm[MAX_EXPORT_PATH];
  size_t norm_len = strlen(path);
  memcpy(norm, path, norm_len + 1);
  while (norm_len > 1 && norm[norm_len - 1] == '/') {
    norm[--norm_len] = '\0';
  }

  // Resolve the mount-point prefix once: every file of one export lands on
  // the same storage device, addressed by its storage-relative path.
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(norm, &rel);
  if (ps == nullptr) {
    ESP_LOGE(TAG, "No storage mounted for '%s'", norm);
    return false;
  }

  // PROGMEM is a no-op on every platform this action supports (ESP32 / host)
  // — the blob is directly addressable.
  if (raw) {
    // The compressed EHY1 envelope as-is; decompress off-device
    // (zstd CLI / Python `compression.zstd`).
    if (rel == nullptr || rel[0] == '\0' || strcmp(rel, "/") == 0) {
      ESP_LOGE(TAG, "raw export needs a file path, '%s' is a mount root", norm);
      return false;
    }
    void *mem = RAMAllocator<Export>().allocate(1);
    if (mem == nullptr) {
      ESP_LOGE(TAG, "No memory for the export");
      return false;
    }
    this->export_ = new (mem) Export();
    Export &e = *this->export_;
    e.ps = ps;
    e.on_done = std::move(on_done);
    e.content = data;
    e.content_len = size;
    memcpy(e.norm, norm, norm_len + 1);
    strcpy(e.path, rel);
    this->export_dirs_();
    return true;
  }

  // Decompressed export: one-shot decode into a single buffer, PSRAM
  // preferred. Envelope size == uncompressed size is known from codegen, so
  // no streaming machinery is needed; configs are small by nature.
  const size_t out_size = uncompressed_size;
  uint8_t *out = nullptr;
#ifdef USE_ESP32
  out = static_cast<uint8_t *>(heap_caps_malloc(out_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
#endif
  if (out == nullptr)
    out = static_cast<uint8_t *>(malloc(out_size));  // NOLINT
  if (out == nullptr) {
    ESP_LOGE(TAG, "Cannot allocate %zu bytes for decompression (no PSRAM?) — use raw: true instead", out_size);
    return false;
  }

  // Storage-relative base directory of the export; may be empty when the
  // target is the mount root itself (e.g. path == "/data").
  const char *base = (rel != nullptr && strcmp(rel, "/") != 0) ? rel : "";

  void *mem = nullptr;
  const size_t res = ZSTD_decompress(out, out_size, data, size);
  if (ZSTD_isError(res) || res != out_size) {
    ESP_LOGE(TAG, "zstd decompression failed (result %zu, expected %zu)", res, out_size);
  } else if (out_size < 8 || memcmp(out, ENVELOPE_MAGIC, 4) != 0) {
    ESP_LOGE(TAG, "Invalid envelope (bad magic)");
  } else if ((mem = RAMAllocator<Export>().allocate(1)) == nullptr) {
    ESP_LOGE(TAG, "No memory for the export");
  }
  if (mem == nullptr) {
    free(out);  // NOLINT
    return false;
  }
  this->export_ = new (mem) Export();
  Export &e = *this->export_;
  e.ps = ps;
  e.on_done = std::move(on_done);
  e.out = out;
  e.out_size = out_size;
  e.left = read_u32_le(out + 4);
  e.off = 8;
  memcpy(e.norm, norm, norm_len + 1);
  strcpy(e.base, base);
  this->export_file_();
  return true;
}

void StoreYamlComponent::export_file_() {
  Export &e = *this->export_;
  if (e.left == 0) {
    if (e.out != nullptr && e.off != e.out_size) {
      ESP_LOGW(TAG, "Envelope has %zu trailing bytes (ignored)", e.out_size - e.off);
    }
    this->export_end_(true);
    return;
  }
  e.left--;
  // Envelope: magic(4) | u32 count | { u16 path_len | path | u32 len | content }
  if (e.off + 2 > e.out_size) {
    this->export_end_(false);
    return;
  }
  const uint16_t path_len = read_u16_le(e.out + e.off);
  e.off += 2;
  char env_rel[MAX_EXPORT_PATH];
  if (e.off + path_len + 4 > e.out_size || path_len == 0 || path_len >= sizeof(env_rel)) {
    this->export_end_(false);
    return;
  }
  memcpy(env_rel, e.out + e.off, path_len);
  env_rel[path_len] = '\0';
  e.off += path_len;
  const uint32_t content_len = read_u32_le(e.out + e.off);
  e.off += 4;
  if (e.off + content_len > e.out_size) {
    this->export_end_(false);
    return;
  }
  // Envelope paths are relative; reject what could escape the target directory
  if (env_rel[0] == '/' || strstr(env_rel, "..") != nullptr) {
    ESP_LOGE(TAG, "Refusing unsafe envelope path '%s'", env_rel);
    this->export_end_(false);
    return;
  }
  const int n = e.base[0] != '\0' ? snprintf(e.path, sizeof(e.path), "%s/%s", e.base, env_rel)
                                  : snprintf(e.path, sizeof(e.path), "%s", env_rel);
  if (n < 0 || static_cast<size_t>(n) >= sizeof(e.path)) {
    ESP_LOGE(TAG, "Target path too long for '%s'", env_rel);
    this->export_end_(false);
    return;
  }
  e.content = e.out + e.off;
  e.content_len = content_len;
  e.off += content_len;
  e.dir_pos = 1;
  this->export_dirs_();
}

}  // namespace esphome::store_yaml

#endif  // USE_STORE_YAML && USE_STORE_YAML_EXPORT
