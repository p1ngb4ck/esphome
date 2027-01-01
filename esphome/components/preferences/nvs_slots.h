#pragma once

#include "esphome/core/defines.h"

#if defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)

#include <cstdint>
#include <functional>

#include "preferences_backup.h"

namespace esphome::preferences {

struct NvsSlots {
  static constexpr uint8_t MAX_SLOTS = 6;
  static constexpr uint8_t VALUE_LEN = 12;
  const char *name;
  const char *const *keys;
  uint8_t key_count;
  const char *u32_key;
  void (*written)(void *slot);
  uint8_t (*pins)(const void *slot, int8_t *out, uint8_t max){nullptr};
  bool (*accept)(const void *slot, const char *field, long value){nullptr};
  const char *namespaces[MAX_SLOTS]{};
  void *slots[MAX_SLOTS]{};
  bool changed[MAX_SLOTS]{};
  bool busy[MAX_SLOTS]{};
  void *jobs[MAX_SLOTS]{};
  uint8_t count{0};
  SettingsSection section{};
};

using NvsSlotsDone = std::function<void(const char *error, const char *const *values)>;

void nvs_slots_add(NvsSlots *slots, const char *ns, void *slot);
bool nvs_slots_busy(const NvsSlots *slots, const void *slot);
void *nvs_slots_find(const char *set_name, const char *ns);
uint8_t nvs_slots_list(const char *set_name, void **slots, const char **namespaces, uint8_t max);
bool nvs_slots_pin_taken(int pin, const void *except_slot);
void nvs_slots_pin_users(bool (*taken)(int pin));
void nvs_slots_pin_reserved(bool (*reserved)(int pin));
bool nvs_slots_pin_in_use(int pin, const void *except_slot);
uint64_t nvs_slots_free_pins(const void *except_slot);
const char *nvs_slots_pin_holder(int pin, bool (*own)(const void *slot, void *ctx), void *ctx, const char **ns);
const char *nvs_slots_save(NvsSlots *slots, void *slot, const char *const *values, NvsSlotsDone &&done,
                           const void *owner = nullptr);
const char *nvs_slots_clear(NvsSlots *slots, void *slot, NvsSlotsDone &&done, const void *owner = nullptr);
const char *nvs_slots_load(NvsSlots *slots, void *slot, NvsSlotsDone &&done, const void *owner = nullptr);
void nvs_slots_cancel(const void *owner);

}

#endif
