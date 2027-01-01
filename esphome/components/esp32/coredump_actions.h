#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_COREDUMP_ACTIONS

#include "esphome/core/alloc_helpers.h"
#include "esphome/core/commands.h"
#include "esphome/core/helpers.h"

#include <esp_core_dump.h>
#include <esp_flash.h>

#include <algorithm>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

namespace esphome::esp32 {

static constexpr size_t COREDUMP_CHUNK_SIZE = 32 * 1024;
static constexpr size_t COREDUMP_JSON_HEAD = 64;
static constexpr size_t COREDUMP_BASE64_STEP = 9;

inline void coredump_answer(uint32_t call_id, bool success, const char *error, const uint8_t *data, size_t len) {
  global_commands.respond(call_id, success, error, data, len);
}

inline void coredump_info_command(uint32_t call_id) {
  size_t address = 0;
  size_t size = 0;
  char json[256];
  if (esp_core_dump_image_get(&address, &size) != ESP_OK || size == 0) {
    const int len = snprintf(json, sizeof(json), "{\"present\":false}");
    coredump_answer(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(len));
    return;
  }
  RAMAllocator<esp_core_dump_summary_t> allocator(RAMAllocator<esp_core_dump_summary_t>::ALLOC_EXTERNAL);
  esp_core_dump_summary_t *summary = allocator.allocate(1);
  char reason[64] = "";
  esp_core_dump_get_panic_reason(reason, sizeof(reason));
  for (char *c = reason; *c != '\0'; c++) {
    if (*c == '"' || *c == '\\' || static_cast<unsigned char>(*c) < 0x20)
      *c = ' ';
  }
  int len;
  if (summary != nullptr && esp_core_dump_get_summary(summary) == ESP_OK) {
    summary->exc_task[sizeof(summary->exc_task) - 1] = '\0';
    len = snprintf(json, sizeof(json),
                   "{\"present\":true,\"size\":%u,\"elf_sha256\":\"%.64s\",\"task\":\"%s\",\"pc\":\"0x%08" PRIx32
                   "\",\"reason\":\"%s\"}",
                   static_cast<unsigned>(size), reinterpret_cast<const char *>(summary->app_elf_sha256),
                   summary->exc_task, summary->exc_pc, reason);
  } else {
    len = snprintf(json, sizeof(json), "{\"present\":true,\"size\":%u,\"reason\":\"%s\"}",
                   static_cast<unsigned>(size), reason);
  }
  if (summary != nullptr)
    allocator.deallocate(summary, 1);
  coredump_answer(call_id, true, "", reinterpret_cast<const uint8_t *>(json), static_cast<size_t>(len));
}

inline void coredump_read_command(uint32_t call_id, int32_t offset) {
  size_t address = 0;
  size_t size = 0;
  if (esp_core_dump_image_get(&address, &size) != ESP_OK || offset < 0 || static_cast<size_t>(offset) > size) {
    coredump_answer(call_id, false, "No crash dump at this offset", nullptr, 0);
    return;
  }
  const size_t len = std::min(COREDUMP_CHUNK_SIZE, size - static_cast<size_t>(offset));
  RAMAllocator<uint8_t> allocator(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *chunk = allocator.allocate(len == 0 ? 1 : len);
  if (chunk == nullptr) {
    coredump_answer(call_id, false, "No PSRAM for the chunk", nullptr, 0);
    return;
  }
  if (len > 0 && esp_flash_read(nullptr, chunk, address + offset, len) != ESP_OK) {
    allocator.deallocate(chunk, len);
    coredump_answer(call_id, false, "Reading the crash dump failed", nullptr, 0);
    return;
  }
  const size_t text_size = COREDUMP_JSON_HEAD + 4 * ((len + 2) / 3) + 2;
  uint8_t *text = allocator.allocate(text_size);
  if (text == nullptr) {
    allocator.deallocate(chunk, len == 0 ? 1 : len);
    coredump_answer(call_id, false, "No PSRAM for the chunk", nullptr, 0);
    return;
  }
  size_t used = snprintf(reinterpret_cast<char *>(text), COREDUMP_JSON_HEAD, "{\"offset\":%d,\"length\":%u,\"data\":\"",
                         static_cast<int>(offset), static_cast<unsigned>(len));
  for (size_t pos = 0; pos < len; pos += COREDUMP_BASE64_STEP) {
    const std::string part = base64_encode(chunk + pos, std::min<size_t>(COREDUMP_BASE64_STEP, len - pos));
    std::memcpy(text + used, part.data(), part.size());
    used += part.size();
  }
  text[used++] = '"';
  text[used++] = '}';
  allocator.deallocate(chunk, len == 0 ? 1 : len);
  coredump_answer(call_id, true, "", text, used);
  allocator.deallocate(text, text_size);
}

inline void coredump_erase_command(uint32_t call_id) {
  const bool erased = esp_core_dump_image_erase() == ESP_OK;
  static constexpr char ANSWER[] = "{\"erased\":true}";
  if (erased) {
    coredump_answer(call_id, true, "", reinterpret_cast<const uint8_t *>(ANSWER), sizeof(ANSWER) - 1);
  } else {
    coredump_answer(call_id, false, "Erasing the crash dump failed", nullptr, 0);
  }
}

}

#endif
