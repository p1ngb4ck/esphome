#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "esphome/components/json/json_util.h"
#include "esphome/core/automation.h"
#include "esphome/core/commands.h"

namespace esphome::commands {

template<typename T> T command_arg(JsonVariantConst value);
template<> bool command_arg<bool>(JsonVariantConst value);
template<> int32_t command_arg<int32_t>(JsonVariantConst value);
template<> float command_arg<float>(JsonVariantConst value);
template<> std::string command_arg<std::string>(JsonVariantConst value);
template<> std::vector<bool> command_arg<std::vector<bool>>(JsonVariantConst value);
template<> std::vector<int32_t> command_arg<std::vector<int32_t>>(JsonVariantConst value);
template<> std::vector<float> command_arg<std::vector<float>>(JsonVariantConst value);
template<> std::vector<std::string> command_arg<std::vector<std::string>>(JsonVariantConst value);

class YamlCommandBase : public Command {
 public:
  YamlCommandBase(const char *const *strings, const CommandArgType *types, uint8_t count)
      : strings_(strings), types_(types), count_(count) {}

  const char *name() const override { return this->strings_[0]; }
  uint8_t arg_count() const override { return this->count_; }
  const char *arg_name(uint8_t index) const override { return this->strings_[1 + index]; }
  CommandArgType arg_type(uint8_t index) const override { return this->types_[index]; }

 protected:
  JsonDocument parse_(const char *args, size_t length, const char **problem) const;

  const char *const *strings_;
  const CommandArgType *types_;
  uint8_t count_;
};

template<typename... Ts> class YamlCommand final : public YamlCommandBase, public Trigger<uint32_t, Ts...> {
 public:
  YamlCommand(const char *const *strings, const CommandArgType *types)
      : YamlCommandBase(strings, types, sizeof...(Ts)) {}

  bool run(const char *args, size_t length, uint32_t call_id, const char **problem) override {
    JsonDocument document = this->parse_(args, length, problem);
    if (*problem != nullptr)
      return false;
    this->run_(document.as<JsonObjectConst>(), call_id, std::index_sequence_for<Ts...>{});
    return true;
  }

 protected:
  template<size_t... S> void run_([[maybe_unused]] JsonObjectConst root, uint32_t call_id, std::index_sequence<S...>) {
    this->trigger(call_id, command_arg<Ts>(root[this->strings_[1 + S]])...);
  }
};

template<typename... Ts> class CommandRespondAction final : public Action<Ts...> {
 public:
  template<typename V> void set_success(V success) { this->success_ = success; }
  template<typename V> void set_error_message(V error) { this->error_message_ = error; }
  void set_data(std::function<void(Ts..., JsonObject)> &&func) {
    this->json_builder_ = std::move(func);
    this->has_data_ = true;
  }

  void play(const Ts &...x) override {
    auto args = std::forward_as_tuple(x...);
    const uint32_t call_id = std::get<0>(args);
    const bool success = this->success_.value(x...);
    const std::string error_message = this->error_message_.value(x...);
    if (this->has_data_) {
      json::JsonBuilder builder;
      this->json_builder_(x..., builder.root());
      auto text = builder.serialize();
      global_commands.respond(call_id, success, error_message.c_str(),
                              reinterpret_cast<const uint8_t *>(text.data()), text.size());
      return;
    }
    global_commands.respond(call_id, success, error_message.c_str());
  }

 protected:
  TemplatableFn<bool, Ts...> success_{[](Ts...) -> bool { return true; }};
  TemplatableValue<std::string, Ts...> error_message_{""};
  std::function<void(Ts..., JsonObject)> json_builder_;
  bool has_data_{false};
};

template<typename... Ts> class CommandFinishAction final : public Action<Ts...> {
 public:
  void play(const Ts &...x) override {
    auto args = std::forward_as_tuple(x...);
    global_commands.finish(std::get<0>(args));
  }
};

}
