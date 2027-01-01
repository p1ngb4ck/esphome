#include "preferences_backup.h"

#if defined(USE_PREFERENCES_INITIAL_SETTINGS) && defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)

#include "preferences_store.h"

#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/preferences.h"
#ifdef USE_SAFE_MODE_SPLIT
#include "esphome/components/safe_mode/safe_mode.h"
#endif

#include <esp_attr.h>

#include <cstring>
#include <new>

namespace esphome::preferences {

static const char *const TAG = "preferences.initial";

#ifdef USE_STORAGE_WORKER

using storage::FileStat;
using storage::KeyValueStorage;
using storage::PathStorage;
using storage::Storage;
using storage::StorageError;
using storage::StorageRegistry;
using storage::StorageType;
using storage::error_to_string;
using storage::global_storage_registry;
using storage::global_storage_worker;
using storage::STORAGE_MAX_DEVICES;
using storage::STORAGE_VFS_PATH_MAX;

static constexpr uint32_t MARKER_KEY = fnv1_hash_extend(FNV1_OFFSET_BASIS, "preferences.initial_settings");

enum Marker : uint8_t {
  MARKER_UNKNOWN,
  MARKER_MISSING,
  MARKER_PRESENT,
};

struct InitialState {
  PathStorage *pending[STORAGE_MAX_DEVICES];
  PathStorage *current;
  FileStat stat;
  uint8_t count;
  bool looking;
  bool importing;
};

static constexpr uint32_t RESTART_GUARD = 0x1517E77A;

static InitialState *s_state = nullptr;
static uint8_t s_marker = MARKER_UNKNOWN;
static RTC_NOINIT_ATTR uint32_t s_restart_guard;

static void pump();

static bool in_safe_mode() {
#ifdef USE_SAFE_MODE_SPLIT
  return safe_mode::global_safe_mode_component != nullptr &&
         safe_mode::global_safe_mode_component->get_target_level() < safe_mode::LEVEL_NORMAL;
#else
  return false;
#endif
}

static RAMAllocator<InitialState> state_allocator() {
#ifdef USE_PSRAM
  return RAMAllocator<InitialState>(RAMAllocator<InitialState>::ALLOC_EXTERNAL);
#else
  return RAMAllocator<InitialState>();
#endif
}

static void drop_state() {
  if (s_state == nullptr || s_state->looking || s_state->importing)
    return;
  s_state->~InitialState();
  state_allocator().deallocate(s_state, 1);
  s_state = nullptr;
}

static void add_pending(PathStorage *storage) {
  if (s_state == nullptr) {
    void *memory = state_allocator().allocate(1);
    if (memory == nullptr) {
      ESP_LOGE(TAG, "Cannot allocate %zu bytes for the initial settings lookup", sizeof(InitialState));
      return;
    }
    s_state = new (memory) InitialState();
  }
  if (s_state->current == storage)
    return;
  for (uint8_t i = 0; i < s_state->count; i++) {
    if (s_state->pending[i] == storage)
      return;
  }
  if (s_state->count < STORAGE_MAX_DEVICES)
    s_state->pending[s_state->count++] = storage;
}

static void restart_now() {
  if (in_safe_mode()) {
    ESP_LOGI(TAG, "Initial settings imported in safe mode: no restart");
    return;
  }
  s_restart_guard = RESTART_GUARD;
  App.safe_reboot();
}

static void import_done(uint32_t, bool success, const char *error) {
  if (s_state == nullptr)
    return;
  s_state->importing = false;
  s_state->current = nullptr;
  if (!success) {
    ESP_LOGE(TAG, "Initial settings not imported: %s", error);
    pump();
    return;
  }
  KeyValueStorage *store = get_backup_store();
  const uint8_t done = 1;
  global_preferences->sync();
  if (store == nullptr || store->set(MARKER_KEY, &done, sizeof(done)) != StorageError::STORAGE_ERROR_OK ||
      !store->has(MARKER_KEY)) {
    ESP_LOGE(TAG, "Initial settings marker not saved: no restart");
    s_marker = MARKER_PRESENT;
    s_state->count = 0;
    drop_state();
    return;
  }
  s_marker = MARKER_PRESENT;
  s_state->count = 0;
  drop_state();
  if (in_safe_mode()) {
    ESP_LOGI(TAG, "Initial settings imported in safe mode: no restart");
    return;
  }
  ESP_LOGI(TAG, "Initial settings imported, restarting");
  settings_restart(&restart_now);
}

static void lookup_done(StorageError found) {
  if (s_state == nullptr)
    return;
  s_state->looking = false;
  PathStorage *storage = s_state->current;
  if (found != StorageError::STORAGE_ERROR_OK || s_state->stat.is_dir || storage == nullptr || in_safe_mode()) {
    s_state->current = nullptr;
    pump();
    return;
  }
  if (settings_job_running()) {
    s_state->current = nullptr;
    add_pending(storage);
    return;
  }
  char path[STORAGE_VFS_PATH_MAX];
  const char *problem = nullptr;
  if (!StorageRegistry::build_path(storage, USE_PREFERENCES_INITIAL_SETTINGS, path, sizeof(path)) ||
      !settings_import_start(path, PREFERENCES_INITIAL_SETTINGS_FORMAT, &import_done, 0, &problem, true)) {
    ESP_LOGE(TAG, "Initial settings not imported: %s", problem != nullptr ? problem : "path too long");
    s_state->current = nullptr;
    pump();
    return;
  }
  s_state->importing = true;
}

static void pump() {
  if (s_state == nullptr || s_state->looking || s_state->importing)
    return;
  if (s_marker == MARKER_PRESENT || in_safe_mode()) {
    s_state->count = 0;
    drop_state();
    return;
  }
  if (!backup_store_ready() || global_storage_worker == nullptr || global_storage_registry == nullptr)
    return;
  if (s_marker == MARKER_UNKNOWN) {
    KeyValueStorage *store = get_backup_store();
    if (store == nullptr)
      return;
    s_marker = store->has(MARKER_KEY) ? MARKER_PRESENT : MARKER_MISSING;
    if (s_marker == MARKER_MISSING && s_restart_guard == RESTART_GUARD) {
      ESP_LOGE(TAG, "Initial settings marker is gone after the restart: not imported again");
      s_marker = MARKER_PRESENT;
    }
    s_restart_guard = 0;
    if (s_marker == MARKER_PRESENT) {
      s_state->count = 0;
      drop_state();
      return;
    }
  }
  while (s_state->count > 0) {
    PathStorage *storage = s_state->pending[0];
    s_state->count--;
    for (uint8_t i = 0; i < s_state->count; i++)
      s_state->pending[i] = s_state->pending[i + 1];
    if (!global_storage_registry->is_registered(storage))
      continue;
    s_state->current = storage;
    const StorageError queued =
        global_storage_worker->async_stat(storage, USE_PREFERENCES_INITIAL_SETTINGS, &s_state->stat,
                                          [](StorageError found) { lookup_done(found); });
    if (queued == StorageError::STORAGE_ERROR_OK) {
      s_state->looking = true;
      return;
    }
    s_state->current = nullptr;
    ESP_LOGE(TAG, "Initial settings lookup not started: %s", error_to_string(queued));
  }
  drop_state();
}

static void on_storage_registered(Storage *storage) {
  if (s_marker == MARKER_PRESENT)
    return;
  if (storage != nullptr) {
    const StorageType type = storage->get_storage_type();
    if (type == StorageType::STORAGE_TYPE_FILESYSTEM || type == StorageType::STORAGE_TYPE_NETWORK)
      add_pending(static_cast<PathStorage *>(storage));
  }
  if (s_state != nullptr)
    App.scheduler.set_timeout(static_cast<const void *>(&s_state), 0, []() { pump(); });
}

void initial_settings_job_idle() { pump(); }

void setup_initial_settings() {
  if (global_storage_registry == nullptr) {
    ESP_LOGE(TAG, "initial_settings needs the storage component");
    return;
  }
  global_storage_registry->add_on_registered_callback(&on_storage_registered);
}

#else

void initial_settings_job_idle() {}

void setup_initial_settings() { ESP_LOGE(TAG, "initial_settings needs a path storage"); }

#endif

}

#endif
