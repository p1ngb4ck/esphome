#include "preferences_backup.h"

#if defined(USE_PREFERENCES_COMMANDS) && defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)

#include "esphome/components/json/json_util.h"
#include "esphome/core/application.h"
#include "esphome/core/commands.h"
#include "esphome/core/log.h"

#include <algorithm>
#include <cstring>

namespace esphome::preferences {

static const char *const TAG = "preferences.commands";

enum SettingsRun : uint8_t {
  RUN_EXPORT,
  RUN_IMPORT,
};

static constexpr uint8_t COMMAND_ARGS_MAX = 4;

struct SettingsCommand {
  const char *name;
  const char *args[COMMAND_ARGS_MAX];
  uint8_t count;
  uint8_t bools;
  uint8_t run;
};

static constexpr SettingsCommand COMMANDS[] = {
    {"settings_export", {"path", "format"}, 2, 0, RUN_EXPORT},
    {"settings_import", {"path", "format", "text", "reboot"}, 4, 0x08, RUN_IMPORT},
};

static constexpr uint16_t COMMAND_COUNT = sizeof(COMMANDS) / sizeof(COMMANDS[0]);

static bool s_reboot = false;

static size_t copy_text(const char *text, char *buffer, size_t size) {
  if (size == 0)
    return 0;
  const size_t length = std::min<size_t>(strlen(text), size - 1);
  std::memcpy(buffer, text, length);
  buffer[length] = '\0';
  return length;
}

static void restart_device() { App.safe_reboot(); }

static void answer(uint32_t call_id, bool success, const char *error) {
  const bool reboot = success && s_reboot;
  s_reboot = false;
  global_commands.respond(call_id, success, error);
  if (reboot) {
    ESP_LOGI(TAG, "Rebooting to apply imported settings");
    settings_restart(&restart_device);
  }
}

class SettingsCommands final : public CommandProvider {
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
    const bool flag =
        index < COMMAND_COUNT && arg < COMMANDS[index].count && ((COMMANDS[index].bools >> arg) & 1) != 0;
    return flag ? COMMAND_ARG_BOOL : COMMAND_ARG_STRING;
  }

  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override {
    const SettingsCommand *command = nullptr;
    for (const SettingsCommand &candidate : COMMANDS) {
      if (strcmp(candidate.name, name) == 0) {
        command = &candidate;
        break;
      }
    }
    if (command == nullptr)
      return false;
    JsonDocument document;
    if (args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonObjectConst root = document.as<JsonObjectConst>();
    const auto text = [&](uint8_t index) {
      const char *value = root[command->args[index]].as<const char *>();
      return value != nullptr ? value : "";
    };
    const char *path = text(0);
    const char *format = text(1);
    if (format[0] == '\0')
      format = "kv";
    if (command->run == RUN_EXPORT) {
      if (path[0] == '\0') {
        *problem = "missing argument";
        return false;
      }
      return settings_export_start(path, format, &answer, call_id, problem);
    }
    const char *content = text(2);
    if ((path[0] == '\0') == (content[0] == '\0')) {
      *problem = "exactly one of path or text";
      return false;
    }
    JsonVariantConst flag = root[command->args[3]];
    const bool reboot = flag.is<const char *>() ? (std::strcmp(flag.as<const char *>(), "true") == 0 ||
                                                   std::strcmp(flag.as<const char *>(), "1") == 0)
                                                : flag.as<bool>();
    if (content[0] != '\0') {
      if (!settings_import_text(content, strlen(content), format, problem, reboot))
        return false;
      s_reboot = reboot;
      answer(call_id, true, "");
      return true;
    }
    if (!settings_import_start(path, format, &answer, call_id, problem, reboot))
      return false;
    s_reboot = reboot;
    return true;
  }
};

static SettingsCommands provider;

void register_commands() { global_commands.add_provider(&provider); }

}

#endif
