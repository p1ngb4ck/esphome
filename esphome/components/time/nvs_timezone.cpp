#include "nvs_timezone.h"

#ifdef USE_TIME_TIMEZONE

#include "posix_tz.h"

#ifdef USE_ESP32
#include <nvs.h>
#include "esphome/core/log.h"
#ifdef USE_PREFERENCES_BACKUP
#include "esphome/components/preferences/nvs_slots.h"
#endif
#endif

namespace esphome::time {

#ifdef USE_ESP32

ESPHOME_LOG_TAG(TAG_NVS_TZ, "time");

static constexpr const char *NVS_TZ_NAMESPACE = "time";
static constexpr const char *const NVS_TZ_KEYS[] = {"std",    "dst",    "s_sec",  "s_day", "s_type",
                                                    "s_mon",  "s_week", "s_dow",  "e_sec", "e_day",
                                                    "e_type", "e_mon",  "e_week", "e_dow"};
static constexpr uint8_t NVS_TZ_KEY_COUNT = sizeof(NVS_TZ_KEYS) / sizeof(NVS_TZ_KEYS[0]);

static void nvs_timezone_read() {
  nvs_handle_t handle;
  if (nvs_open(NVS_TZ_NAMESPACE, NVS_READONLY, &handle) != ESP_OK)
    return;
  uint32_t values[NVS_TZ_KEY_COUNT]{};
  bool complete = true;
  for (uint8_t i = 0; i < NVS_TZ_KEY_COUNT && complete; i++)
    complete = nvs_get_u32(handle, NVS_TZ_KEYS[i], &values[i]) == ESP_OK;
  nvs_close(handle);
  if (!complete)
    return;
  ParsedTimezone tz{};
  tz.std_offset_seconds = static_cast<int32_t>(values[0]);
  tz.dst_offset_seconds = static_cast<int32_t>(values[1]);
  DSTRule *rules[2] = {&tz.dst_start, &tz.dst_end};
  for (uint8_t r = 0; r < 2; r++) {
    const uint32_t *v = &values[2 + r * 6];
    rules[r]->time_seconds = static_cast<int32_t>(v[0]);
    rules[r]->day = static_cast<uint16_t>(v[1]);
    rules[r]->type = static_cast<DSTRuleType>(v[2]);
    rules[r]->month = static_cast<uint8_t>(v[3]);
    rules[r]->week = static_cast<uint8_t>(v[4]);
    rules[r]->day_of_week = static_cast<uint8_t>(v[5]);
  }
  set_global_tz(tz);
  ESP_LOGD(TAG_NVS_TZ, "Time zone from NVS");
}

#ifdef USE_PREFERENCES_BACKUP
static preferences::NvsSlots nvs_time_zone{.name = "time_zone",
                                           .keys = NVS_TZ_KEYS,
                                           .key_count = NVS_TZ_KEY_COUNT,
                                           .u32_key = "std dst s_sec s_day s_type s_mon s_week s_dow e_sec e_day "
                                                      "e_type e_mon e_week e_dow",
                                           .written = [](void *) { nvs_timezone_read(); }};
#endif

void nvs_timezone_apply() {
#ifdef USE_PREFERENCES_BACKUP
  if (nvs_time_zone.count == 0)
    preferences::nvs_slots_add(&nvs_time_zone, NVS_TZ_NAMESPACE, nullptr);
#endif
  nvs_timezone_read();
}

#else

void nvs_timezone_apply() {}

#endif

}

#endif
