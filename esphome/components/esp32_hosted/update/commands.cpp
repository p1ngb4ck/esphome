#include "esphome/core/defines.h"

#ifdef USE_ESP32_HOSTED_COMMANDS

#include "esp32_hosted_update.h"

#include "esphome/components/json/json_util.h"
#ifdef USE_ESP32_HOSTED_SERIAL
#include "esphome/components/preferences/nvs_slots.h"
#endif
#include "esphome/core/commands.h"
#include "esphome/core/helpers.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace esphome::esp32_hosted {

enum HostedRun : uint8_t {
  RUN_UART_LOG,
  RUN_SERIAL_SETTINGS,
  RUN_SERIAL_PORTS,
  RUN_UPDATE_SOURCE,
  RUN_UPDATE_CHECK,
  RUN_UPDATE_INSTALL,
  RUN_UPDATE_STATE,
};

static constexpr uint8_t COMMAND_ARGS_MAX = 5;

struct HostedCommand {
  const char *name;
  const char *args[COMMAND_ARGS_MAX];
  CommandArgType types[COMMAND_ARGS_MAX];
  uint8_t count;
  uint8_t run;
};

static constexpr HostedCommand COMMANDS[] = {
#ifdef USE_ESP32_HOSTED_SERIAL
    {"c6_uart_log", {"enabled"}, {COMMAND_ARG_BOOL}, 1, RUN_UART_LOG},
    {"c6_serial_settings",
     {"enabled", "port", "boot_pin"},
     {COMMAND_ARG_BOOL, COMMAND_ARG_STRING, COMMAND_ARG_INT},
     3,
     RUN_SERIAL_SETTINGS},
    {"c6_serial_ports", {}, {}, 0, RUN_SERIAL_PORTS},
#endif
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
    {"c6_update_source", {"path"}, {COMMAND_ARG_STRING}, 1, RUN_UPDATE_SOURCE},
#endif
    {"c6_update_check", {}, {}, 0, RUN_UPDATE_CHECK},
    {"c6_update_install", {}, {}, 0, RUN_UPDATE_INSTALL},
    {"c6_update_state", {}, {}, 0, RUN_UPDATE_STATE},
};

static constexpr uint16_t COMMAND_COUNT = sizeof(COMMANDS) / sizeof(COMMANDS[0]);

static size_t copy_text(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min<size_t>(strlen(text), size - 1);
  std::memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

class HostedCommands final : public CommandProvider {
 public:
  void set_target(Esp32HostedUpdate *target) { this->target_ = target; }

  uint16_t command_count() const override { return COMMAND_COUNT; }

  size_t command_name(uint16_t index, char *buffer, size_t size) const override {
    return copy_text(index < COMMAND_COUNT ? COMMANDS[index].name : "", buffer, size);
  }

  uint8_t command_arg_count(uint16_t index) const override {
    return index < COMMAND_COUNT ? COMMANDS[index].count : 0;
  }

  size_t command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const override {
    const bool known = index < COMMAND_COUNT && arg < COMMANDS[index].count;
    return copy_text(known ? COMMANDS[index].args[arg] : "", buffer, size);
  }

  CommandArgType command_arg_type(uint16_t index, uint8_t arg) const override {
    const bool known = index < COMMAND_COUNT && arg < COMMANDS[index].count;
    return known ? COMMANDS[index].types[arg] : COMMAND_ARG_STRING;
  }

  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override {
    const HostedCommand *command = nullptr;
    for (const HostedCommand &candidate : COMMANDS) {
      if (strcmp(candidate.name, name) == 0) {
        command = &candidate;
        break;
      }
    }
    if (command == nullptr)
      return false;
    JsonDocument document;
    if (command->count != 0 && args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonObjectConst root = document.as<JsonObjectConst>();
    for (uint8_t i = 0; i < command->count; i++) {
      if (root[command->args[i]].isNull()) {
        *problem = "missing argument";
        return false;
      }
    }
    const char *error = nullptr;
    switch (command->run) {
#ifdef USE_ESP32_HOSTED_SERIAL
      case RUN_UART_LOG:
        if (this->target_ == nullptr) {
          error = "no update";
        } else if (!this->target_->set_serial_log(root[command->args[0]].as<bool>())) {
          error = this->target_->is_serial_enabled() ? "UART log not started" : "serial route off";
        }
        break;
      case RUN_SERIAL_SETTINGS:
        if (this->target_ == nullptr) {
          error = "no update";
        } else if (this->target_->is_busy()) {
          error = "busy";
        } else {
          const char *port = root[command->args[1]].as<const char *>();
          error = this->target_->set_serial_settings(root[command->args[0]].as<bool>(),
                                                     C6Serial::port_id(port != nullptr ? port : ""),
                                                     root[command->args[2]].as<int32_t>());
        }
        break;
      case RUN_SERIAL_PORTS: {
        if (this->target_ == nullptr) {
          error = "no update";
          break;
        }
        const char *names[C6Serial::PORTS_MAX];
        uart::UARTComponent *uarts[C6Serial::PORTS_MAX];
        const uint8_t count = C6Serial::ports(names, uarts, C6Serial::PORTS_MAX);
        const char *chosen = "";
        JsonDocument answer;
        JsonArray list = answer["ports"].to<JsonArray>();
        for (uint8_t i = 0; i < count; i++) {
          list.add(names[i]);
          if (C6Serial::port_id(names[i]) == this->target_->get_serial_port())
            chosen = names[i];
        }
        answer["enabled"] = this->target_->is_serial_enabled();
        answer["port"] = chosen;
        answer["boot_pin"] = this->target_->get_serial_boot_pin();
        JsonArray pins = answer["free_pins"].to<JsonArray>();
        const uint64_t free = preferences::nvs_slots_free_pins(this->target_);
        for (int pin = 0; pin < 64; pin++) {
          if ((free >> pin) & 1u)
            pins.add(pin);
        }
        std::string text;
        serializeJson(answer, text);
        global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(text.data()), text.size());
        return true;
      }
#endif
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
      case RUN_UPDATE_SOURCE: {
        const char *path = root[command->args[0]].as<const char *>();
        if (this->target_ == nullptr || !this->target_->takes_storage_path()) {
          error = "no storage update";
        } else if (this->target_->is_busy()) {
          error = "busy";
        } else {
          this->target_->set_storage_path(path != nullptr ? path : "");
        }
        break;
      }
#endif
      case RUN_UPDATE_CHECK:
        if (this->target_ == nullptr) {
          error = "no update";
        } else if (this->target_->is_busy()) {
          error = "busy";
        } else {
          this->target_->check();
        }
        break;
      case RUN_UPDATE_INSTALL:
        if (this->target_ == nullptr) {
          error = "no update";
        } else if (this->target_->is_busy()) {
          error = "busy";
        } else if (this->target_->state != update::UPDATE_STATE_AVAILABLE) {
          error = "no new version";
        } else {
          this->target_->perform(false);
          if (!this->target_->is_busy() && !this->target_->is_waiting())
            error = this->target_->update_info.summary.c_str();
        }
        break;
      case RUN_UPDATE_STATE: {
        if (this->target_ == nullptr) {
          error = "no update";
          break;
        }
        const update::UpdateInfo &info = this->target_->update_info;
        // The minimal firmware can carry the same version text as the main one
        const bool minimal =
            global_esp32_hosted != nullptr && global_esp32_hosted->get_firmware() == CoprocessorFirmware::MINIMAL;
        char answer[192];
        const int written = snprintf(answer, sizeof(answer),
                                     "{\"installing\":%s,\"progress\":%.0f,\"current\":\"%s\",\"latest\":\"%s\"}",
                                     this->target_->state == update::UPDATE_STATE_INSTALLING ? "true" : "false",
                                     info.has_progress ? info.progress : 0.0f,
                                     minimal ? "" : info.current_version.c_str(), info.latest_version.c_str());
        if (written <= 0 || static_cast<size_t>(written) >= sizeof(answer)) {
          error = "answer too long";
          break;
        }
        global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(answer),
                                static_cast<size_t>(written));
        return true;
      }
      default:
        return false;
    }
    if (error != nullptr) {
      *problem = error;
      return false;
    }
    global_commands.finish(call_id);
    return true;
  }

 protected:
  Esp32HostedUpdate *target_{nullptr};
};

static HostedCommands provider;

void register_commands(Esp32HostedUpdate *target) {
  provider.set_target(target);
  global_commands.add_provider(&provider);
}

}

#endif
