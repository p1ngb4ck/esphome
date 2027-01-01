#include "esphome/core/defines.h"

#ifdef USE_ESP32_HOSTED_LOG_COMMAND

#include "esp32_hosted.h"

#include "esphome/components/json/json_util.h"
#include "esphome/core/commands.h"

#include <algorithm>
#include <cstring>

namespace esphome::esp32_hosted {

static constexpr const char *LOG_COMMAND = "c6_log";
static constexpr const char *LOG_LEVEL = "level";

class LogCommand final : public CommandProvider {
 public:
  uint16_t command_count() const override { return 1; }

  size_t command_name(uint16_t index, char *buffer, size_t size) const override {
    return copy_text_(index == 0 ? LOG_COMMAND : "", buffer, size);
  }

  uint8_t command_arg_count(uint16_t index) const override { return index == 0 ? 1 : 0; }

  size_t command_arg_name(uint16_t index, uint8_t arg, char *buffer, size_t size) const override {
    return copy_text_(index == 0 && arg == 0 ? LOG_LEVEL : "", buffer, size);
  }

  CommandArgType command_arg_type(uint16_t index, uint8_t arg) const override {
    return index == 0 && arg == 0 ? COMMAND_ARG_INT : COMMAND_ARG_STRING;
  }

  bool run_command(const char *name, const char *args, size_t length, uint32_t call_id,
                   const char **problem) override {
    if (strcmp(name, LOG_COMMAND) != 0)
      return false;
    JsonDocument document;
    if (args != nullptr && length != 0)
      document = json::parse_json(reinterpret_cast<const uint8_t *>(args), length);
    const JsonVariantConst level = document.as<JsonObjectConst>()[LOG_LEVEL];
    if (level.isNull()) {
      *problem = "missing argument";
      return false;
    }
    const C6LogSetter setter = get_c6_log_setter();
    if (setter == nullptr) {
      *problem = "no C6 log link";
      return false;
    }
    if (!setter(static_cast<uint8_t>(level.as<int32_t>()))) {
      *problem = "not sent";
      return false;
    }
    global_commands.finish(call_id);
    return true;
  }

 protected:
  static size_t copy_text_(const char *text, char *buffer, size_t size) {
    if (size == 0)
      return 0;
    const size_t length = std::min<size_t>(strlen(text), size - 1);
    std::memcpy(buffer, text, length);
    buffer[length] = '\0';
    return length;
  }
};

static LogCommand log_command;

void register_log_command() { global_commands.add_provider(&log_command); }

}

#endif
