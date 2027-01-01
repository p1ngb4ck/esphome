#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "esphome/core/automation.h"
#include "esphome/core/defines.h"
#include "esphome/core/entity_base.h"

namespace esphome {
namespace package_manager {

struct IdEntry {
  const char *name;
  void *addr;
  uint32_t type;
};

void set_core_ids(const IdEntry *entries, size_t count);
bool register_ids(const void *owner, const IdEntry *entries, size_t count);
void unregister_ids(const void *owner);
void *query(const char *name, uint32_t type);
uint8_t list_ids(uint32_t type, const char **names, uint8_t max);
bool entity_key_free(const EntityBase *entity);
bool pin_claim(const char *path, const char *value, bool shared);

class Handler {
 public:
  using Fn = bool (*)(std::string, int);
  Handler(const char *name, Fn fn) : name_(name), fn_(fn) {}
  Handler(const char *name, Condition<std::string, int> *condition, Trigger<std::string, int> *trigger)
      : name_(name), condition_(condition), trigger_(trigger) {}
  const char *get_name() const { return this->name_; }
  bool run(const std::string &text, int number) {
    if (this->fn_ != nullptr)
      return this->fn_(text, number);
    if (this->trigger_ == nullptr || (this->condition_ != nullptr && !this->condition_->check(text, number)))
      return false;
    this->trigger_->trigger(text, number);
    return true;
  }

 protected:
  const char *name_;
  Fn fn_{nullptr};
  Condition<std::string, int> *condition_{nullptr};
  Trigger<std::string, int> *trigger_{nullptr};
};

void register_handler(Handler *handler);
void unregister_handler(Handler *handler);
bool call(const char *name, const std::string &text = std::string(), int number = 0);
bool call_all(const char *name, const std::string &text = std::string(), int number = 0);

}
}

extern "C" void *package_manager_query_id(const char *name, uint32_t type);
