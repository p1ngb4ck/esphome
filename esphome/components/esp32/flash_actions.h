#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_COMMANDS

#include "esphome/core/commands.h"

#include <esp_flash.h>
#include <esp_image_format.h>
#include <esp_ota_ops.h>
#include <sdkconfig.h>

#include <cinttypes>
#include <cstdint>
#include <cstdio>

namespace esphome::esp32 {

inline void flash_info_command(uint32_t call_id) {
  uint32_t id = 0;
  uint32_t size = 0;
  if (esp_flash_read_id(esp_flash_default_chip, &id) != ESP_OK ||
      esp_flash_get_physical_size(esp_flash_default_chip, &size) != ESP_OK) {
    global_commands.respond(call_id, false, "Reading the flash ID failed");
    return;
  }
  char json[80];
  const int len = snprintf(json, sizeof(json), "{\"id\":\"%06" PRIx32 "\",\"size\":%" PRIu32 ",\"frequency\":\"%uMHZ\"}",
                           id & 0xFFFFFF, size, static_cast<unsigned>(CONFIG_ESPTOOLPY_FLASHFREQ_VAL));
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(len));
}

inline void flash_verify_command(uint32_t call_id) {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_pos_t position = {.offset = running->address, .size = running->size};
  esp_image_metadata_t metadata{};
  const bool ok = esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &position, &metadata) == ESP_OK;
  char json[96];
  const int len = snprintf(json, sizeof(json), "{\"ok\":%s,\"frequency\":\"%uMHZ\",\"bytes\":%" PRIu32 "}",
                           ok ? "true" : "false", static_cast<unsigned>(CONFIG_ESPTOOLPY_FLASHFREQ_VAL),
                           ok ? metadata.image_len : 0);
  global_commands.respond(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(len));
}

}

#endif
