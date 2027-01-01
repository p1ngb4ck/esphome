#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include <cstddef>
#include <cstdint>

#include "package_window.h"

namespace esphome::package_manager {

using SymbolLookup = uintptr_t (*)(const char *name, void *ctx);

struct PackageExit {
  void (*fn)(void *);
  void *arg;
};

class LoadedPackage {
 public:
  bool ok() const { return this->ready_; }
  bool releasing() const { return this->releasing_; }
  void *symbol(const char *name) const;
  uint32_t data_bytes() const { return this->data_end_ - this->data_start_; }
  bool owns(const void *address) const;
  bool runs(const void *address) const;

 protected:
  friend class PackageLoader;

  uintptr_t base_{0};
  uint32_t span_{0};
  const uint8_t *image_{nullptr};
  uint32_t data_start_{0};
  uint32_t data_end_{0};
  const uint8_t *symtab_{nullptr};
  const char *strtab_{nullptr};
  const uint32_t *hash_{nullptr};
  uint32_t symbols_{0};
  uintptr_t fini_array_{0};
  uint32_t fini_count_{0};
  uintptr_t fini_{0};
  PackageExit *exits_{nullptr};
  uint16_t exit_count_{0};
  uint16_t exit_capacity_{0};
  LoadedPackage *next_{nullptr};
  const package_window_t *window_{nullptr};
  void *code_mapped_{nullptr};
  void *code_block_{nullptr};
  uint32_t code_pages_{0};
  uint32_t code_bytes_{0};
  uintptr_t init_{0};
  uintptr_t init_array_{0};
  uint32_t init_bytes_{0};
  uintptr_t release_next_{0};
  uint8_t release_part_{0};
  bool ready_{false};
  bool releasing_{false};
};

class PackageLoader {
 public:
  bool prepare(const uint8_t *image, size_t size, LoadedPackage &pkg, SymbolLookup lookup, void *ctx);
  void finish(LoadedPackage &pkg);
  bool load_block(uint8_t *block, size_t size, size_t capacity, LoadedPackage &pkg);
  void unload(LoadedPackage &pkg);
  void begin_unload(LoadedPackage &pkg);
  bool release_step(LoadedPackage &pkg);
  const char *last_error() const { return this->error_; }
  static int at_exit(void (*fn)(void *), void *arg, void *dso);

 protected:
  struct DataPage {
    uintptr_t vaddr;
    void *memory;
    void *mapped;
    uint16_t users;
  };
  struct PageRun {
    uint8_t *memory;
    uint16_t used;
    uint8_t pages;
  };

  bool fail_(const char *error);
  bool load_window_(const uint8_t *image, size_t size, LoadedPackage &pkg, uint8_t *own = nullptr,
                    size_t capacity = 0);
  bool map_pages_(uintptr_t start, uintptr_t end, uint32_t caps);
  bool write_code_(uintptr_t base, const uint8_t *image, uint32_t bytes, uint32_t mapped);
  void release_(LoadedPackage &pkg);
  void unmap_pages_(uintptr_t start, uintptr_t end);
  bool release_page_(uintptr_t vaddr);
  DataPage *page_(uintptr_t vaddr);
  void *take_page_();
  void give_page_(void *memory);
  bool relocate_(LoadedPackage &pkg, const uint8_t *table, uint32_t bytes, SymbolLookup lookup, void *ctx);
  bool relocate_relr_(LoadedPackage &pkg, const uint8_t *image, size_t size, uint32_t table);
  uintptr_t resolve_(const LoadedPackage &pkg, uint32_t index, SymbolLookup lookup, void *ctx);

  DataPage *pages_{nullptr};
  uint16_t page_count_{0};
  uint16_t page_capacity_{0};
  PageRun *runs_{nullptr};
  uint16_t run_count_{0};
  uint16_t run_capacity_{0};
  const char *error_{nullptr};
  char detail_[96]{};
};

}

#endif
