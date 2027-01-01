#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_COMMANDS

#include "esphome/core/commands.h"

#include <esp_chip_info.h>

#include <cstdint>
#include <cstdio>

namespace esphome::esp32 {

inline void chip_revision_command(uint32_t call_id) {
  esp_chip_info_t info;
  esp_chip_info(&info);
  char json[24];
  const int len = snprintf(json, sizeof(json), "{\"revision\":%u}", static_cast<unsigned>(info.revision));
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(len));
}

}

#endif
