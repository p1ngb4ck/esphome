#pragma once

#include "esphome/core/defines.h"

#ifdef USE_LVGL

#include "esphome/core/automation.h"
#include "esphome/core/helpers.h"
#include "esphome/components/lvgl/lvgl_esphome.h"

#include <tuple>

#if defined(USE_LVGL_CONFIG_CACHE) && defined(USE_PACKAGE_MANAGER)
#include "esphome/components/package_manager/package_manager.h"
#endif

namespace esphome::lvgl {

template<typename... Ts> class DisplayInvalidationAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  TEMPLATABLE_VALUE(bool, enabled)
  void play(const Ts &...x) override { this->parent_->set_invalidation(this->enabled_.value(x...)); }
};

#if defined(USE_LVGL_CONFIG_CACHE) && defined(USE_PACKAGE_MANAGER)
static constexpr const char *CONFIG_BLOB = ".lvgl";

template<typename... Ts> class ConfigGeneratedCondition : public Condition<Ts...>, public Parented<LvglComponent> {
 public:
  bool check(const Ts &...x) override { return this->parent_->config_generated(); }
};

template<typename... Ts> class ConfigRestoreAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_manager(package_manager::PackageManager *manager) { this->manager_ = manager; }
  void play_complex(const Ts &...x) override {
    this->num_running_++;
    this->args_ = std::make_tuple(x...);
    this->manager_->blob_load(CONFIG_BLOB, [this](const uint8_t *data, uint32_t len) {
      this->parent_->config_restore(data, len);
      this->play_next_tuple_(this->args_);
    });
  }
  void play(const Ts &...x) override {}

 protected:
  package_manager::PackageManager *manager_{nullptr};
  std::tuple<Ts...> args_;
};

template<typename... Ts> class ConfigStoreAction : public Action<Ts...>, public Parented<LvglComponent> {
 public:
  void set_manager(package_manager::PackageManager *manager) { this->manager_ = manager; }
  void play(const Ts &...x) override {
    const size_t size = this->parent_->config_state_size();
    RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
    uint8_t *buffer = allocator.allocate(size);
    if (buffer == nullptr)
      return;
    this->parent_->config_state_save(buffer, size, this->parent_->config_fingerprint_now());
    this->manager_->blob_store(CONFIG_BLOB, buffer, static_cast<uint32_t>(size), [buffer, size](bool) {
      RAMAllocator<uint8_t> freeing(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
      freeing.deallocate(buffer, size);
    });
  }

 protected:
  package_manager::PackageManager *manager_{nullptr};
};
#endif

}  // namespace esphome::lvgl

#endif
