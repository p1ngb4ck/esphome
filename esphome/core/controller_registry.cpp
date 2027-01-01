#include "esphome/core/controller_registry.h"

#ifdef USE_CONTROLLER_REGISTRY

#include "esphome/core/helpers.h"

namespace esphome {

RuntimeController **ControllerRegistry::runtime_{nullptr};
uint8_t ControllerRegistry::runtime_count_{0};

void ControllerRegistry::add_runtime_controller(RuntimeController *controller) {
  RAMAllocator<RuntimeController *> allocator(RAMAllocator<RuntimeController *>::ALLOC_INTERNAL);
  RuntimeController **grown = allocator.allocate(runtime_count_ + 1);
  if (grown == nullptr)
    return;
  for (uint8_t i = 0; i < runtime_count_; i++)
    grown[i] = runtime_[i];
  grown[runtime_count_] = controller;
  if (callback_change_begin != nullptr)
    callback_change_begin(true);
  RuntimeController **old = runtime_;
  runtime_ = grown;
  if (old != nullptr)
    allocator.deallocate(old, runtime_count_);
  runtime_count_++;
  if (callback_change_end != nullptr)
    callback_change_end();
  note_registration(&ControllerRegistry::remove_runtime_controller_, controller, nullptr, nullptr);
}

void ControllerRegistry::remove_runtime_controller(RuntimeController *controller) {
  for (uint8_t i = 0; i < runtime_count_; i++) {
    if (runtime_[i] != controller)
      continue;
    for (uint8_t j = i; j + 1 < runtime_count_; j++)
      runtime_[j] = runtime_[j + 1];
    RAMAllocator<RuntimeController *> allocator(RAMAllocator<RuntimeController *>::ALLOC_INTERNAL);
    if (runtime_count_ == 1) {
      allocator.deallocate(runtime_, 1);
      runtime_ = nullptr;
    }
    runtime_count_--;
    return;
  }
}

void ControllerRegistry::remove_runtime_controller_(void *controller, void *first, void *second) {
  if (callback_change_begin != nullptr && !callback_change_begin(false)) {
    retry_registration_undo();
    return;
  }
  remove_runtime_controller(static_cast<RuntimeController *>(controller));
  if (callback_change_end != nullptr)
    callback_change_end();
}

}

#endif
