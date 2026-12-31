#pragma once

#include "esphome/core/defines.h"
#ifdef USE_STORE_YAML

#include "esphome/core/component.h"
#include "esphome/core/hal.h"

#ifdef USE_STORE_YAML_EXPORT
#include <functional>

namespace esphome::storage {
class PathStorage;
}  // namespace esphome::storage
#endif  // USE_STORE_YAML_EXPORT

namespace esphome::api {
extern const uint8_t STORE_YAML_DATA[] PROGMEM;
}

namespace esphome::store_yaml {

// "zstd" — published in GetYamlResponse.encoding so clients know how to decompress.
constexpr const char *ENCODING = "zstd";

class StoreYamlComponent : public Component {
 public:
  void setup() override;
  void dump_config() override;

  // Called once from codegen with the PROGMEM blob.
  void set_data(const uint8_t *data, size_t size, size_t uncompressed_size) {
    this->data_ = data;
    this->size_ = size;
    this->uncompressed_size_ = uncompressed_size;
  }
  size_t get_size() const { return this->size_; }
  size_t get_uncompressed_size() const { return this->uncompressed_size_; }

#ifdef USE_STORE_YAML_EXPORT
  /// Export the embedded YAML to a storage path (fork extension, not part of
  /// upstream PR #16445 — its native-API channel has no storage to write to).
  /// The path is resolved through the storage registry (mount-point prefix ->
  /// PathStorage + relative path), so every registered path-based storage
  /// works as a target — including non-VFS ones like nfs_client.
  /// raw=true writes the zstd-compressed EHY1 envelope as a single file at
  /// `path`; raw=false decompresses on-device and recreates the original file
  /// tree (entry yaml + includes/packages) below the directory `path`.
  using ExportCallback = std::function<void(bool)>;
  // False: refused, no callback; else on_done comes once, all files closed
  bool export_to_storage(const char *path, bool raw, ExportCallback &&on_done = nullptr);
  bool export_blob_to_storage(const uint8_t *data, size_t size, size_t uncompressed_size, const char *path,
                              bool raw, ExportCallback &&on_done = nullptr);

 protected:
  struct Export;
  void export_file_();
  void export_dirs_();
  void export_write_();
  void export_close_();
  void export_end_(bool ok);
  Export *export_{nullptr};

 public:
#endif  // USE_STORE_YAML_EXPORT

  // Raw pointer to the PROGMEM blob. On ESP8266 the address is in instruction
  // flash and must be read via `progmem_memcpy`; everywhere else PROGMEM is a
  // no-op and the data is directly addressable.
  const uint8_t *get_data() const { return this->data_; }

 protected:
  // Points to a `const uint8_t[] PROGMEM` array emitted by codegen.
  const uint8_t *data_{nullptr};
  size_t size_{0};
  size_t uncompressed_size_{0};
};

// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
extern StoreYamlComponent *global_store_yaml;

}  // namespace esphome::store_yaml

#endif  // USE_STORE_YAML
