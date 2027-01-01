#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "esphome/core/entity_base.h"
#include "esphome/core/helpers.h"

namespace esphome {

enum CommandArgType : uint8_t {
  COMMAND_ARG_BOOL = 0,
  COMMAND_ARG_INT = 1,
  COMMAND_ARG_FLOAT = 2,
  COMMAND_ARG_STRING = 3,
  COMMAND_ARG_BOOL_ARRAY = 4,
  COMMAND_ARG_INT_ARRAY = 5,
  COMMAND_ARG_FLOAT_ARRAY = 6,
  COMMAND_ARG_STRING_ARRAY = 7,
};

class Command {
 public:
  virtual const char *name() const = 0;
  virtual uint8_t arg_count() const = 0;
  virtual const char *arg_name(uint8_t index) const = 0;
  virtual CommandArgType arg_type(uint8_t index) const = 0;
  virtual bool run(const char *args, size_t length, uint32_t call_id, const char **problem) = 0;
};

class CommandProvider {
 public:
  virtual uint16_t command_count() const = 0;
  virtual size_t command_name(uint16_t index, char *buffer, size_t size) const = 0;
  virtual uint8_t command_arg_count(uint16_t) const { return 0; }
  virtual size_t command_arg_name(uint16_t, uint8_t, char *, size_t) const { return 0; }
  virtual CommandArgType command_arg_type(uint16_t, uint8_t) const { return COMMAND_ARG_STRING; }
  virtual bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                           const char **problem) = 0;
};

class CommandRegistry {
 public:
  void add(Command *command);
  void add_provider(CommandProvider *provider);
  const std::vector<Command *> &commands() const { return this->commands_; }

  uint16_t count() const;
  size_t name(uint16_t index, char *buffer, size_t size) const;
  uint8_t arg_count(uint16_t index) const;
  size_t arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const;
  CommandArgType arg_type(uint16_t index, uint8_t arg) const;
  const void *owner(uint16_t index) const;
  void call(const char *name, const char *args, size_t length, CommandAnswer answer, void *context);
  void drop(void *context);
  void drop_answers(CommandAnswer answer);
  void respond(uint32_t call_id, bool success, const char *error, const uint8_t *data = nullptr, size_t length = 0);
  void finish(uint32_t call_id) { this->respond(call_id, true, ""); }
  void set_serial_answer(CommandAnswer answer) { this->serial_answer_ = answer; }
  bool over_serial(uint32_t call_id) const;

  template<typename F> void add_on_change_callback(F &&callback) {
    this->change_callbacks_.add(std::forward<F>(callback));
  }

  static size_t envelope_size(const char *error, size_t length);
  static size_t envelope(char *buffer, size_t size, bool success, const char *error, const uint8_t *data,
                         size_t length);

 protected:
  static constexpr uint8_t PENDING = 8;
  struct Pending {
    uint32_t call_id;
    CommandAnswer answer;
    void *context;
  };
  static size_t copy_(const char *text, char *buffer, size_t size);
  const CommandProvider *provider_of_(uint16_t &index) const;
  static void remove_(void *registry, void *command, void *unused);
  static void remove_provider_(void *registry, void *provider, void *unused);
  void changed_();

  std::vector<Command *> commands_;
  std::vector<CommandProvider *> providers_;
  CallbackManager<void()> change_callbacks_;
  CommandAnswer serial_answer_{nullptr};
  std::array<Pending, PENDING> pending_{};
  uint32_t next_call_id_{0};
};

extern CommandRegistry global_commands;

}
