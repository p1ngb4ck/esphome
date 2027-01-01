#include "commands.h"

#include <cstdio>
#include <cstring>

#include "esphome/core/application.h"

namespace esphome {

static constexpr uint32_t COMMAND_TIMEOUT_MS = 30000;
static constexpr uint32_t COMMAND_ID_MASK = 0x7FFFFFFF;

CommandRegistry global_commands;

static const CommandHooks HOOKS = {
    []() -> uint16_t { return global_commands.count(); },
    [](uint16_t index, char *buffer, size_t size) -> size_t { return global_commands.name(index, buffer, size); },
    [](const char *name, const char *args, size_t length, CommandAnswer answer, void *context) {
      global_commands.call(name, args, length, answer, context);
    },
    [](void *context) { global_commands.drop(context); },
};

static size_t escaped_size(const char *text) {
  size_t size = 0;
  for (const char *c = text; *c != '\0'; c++) {
    const auto value = static_cast<uint8_t>(*c);
    size += value == '"' || value == '\\' ? 2 : value < 0x20 ? 6 : 1;
  }
  return size;
}

static size_t escape(char *out, const char *text) {
  size_t size = 0;
  for (const char *c = text; *c != '\0'; c++) {
    const auto value = static_cast<uint8_t>(*c);
    if (value == '"' || value == '\\') {
      out[size++] = '\\';
      out[size++] = *c;
    } else if (value < 0x20) {
      size += snprintf(out + size, 7, "\\u%04x", value);
    } else {
      out[size++] = *c;
    }
  }
  return size;
}

static constexpr char ENVELOPE_SUCCESS[] = "{\"success\":";
static constexpr char ENVELOPE_ERROR[] = ",\"error\":\"";
static constexpr char ENVELOPE_DATA[] = "\",\"data\":";

size_t CommandRegistry::envelope_size(const char *error, size_t length) {
  return sizeof(ENVELOPE_SUCCESS) - 1 + 5 + sizeof(ENVELOPE_ERROR) - 1 + escaped_size(error) +
         sizeof(ENVELOPE_DATA) - 1 + (length != 0 ? length : 4) + 1 + 1;
}

size_t CommandRegistry::envelope(char *buffer, size_t size, bool success, const char *error, const uint8_t *data,
                                 size_t length) {
  if (size < envelope_size(error, length))
    return 0;
  size_t at = 0;
  const auto put = [&](const char *text, size_t count) {
    std::memcpy(buffer + at, text, count);
    at += count;
  };
  put(ENVELOPE_SUCCESS, sizeof(ENVELOPE_SUCCESS) - 1);
  put(success ? "true" : "false", success ? 4 : 5);
  put(ENVELOPE_ERROR, sizeof(ENVELOPE_ERROR) - 1);
  at += escape(buffer + at, error);
  put(ENVELOPE_DATA, sizeof(ENVELOPE_DATA) - 1);
  if (data != nullptr && length != 0) {
    put(reinterpret_cast<const char *>(data), length);
  } else {
    put("null", 4);
  }
  buffer[at++] = '}';
  buffer[at] = '\0';
  return at;
}

void CommandRegistry::add(Command *command) {
  this->commands_.push_back(command);
  note_registration(&CommandRegistry::remove_, this, command, nullptr);
  this->changed_();
}

void CommandRegistry::add_provider(CommandProvider *provider) {
  this->providers_.push_back(provider);
  note_registration(&CommandRegistry::remove_provider_, this, provider, nullptr);
  this->changed_();
}

void CommandRegistry::remove_(void *registry, void *command, void *) {
  auto *self = static_cast<CommandRegistry *>(registry);
  if (std::erase(self->commands_, static_cast<Command *>(command)) == 0)
    return;
  if (self->commands_.empty())
    std::vector<Command *>().swap(self->commands_);
  self->changed_();
}

void CommandRegistry::remove_provider_(void *registry, void *provider, void *) {
  auto *self = static_cast<CommandRegistry *>(registry);
  if (std::erase(self->providers_, static_cast<CommandProvider *>(provider)) == 0)
    return;
  if (self->providers_.empty())
    std::vector<CommandProvider *>().swap(self->providers_);
  self->changed_();
}

void CommandRegistry::changed_() {
  const bool empty = this->commands_.empty() && this->providers_.empty();
  command_hooks = empty ? nullptr : &HOOKS;
  if (empty) {
    for (auto &pending : this->pending_) {
      if (pending.call_id != 0)
        this->respond(pending.call_id, false, "gone");
    }
  }
  this->change_callbacks_.call();
}

uint16_t CommandRegistry::count() const {
  size_t total = this->commands_.size();
  for (const CommandProvider *provider : this->providers_)
    total += provider->command_count();
  return static_cast<uint16_t>(total);
}

size_t CommandRegistry::copy_(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min<size_t>(strlen(text), size - 1);
  std::memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

const CommandProvider *CommandRegistry::provider_of_(uint16_t &index) const {
  index -= this->commands_.size();
  for (const CommandProvider *provider : this->providers_) {
    const uint16_t count = provider->command_count();
    if (index < count)
      return provider;
    index -= count;
  }
  return nullptr;
}

size_t CommandRegistry::name(uint16_t index, char *buffer, size_t size) const {
  if (index < this->commands_.size())
    return copy_(this->commands_[index]->name(), buffer, size);
  const CommandProvider *provider = this->provider_of_(index);
  return provider != nullptr ? provider->command_name(index, buffer, size) : copy_("", buffer, size);
}

uint8_t CommandRegistry::arg_count(uint16_t index) const {
  if (index < this->commands_.size())
    return this->commands_[index]->arg_count();
  const CommandProvider *provider = this->provider_of_(index);
  return provider != nullptr ? provider->command_arg_count(index) : 0;
}

size_t CommandRegistry::arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const {
  if (index < this->commands_.size())
    return copy_(this->commands_[index]->arg_name(arg), buffer, size);
  const CommandProvider *provider = this->provider_of_(index);
  return provider != nullptr ? provider->command_arg_name(index, arg, buffer, size) : copy_("", buffer, size);
}

CommandArgType CommandRegistry::arg_type(uint16_t index, uint8_t arg) const {
  if (index < this->commands_.size())
    return this->commands_[index]->arg_type(arg);
  const CommandProvider *provider = this->provider_of_(index);
  return provider != nullptr ? provider->command_arg_type(index, arg) : COMMAND_ARG_STRING;
}

const void *CommandRegistry::owner(uint16_t index) const {
  if (index < this->commands_.size())
    return this->commands_[index];
  return this->provider_of_(index);
}

void CommandRegistry::call(const char *name, const char *args, size_t length, CommandAnswer answer, void *context) {
  Pending *slot = nullptr;
  for (auto &pending : this->pending_) {
    if (pending.call_id == 0) {
      slot = &pending;
      break;
    }
  }
  if (slot == nullptr) {
    answer(context, false, "busy", nullptr, 0);
    return;
  }
  this->next_call_id_ = (this->next_call_id_ + 1) & COMMAND_ID_MASK;
  if (this->next_call_id_ == 0)
    this->next_call_id_ = 1;
  const uint32_t call_id = this->next_call_id_;
  *slot = {call_id, answer, context};
  App.scheduler.set_timeout(slot, COMMAND_TIMEOUT_MS, [this, call_id]() { this->respond(call_id, false, "timeout"); });
  const char *problem = nullptr;
  bool started = false;
  bool found = false;
  for (Command *command : this->commands_) {
    if (strcmp(command->name(), name) != 0)
      continue;
    found = true;
    started = command->run(args, length, call_id, &problem);
    break;
  }
  for (size_t i = 0; !found && i < this->providers_.size(); i++) {
    started = this->providers_[i]->run_command(name, args, length, call_id, &problem);
    found = started || problem != nullptr;
  }
  if (!started)
    this->respond(call_id, false, !found ? "unknown command" : problem != nullptr ? problem : "failed");
}

void CommandRegistry::respond(uint32_t call_id, bool success, const char *error, const uint8_t *data, size_t length) {
  for (auto &pending : this->pending_) {
    if (pending.call_id != call_id || call_id == 0)
      continue;
    const Pending found = pending;
    App.scheduler.cancel_timeout(&pending);
    pending = {};
    found.answer(found.context, success, error, data, length);
    return;
  }
}

bool CommandRegistry::over_serial(uint32_t call_id) const {
  for (const auto &pending : this->pending_) {
    if (pending.call_id == call_id && call_id != 0)
      return this->serial_answer_ != nullptr && pending.answer == this->serial_answer_;
  }
  return false;
}

void CommandRegistry::drop(void *context) {
  for (auto &pending : this->pending_) {
    if (pending.call_id == 0 || pending.context != context)
      continue;
    App.scheduler.cancel_timeout(&pending);
    pending = {};
  }
}

void CommandRegistry::drop_answers(CommandAnswer answer) {
  for (auto &pending : this->pending_) {
    if (pending.call_id == 0 || pending.answer != answer)
      continue;
    App.scheduler.cancel_timeout(&pending);
    pending = {};
  }
}

}
