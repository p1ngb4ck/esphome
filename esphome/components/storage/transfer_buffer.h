#pragma once
#include "esphome/core/defines.h"
// ESP32-only in fact as well as in name: the arena is external RAM reached through
// heap_caps_malloc, and codegen only sets the define when the psram component is configured
// (_transfer_buffer_final_validate enforces that). Spelling USE_ESP32 out keeps every other
// target -- and the host build the C++ unit tests use -- from reaching for esp_heap_caps.h.
#if defined(USE_STORAGE_TRANSFER_BUFFER) && defined(USE_ESP32)

#include <atomic>
#include <cstddef>
#include <cstdint>

#include "esphome/core/component.h"

namespace esphome::storage {

// Optional PSRAM staging buffer for file transfers. Consumers borrow it with single-owner
// semantics and give it back when done; its memory exists only while it is borrowed. Purely
// additive: when the buffer is disabled, busy, too small or PSRAM is short, every consumer
// falls back to its plain streaming path -- no behavior depends on it.
class TransferBuffer : public Component {
 public:
  void setup() override;
  void dump_config() override;

  void set_size(size_t size) { this->size_ = size; }
  // Removes the 80%-of-PSRAM safety line for explicit sizes; a failing allocation then
  // remains the only (graceful) guard.
  void set_override_limit(bool v) { this->override_limit_ = v; }

  // Single-owner borrow, callable from any task (atomic claim). Allocates and returns `need`
  // bytes when they fit and nobody holds the buffer, nullptr otherwise -- callers must treat a
  // nullptr as "stream instead", never as an error.
  uint8_t *try_acquire(size_t need);
  void release();
  size_t capacity() const { return this->usable_ ? this->size_ : 0; }

 protected:
  size_t size_{0};
  bool override_limit_{false};
  bool usable_{false};
  uint8_t *buf_{nullptr};
  std::atomic<bool> busy_{false};
};

extern TransferBuffer *global_transfer_buffer;  // NOLINT(cppcoreguidelines-avoid-non-const-global-variables)

}  // namespace esphome::storage
#endif  // USE_STORAGE_TRANSFER_BUFFER && USE_ESP32
