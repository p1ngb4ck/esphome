#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32_COMMANDS

#include "nvs_browse.h"

#include "esphome/core/application.h"
#include "esphome/core/commands.h"
#include "esphome/core/helpers.h"

#include <cstdio>
#include <cstring>

namespace esphome::esp32 {

static constexpr size_t NVS_LIST_PAGE = 20;
static constexpr size_t NVS_LIST_BUFFER = 4096;
static constexpr char NVS_ERASE_EVERYTHING[] = "*";

inline void nvs_list_command(uint32_t call_id, const char *name, int32_t page) {
  RAMAllocator<char> allocator(RAMAllocator<char>::ALLOC_EXTERNAL);
  char *json = allocator.allocate(NVS_LIST_BUFFER);
  if (json == nullptr) {
    global_commands.respond(call_id, false, "No PSRAM for the answer");
    return;
  }
  size_t len = 0;
  auto put = [&](const char *format, auto... args) {
    if (len < NVS_LIST_BUFFER)
      len += snprintf(json + len, NVS_LIST_BUFFER - len, format, args...);
  };
  char usage[48];
  nvs_browse::usage_text(usage, sizeof(usage));
  if (name[0] == '\0') {
    nvs_browse::Namespace found[nvs_browse::MAX_NAMESPACES];
    const size_t count = nvs_browse::namespaces(found, nvs_browse::MAX_NAMESPACES);
    put("{\"usage\":\"%s\",\"namespaces\":[", usage);
    for (size_t i = 0; i < count; i++)
      put("%s{\"name\":\"%s\",\"count\":%u}", i == 0 ? "" : ",", found[i].name, static_cast<unsigned>(found[i].count));
    put("]}");
  } else {
    const size_t skip = page > 0 ? static_cast<size_t>(page) * NVS_LIST_PAGE : 0;
    bool first = true;
    put("{\"namespace\":\"%s\",\"page\":%d,\"entries\":[", name, static_cast<int>(page > 0 ? page : 0));
    const size_t total = nvs_browse::entries(name, skip, NVS_LIST_PAGE,
                                             [&](const char *key, const char *type, const char *value) {
                                               put("%s{\"key\":\"%s\",\"type\":\"%s\",\"value\":\"%s\"}",
                                                   first ? "" : ",", key, type, value);
                                               first = false;
                                             });
    put("],\"total\":%u}", static_cast<unsigned>(total));
  }
  const bool fits = len < NVS_LIST_BUFFER;
  global_commands.respond(call_id, fits, fits ? "" : "Answer too long", reinterpret_cast<const uint8_t *>(json),
                          fits ? len : 0);
  allocator.deallocate(json, NVS_LIST_BUFFER);
}

inline void nvs_erase_command(uint32_t call_id, const char *name, const char *key) {
  if (strcmp(name, NVS_ERASE_EVERYTHING) == 0) {
    const bool erased = nvs_browse::erase_everything();
    global_commands.respond(call_id, erased, erased ? "" : "Erasing NVS failed");
    if (erased)
      App.safe_reboot();
    return;
  }
  const bool erased = name[0] != '\0' && nvs_browse::erase(name, key);
  global_commands.respond(call_id, erased, erased ? "" : "Nothing erased");
}

}

#endif
