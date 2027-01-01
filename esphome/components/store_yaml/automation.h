#pragma once

#include "esphome/core/defines.h"
#if defined(USE_STORE_YAML) && defined(USE_STORE_YAML_EXPORT)

#include "esphome/core/automation.h"
#include "store_yaml.h"

namespace esphome::store_yaml {

// store_yaml.export_to_storage: write the embedded YAML to a storage path —
// raw compressed envelope (raw: true) or decompressed original file tree
// (raw: false, default). Fork extension on top of upstream PR #16445.
template<typename... Ts> class ExportToStorageAction : public Action<Ts...> {
 public:
  explicit ExportToStorageAction(StoreYamlComponent *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(std::string, path)
  void set_raw(bool raw) { this->raw_ = raw; }
  Trigger<std::string> *get_done_trigger() { return &this->done_trigger_; }
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play_complex(const Ts &...x) override {
    this->num_running_++;
    const std::string path = this->path_.value(x...);
    auto finish = [this, path, x...](bool ok) {
      if (ok) {
        this->done_trigger_.trigger(path);
      } else {
        this->error_trigger_.trigger(path);
      }
      this->play_next_(x...);
    };
    if (this->parent_ == nullptr || !this->parent_->export_to_storage(path.c_str(), this->raw_, finish))
      finish(false);
  }

 protected:
  void play(const Ts &...x) override {}

  StoreYamlComponent *parent_;
  bool raw_{false};
  Trigger<std::string> done_trigger_;
  Trigger<std::string> error_trigger_;
};

}  // namespace esphome::store_yaml

#endif  // USE_STORE_YAML && USE_STORE_YAML_EXPORT
