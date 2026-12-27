#include "commands.h"

#ifdef USE_ESP32_COMMANDS

#include "chip_revision.h"
#include "coredump_actions.h"
#include "flash_actions.h"
#include "nvs_actions.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/commands.h"

#include <algorithm>
#include <cstring>

namespace esphome::esp32 {

enum Esp32Run : uint8_t {
  RUN_CHIP_REVISION,
  RUN_FLASH_INFO,
  RUN_FLASH_VERIFY,
  RUN_NVS_LIST,
  RUN_NVS_ERASE,
  RUN_COREDUMP_INFO,
  RUN_COREDUMP_READ,
  RUN_COREDUMP_ERASE,
};

static constexpr uint8_t COMMAND_ARGS_MAX = 2;

struct Esp32Command {
  const char *name;
  const char *args[COMMAND_ARGS_MAX];
  CommandArgType types[COMMAND_ARGS_MAX];
  uint8_t count;
  uint8_t run;
};

static constexpr Esp32Command COMMANDS[] = {
    {"chip_revision", {}, {}, 0, RUN_CHIP_REVISION},
    {"flash_info", {}, {}, 0, RUN_FLASH_INFO},
    {"flash_verify", {}, {}, 0, RUN_FLASH_VERIFY},
    {"nvs_list", {"namespace", "page"}, {COMMAND_ARG_STRING, COMMAND_ARG_INT}, 2, RUN_NVS_LIST},
    {"nvs_erase", {"namespace", "key"}, {COMMAND_ARG_STRING, COMMAND_ARG_STRING}, 2, RUN_NVS_ERASE},
#ifdef USE_ESP32_COREDUMP_ACTIONS
    {"coredump_info", {}, {}, 0, RUN_COREDUMP_INFO},
    {"coredump_read", {"offset"}, {COMMAND_ARG_INT}, 1, RUN_COREDUMP_READ},
    {"coredump_erase", {}, {}, 0, RUN_COREDUMP_ERASE},
#endif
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

class Esp32Commands final : public CommandProvider {
 public:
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
    const Esp32Command *command = nullptr;
    for (const Esp32Command &candidate : COMMANDS) {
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
    const auto text = [&](uint8_t index) {
      const char *value = root[command->args[index]].as<const char *>();
      return value != nullptr ? value : "";
    };
    switch (command->run) {
      case RUN_CHIP_REVISION:
        chip_revision_command(call_id);
        return true;
      case RUN_FLASH_INFO:
        flash_info_command(call_id);
        return true;
      case RUN_FLASH_VERIFY:
        flash_verify_command(call_id);
        return true;
      case RUN_NVS_LIST:
        nvs_list_command(call_id, text(0), root[command->args[1]].as<int32_t>());
        return true;
      case RUN_NVS_ERASE:
        nvs_erase_command(call_id, text(0), text(1));
        return true;
#ifdef USE_ESP32_COREDUMP_ACTIONS
      case RUN_COREDUMP_INFO:
        coredump_info_command(call_id);
        return true;
      case RUN_COREDUMP_READ:
        coredump_read_command(call_id, root[command->args[0]].as<int32_t>());
        return true;
      case RUN_COREDUMP_ERASE:
        coredump_erase_command(call_id);
        return true;
#endif
      default:
        return false;
    }
  }
};

static Esp32Commands provider;

void register_commands() { global_commands.add_provider(&provider); }

}

#endif
