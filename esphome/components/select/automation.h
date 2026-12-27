#pragma once

#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "select.h"

namespace esphome::select {

template<size_t N, typename... Ts> class SelectIsCondition final : public Condition<Ts...> {
 public:
  SelectIsCondition(Select *parent, const char *const *option_list) : parent_(parent), option_list_(option_list) {}

  bool check(const Ts &...x) override {
    auto current = this->parent_->current_option();
    for (size_t i = 0; i != N; i++) {
      if (current == this->option_list_[i]) {
        return true;
      }
    }
    return false;
  }

 protected:
  Select *parent_;
  const char *const *option_list_;
};

template<typename... Ts> class SelectIsCondition<0, Ts...> final : public Condition<Ts...> {
 public:
  // process_lambda emits lambdas without captures, so they convert to a function pointer
  SelectIsCondition(Select *parent, bool (*f)(const StringRef &, Ts...)) : parent_(parent), f_(f) {}

  bool check(const Ts &...x) override { return this->f_(this->parent_->current_option(), x...); }

 protected:
  Select *parent_;
  bool (*f_)(const StringRef &, Ts...);
};

template<typename... Ts> class SelectOptionReadAction : public Action<Ts...> {
 public:
  explicit SelectOptionReadAction(Select *parent) : parent_(parent) {}
  TEMPLATABLE_VALUE(int, index)
  Trigger<int, std::string, bool> *get_read_trigger() { return &this->read_trigger_; }
  Trigger<int> *get_missing_trigger() { return &this->missing_trigger_; }

  void play(const Ts &...x) override {
    const int index = this->index_.value(x...);
    if (this->parent_ == nullptr || index < 0 || !this->parent_->has_index(static_cast<size_t>(index))) {
      this->missing_trigger_.trigger(index);
      return;
    }
    const auto active = this->parent_->active_index();
    const bool selected = this->parent_->has_state() && active.has_value() && *active == static_cast<size_t>(index);
    this->read_trigger_.trigger(index, std::string(this->parent_->option_at(static_cast<size_t>(index))), selected);
  }

 protected:
  Select *parent_;
  Trigger<int, std::string, bool> read_trigger_;
  Trigger<int> missing_trigger_;
};
}  // namespace esphome::select
