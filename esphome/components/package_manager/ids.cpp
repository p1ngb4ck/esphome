#include "ids.h"

#include <cstring>

#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

namespace esphome {
namespace package_manager {

static const char *const TAG = "package_manager.ids";

struct Table {
  const void *owner;
  const IdEntry *entries;
  size_t count;
};

static const IdEntry *core_entries = nullptr;
static size_t core_count = 0;
static Table *tables = nullptr;
static uint8_t table_count = 0;
static uint8_t table_capacity = 0;

void set_core_ids(const IdEntry *entries, size_t count) {
  core_entries = entries;
  core_count = count;
}

static const IdEntry *find_in(const IdEntry *entries, size_t count, const char *name) {
  size_t low = 0;
  size_t high = count;
  while (low < high) {
    const size_t mid = (low + high) / 2;
    const int order = std::strcmp(entries[mid].name, name);
    if (order == 0)
      return &entries[mid];
    if (order < 0) {
      low = mid + 1;
    } else {
      high = mid;
    }
  }
  return nullptr;
}

static const IdEntry *find(const char *name) {
  const IdEntry *found = find_in(core_entries, core_count, name);
  for (uint8_t i = 0; found == nullptr && i < table_count; i++)
    found = find_in(tables[i].entries, tables[i].count, name);
  return found;
}

bool register_ids(const void *owner, const IdEntry *entries, size_t count) {
  for (size_t i = 0; i < count; i++) {
    if (find(entries[i].name) != nullptr) {
      ESP_LOGE(TAG, "id '%s' is registered already", entries[i].name);
      return false;
    }
  }
  if (table_count == table_capacity) {
    const uint8_t capacity = table_capacity == 0 ? 4 : table_capacity * 2;
    RAMAllocator<Table> allocator(RAMAllocator<Table>::ALLOC_EXTERNAL);
    Table *grown = allocator.allocate(capacity);
    if (grown == nullptr)
      return false;
    if (tables != nullptr) {
      std::memcpy(grown, tables, table_count * sizeof(Table));
      allocator.deallocate(tables, table_capacity);
    }
    tables = grown;
    table_capacity = capacity;
  }
  tables[table_count++] = Table{owner, entries, count};
  return true;
}

void unregister_ids(const void *owner) {
  for (uint8_t i = 0; i < table_count; i++) {
    if (tables[i].owner != owner)
      continue;
    std::memmove(&tables[i], &tables[i + 1], (table_count - i - 1) * sizeof(Table));
    table_count--;
    break;
  }
  if (table_count == 0 && tables != nullptr) {
    RAMAllocator<Table>(RAMAllocator<Table>::ALLOC_EXTERNAL).deallocate(tables, table_capacity);
    tables = nullptr;
    table_capacity = 0;
  }
}

void *query(const char *name, uint32_t type) {
  const IdEntry *found = find(name);
  return found != nullptr && found->type == type ? found->addr : nullptr;
}

uint8_t list_ids(uint32_t type, const char **names, uint8_t max) {
  uint8_t count = 0;
  for (size_t i = 0; i < core_count && count < max; i++) {
    if (core_entries[i].type == type)
      names[count++] = core_entries[i].name;
  }
  for (uint8_t t = 0; t < table_count; t++) {
    for (size_t i = 0; i < tables[t].count && count < max; i++) {
      if (tables[t].entries[i].type == type)
        names[count++] = tables[t].entries[i].name;
    }
  }
  return count;
}

static Handler **handlers = nullptr;
static uint16_t handler_count = 0;
static uint16_t handler_capacity = 0;

void register_handler(Handler *handler) {
  if (handler_count == handler_capacity) {
    const uint16_t capacity = handler_capacity == 0 ? 8 : handler_capacity * 2;
    RAMAllocator<Handler *> allocator(RAMAllocator<Handler *>::ALLOC_EXTERNAL);
    Handler **grown = allocator.allocate(capacity);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "no PSRAM for handler '%s'", handler->get_name());
      return;
    }
    if (handlers != nullptr) {
      std::memcpy(grown, handlers, handler_count * sizeof(Handler *));
      allocator.deallocate(handlers, handler_capacity);
    }
    handlers = grown;
    handler_capacity = capacity;
  }
  handlers[handler_count++] = handler;
  note_registration([](void *target, void *, void *) { unregister_handler(static_cast<Handler *>(target)); }, handler,
                    nullptr, nullptr);
}

void unregister_handler(Handler *handler) {
  for (uint16_t i = 0; i < handler_count; i++) {
    if (handlers[i] != handler)
      continue;
    std::memmove(&handlers[i], &handlers[i + 1], (handler_count - i - 1) * sizeof(Handler *));
    handler_count--;
    break;
  }
  if (handler_count == 0 && handlers != nullptr) {
    RAMAllocator<Handler *>(RAMAllocator<Handler *>::ALLOC_EXTERNAL).deallocate(handlers, handler_capacity);
    handlers = nullptr;
    handler_capacity = 0;
  }
}

bool call(const char *name, const std::string &text, int number) {
  for (uint16_t i = 0; i < handler_count; i++) {
    if (std::strcmp(handlers[i]->get_name(), name) == 0 && handlers[i]->run(text, number))
      return true;
  }
  return false;
}

bool call_all(const char *name, const std::string &text, int number) {
  bool answered = false;
  for (uint16_t i = 0; i < handler_count;) {
    Handler *handler = handlers[i];
    if (std::strcmp(handler->get_name(), name) == 0 && handler->run(text, number))
      answered = true;
    if (i < handler_count && handlers[i] == handler)
      i++;
  }
  return answered;
}

bool entity_key_free(const EntityBase *entity) {
  const uint32_t key = entity->get_entity_key();
#ifdef USE_DEVICES
  const uint32_t device_id = entity->get_device_id();
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  for (auto *other : App.get_##plural()) { \
    if (static_cast<const EntityBase *>(other) != entity && other->get_entity_key() == key && \
        other->get_device_id() == device_id) \
      return false; \
  }
#else
#define ENTITY_TYPE_(type, singular, plural, count, upper) \
  for (auto *other : App.get_##plural()) { \
    if (static_cast<const EntityBase *>(other) != entity && other->get_entity_key() == key) \
      return false; \
  }
#endif
#define ENTITY_CONTROLLER_TYPE_(type, singular, plural, count, upper, callback) \
  ENTITY_TYPE_(type, singular, plural, count, upper)
#include "esphome/core/entity_types.h"
#undef ENTITY_TYPE_
#undef ENTITY_CONTROLLER_TYPE_
  return true;
}

}
}

extern "C" void *package_manager_query_id(const char *name, uint32_t type) {
  return esphome::package_manager::query(name, type);
}
