#include "package_manager.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)

#include "ids.h"
#include "pin_hub.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/components/storage/browse.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#ifdef USE_BINARY_STORAGE_PSRAM
#include "esphome/components/binary_storage/littlefs_mount.h"
#include "esphome/components/binary_storage/psram_disk.h"
#endif
#ifdef USE_ESP32_PREFERENCES_STORAGE
#include "esphome/components/preferences/preferences_store.h"
#endif
#ifdef USE_PREFERENCES_BACKUP
#include "esphome/components/preferences/preferences_backup.h"
#include "esphome/components/preferences/nvs_slots.h"
#endif
#include "esphome/core/entity_base.h"
#ifdef USE_SAFE_MODE_SPLIT
#include "esphome/components/safe_mode/safe_mode.h"
#endif
#if defined(USE_PACKAGE_MANAGER_HTTP) && defined(USE_NETWORK)
#include "esphome/components/network/util.h"
#endif
#ifdef USE_IMPROV_SERIAL
#include "esphome/components/improv_serial/improv_serial_component.h"
#endif
#include <esp_attr.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_partition.h>
#include <esp_rom_crc.h>
#include <esp_idf_version.h>
#include <esp_vfs.h>
#include <esp_vfs_ops.h>
#if __has_include(<esp_private/esp_gpio_reserve.h>)
#include <esp_private/esp_gpio_reserve.h>
#define PACKAGE_MANAGER_GPIO_RESERVE
#endif
#if __has_include(<soc/uart_pins.h>)
#include <soc/uart_pins.h>
#endif
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <pthread.h>
#ifdef USE_PACKAGE_MANAGER_HTTP
#include <miniz.h>
#include <sodium.h>
#endif
#include <sdkconfig.h>
#include <strings.h>
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cctype>
#include <cinttypes>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <nvs.h>

extern "C" __attribute__((weak)) uintptr_t component_as_lib_find_symbol(const char *name);
extern "C" __attribute__((weak)) const uint32_t component_as_lib_abi_id;

namespace esphome::package_manager {

using storage::StorageError;

static const char *const TAG = "package_manager";
static const size_t REL_LEN = 160;
static const size_t SETTING_KEY_MAX = 15;
static const size_t SETTING_VALUE_MAX = 255;
static const uint32_t DATA_PAGE = 0x10000;
static const size_t FILES_MAX = 1024;
static const char *const FILES_KEY = ".files";
static const char *const OPTIONS_KEY = ".options";
static const char *const TITLE_KEY = ".title";
static const char *const SECTION_KEY = ".section";
static const char *const ICON_KEY = ".icon";
static const char *const TILE_KEY = ".tile";
static const char *const PINS_KEY = ".pins";
static const size_t TILE_PICTURE_MAX = 64 * 1024;
static const char *const TILE_PICTURE_SOURCE = "package:";
static constexpr uint32_t PICTURE_MAGIC = 0x31434950;
static constexpr uint32_t PICTURE_HEAD = 16;
static constexpr uint8_t PICTURE_TRIES = 50;
static constexpr uint32_t picture_room(uint32_t len) { return len == 0 ? 0 : ((len + 15u) & ~15u) + PICTURE_HEAD; }
static const char *const DIR_KEY = ".dir";
static const char *const FEATURES_KEY = ".feat";
static const char *const SELECTION_KEY = ".sel";
static const char *const SETTINGS_KEY = ".set";
static const char *const CREDITS_KEY = ".credits";
static const size_t CREDITS_MAX = 128;
static const size_t FOLDER_MAX = 63;
static constexpr uint32_t RAMDISK_HEADROOM = 64 * 1024;
static constexpr uint32_t RAMDISK_ALIGN = 64 * 1024;
static const char *const RAMDISK_PATH = "/ramdisk";
static constexpr size_t PUT_CHUNK_MAX = 16 * 1024;
static const size_t OPTIONS_MAX = 4000;
static const char *const META_FILE = "package.meta";
static constexpr uint32_t META_MAGIC = 0x314D4B50;
static constexpr uint32_t META_HEAD = 8;
static constexpr uint32_t META_FIELDS_ROOM = 512;
static constexpr uint32_t meta_offset(uint32_t code_length) { return (code_length + 15u) & ~15u; }
static constexpr size_t META_KEY_COUNT = 11;
static const char *const META_KEYS[META_KEY_COUNT] = {FILES_KEY, OPTIONS_KEY, TITLE_KEY,    SECTION_KEY,
                                                      DIR_KEY,   FEATURES_KEY, ICON_KEY,    SETTINGS_KEY,
                                                      TILE_KEY,  CREDITS_KEY,  PINS_KEY};

static int meta_key_index(const char *key) {
  for (size_t i = 0; i < META_KEY_COUNT; i++) {
    if (std::strcmp(META_KEYS[i], key) == 0)
      return static_cast<int>(i);
  }
  return -1;
}

static const char *meta_field(const char *text, uint32_t len, int index, size_t *out_len) {
  uint32_t magic = 0;
  if (text == nullptr || len < META_HEAD || (std::memcpy(&magic, text, sizeof(magic)), magic) != META_MAGIC)
    return nullptr;
  text += META_HEAD;
  len -= META_HEAD;
  uint32_t at = 0;
  for (int i = 0; text != nullptr && at < len; i++) {
    const char *end = static_cast<const char *>(std::memchr(text + at, '\0', len - at));
    if (end == nullptr)
      return nullptr;
    if (i == index) {
      *out_len = static_cast<size_t>(end - (text + at));
      return text + at;
    }
    at = static_cast<uint32_t>(end - text) + 1;
  }
  return nullptr;
}
static constexpr uint8_t DEPEND_DEPTH_MAX = 16;
#ifdef USE_PACKAGE_MANAGER_HTTP
static const uint32_t AVAILABLE_KEEP_MS = 10 * 60 * 1000;
static const uint8_t GZ_NONE = 0;
static const uint8_t GZ_HEADER = 1;
static const uint8_t GZ_INFLATE = 2;
static const uint8_t GZ_DONE = 3;

struct IndexInflate {
  tinfl_decompressor decompressor;
  uint8_t window[TINFL_LZ_DICT_SIZE];
  size_t window_pos;
};

static const uint8_t FETCH_KEY = 1;
static const uint8_t FETCH_SIGNATURE = 2;

struct IndexSignature {
  sha256::SHA256 sha;
  uint8_t key[40]{};
  bool has_key{false};
  uint8_t signature[64]{};
  char text[200]{};
  size_t len{0};
};
static const char *const AVAILABLE_TIMEOUT = "available";

enum PackPart : uint8_t { PACK_SECTION, PACK_HEAD, PACK_OBJECT, PACK_DATA };
static const uint8_t PACK_BAND_DATA = 1;
static const uint8_t PACK_BAND_ERROR = 3;
static const uint8_t PACK_BLOB = 3;

struct GitPack {
  tinfl_decompressor inflate;
  std::string request;
  uint8_t *data{nullptr};
  uint32_t cap{0};
  uint32_t size{0};
  uint32_t have{0};
  uint32_t objects{0};
  uint32_t line{0};
  size_t pos{0};
  size_t len{0};
  PackPart part{PACK_SECTION};
  uint8_t band{0};
  uint8_t mark_len{0};
  uint8_t head_len{0};
  char mark[4]{};
  uint8_t head[12]{};
  uint8_t digest[32]{};
  uint8_t in[16 * 1024];
};

struct SavedRepository {
  char name[sizeof(Repository::name)];
  char url[sizeof(Repository::url)];
  uint8_t key[sizeof(Repository::key)];
  uint8_t has_key;
  uint8_t enabled;
};

struct SavedRepositories {
  SavedRepository items[REPO_MAX];
};
#endif

static void host_log(const char *msg) { ESP_LOGI("package", "%s", msg); }
static uint32_t host_millis() { return millis(); }
static int host_no_setting_get(void *ctx, const char *key, char *out, size_t len) { return -1; }
static int host_no_setting_set(void *ctx, const char *key, const char *value) { return -1; }
static const module_host_api_t HOST_API = {
    ESPHOME_MODULE_ABI_VERSION, host_log, host_millis, nullptr, host_no_setting_get, host_no_setting_set,
};

static uint32_t core_abi_id() {
  return &component_as_lib_abi_id != nullptr ? component_as_lib_abi_id : ESPHOME_MODULE_ABI_VERSION;
}

static size_t clean_other_firmware(StoreIndex &index, PackageManager *manager, uint8_t store) {
  const uint32_t abi = core_abi_id();
  size_t removed = 0;
  for (auto &entry : index.entries) {
    if (!entry.used || entry.abi == abi)
      continue;
    ESP_LOGI(TAG, "%s %s removed: built for another firmware", entry.name, entry.version);
    manager->restore_note(entry.name, (entry.recovery & RECOVERY_BIT) != 0,
                          (entry.recovery & (RECOVERY_BIT | CHOSEN_BIT)) == CHOSEN_BIT, store);
    entry = StoreEntry{};
    removed++;
  }
  return removed;
}

static constexpr uint32_t STARTING = 0x57A27ED0;
static RTC_NOINIT_ATTR uint32_t s_starting[2];

static void mark_starting(const Package *pkg) {
  s_starting[1] = pkg != nullptr ? (static_cast<uint32_t>(pkg->store) << 24) | pkg->slot : 0;
  s_starting[0] = pkg != nullptr ? STARTING : 0;
}

static constexpr uint32_t CRASHES = 0xC4A5E000;
static constexpr uint32_t CRASHES_MASK = 0xFFFFFF00;
static constexpr uint8_t CRASHES_TO_DISABLE = 3;
static RTC_NOINIT_ATTR uint32_t s_crashes[2];

static void crashes_clear(const Package &pkg) {
  if ((s_crashes[0] & CRASHES_MASK) == CRASHES && s_crashes[1] == ((static_cast<uint32_t>(pkg.store) << 24) | pkg.slot))
    s_crashes[0] = 0;
}

static bool safe_mode_active() {
#ifdef USE_SAFE_MODE_SPLIT
  return safe_mode::global_safe_level < safe_mode::LEVEL_NORMAL;
#else
  return false;
#endif
}

static void name_namespace(const char *name, char *out, size_t len) {
  snprintf(out, len, "pk%08" PRIx32, fnv1_hash(name));
}

static esp_err_t settings_open(const char *ns, bool write, nvs_handle_t *handle);
static bool settings_read_str(const char *ns, const char *key, char *out, size_t len);

static constexpr uint8_t AUTO_NONE = 0;
static constexpr uint8_t AUTO_PENDING = 1;
static constexpr uint8_t AUTO_STARTED = 2;
static constexpr uint8_t FIRST_INSTALL_NONE = 0;
static constexpr uint8_t FIRST_INSTALL_LISTED = 1;
static constexpr uint8_t FIRST_INSTALL_STARTED = 2;
static const size_t PARKED_KEY_SIZE = 12;

struct ParkedOption {
  const char *line;
  uint16_t line_len;
  uint16_t path_len;
  bool stored;
  char key[PARKED_KEY_SIZE];
  char target[PARKED_KEY_SIZE];
  char value[SETTING_VALUE_MAX + 1];
};

static void parked_key(const char *path, size_t len, char *out, size_t size) {
  uint32_t hash = FNV1_OFFSET_BASIS;
  for (size_t i = 0; i < len; i++) {
    hash *= FNV1_PRIME;
    hash ^= static_cast<uint32_t>(path[i]);
  }
  snprintf(out, size, "p%08" PRIx32, hash);
}

static void value_key(const char *path, size_t len, char *out, size_t size) {
  parked_key(path, len, out, size);
  out[0] = 'v';
}

#ifdef USE_SAFE_MODE_SPLIT
static PackageManager *global_manager{nullptr};

static void settings_namespace(const Package &pkg, char *out, size_t len) {
  snprintf(out, len, "pk%08" PRIx32, fnv1_hash(pkg.name));
}

bool go_safe() { return global_manager == nullptr || global_manager->go_safe(); }

const char *safe_refusal() { return global_manager != nullptr ? global_manager->safe_refusal() : nullptr; }

bool safe_after_load() { return global_manager != nullptr && global_manager->safe_after_load(); }

bool core_ready() { return global_manager == nullptr || !global_manager->core_booting(); }

void go_normal() {
  if (global_manager == nullptr)
    return;
  global_manager->tier_started();
  global_manager->load();
}

void hold_kept() {
  if (global_manager != nullptr)
    global_manager->hold_kept();
}
#endif

static int package_setting_get(void *ctx, const char *key, char *out, size_t len) {
  auto *pkg = static_cast<Package *>(ctx);
  return pkg->manager->setting_get(*pkg, key, out, len);
}

static int package_setting_set(void *ctx, const char *key, const char *value) {
  auto *pkg = static_cast<Package *>(ctx);
  return pkg->manager->setting_set(*pkg, key, value);
}

static uintptr_t package_symbol(const char *name, void *ctx) {
  return static_cast<PackageManager *>(ctx)->bind_symbol(name);
}

static bool module_owns(const void *address, void *ctx) {
  const auto *module = static_cast<const LoadedPackage *>(ctx);
  return module->owns(address) || module->runs(address);
}

static Package *recording = nullptr;
static PackageManager *registration_owner{nullptr};
static PackageManager *core_manager{nullptr};
static const char *const CORE_NONE = "none";
static const char *const CORE_MARK_NS = "pkg_core";
static const char *const CORE_MARK_KEY = "installed";

static bool core_mark_get() {
  nvs_handle_t handle = 0;
  if (nvs_open_from_partition(NVS_DEFAULT_PART_NAME, CORE_MARK_NS, NVS_READONLY, &handle) != ESP_OK)
    return false;
  uint8_t value = 0;
  const bool set = nvs_get_u8(handle, CORE_MARK_KEY, &value) == ESP_OK && value == 1;
  nvs_close(handle);
  return set;
}

static void core_mark_set(bool on) {
  nvs_handle_t handle = 0;
  if (nvs_open_from_partition(NVS_DEFAULT_PART_NAME, CORE_MARK_NS, NVS_READWRITE, &handle) != ESP_OK) {
    ESP_LOGE(TAG, "Initial coreinstall mark not written: internal NVS not available");
    return;
  }
  const esp_err_t err = on ? nvs_set_u8(handle, CORE_MARK_KEY, 1) : nvs_erase_all(handle);
  if (err == ESP_OK || err == ESP_ERR_NVS_NOT_FOUND)
    nvs_commit(handle);
  nvs_close(handle);
}
static TaskHandle_t registration_task{nullptr};
static StaticSemaphore_t registration_lock_buf;
static SemaphoreHandle_t registration_lock{nullptr};

struct RegistrationLock {
  RegistrationLock() {
    if (registration_lock != nullptr)
      xSemaphoreTake(registration_lock, portMAX_DELAY);
  }
  ~RegistrationLock() {
    if (registration_lock != nullptr)
      xSemaphoreGive(registration_lock);
  }
};

static void copy_field(char *dst, size_t len, const char *src) {
  std::strncpy(dst, src, len - 1);
  dst[len - 1] = '\0';
}

static const char *owner_title(const EntityBase *entity) {
  Package *pkg = registration_owner != nullptr ? registration_owner->data_owner(entity) : nullptr;
  if (pkg == nullptr)
    return nullptr;
  if (pkg->title_cache[0] == '\0') {
    copy_field(pkg->title_cache, sizeof(pkg->title_cache), pkg->name);
    for (char *c = pkg->title_cache; *c != '\0'; c++)
      *c = *c == '_' ? ' ' : *c;
    pkg->title_cache[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(pkg->title_cache[0])));
  }
  return pkg->title_cache;
}

static Mutex call_gate;
static SemaphoreHandle_t calls_idle{nullptr};
static std::atomic<uint32_t> calls_running{0};
static std::atomic<bool> calls_held{false};
static std::atomic<bool> calls_waiting{false};

static void call_leave() {
  if (calls_running.fetch_sub(1) == 1 && calls_waiting.load())
    xSemaphoreGive(calls_idle);
}

static bool call_enter() {
  if (xPortInIsrContext() || xTaskGetCurrentTaskHandle() == registration_task)
    return false;
  for (;;) {
    calls_running.fetch_add(1);
    if (!calls_held.load())
      return true;
    call_leave();
    call_gate.lock();
    call_gate.unlock();
  }
}

static bool calls_hold() {
  if (!call_gate.try_lock())
    return false;
  calls_held.store(true);
  if (calls_running.load() == 0)
    return true;
  calls_held.store(false);
  call_gate.unlock();
  return false;
}

static void calls_hold_wait() {
  calls_waiting.store(true);
  for (;;) {
    call_gate.lock();
    calls_held.store(true);
    if (calls_running.load() == 0)
      break;
    calls_held.store(false);
    call_gate.unlock();
    xSemaphoreTake(calls_idle, portMAX_DELAY);
  }
  calls_waiting.store(false);
}

static void calls_release() {
  calls_held.store(false);
  call_gate.unlock();
}

static bool undo_retries{false};
static bool undo_refused{false};
static uint8_t change_depth{0};

static bool change_begin(bool wait) {
  if (xTaskGetCurrentTaskHandle() != registration_task)
    return true;
  if (change_depth == 0 && !calls_hold()) {
    if (!wait && undo_retries) {
      undo_refused = true;
      return false;
    }
    calls_hold_wait();
  }
  change_depth++;
  return true;
}

static void change_end() {
  if (xTaskGetCurrentTaskHandle() != registration_task)
    return;
  if (--change_depth == 0)
    calls_release();
}

static bool undo_retry() {
  if (!undo_retries || xTaskGetCurrentTaskHandle() != registration_task)
    return false;
  undo_refused = true;
  return true;
}

static bool append_registration(Package *pkg, const PackageRegistration &entry) {
  if (pkg->registration_count == pkg->registration_capacity) {
    const uint16_t capacity = pkg->registration_capacity == 0 ? 16 : pkg->registration_capacity * 2;
    RAMAllocator<PackageRegistration> allocator(RAMAllocator<PackageRegistration>::ALLOC_EXTERNAL);
    PackageRegistration *grown = allocator.allocate(capacity);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "%s: no PSRAM to note a registration", pkg->name);
      return false;
    }
    if (pkg->registrations != nullptr) {
      std::memcpy(grown, pkg->registrations, pkg->registration_count * sizeof(PackageRegistration));
      allocator.deallocate(pkg->registrations, pkg->registration_capacity);
    }
    pkg->registrations = grown;
    pkg->registration_capacity = capacity;
  }
  pkg->registrations[pkg->registration_count++] = entry;
  return true;
}

static bool record_registration(RegistrationUndo undo, void *target, void *first, void *second) {
  if (registration_owner == nullptr)
    return false;
  RegistrationLock lock;
  const bool on_loop = xTaskGetCurrentTaskHandle() == registration_task;
  Package *pkg = registration_owner->data_owner(second);
  if (pkg == nullptr)
    pkg = registration_owner->data_owner(first);
  if (pkg == nullptr && on_loop)
    pkg = recording;
  if (pkg == nullptr)
    pkg = registration_owner->code_owner(first);
  if (pkg == nullptr)
    return false;
  return append_registration(pkg, PackageRegistration{undo, target, first, second, registration_scope});
}

static void record_into(Package *pkg) { recording = pkg; }

static void unregister_vfs(void *, void *id, void *) { esp_vfs_unregister_with_id(*static_cast<esp_vfs_id_t *>(id)); }

extern "C" esp_err_t __wrap_esp_vfs_register_fs_with_id(const esp_vfs_fs_ops_t *vfs, int flags, void *ctx,
                                                        esp_vfs_id_t *id) {
  const esp_err_t err = esp_vfs_register_fs_with_id(vfs, flags, ctx, id);
  if (err == ESP_OK && id != nullptr)
    note_registration(unregister_vfs, nullptr, id, nullptr);
  return err;
}

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
extern "C" esp_err_t __wrap_esp_vfs_register_with_id(const esp_vfs_t *vfs, void *ctx, esp_vfs_id_t *id) {
  const esp_err_t err = esp_vfs_register_with_id(vfs, ctx, id);
  if (err == ESP_OK && id != nullptr)
    note_registration(unregister_vfs, nullptr, id, nullptr);
  return err;
}
#pragma GCC diagnostic pop

static void forget_registration_target(void *target) {
  if (registration_owner != nullptr)
    registration_owner->forget_registrations(target);
}

static void *key_target(pthread_key_t key) { return reinterpret_cast<void *>(static_cast<uintptr_t>(key)); }

static void delete_thread_key(void *key, void *, void *) {
  // IDF numbers from the newest key: one stays, so tasks' old values never match
  static pthread_key_t newest{0};
  const pthread_key_t previous = newest;
  const bool kept = pthread_key_create(&newest, nullptr) == 0;
  pthread_key_delete(static_cast<pthread_key_t>(reinterpret_cast<uintptr_t>(key)));
  if (kept && previous != 0)
    pthread_key_delete(previous);
}

extern "C" int __wrap_pthread_key_create(pthread_key_t *key, void (*destructor)(void *)) {
  const int err = pthread_key_create(key, destructor);
  if (err == 0)
    note_registration(delete_thread_key, key_target(*key), reinterpret_cast<void *>(destructor), key);
  return err;
}

extern "C" int __wrap_pthread_key_delete(pthread_key_t key) {
  forget_registration_target(key_target(key));
  return pthread_key_delete(key);
}

void PackageManager::forget_registrations(void *target) {
  if (this->packages_ == nullptr)
    return;
  RegistrationLock lock;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    uint16_t kept = 0;
    for (uint16_t j = 0; j < pkg.registration_count; j++) {
      if (pkg.registrations[j].target != target)
        pkg.registrations[kept++] = pkg.registrations[j];
    }
    pkg.registration_count = kept;
  }
}

static void undo_scope(void *scope) {
  if (registration_owner != nullptr)
    registration_owner->undo_registration_scope(scope);
}

void PackageManager::undo_registration_scope(void *scope) {
  if (this->packages_ == nullptr || scope == nullptr)
    return;
  const bool retries = undo_retries;
  undo_retries = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    for (uint16_t j = pkg.registration_count; j-- > 0;) {
      if (j >= pkg.registration_count)
        continue;
      const PackageRegistration entry = pkg.registrations[j];
      if (entry.scope != scope && entry.first != scope && entry.second != scope)
        continue;
      std::memmove(&pkg.registrations[j], &pkg.registrations[j + 1],
                   (pkg.registration_count - j - 1) * sizeof(PackageRegistration));
      pkg.registration_count--;
      entry.undo(entry.target, entry.first, entry.second);
    }
  }
  undo_retries = retries;
}

Package *PackageManager::code_owner(const void *address) {
  if (this->packages_ == nullptr || address == nullptr)
    return nullptr;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package *pkg = this->packages_[i];
    if (pkg != nullptr && !pkg->stopping && pkg->module.runs(address))
      return pkg;
  }
  return nullptr;
}

Package *PackageManager::data_owner(const void *address) {
  if (this->packages_ == nullptr || address == nullptr)
    return nullptr;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package *pkg = this->packages_[i];
    if (pkg != nullptr && !pkg->stopping && pkg->module.owns(address))
      return pkg;
  }
  return nullptr;
}

static bool start_refused{false};
static bool start_pins_ran{false};

static constexpr uint64_t pin_bit(int pin) { return pin >= 0 && pin < 64 ? 1ULL << pin : 0; }

#if defined(U0TXD_GPIO_NUM) && defined(U0RXD_GPIO_NUM)
static constexpr uint64_t LOG_UART_PINS = pin_bit(U0TXD_GPIO_NUM) | pin_bit(U0RXD_GPIO_NUM);
#else
static constexpr uint64_t LOG_UART_PINS = 0;
#endif
#ifdef PACKAGE_MANAGER_CHIP_PINS
static constexpr uint64_t CHIP_PINS = static_cast<uint64_t>(PACKAGE_MANAGER_CHIP_PINS) | LOG_UART_PINS;
#else
static constexpr uint64_t CHIP_PINS = LOG_UART_PINS;
#endif

static int pin_number(const char *text, size_t len) {
  if (len > 4 && std::memcmp(text, "GPIO", 4) == 0) {
    text += 4;
    len -= 4;
  }
  if (len == 0 || len > 2)
    return -1;
  int pin = 0;
  for (size_t i = 0; i < len; i++) {
    if (text[i] < '0' || text[i] > '9')
      return -1;
    pin = pin * 10 + (text[i] - '0');
  }
  return pin < 64 ? pin : -1;
}

const char *PackageManager::pin_holder_(const Package *self, int pin, bool assign,
                                        [[maybe_unused]] const char **detail) {
  const uint64_t bit = pin_bit(pin);
  if (bit == 0)
    return nullptr;
  if (assign && (CHIP_PINS & bit) != 0)
    return "the chip";
  if (assign && (this->pins_board_ & bit) != 0)
    return "the board";
  for (size_t i = 0; this->packages_ != nullptr && i < this->package_count_; i++) {
    const Package *other = this->packages_[i];
    if (other != nullptr && other != self && other->used && (other->pins & bit) != 0)
      return other->name;
  }
#if defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)
  const char *ns = nullptr;
  const char *set = preferences::nvs_slots_pin_holder(
      pin, self != nullptr ? module_owns : nullptr,
      self != nullptr ? const_cast<LoadedPackage *>(&self->module) : nullptr, &ns);
  if (set != nullptr) {
    if (detail != nullptr)
      *detail = ns;
    return set;
  }
#endif
#ifdef PACKAGE_MANAGER_GPIO_RESERVE
  if (esp_gpio_is_reserved(bit) && (self == nullptr || (self->claimed & bit) == 0))
    return "an IDF driver";
#endif
  return nullptr;
}

bool PackageManager::pin_claim(Package &pkg, const char *path, const char *value, bool shared) {
  start_pins_ran = true;
  if (path == nullptr)
    return true;
  if (value == nullptr) {
    if (start_refused)
      return false;
    start_refused = true;
    return this->refuse_("%s: %s not set", pkg.name, path);
  }
  PinHub *hub = nullptr;
  int hub_pin = -1;
  if (pin_hub_parse(value, &hub, &hub_pin)) {
    const char *user = hub != nullptr ? hub->holder(hub_pin) : nullptr;
    const bool own = user != nullptr && std::strncmp(user, pkg.name, sizeof(pkg.name)) == 0;
    if (hub != nullptr && !hub->failed() && hub->has(hub_pin) && (user == nullptr || shared || own)) {
      if (!own)
        hub->claim(hub_pin, pkg.name);
      return true;
    }
    if (start_refused)
      return false;
    start_refused = true;
    if (user != nullptr && !shared)
      return this->refuse_("%s: %s (%s) is in use by %s", pkg.name, value, path, user);
    return this->refuse_("%s: %s (%s): %s", pkg.name, value, path,
                         hub == nullptr   ? "this IO expander does not run"
                         : hub->failed() ? "this IO expander does not answer"
                                         : "this IO expander has no such pin");
  }
  const int pin = pin_number(value, std::strlen(value));
  if (pin < 0)
    return true;
  const char *detail = nullptr;
  const char *holder = shared ? nullptr : this->pin_holder_(&pkg, pin, false, &detail);
  if (holder != nullptr) {
    if (start_refused)
      return false;
    start_refused = true;
    return this->refuse_("%s: GPIO%d (%s) is in use by %s%s%s", pkg.name, pin, path, holder,
                         detail != nullptr ? " " : "", detail != nullptr ? detail : "");
  }
  pkg.pins |= pin_bit(pin);
  pkg.claimed |= pin_bit(pin);
  return true;
}

bool pin_claim(const char *path, const char *value, bool shared) {
  return recording == nullptr || recording->manager == nullptr ||
         recording->manager->pin_claim(*recording, path, value, shared);
}

bool PackageManager::package_pin_held(int pin) const {
  const uint64_t bit = pin_bit(pin);
  if (bit == 0)
    return false;
  for (size_t i = 0; this->packages_ != nullptr && i < this->package_count_; i++) {
    const Package *other = this->packages_[i];
    if (other != nullptr && other->used && (other->pins & bit) != 0)
      return true;
  }
  return false;
}

bool PackageManager::pin_reserved(int pin) const {
  const uint64_t bit = pin_bit(pin);
  if (bit == 0)
    return true;
  if ((CHIP_PINS & bit) != 0 || (this->pins_board_ & bit) != 0)
    return true;
#ifdef PACKAGE_MANAGER_GPIO_RESERVE
  if (esp_gpio_is_reserved(bit))
    return true;
#endif
  return false;
}

#if defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)
static bool packages_hold_pin(int pin) {
  return registration_owner != nullptr && registration_owner->package_pin_held(pin);
}

static bool chip_holds_pin(int pin) { return registration_owner != nullptr && registration_owner->pin_reserved(pin); }
#endif

struct SavedFolder {
  char path[FOLDER_MAX + 1];
};

struct SavedDownload {
  uint8_t override_folder;
  uint8_t keep_files;
};

// Set while the coreinstall waits, before the preferences are up
static constexpr uint8_t EARLY_FOLDER = 1;
static constexpr uint8_t EARLY_INSTALL_DIR = 2;
static constexpr uint8_t EARLY_DOWNLOAD = 4;
static constexpr uint8_t EARLY_AUTO_RESTORE = 8;
static constexpr uint8_t EARLY_PINS = 16;

#ifdef USE_PREFERENCES_BACKUP
static PackageManager *settings_owner{nullptr};

static void packages_settings_write(void *, std::string &out, bool json) {
  if (settings_owner != nullptr)
    settings_owner->section_write(false, out, json);
}

static void package_settings_write(void *, std::string &out, bool json) {
  if (settings_owner != nullptr)
    settings_owner->section_write(true, out, json);
}

static bool settings_read(void *, const char *section, const char *key, size_t key_len, const char *value,
                          size_t value_len) {
  return settings_owner != nullptr && settings_owner->section_read(section, key, key_len, value, value_len);
}

static void settings_end(void *) {}

static const preferences::SettingsSection PACKAGES_SECTION = {
    .name = "packages",
    .write = packages_settings_write,
    .read = settings_read,
    .end = settings_end,
    .ctx = nullptr,
};

static const preferences::SettingsSection PACKAGE_SECTION = {
    .name = "package",
    .write = package_settings_write,
    .read = settings_read,
    .end = settings_end,
    .ctx = nullptr,
};
#endif

PackageManager::PackageManager() {
#ifdef USE_PREFERENCES_BACKUP
  settings_owner = this;
  preferences::register_settings_section(&PACKAGES_SECTION);
  preferences::register_settings_section(&PACKAGE_SECTION);
#endif
}

void PackageManager::setup() {
  App.set_packages_loaded(false);
  if (s_starting[0] == STARTING) {
    this->crashed_ = true;
    this->crashed_id_ = s_starting[1];
    const bool counting = (s_crashes[0] & CRASHES_MASK) == CRASHES && s_crashes[1] == this->crashed_id_;
    this->crashed_count_ = counting ? std::min<uint8_t>(static_cast<uint8_t>(s_crashes[0] & 0xFF), 254) + 1 : 1;
    s_crashes[0] = CRASHES | this->crashed_count_;
    s_crashes[1] = this->crashed_id_;
  }
  mark_starting(nullptr);
#ifdef USE_SAFE_MODE_SPLIT
  global_manager = this;
#endif
  registration_owner = this;
#if defined(USE_PREFERENCES_BACKUP) && defined(USE_ESP32)
  preferences::nvs_slots_pin_users(packages_hold_pin);
  preferences::nvs_slots_pin_reserved(chip_holds_pin);
#endif
  entity_owner_title = owner_title;
  registration_task = xTaskGetCurrentTaskHandle();
  registration_lock = xSemaphoreCreateMutexStatic(&registration_lock_buf);
  registration_hook = record_registration;
  registration_target_gone = forget_registration_target;
  registration_undo_retry = undo_retry;
  registration_scope_undo = undo_scope;
  calls_idle = xSemaphoreCreateBinary();
  if (calls_idle != nullptr) {
    callback_call_enter = call_enter;
    callback_call_leave = call_leave;
    callback_change_begin = change_begin;
    callback_change_end = change_end;
  }
  global_commands.add_provider(this);
  this->core_list_load_();
  core_manager = this;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  ota::set_update_file_handler(this->update_chain_get_());
#endif
  this->core_waiting_ = true;
  this->core_marked_ = core_mark_get() && this->core_list_ != nullptr;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (this->update_chain_get_()->move_start()) {
    this->core_marked_ = false;
    this->disable_loop();
    return;
  }
  const bool first_start = this->first_start_load_();
  this->setup_load_(first_start);
#else
  const bool first_start = this->first_start_load_();
#endif
  if (first_start) {
    core_mark_set(false);
    this->core_marked_ = false;
    this->first_start_run_();
  } else if (this->core_marked_ && std::strcmp(this->core_list_, CORE_NONE) != 0 && this->open_() &&
             this->core_missing_()) {
    core_mark_set(false);
    this->core_marked_ = false;
    ESP_LOGW(TAG, "Corepackages missing: waiting for the coreinstaller");
  }
  if (this->running_ == 0 && this->stopping_ == 0)
    this->disable_loop();
}

void PackageManager::prefs_setup_() {
  this->restore_load_();
  this->mounts_load_();
  this->folder_pref_ = global_preferences->make_preference<SavedFolder>(fnv1_hash("package_manager.download_folder"), true);
  SavedFolder saved{};
  if ((this->early_prefs_ & EARLY_FOLDER) != 0) {
    copy_field(saved.path, sizeof(saved.path), this->download_folder_ != nullptr ? this->download_folder_ : "");
    this->folder_pref_.save(&saved);
  } else if (this->folder_pref_.load(&saved) && saved.path[0] == '/') {
    saved.path[FOLDER_MAX] = '\0';
    this->set_download_folder(saved.path);
  }
  this->install_dir_pref_ = global_preferences->make_preference<SavedFolder>(fnv1_hash("package_manager.install_dir"), true);
  SavedFolder install_dir{};
  if ((this->early_prefs_ & EARLY_INSTALL_DIR) != 0) {
    copy_field(install_dir.path, sizeof(install_dir.path), this->install_dir_ != nullptr ? this->install_dir_ : "");
    this->install_dir_pref_.save(&install_dir);
  } else if (this->install_dir_pref_.load(&install_dir) && install_dir.path[0] == '/') {
    install_dir.path[FOLDER_MAX] = '\0';
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    this->install_dir_ = chars.allocate(FOLDER_MAX + 1);
    if (this->install_dir_ != nullptr)
      copy_field(this->install_dir_, FOLDER_MAX + 1, install_dir.path);
  }
  this->download_pref_ = global_preferences->make_preference<SavedDownload>(fnv1_hash("package_manager.download"), true);
  SavedDownload download{static_cast<uint8_t>(this->download_override_), static_cast<uint8_t>(this->download_keep_)};
  if ((this->early_prefs_ & EARLY_DOWNLOAD) != 0) {
    this->download_pref_.save(&download);
  } else if (this->download_pref_.load(&download)) {
    this->download_override_ = download.override_folder != 0;
    this->download_keep_ = download.keep_files != 0;
  }
  this->auto_restore_pref_ = global_preferences->make_preference<uint8_t>(fnv1_hash("package_manager.auto_restore"), true);
  uint8_t auto_restore = this->auto_restore_ ? 1 : 0;
  if ((this->early_prefs_ & EARLY_AUTO_RESTORE) != 0) {
    this->auto_restore_pref_.save(&auto_restore);
  } else if (this->auto_restore_pref_.load(&auto_restore)) {
    this->auto_restore_ = auto_restore != 0;
  }
  this->pins_board_pref_ =
      global_preferences->make_preference<uint64_t>(fnv1_hash("package_manager.pins_board"), true);
  uint64_t pins_board = this->pins_board_;
  if ((this->early_prefs_ & EARLY_PINS) != 0) {
    this->pins_board_pref_.save(&pins_board);
  } else if (this->pins_board_pref_.load(&pins_board)) {
    this->pins_board_ = pins_board;
  }
  this->early_prefs_ = 0;
  this->disks_load_();
#ifdef USE_PACKAGE_MANAGER_HTTP
  this->load_repositories_();
  if (this->restore_marked_ != 0 || this->restore_auto_ != AUTO_NONE)
    this->defer([this]() { this->restore_marked_start_(); });
#endif
#ifdef USE_PACKAGE_MANAGER_MQTT
  this->setup_mqtt_();
#endif
}

bool PackageManager::core_pending() {
  return this->core_waiting_ && (this->core_names_ != nullptr || !this->core_marked_);
}

void PackageManager::core_resume() {
  this->core_waiting_ = false;
  if (this->bundle_last_)
    this->bundle_release();
  this->bundle_last_ = false;
  this->prefs_setup_();
  this->parked_keep_();
  this->load();
}

void PackageManager::core_start() {
  if (!this->core_marked_ || this->core_list_ == nullptr || std::strcmp(this->core_list_, CORE_NONE) == 0 ||
      !this->open_())
    return;
  ESP_LOGI(TAG, "Starting corepackages: %s", this->core_list_);
  if (this->tree_dirty_)
    this->tree_read_();
  if (this->order_dirty_)
    this->tree_order_();
  bool progress = true;
  while (progress) {
    progress = false;
    for (int libraries = 1; libraries >= 0 && !progress; libraries--) {
      for (size_t i = 0; i < this->package_count_ && !progress; i++) {
        Package &p = *this->packages_[i];
        if ((std::strncmp(p.name, "lib_", 4) == 0) != (libraries == 1))
          continue;
        if (p.used && !p.module.ok() && !p.start_failed && this->is_core_(p, 0) && this->core_start_(p))
          progress = true;
      }
    }
  }
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &p = *this->packages_[i];
    if (p.used && !p.module.ok() && this->is_core_(p, 0))
      ESP_LOGE(TAG, "Corepackage not started: %s", p.name);
  }
}

static constexpr uint16_t TREE_NONE = 0xFFFF;
static constexpr uint16_t EDGE_LAST = 0x8000;
static constexpr uint16_t EDGE_SELECTED = 0x4000;
static constexpr uint16_t EDGE_NODE = 0x3FFF;

static bool hard_listed(const char *list, const char *name, size_t len) {
  return !each_group(list, std::strlen(list), [name, len](const char *group, size_t group_len, bool soft) {
    return soft || group_len != len || std::memcmp(group, name, len) != 0;
  });
}

static bool dep_is(const DepRef &dep, const char *name) {
  const size_t len = strnlen(name, sizeof(StoreEntry::name));
  return len == dep.name_len && std::memcmp(dep.name, name, len) == 0;
}

template<typename F> bool PackageManager::each_dep_(const Package &pkg, F &&fn, bool start) const {
  if (pkg.tree_node < this->tree_lines_) {
    const TreeNode &node = this->tree_nodes_[pkg.tree_node];
    bool first = true;
    for (uint16_t e = node.first; e < (start ? node.end : node.after); e++) {
      const uint16_t item = this->tree_edges_[e];
      const bool soft = e >= node.soft;
      const bool last = (item & EDGE_LAST) != 0;
      if (soft && e < node.after && (item & EDGE_SELECTED) == 0) {
        first = last;
        continue;
      }
      const TreeNode &dep = this->tree_nodes_[item & EDGE_NODE];
      DepRef ref{dep.pkg != nullptr && dep.pkg->used ? dep.pkg : nullptr, this->tree_text_ + dep.name, dep.name_len,
                 soft, first, last, e >= node.after};
      first = last;
      if (!fn(ref))
        return false;
    }
    return true;
  }
  PackageManager *self = const_cast<PackageManager *>(this);
  return each_group(pkg.depends, pkg.depends.size(),
                    [self, &fn](const char *group, size_t len, bool soft) {
                      const char *held = nullptr;
                      size_t held_len = 0;
                      bool first = true;
                      auto deliver = [&](bool last) {
                        char name[sizeof(StoreEntry::name)];
                        const size_t n = std::min<size_t>(held_len, sizeof(name) - 1);
                        std::memcpy(name, held, n);
                        name[n] = '\0';
                        DepRef ref{self->find_(name), held, held_len, soft, first, last};
                        first = false;
                        return fn(ref);
                      };
                      size_t start = 0;
                      for (size_t i = 0; i <= len; i++) {
                        if (i < len && group[i] != '|')
                          continue;
                        if (i > start) {
                          if (held != nullptr && !deliver(false))
                            return false;
                          held = group + start;
                          held_len = i - start;
                        }
                        start = i + 1;
                      }
                      return held == nullptr || deliver(true);
                    });
}

bool PackageManager::core_start_(Package &pkg) {
  const uint32_t core_abi = core_abi_id();
  if (pkg.abi != core_abi || pkg.store != 0) {
    pkg.start_failed = true;
    return this->refuse_("%s: corepackage not startable (ABI %" PRIu32 ", core %" PRIu32 ", store %u)", pkg.name,
                         pkg.abi, core_abi, pkg.store);
  }
  bool waiting = false;
  bool running = false;
  bool startable = false;
  if (!this->each_dep_(pkg, [&](const DepRef &ref) {
        if (ref.after && (ref.pkg == nullptr || !this->is_core_(*ref.pkg, 0)))
          return true;
        if (ref.first) {
          running = false;
          startable = false;
        }
        if (ref.pkg != nullptr) {
          running = running || ref.pkg->module.ok();
          startable = startable || (!ref.pkg->start_failed && ref.pkg->store == 0);
        }
        if (!ref.last || running)
          return true;
        if (startable) {
          waiting = true;
          return false;
        }
        return ref.soft;
      }, true)) {
    if (!waiting) {
      pkg.start_failed = true;
      return this->refuse_("%s: a corepackage it needs is not installed", pkg.name);
    }
    return false;
  }
  if (!this->loader_.prepare(this->store_.code_base() + pkg.offset, pkg.length, pkg.module, package_symbol, this)) {
    pkg.start_failed = true;
    const char *e = this->loader_.last_error();
    return this->refuse_("%s: load failed: %s", pkg.name, e != nullptr ? e : "unknown");
  }
  App.set_core_package_starting(true);
  const bool ok = this->started_(pkg, true);
  App.set_core_package_starting(false);
  return ok;
}

bool coreinstall_pending() { return core_manager != nullptr && core_manager->core_pending(); }

void coreinstall_resume() {
  if (core_manager != nullptr)
    core_manager->core_resume();
}

void coreinstall_start() {
  if (core_manager != nullptr)
    core_manager->core_start();
}

void PackageManager::loop() {
  if (this->packages_ == nullptr) {
    this->disable_loop();
    return;
  }
  bool became_ready = false;
  bool still_starting = false;
  bool finished = false;
  bool released = false;
  this->in_loop_ = true;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if (pkg.stopping) {
      if (this->load_pkg_ != nullptr)
        continue;
      if (!pkg.stop_done) {
        record_into(&pkg);
        package_stopping = true;
        pkg.stop_done = pkg.stop() != 0;
        package_stopping = false;
        record_into(nullptr);
      }
      if (pkg.stop_done && !finished && (package_stop_blocked == nullptr || !package_stop_blocked()) &&
#ifdef USE_STORAGE_WORKER
          (storage::global_storage_worker == nullptr ||
           !storage::global_storage_worker->has_pending_callbacks(module_owns, &pkg.module)) &&
#endif
          this->undo_registrations_(pkg, true)) {
        pkg.stop_done = false;
        this->finish_stop_(pkg);
        finished = true;
      }
      continue;
    }
    if (pkg.module.releasing()) {
      if (!released && this->load_pkg_ == nullptr) {
        released = true;
        if (this->loader_.release_step(pkg.module))
          this->released_(pkg);
      }
      continue;
    }
    if (pkg.loop == nullptr)
      continue;
    const bool starting = pkg.ready != nullptr;
    if (starting)
      mark_starting(&pkg);
    record_into(&pkg);
    pkg.loop();
    record_into(nullptr);
    if (starting) {
      if (pkg.ready != nullptr && pkg.ready() != 0) {
        pkg.ready = nullptr;
        became_ready = true;
      }
      still_starting = still_starting || pkg.ready != nullptr;
      mark_starting(this->load_pkg_);
    }
  }
  this->in_loop_ = false;
  if (became_ready) {
    this->queue_disk_resume_();
    this->boot_settle_();
    this->changed_();
  }
  if (this->boot_settling_)
    this->meta_fetch_();
  if (this->boot_settling_ && !still_starting && !this->disks_coming_() && !this->meta_loading_()) {
    this->boot_settling_ = false;
    this->boot_settled_ = true;
    this->changed_();
  }
  if (became_ready && this->start_wait_)
    this->load();
  if (this->running_ == 0 && this->stopping_ == 0 && !this->boot_settling_)
    this->disable_loop();
}

bool PackageManager::undo_registrations_(Package &pkg, bool retry) {
  undo_retries = retry;
  uint16_t budget = 32;
  while (pkg.registration_count > 0) {
    if (retry && budget-- == 0) {
      undo_retries = false;
      return false;
    }
    PackageRegistration entry;
    {
      RegistrationLock lock;
      entry = pkg.registrations[--pkg.registration_count];
    }
    undo_refused = false;
    entry.undo(entry.target, entry.first, entry.second);
    if (undo_refused) {
      RegistrationLock lock;
      append_registration(&pkg, entry);
      undo_retries = false;
      return false;
    }
  }
  undo_retries = false;
  RegistrationLock lock;
  if (pkg.registration_count > 0)
    return false;
  if (pkg.registrations != nullptr) {
    RAMAllocator<PackageRegistration>(RAMAllocator<PackageRegistration>::ALLOC_EXTERNAL)
        .deallocate(pkg.registrations, pkg.registration_capacity);
  }
  pkg.registrations = nullptr;
  pkg.registration_count = 0;
  pkg.registration_capacity = 0;
  return true;
}

void PackageManager::dump_config() {
  ESP_LOGCONFIG(TAG, "Package manager:\n  Packages partition: %" PRIu32 " bytes", this->store_.size());
  if (this->packages_ == nullptr)
    return;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &p = *this->packages_[i];
    if (!p.used)
      continue;
    ESP_LOGCONFIG(TAG,
                  "  %s %s: %s%s\n"
                  "    Flash: %" PRIu32 ", PSRAM: %" PRIu32 ", IRAM: %" PRIu32,
                  p.name, p.version, p.module.ok() ? "running" : (p.enabled ? "enabled" : "disabled"),
                  (p.recovery & RECOVERY_BIT) ? ", recovery" : "", p.size, p.psram, p.iram);
  }
}

storage::PathStorage *PackageManager::storage_at_(const char *dir, char *rel, size_t len, const char *file) {
  const char *base = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(dir, &base);
  if (ps == nullptr || base == nullptr)
    return nullptr;
  int n = snprintf(rel, len, "%s/%s", base, file);
  return n > 0 && static_cast<size_t>(n) < len ? ps : nullptr;
}

bool PackageManager::refuse_(const char *format, ...) {
  va_list args;
  va_start(args, format);
  vsnprintf(this->last_error_, sizeof(this->last_error_), format, args);
  va_end(args);
  ESP_LOGW(TAG, "%s", this->last_error_);
  if (!this->boot_settled_ && this->boot_issues_ < UINT16_MAX)
    this->boot_issues_++;
  return false;
}

bool PackageManager::update_refuses_() {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (this->update_chain_ != nullptr && this->update_chain_->running())
    return !this->refuse_("Refused: the firmware update is running");
#endif
  return false;
}

Package *PackageManager::installed_or_refuse_(const std::string &name) {
  this->last_error_[0] = '\0';
  if (!this->open_())
    return nullptr;
  Package *pkg = this->find_(name.c_str());
  if (pkg == nullptr)
    this->refuse_("%s is not installed", name.c_str());
  return pkg;
}

bool PackageManager::open_() {
  if (this->packages_ != nullptr)
    return true;
  if (!this->store_.open()) {
    this->enter_safe_mode_();
    return this->refuse_("The package store is not available");
  }
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->register_storage(this->store_.raw());
  if (clean_other_firmware(this->store_.index(), this, 0) > 0)
    this->store_.commit([](bool) {});
  const uint32_t count = this->store_.index().entries.count;
  Package **table = RAMAllocator<Package *>(RAMAllocator<Package *>::ALLOC_EXTERNAL).allocate(count > 0 ? count : 1);
  if (table == nullptr)
    return this->refuse_("No PSRAM for the package table");
  this->packages_ = table;
  this->package_cap_ = count > 0 ? count : 1;
  this->package_count_ = 0;
  for (uint32_t s = 0; s < count; s++) {
    const StoreEntry &entry = this->store_.index().entries[s];
    if (entry.used && entry.name[0] == '.')
      continue;
    const uint8_t disk = (entry.recovery & DISK_RECORD_MASK) >> DISK_RECORD_SHIFT;
    Package *pkg = disk != 0 ? this->add_package_(disk, SLOT_UNPLACED) : this->add_package_(0, s);
    if (pkg == nullptr)
      return this->refuse_("No PSRAM for the package table");
    static_cast<StoreEntry &>(*pkg) = entry;
    pkg->recovery &= static_cast<uint8_t>(~DISK_RECORD_MASK);
  }
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] == nullptr || !this->disks_[d]->is_open())
      continue;
    if (clean_other_firmware(this->disks_[d]->index(), this, static_cast<uint8_t>(d + 1)) > 0)
      this->disks_[d]->commit([](bool) {});
    for (uint32_t s = 0; s < this->disks_[d]->index().entries.count; s++) {
      if (this->disks_[d]->index().entries[s].used && this->disks_[d]->index().entries[s].name[0] == '.')
        continue;
      Package *pkg = this->disk_package_(d + 1, s, this->disks_[d]->index().entries[s].name);
      if (pkg == nullptr)
        return this->refuse_("No PSRAM for the package table");
      static_cast<StoreEntry &>(*pkg) = this->disks_[d]->index().entries[s];
    }
  }
  this->tree_read_();
  return true;
}

Package *PackageManager::add_package_(uint8_t store, uint32_t slot) {
  if (this->package_count_ == this->package_cap_) {
    RAMAllocator<Package *> tables(RAMAllocator<Package *>::ALLOC_EXTERNAL);
    const uint32_t cap = this->package_cap_ * 2;
    Package **table = tables.allocate(cap);
    if (table == nullptr)
      return nullptr;
    std::memcpy(table, this->packages_, this->package_count_ * sizeof(Package *));
    RegistrationLock lock;
    tables.deallocate(this->packages_, this->package_cap_);
    this->packages_ = table;
    this->package_cap_ = cap;
  }
  Package *pkg = RAMAllocator<Package>(RAMAllocator<Package>::ALLOC_EXTERNAL).allocate(1);
  if (pkg == nullptr)
    return nullptr;
  new (pkg) Package{};
  pkg->store = store;
  pkg->slot = slot;
  pkg->manager = this;
  pkg->start_rank = UINT32_MAX;
  pkg->tree_node = TREE_NONE;
  this->packages_[this->package_count_++] = pkg;
  return pkg;
}

Package *PackageManager::slot_package_(uint8_t store, uint32_t slot) {
  for (size_t i = 0; i < this->package_count_; i++) {
    if (this->packages_[i]->store == store && this->packages_[i]->slot == slot)
      return this->packages_[i];
  }
  return this->add_package_(store, slot);
}

Package *PackageManager::disk_package_(uint8_t store, uint32_t slot, const char *name) {
  for (size_t i = 0; i < this->package_count_; i++) {
    Package *pkg = this->packages_[i];
    if (pkg->store == store && pkg->slot == SLOT_UNPLACED && std::strncmp(pkg->name, name, sizeof(pkg->name)) == 0) {
      pkg->slot = slot;
      return pkg;
    }
  }
  return this->slot_package_(store, slot);
}

static bool same_entry(const StoreEntry &a, const StoreEntry &b) {
  constexpr size_t text = offsetof(StoreEntry, depends);
  constexpr size_t rest = text + sizeof(StoreText);
  const auto *pa = reinterpret_cast<const uint8_t *>(&a);
  const auto *pb = reinterpret_cast<const uint8_t *>(&b);
  return std::memcmp(pa, pb, text) == 0 && std::strcmp(a.depends, b.depends) == 0 &&
         std::memcmp(pa + rest, pb + rest, sizeof(StoreEntry) - rest) == 0;
}

void PackageManager::record_update_(const Package &pkg) {
  if (pkg.store == 0 || !pkg.used)
    return;
  StoreIndex &index = this->store_.index();
  StoreEntry record = static_cast<const StoreEntry &>(pkg);
  record.offset = 0;
  record.size = 0;
  record.length = 0;
  record.recovery = static_cast<uint8_t>((record.recovery & ~DISK_RECORD_MASK) | (pkg.store << DISK_RECORD_SHIFT));
  int slot = -1;
  for (uint32_t s = 0; s < index.entries.count && slot < 0; s++) {
    const StoreEntry &entry = index.entries[s];
    if (entry.used && (entry.recovery & DISK_RECORD_MASK) != 0 &&
        std::strncmp(entry.name, record.name, sizeof(entry.name)) == 0)
      slot = static_cast<int>(s);
  }
  if (slot >= 0 && same_entry(index.entries[slot], record))
    return;
  if (slot < 0)
    slot = index.add();
  if (slot < 0) {
    this->refuse_("%s: no room to record where it is installed", pkg.name);
    return;
  }
  index.entries[slot] = std::move(record);
  this->index_changed_(0);
}

void PackageManager::record_remove_(const char *name) {
  StoreIndex &index = this->store_.index();
  for (uint32_t s = 0; s < index.entries.count; s++) {
    StoreEntry &entry = index.entries[s];
    if (!entry.used || (entry.recovery & DISK_RECORD_MASK) == 0 || std::strncmp(entry.name, name, sizeof(entry.name)) != 0)
      continue;
    entry = StoreEntry{};
    this->index_changed_(0);
    return;
  }
}

bool PackageManager::default_disk_pending_() const {
  const uint8_t store = this->default_store_;
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr || this->disks_[store - 1]->is_open() ||
      storage::global_storage_registry == nullptr)
    return false;
  const char *rel = nullptr;
  const storage::PathStorage *ps = storage::global_storage_registry->resolve_path(this->disks_[store - 1]->path(), &rel);
  return ps == nullptr || ps->removable_media();
}

Package *PackageManager::default_provider_() {
  const uint8_t store = this->default_store_;
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr)
    return nullptr;
  char name[sizeof(StoreEntry::name)];
  if (!this->mount_provider_(this->disks_[store - 1]->path(), name, sizeof(name)))
    return nullptr;
  return this->find_(name);
}

bool PackageManager::provider_install_(const char *name, uint8_t store) {
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr)
    return false;
  char provider[sizeof(StoreEntry::name)];
  if (!this->mount_provider_(this->disks_[store - 1]->path(), provider, sizeof(provider)))
    return false;
  return this->disk_needs_(provider, name, 0);
}

bool PackageManager::disk_driver_(const char *name) {
  for (uint8_t store = 1; store <= DISK_MAX; store++) {
    if (this->provider_install_(name, store))
      return true;
  }
  return false;
}

void PackageManager::default_store_check_() {
  const uint8_t store = this->default_store_;
  if (store == 0 || store > DISK_MAX || this->store_open(store) || safe_mode_active() || this->restore_pending())
    return;
  char provider_name[sizeof(StoreEntry::name)];
  const bool has_provider = this->disks_[store - 1] != nullptr &&
                            this->mount_provider_(this->disks_[store - 1]->path(), provider_name, sizeof(provider_name));
  const Package *provider = this->default_provider_();
  if ((has_provider && provider == nullptr) ||
      (provider != nullptr && provider->used && provider->enabled && !provider->start_failed && !provider->module.ok())) {
    this->set_timeout(DEFAULT_STORE_WAIT_ID, DEFAULT_STORE_WAIT_MS, [this]() { this->default_store_check_(); });
    return;
  }
  FileStore *disk = this->disks_[store - 1];
  if (disk != nullptr && storage::global_storage_registry != nullptr) {
    const char *rel = nullptr;
    const storage::PathStorage *ps = storage::global_storage_registry->resolve_path(disk->path(), &rel);
    if (ps == nullptr && !storage::global_storage_registry->removable_scans_done())
      return;
    if (disk->busy() || (ps != nullptr && !ps->mount_settled())) {
      this->set_timeout(DEFAULT_STORE_WAIT_ID, DEFAULT_STORE_WAIT_MS, [this]() { this->default_store_check_(); });
      return;
    }
  }
  if (this->default_disk_unavailable_)
    return;
  snprintf(this->last_error_, sizeof(this->last_error_), "Default packages cannot be loaded: %s is not available",
           this->store_path(store));
  ESP_LOGE(TAG, "%s", this->last_error_);
  this->default_disk_unavailable_ = true;
  this->meta_fetch_();
}

template<typename F> static bool each_depend(const char *list, F &&fn) {
  char name[sizeof(StoreEntry::name)];
  const char *p = list;
  while (*p != '\0') {
    size_t n = 0;
    for (; *p != '\0' && *p != ',' && *p != ';' && *p != '|'; p++) {
      if (n + 1 < sizeof(name))
        name[n++] = *p;
    }
    name[n] = '\0';
    if (*p != '\0')
      p++;
    if (n > 0 && !fn(name))
      return false;
  }
  return true;
}

bool PackageManager::disk_needs_(const char *user, const char *name, uint8_t depth) {
  if (std::strncmp(user, name, sizeof(StoreEntry::name)) == 0)
    return true;
  if (depth > DEPEND_DEPTH_MAX)
    return false;
  const Package *installed = this->find_(user);
  const AvailablePackage *offered = installed == nullptr ? this->find_available_(user) : nullptr;
  const char *depends = installed != nullptr ? installed->depends.c_str()
                        : offered != nullptr ? offered->depends.c_str()
                                             : nullptr;
  if (depends == nullptr)
    return false;
  const char *soft = std::strchr(depends, ';');
  const size_t len = soft != nullptr ? static_cast<size_t>(soft - depends) : std::strlen(depends);
  return !each_group(depends, len, [this, name, depth](const char *group, size_t group_len, bool) {
    return each_alternative(group, group_len, [this, name, depth](const char *dep_name) {
      return !this->disk_needs_(dep_name, name, depth + 1);
    });
  });
}

Package *PackageManager::find_(const char *name) {
  for (size_t i = 0; i < this->package_count_; i++) {
    if (this->packages_[i]->used && std::strncmp(this->packages_[i]->name, name, sizeof(StoreEntry::name)) == 0)
      return this->packages_[i];
  }
  return nullptr;
}

bool PackageManager::write_entry_(Package &pkg) {
  if (pkg.store == 0) {
    this->store_.index().entries[pkg.slot] = static_cast<const StoreEntry &>(pkg);
    this->index_changed_(0);
    return true;
  }
  FileStore *disk = pkg.store <= DISK_MAX ? this->disks_[pkg.store - 1] : nullptr;
  if (disk == nullptr || !disk->is_open() || pkg.slot == SLOT_UNPLACED)
    return this->refuse_("%s: its package disk is not available", pkg.name);
  disk->index().entries[pkg.slot] = static_cast<const StoreEntry &>(pkg);
  this->record_update_(pkg);
  this->index_changed_(pkg.store);
  return true;
}

bool PackageManager::index_held_() const {
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->queue_count_ > 0)
    return true;
#endif
  return this->core_running_ || this->restoring_;
}

bool PackageManager::index_commit_(uint8_t store, std::function<void(bool)> &&done) {
  if (store == 0) {
    this->store_.commit(std::move(done));
    return true;
  }
  FileStore *disk = store <= DISK_MAX ? this->disks_[store - 1] : nullptr;
  return disk != nullptr && disk->is_open() && disk->commit(std::move(done));
}

void PackageManager::index_changed_(uint8_t store) {
  this->index_dirty_ |= static_cast<uint8_t>(1U << store);
  if (!this->index_held_())
    this->index_flush_(0);
}

void PackageManager::index_flush_(uint8_t after) {
  this->after_flush_ |= after;
  if (!this->flushing_)
    this->index_flush_next_();
}

void PackageManager::index_flush_next_() {
  for (uint8_t store = 0; store <= DISK_MAX; store++) {
    const uint8_t bit = static_cast<uint8_t>(1U << store);
    if ((this->index_dirty_ & bit) == 0)
      continue;
    this->index_dirty_ &= static_cast<uint8_t>(~bit);
    if (store != 0 && !this->store_open(store)) {
      this->index_failed_ |= bit;
      continue;
    }
    this->flushing_ = true;
    auto done = [this, store, bit](bool ok) {
      if (!ok) {
        this->index_failed_ |= bit;
        this->refuse_("The package index of %s was not written", this->store_path(store));
      }
      this->defer([this]() { this->index_flush_next_(); });
    };
    if (!this->index_commit_(store, done))
      done(false);
    return;
  }
  const bool waited = this->flushing_;
  this->flushing_ = false;
  this->index_dirty_ |= this->index_failed_;
  this->index_failed_ = 0;
  if (this->index_dirty_ == 0 && !this->restore_held_.empty()) {
    this->restore_held_.clear();
    this->restore_save_();
  }
  const uint8_t after = this->after_flush_;
  this->after_flush_ = 0;
  if ((after & AFTER_ROOM) != 0 && this->up_ != nullptr)
    this->unpack_open_();
  if ((after & AFTER_CORE) != 0)
    this->core_end_(this->core_ok_ && this->index_dirty_ == 0);
  if ((after & (AFTER_STARTS | AFTER_RESTORE | AFTER_CORE)) != 0)
    this->start_queued_();
#ifdef USE_PACKAGE_MANAGER_HTTP
  if ((after & AFTER_RESTORE) != 0)
    this->restore_finish_();
#endif
  if (waited)
    this->changed_();
}

uintptr_t PackageManager::find_symbol(const char *name, Package **provider) {
  for (size_t i = 0; i < this->package_count_; i++) {
    if (!this->packages_[i]->module.ok())
      continue;
    void *found = this->packages_[i]->module.symbol(name);
    if (found != nullptr) {
      if (provider != nullptr)
        *provider = this->packages_[i];
      return reinterpret_cast<uintptr_t>(found);
    }
  }
  return 0;
}

uintptr_t PackageManager::bind_symbol(const char *name) {
  Package *provider = nullptr;
  uintptr_t address;
  {
    RegistrationLock lock;
    address = this->find_symbol(name, &provider);
  }
  Package *user = this->load_pkg_;
  if (provider == nullptr || user == nullptr || provider == user)
    return address;
  for (uint16_t i = 0; i < user->bound_count; i++) {
    if (user->bound[i] == provider)
      return address;
  }
  if (user->bound_count == user->bound_capacity) {
    const uint16_t capacity = user->bound_capacity == 0 ? 4 : user->bound_capacity * 2;
    RAMAllocator<Package *> allocator(RAMAllocator<Package *>::ALLOC_EXTERNAL);
    Package **grown = allocator.allocate(capacity);
    if (grown == nullptr) {
      ESP_LOGE(TAG, "%s: no PSRAM to note its binding to %s", user->name, provider->name);
      return 0;
    }
    if (user->bound != nullptr) {
      std::memcpy(grown, user->bound, user->bound_count * sizeof(Package *));
      allocator.deallocate(user->bound, user->bound_capacity);
    }
    user->bound = grown;
    user->bound_capacity = capacity;
  }
  user->bound[user->bound_count++] = provider;
  return address;
}

void PackageManager::release_bindings_(Package &pkg) {
  if (pkg.bound != nullptr)
    RAMAllocator<Package *>(RAMAllocator<Package *>::ALLOC_EXTERNAL).deallocate(pkg.bound, pkg.bound_capacity);
  pkg.bound = nullptr;
  pkg.bound_count = 0;
  pkg.bound_capacity = 0;
}

bool PackageManager::start_(Package &pkg) {
  if (pkg.module.ok() || (pkg.recovery & FILE_BIT))
    return true;
  if (pkg.module.releasing())
    return false;
  if (package_stop_blocked != nullptr && package_stop_blocked())
    return false;
  const uint32_t core_abi = core_abi_id();
  if (pkg.abi != core_abi) {
    pkg.start_failed = true;
    return this->refuse_("%s: built for ABI %" PRIu32 ", core has %" PRIu32, pkg.name, pkg.abi, core_abi);
  }
  char missing[sizeof(StoreEntry::name)] = "";
  bool missing_installed = false;
  bool missing_waiting = false;
  bool running = false;
  bool waiting = false;
  bool installed = false;
  if (!this->each_dep_(pkg, [&](const DepRef &ref) {
        if (ref.first) {
          running = false;
          waiting = false;
          installed = false;
          const size_t n = std::min<size_t>(ref.name_len, sizeof(missing) - 1);
          std::memcpy(missing, ref.name, n);
          missing[n] = '\0';
        }
        if (ref.pkg != nullptr) {
          installed = true;
          if (ref.pkg->module.ok() || (ref.pkg->recovery & FILE_BIT)) {
            running = true;
          } else if (ref.pkg->enabled && !ref.pkg->start_failed && this->store_open(ref.pkg->store)) {
            waiting = true;
          }
        }
        if (!ref.last)
          return true;
        if (waiting) {
          missing_waiting = true;
          return false;
        }
        if (running || ref.soft)
          return true;
        missing_installed = installed;
        return false;
      })) {
    if (missing_waiting)
      return false;
    if (missing_installed)
      return this->refuse_("%s: needs %s, which is installed but not running", pkg.name, missing);
    return this->refuse_("%s: needs %s, which is not installed", pkg.name, missing);
  }
  const uint8_t *image = nullptr;
  if (pkg.store == 0) {
    image = this->store_.code_base() + pkg.offset;
  } else {
    FileStore *disk = pkg.store <= DISK_MAX ? this->disks_[pkg.store - 1] : nullptr;
    if (disk == nullptr || !disk->is_open())
      return false;
    if (pkg.code == nullptr) {
      if (pkg.code_loading || (this->load_pkg_ != nullptr && this->load_pkg_ != &pkg))
        return true;
      Package *target = &pkg;
      pkg.code_loading = true;
      if (!disk->code(pkg, [this, target](uint8_t *code) {
            target->code_loading = false;
            if (code != nullptr && !this->store_open(target->store)) {
              FileStore::free_code(code, target->length);
              code = nullptr;
            }
            target->code = code;
            const bool again = target->code_failed;
            target->code_failed = code == nullptr;
            if (code == nullptr) {
              this->refuse_("%s: code not read from its package disk", target->name);
              if (again) {
                this->changed_();
              } else {
                this->load();
              }
            } else {
              this->load();
            }
            if (this->install_wait_ == target && !target->code_loading) {
              this->install_wait_ = nullptr;
              this->install_ended_(true);
            }
          })) {
        pkg.code_loading = false;
        return false;
      }
      return true;
    }
    image = pkg.code;
  }
  if (this->load_pkg_ != nullptr && (this->load_pkg_ != &pkg || pkg.code_loading))
    return true;
  if (!pkg.prepared) {
    mark_starting(&pkg);
    if (!this->load_worker_.create(PackageManager::load_run_, "pkg_load", 8192, this, 1, false, xPortGetCoreID())) {
      mark_starting(nullptr);
      FileStore::free_code(pkg.code, pkg.length);
      pkg.code = nullptr;
      pkg.start_failed = true;
      return this->refuse_("%s: no memory for its load task", pkg.name);
    }
    this->release_bindings_(pkg);
    this->load_pkg_ = &pkg;
    this->starting_pkg_ = &pkg;
    this->load_image_ = image;
    pkg.code_loading = true;
    xTaskNotifyGive(this->load_worker_.get_handle());
    return true;
  }
  this->load_pkg_ = nullptr;
  pkg.prepared = false;
  return this->started_(pkg, false);
}

bool PackageManager::started_(Package &pkg, bool core) {
  this->loader_.finish(pkg.module);
  FileStore::free_code(pkg.code, pkg.length);
  pkg.code = nullptr;
  pkg.api = HOST_API;
  pkg.api.ctx = &pkg;
  pkg.api.setting_get = package_setting_get;
  pkg.api.setting_set = package_setting_set;
  this->title_load_(pkg);
  auto init = reinterpret_cast<module_init_fn>(pkg.module.symbol(MODULE_SYM_INIT));
  pkg.stop = reinterpret_cast<module_stop_fn>(pkg.module.symbol(MODULE_SYM_STOP));
  pkg.deinit = reinterpret_cast<module_deinit_fn>(pkg.module.symbol(MODULE_SYM_DEINIT));
  bool ok = init != nullptr && pkg.stop != nullptr && pkg.deinit != nullptr;
  start_refused = false;
  start_pins_ran = false;
  const uint64_t pins_before = pkg.pins;
  pkg.pins = 0;
  if (ok) {
    record_into(&pkg);
    ok = init(&pkg.api) == ESPHOME_MODULE_ABI_VERSION;
    record_into(nullptr);
  }
  if (!start_pins_ran)
    pkg.pins = pins_before;
  if (!ok) {
    mark_starting(nullptr);
    this->undo_registrations_(pkg, false);
    App.scheduler.release_owned(module_owns, &pkg.module);
    this->loader_.unload(pkg.module);
    this->release_bindings_(pkg);
    pkg.stop = nullptr;
    pkg.deinit = nullptr;
    pkg.start_failed = true;
    if (start_refused) {
      start_refused = false;
      return false;
    }
    return this->refuse_("%s: init failed", pkg.name);
  }
  pkg.loop = core ? nullptr : reinterpret_cast<module_loop_fn>(pkg.module.symbol(MODULE_SYM_LOOP));
  pkg.ready =
      pkg.loop != nullptr ? reinterpret_cast<module_ready_fn>(pkg.module.symbol(MODULE_SYM_READY)) : nullptr;
  if (pkg.loop != nullptr && this->running_++ == 0)
    this->enable_loop();
  ESP_LOGI(TAG, "%s %s started", pkg.name, pkg.version);
  crashes_clear(pkg);
  this->meta_fetch_();
  if (pkg.loop != nullptr) {
    record_into(&pkg);
    pkg.loop();
    record_into(nullptr);
    if (pkg.ready != nullptr && pkg.ready() != 0)
      pkg.ready = nullptr;
  }
  mark_starting(nullptr);
  return true;
}

void PackageManager::load_run_(void *arg) {
  auto *self = static_cast<PackageManager *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Package *pkg = self->load_pkg_;
    const bool loaded = self->loader_.prepare(self->load_image_, pkg->length, pkg->module, package_symbol, self);
    self->defer([self, loaded]() { self->load_done_(loaded); });
  }
}

void PackageManager::load_done_(bool loaded) {
  this->load_worker_.deallocate();
  Package *pkg = this->load_pkg_;
  pkg->code_loading = false;
  if (loaded) {
    pkg->prepared = true;
  } else {
    this->load_pkg_ = nullptr;
    mark_starting(nullptr);
    FileStore::free_code(pkg->code, pkg->length);
    pkg->code = nullptr;
    pkg->start_failed = true;
    this->release_bindings_(*pkg);
    const char *e = this->loader_.last_error();
    this->refuse_("%s: load failed: %s", pkg->name, e != nullptr ? e : "unknown");
  }
  this->load();
  if (this->install_wait_ == pkg && !pkg->code_loading) {
    this->install_wait_ = nullptr;
    this->install_ended_(true);
  }
}

bool PackageManager::request_stop_(Package &pkg, AfterStop after) {
  if (!pkg.module.ok()) {
    pkg.after = after;
    this->after_stop_(pkg);
    return true;
  }
  if (pkg.stopping) {
    pkg.after = after;
    return true;
  }
  if (this->is_core_(pkg, 0))
    return this->refuse_("%s: a corepackage is never stopped", pkg.name);
  if (const Package *other = this->needed_by_(pkg); other != nullptr)
    return this->refuse_("%s: not stopped, %s needs it", pkg.name, other->name);
  if (const uint8_t store = this->backed_disk_(pkg.name); store != 0)
    return this->refuse_("%s: not stopped, the package disk %s is on it", pkg.name,
                         this->disks_[store - 1]->path());
  if (!this->going_safe_ && package_stop_blocked != nullptr && package_stop_blocked())
    return this->refuse_("%s: not stopped while the display is paused", pkg.name);
  pkg.after = after;
  pkg.stopping = true;
  this->stopping_++;
  this->enable_loop();
  return true;
}

const Package *PackageManager::needed_by_(const Package &pkg) const {
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &other = *this->packages_[i];
#ifdef USE_SAFE_MODE_SPLIT
    if (this->going_safe_ && other.safe_kept)
      continue;
#endif
    if (&other == &pkg || !other.module.ok())
      continue;
    if (!this->each_dep_(other, [&pkg](const DepRef &ref) { return !dep_is(ref, pkg.name); }) ||
        pin_hub_used(pkg.name, other.name))
      return &other;
    for (uint16_t j = 0; j < other.bound_count; j++) {
      if (other.bound[j] == &pkg)
        return &other;
    }
  }
  return nullptr;
}

bool PackageManager::stop_overlaps_(const Package &pkg) const {
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &other = *this->packages_[i];
    if (&other == &pkg || !other.stopping)
      continue;
    const bool overlap = !this->each_dep_(pkg, [this, &other](const DepRef &ref) {
      if (dep_is(ref, other.name))
        return false;
      return this->each_dep_(other, [&ref](const DepRef &other_ref) {
        return other_ref.name_len != ref.name_len || std::memcmp(other_ref.name, ref.name, ref.name_len) != 0;
      });
    }) || !this->each_dep_(other, [&pkg](const DepRef &ref) { return !dep_is(ref, pkg.name); });
    if (overlap)
      return true;
  }
  return false;
}

bool PackageManager::uses_(const Package &user, const Package &target, uint8_t depth) {
  if (depth > DEPEND_DEPTH_MAX)
    return false;
  for (uint16_t i = 0; i < user.bound_count; i++) {
    if (user.bound[i] == &target)
      return true;
  }
  if (pin_hub_used(target.name, user.name))
    return true;
  return !this->each_dep_(user, [this, &target, depth](const DepRef &ref) {
    if (dep_is(ref, target.name))
      return false;
    return ref.pkg == nullptr || !this->uses_(*ref.pkg, target, depth + 1);
  });
}

bool PackageManager::follows_(const Package &user, const Package &target) const {
  return !this->each_dep_(user, [&target](const DepRef &ref) { return !ref.after || !dep_is(ref, target.name); }, true);
}

bool PackageManager::needs_name_(const Package &user, const char *name, uint8_t depth, bool start) {
  if (std::strncmp(user.name, name, sizeof(StoreEntry::name)) == 0)
    return true;
  if (depth > DEPEND_DEPTH_MAX)
    return false;
  return !this->each_dep_(user, [this, name, depth, start](const DepRef &ref) {
    if (dep_is(ref, name))
      return false;
    return ref.pkg == nullptr || !this->needs_name_(*ref.pkg, name, depth + 1, start);
  }, start);
}

bool PackageManager::backs_store_(const char *name, uint8_t store) {
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr || this->packages_ == nullptr)
    return false;
  char provider[sizeof(StoreEntry::name)];
  return this->mount_provider_(this->disks_[store - 1]->path(), provider, sizeof(provider)) &&
         this->disk_needs_(provider, name, 0);
}

uint8_t PackageManager::backed_disk_(const char *name) {
  return this->backs_store_(name, this->default_store_) ? this->default_store_ : 0;
}

void PackageManager::restart_with_users_(Package &pkg) {
  if (this->needed_by_(pkg) == nullptr) {
    this->request_stop_(pkg, AfterStop::RESTART);
    return;
  }
  this->restart_target_ = &pkg;
  this->restart_after_ = AfterStop::RESTART;
  this->restart_pass_();
}

void PackageManager::restart_pass_() {
  Package *target = this->restart_target_;
  if (target == nullptr)
    return;
  if (const uint8_t store = this->backed_disk_(target->name); store != 0) {
    this->restart_target_ = nullptr;
    this->refuse_("%s: not stopped, the package disk %s is on it", target->name, this->disks_[store - 1]->path());
    this->load();
    return;
  }
  bool left = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &other = *this->packages_[i];
    if (&other == target || !other.module.ok() || !this->uses_(other, *target, 0))
      continue;
    left = true;
    if (!other.stopping && this->needed_by_(other) == nullptr)
      this->request_stop_(other, AfterStop::NONE);
  }
  if (left && this->stopping_ == 0) {
    this->restart_target_ = nullptr;
    this->load();
    return;
  }
  if (left || target->stopping)
    return;
  if (!this->request_stop_(*target, this->restart_after_)) {
    this->restart_target_ = nullptr;
    this->load();
  }
}

#ifdef USE_SAFE_MODE_SPLIT
bool PackageManager::go_safe() {
  if (this->packages_ == nullptr)
    return true;
  this->going_safe_ = true;
  this->starting_ = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    pkg.safe_kept = this->kept_in_safe_(pkg, 0) || this->backed_disk_(pkg.name) != 0;
  }
  this->safe_stop_pass_();
  return !this->going_safe_;
}

const char *PackageManager::safe_refusal() {
  if (this->installing_) {
    this->refuse_("Safe mode refused: %s is being installed", this->pending_name_);
    return this->last_error_;
  }
  if (this->restoring_) {
    this->refuse_("Safe mode refused: the package restore is running");
    return this->last_error_;
  }
  return nullptr;
}

void PackageManager::tier_started() {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (this->update_chain_ != nullptr)
    this->update_chain_->tier_started();
#endif
}

bool PackageManager::safe_after_load() {
  this->safe_after_load_ = this->load_pkg_ != nullptr;
  return this->safe_after_load_;
}

bool PackageManager::kept_in_safe_(const Package &pkg, uint8_t depth) const {
  if (this->is_core_(pkg, 0))
    return true;
  if (!(pkg.recovery & SAFE_BIT))
    return false;
  if (pkg.recovery & RECOVERY_BIT)
    return true;
  if (depth > DEPEND_DEPTH_MAX)
    return false;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &other = *this->packages_[i];
    if (&other == &pkg || !other.used || !other.enabled)
      continue;
    if (!this->each_dep_(other, [&pkg](const DepRef &ref) {
          return ref.soft || !ref.first || !ref.last || !dep_is(ref, pkg.name);
        }) &&
        this->kept_in_safe_(other, depth + 1))
      return true;
  }
  return false;
}

void PackageManager::safe_stop_pass_() {
  bool left = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if ((!pkg.module.ok() && !pkg.module.releasing()) || pkg.safe_kept || this->is_core_(pkg, 0))
      continue;
    left = true;
    if (pkg.stopping || pkg.module.releasing()) {
      pkg.after = AfterStop::NONE;
    } else if (this->needed_by_(pkg) == nullptr && !this->stop_overlaps_(pkg)) {
      this->request_stop_(pkg, AfterStop::NONE);
    }
  }
  this->going_safe_ = left;
}
#endif

void PackageManager::finish_stop_(Package &pkg) {
  pkg.stopping = false;
  pkg.deinit();
  if (pkg.loop != nullptr)
    this->running_--;
  pkg.loop = nullptr;
  pkg.ready = nullptr;
  pkg.stop = nullptr;
  pkg.deinit = nullptr;
  App.scheduler.release_owned(module_owns, &pkg.module);
  this->loader_.begin_unload(pkg.module);
  this->release_bindings_(pkg);
}

void PackageManager::released_(Package &pkg) {
  this->stopping_--;
  ESP_LOGI(TAG, "%s stopped", pkg.name);
  this->after_stop_(pkg);
}

void PackageManager::after_stop_(Package &pkg) {
  const AfterStop after = pkg.after;
  pkg.after = AfterStop::NONE;
  bool waits = false;
  switch (after) {
    case AfterStop::DISABLE:
      pkg.enabled = 0;
      this->write_entry_(pkg);
      break;
    case AfterStop::REMOVE:
      if (&pkg == this->restart_target_) {
        this->restart_target_ = nullptr;
        waits = true;
      }
      ESP_LOGI(TAG, "%s removed", pkg.name);
      if (pkg.recovery & FILE_BIT) {
        storage::RamBuffer dir;
        size_t size = 0;
        if (this->files_read_(pkg, DIR_KEY, dir, &size) && size > 0 && storage::global_storage_registry != nullptr &&
            storage::global_storage_worker != nullptr) {
          const std::string path(reinterpret_cast<const char *>(dir.get()), size);
          const char *rel = nullptr;
          storage::PathStorage *ps = storage::global_storage_registry->resolve_path(path.c_str(), &rel);
          if (ps != nullptr && rel != nullptr)
            storage::global_storage_worker->async_remove(ps, rel, [](StorageError) {});
        }
      }
      this->files_erase_(pkg, (pkg.recovery & FILE_BIT) != 0);
      this->meta_take_(pkg, nullptr, 0);
      pkg.meta_known = 0;
      if (pkg.store != 0)
        this->record_remove_(pkg.name);
      static_cast<StoreEntry &>(pkg) = StoreEntry{};
      pkg.pins = 0;
      pkg.claimed = 0;
      this->tree_bind_(pkg);
      this->write_entry_(pkg);
      break;
    case AfterStop::REPLACE:
      this->commit_install_();
      break;
    case AfterStop::RESTART:
      if (&pkg == this->restart_target_)
        this->restart_target_ = nullptr;
      pkg.start_failed = false;
      this->load();
      break;
    case AfterStop::NONE:
      break;
  }
  waits = waits || this->start_wait_;
#ifdef USE_SAFE_MODE_SPLIT
  waits = waits && !this->going_safe_;
#endif
  if (waits) {
    this->load();
  } else {
    this->changed_();
  }
  if (this->restart_target_ != nullptr)
    this->restart_pass_();
#ifdef USE_SAFE_MODE_SPLIT
  if (this->going_safe_) {
    this->safe_stop_pass_();
    if (!this->going_safe_ && safe_mode::global_safe_mode_component != nullptr)
      safe_mode::global_safe_mode_component->packages_stopped();
  }
#endif
  if (this->closing_apps_)
    this->apps_close_pass_();
}

void PackageManager::demand_(Package &pkg, uint8_t depth) {
  if (depth > 16)
    return;
  if (this->on_demand(pkg))
    pkg.demanded = true;
  this->each_dep_(pkg, [this, depth](const DepRef &ref) {
    if (ref.pkg != nullptr)
      this->demand_(*ref.pkg, depth + 1);
    return true;
  });
}

bool PackageManager::app_open(const std::string &name) {
  Package *pkg = this->find_(name.c_str());
  if (pkg == nullptr)
    return this->refuse_("%s is not installed", name.c_str());
  if (!this->on_demand(*pkg))
    return this->refuse_("%s is no on-demand package, it loads at boot", name.c_str());
  this->closing_apps_ = false;
  this->demand_(*pkg, 0);
  return this->load();
}

void PackageManager::apps_close() {
  this->closing_apps_ = true;
  this->apps_close_pass_();
}

void PackageManager::apps_close_pass_() {
  bool left = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if (!pkg.demanded || this->is_core_(pkg, 0))
      continue;
    if (!pkg.module.ok() && !pkg.code_loading) {
      pkg.demanded = false;
      continue;
    }
    left = true;
    if (!pkg.stopping && pkg.module.ok() && this->needed_by_(pkg) == nullptr)
      this->request_stop_(pkg, AfterStop::NONE);
  }
  this->closing_apps_ = left;
}

bool PackageManager::load() {
  if (!this->open_()) {
    if (!this->boot_settled_) {
      this->boot_settled_ = true;
      this->changed_();
    }
    return false;
  }
  if (this->core_waiting_)
    return true;
  if (this->tree_dirty_ && !this->in_loop_)
    this->tree_read_();
  if (this->order_dirty_ && !this->in_loop_)
    this->tree_order_();
  const bool crash_check = !this->crash_checked_;
  this->crash_checked_ = true;
  if (crash_check && this->crashed_) {
    const uint32_t id = this->crashed_id_;
    for (size_t i = 0; i < this->package_count_; i++) {
      Package &crashed = *this->packages_[i];
      if (crashed.store != (id >> 24) || crashed.slot != (id & 0xFFFFFF) || !crashed.used || !crashed.enabled ||
          this->is_core_(crashed, 0))
        continue;
      if (this->crashed_count_ < CRASHES_TO_DISABLE || safe_mode_active()) {
        ESP_LOGW(TAG, "%s crashed while starting (%u in a row): started again", crashed.name,
                 static_cast<unsigned>(this->crashed_count_));
        continue;
      }
      ESP_LOGE(TAG, "%s crashed while starting %u times in a row: disabled until enabled again", crashed.name,
               static_cast<unsigned>(this->crashed_count_));
      crashed.enabled = 0;
      this->write_entry_(crashed);
    }
  }
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    FileStore *disk = this->disks_[d];
    if (disk == nullptr || disk->is_open() || disk->busy())
      continue;
    const uint8_t store = d + 1;
    const std::string path = disk->path();
    disk->open(path.c_str(), [this, store](bool ok) { this->disk_opened_(store, ok); });
  }
  const bool gated =
      !this->disks_waited_ && this->default_disk_pending_() && this->disk_starting_(this->default_store_);
  if (!gated)
    this->disks_waited_ = true;
  Package *provider = gated ? this->default_provider_() : nullptr;
  auto wanted = [this, gated, provider](const Package &p) {
    const bool startable = p.used && p.enabled && !p.start_queued && !p.module.ok() && !p.stopping && !p.code_loading &&
                           !p.start_failed && (this->restart_target_ == nullptr ||
                            (!this->uses_(p, *this->restart_target_, 0) &&
                             (&p == this->load_pkg_ || !this->follows_(p, *this->restart_target_)))) &&
                           (!this->on_demand(p) || p.demanded) && this->store_open(p.store);
    if (!startable || this->core_waiting_ || (p.store == 0 && this->is_core_(p, 0)))
      return false;
    return
#ifdef USE_SAFE_MODE_SPLIT
           (!gated || (p.store == 0 && provider != nullptr && this->needs_name_(*provider, p.name, 0, true))) &&
           (!this->safe_after_load_ || &p == this->load_pkg_) &&
           (!safe_mode_active() || (!this->safe_hold_ && this->kept_in_safe_(p, 0)));
#else
           !gated;
#endif
  };
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &p = *this->packages_[i];
    if (!p.used || !p.enabled || p.start_failed || (this->on_demand(p) && !p.demanded))
      continue;
    this->each_dep_(p, [this](const DepRef &ref) {
      if (ref.pkg != nullptr)
        this->demand_(*ref.pkg, 1);
      return true;
    });
  }
  bool returning = false;
  // True when x starts in this boot without waiting for user
  auto comes = [this, &wanted, &returning](auto &&self, const Package &x, const Package &user, uint8_t depth) -> bool {
    if (x.after == AfterStop::RESTART) {
      returning = true;
      return true;
    }
    if (x.module.ok())
      return true;
    if (depth > DEPEND_DEPTH_MAX || x.start_failed || x.code_failed ||
        (!x.code_loading && &x != this->load_pkg_ && !wanted(x)))
      return false;
    bool found = false;
    return this->each_dep_(x, [&](const DepRef &ref) {
      if (ref.pkg == &user)
        return false;
      found = (found && !ref.first) || (ref.pkg != nullptr && self(self, *ref.pkg, user, depth + 1));
      return !ref.last || found || ref.soft;
    });
  };
  this->start_wait_ = false;
  bool progress = true;
  bool ordered = true;
  while (progress) {
    progress = false;
    bool held = false;
    bool reading = false;
    returning = false;
    for (size_t i = 0; i < this->package_count_; i++) {
      Package &p = *this->packages_[i];
      if (!wanted(p))
        continue;
      bool deps_up = true;
      bool in_turn = true;
      this->each_dep_(p, [&](const DepRef &ref) {
        if (ref.pkg == nullptr)
          return true;
        if (ref.pkg->ready != nullptr) {
          deps_up = false;
        } else if (ref.after && ordered && (!ref.pkg->module.ok() || ref.pkg->after == AfterStop::RESTART) &&
                   &p != this->load_pkg_ && !p.prepared && comes(comes, *ref.pkg, p, 0)) {
          in_turn = false;
        }
        return deps_up;
      }, true);
      if (!deps_up) {
        this->start_wait_ = true;
        continue;
      }
      if (!in_turn) {
        held = true;
        continue;
      }
      if (this->start_(p) && p.module.ok())
        progress = true;
    }
    for (size_t i = 0; i < this->package_count_ && !reading; i++)
      reading = this->packages_[i]->code_loading;
    // Nothing left that calls load() again: the order gives way
    if (!progress && held && !reading && !returning && !this->start_wait_ && this->load_pkg_ == nullptr &&
        this->restart_target_ == nullptr) {
      ordered = false;
      progress = true;
    }
  }
#ifdef USE_SAFE_MODE_SPLIT
  if (this->safe_after_load_ && this->load_pkg_ == nullptr && safe_mode::global_safe_mode_component != nullptr)
    safe_mode::global_safe_mode_component->switch_to_safe_mode();
#endif
  if (gated) {
    this->changed_();
    return true;
  }
  bool loading = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &p = *this->packages_[i];
    loading = loading || p.code_loading;
    if (p.used && p.enabled && p.start_failed && this->is_required_(p.name, 0))
      this->enter_safe_mode_();
  }
  if (!loading && this->load_pkg_ == nullptr)
    FileStore::release_code_buffer();
  if (!loading && !this->boot_settled_ && !this->disks_coming_() && !this->start_wait_) {
    if (this->running_ == 0 && !this->meta_loading_()) {
      this->boot_settled_ = true;
    } else {
      this->boot_settling_ = true;
      this->enable_loop();
    }
  }
  this->queue_disk_resume_();
  this->changed_();
  return true;
}

void PackageManager::changed_() {
  if (this->boot_settled_) {
    App.release_boot_dump();
    App.set_packages_loaded(true);
  }
  if (this->starting_) {
    const uint16_t left = std::min(this->starting_total_, this->start_left_());
    this->starting_done_ = std::max<uint16_t>(this->starting_done_, this->starting_total_ - left);
  }
  this->on_change_.call();
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  this->setup_next_();
#endif
  bool busy = this->installing_ || this->flushing_ || this->restart_target_ != nullptr ||
              (this->restoring_ && !this->queue_disk_wait_);
#ifdef USE_PACKAGE_MANAGER_HTTP
  busy = busy || (this->queue_count_ > 0 && !this->queue_disk_wait_);
#endif
  bool more = busy || this->restoring_ || this->load_pkg_ != nullptr || this->start_wait_;
  uint32_t sig = 0;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (!pkg.used || !pkg.enabled)
      continue;
    busy = busy || pkg.code_loading;
    sig += fnv1_hash(pkg.name) + (pkg.icon_cache[0] != '\0' ? 2U : 0U);
  }
  more = more || busy;
  App.set_packages_busy(busy);
  if (this->starting_ && !more && sig == this->installed_sig_ && sig == this->installed_seen_) {
    this->starting_ = false;
    ESP_LOGI(TAG, "Package start finished");
  }
  if (sig == this->installed_sig_ || (more && this->boot_settled_))
    return;
  this->installed_sig_ = sig;
  if (!this->boot_settled_) {
    this->installed_seen_ = sig;
    return;
  }
  this->on_installed_change_.call();
}

uint16_t PackageManager::start_left_() const {
  uint16_t left = 0;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (!pkg.used || !pkg.enabled || pkg.start_failed || (pkg.recovery & FILE_BIT) != 0 ||
        (this->on_demand(pkg) && !pkg.demanded))
      continue;
    left += !pkg.module.ok() || pkg.ready != nullptr ? 1 : 0;
  }
  return left;
}

uint8_t PackageManager::boot_progress() const {
  uint32_t total = 0;
  uint32_t up = 0;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (!pkg.used || !pkg.enabled || (this->on_demand(pkg) && !pkg.demanded))
      continue;
    total++;
    up += pkg.module.ok() || (pkg.recovery & FILE_BIT) != 0 ? 1 : 0;
  }
  return total == 0 ? 100 : static_cast<uint8_t>(up * 100 / total);
}

bool PackageManager::boot_complete() const {
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (pkg.used && pkg.enabled && !pkg.module.ok() && (pkg.recovery & FILE_BIT) == 0 &&
        (!this->on_demand(pkg) || pkg.demanded))
      return false;
  }
  return this->boot_settled_;
}

void PackageManager::blob_load(const char *name, std::function<void(const uint8_t *, uint32_t)> &&done) {
  if (this->default_store_ == 0) {
    const StoreEntry *entry = this->store_.is_open() ? this->store_.find(name) : nullptr;
    if (entry == nullptr) {
      done(nullptr, 0);
      return;
    }
    done(this->store_.code_base() + entry->offset, entry->length);
    return;
  }
  FileStore *disk = this->default_store_ <= DISK_MAX ? this->disks_[this->default_store_ - 1] : nullptr;
  const StoreEntry *entry = disk != nullptr && disk->is_open() ? disk->find(name) : nullptr;
  if (entry == nullptr) {
    done(nullptr, 0);
    return;
  }
  const uint32_t length = entry->length;
  auto shared = std::make_shared<std::function<void(const uint8_t *, uint32_t)>>(std::move(done));
  if (!disk->code(*entry, [shared, length](uint8_t *code) {
        (*shared)(code, code != nullptr ? length : 0);
        if (code != nullptr)
          FileStore::free_code(code, length);
      }))
    (*shared)(nullptr, 0);
}

template<typename Store> static void blob_write(Store &store, uint32_t abi, const char *name, const uint8_t *data,
                                                uint32_t len, std::function<void(bool)> &&done) {
  uint32_t offset = 0;
  if (!store.allocate(len, offset)) {
    done(false);
    return;
  }
  auto shared = std::make_shared<std::function<void(bool)>>(std::move(done));
  std::function<void(bool)> written = [&store, abi, name, offset, len, shared](bool ok) {
    StoreEntry *entry = ok ? store.free_entry() : nullptr;
    if (entry == nullptr) {
      (*shared)(false);
      return;
    }
    StoreEntry *old = store.find(name);
    *entry = StoreEntry{};
    copy_field(entry->name, sizeof(entry->name), name);
    entry->abi = abi;
    entry->offset = offset;
    entry->size = len;
    entry->length = len;
    entry->used = 1;
    if (old != nullptr)
      *old = StoreEntry{};
    if constexpr (std::is_same_v<Store, FileStore>) {
      if (!store.commit([shared](bool committed) { (*shared)(committed); }))
        (*shared)(false);
    } else {
      store.commit([shared](bool committed) { (*shared)(committed); });
    }
  };
  if constexpr (std::is_same_v<Store, FileStore>) {
    if (!store.write(offset, 0, data, len, std::move(written)))
      (*shared)(false);
  } else {
    store.write(offset, 0, data, len, std::move(written));
  }
}

void PackageManager::blob_store(const char *name, const uint8_t *data, uint32_t len, std::function<void(bool)> &&done) {
  if (this->installing_ || !this->open_()) {
    done(false);
    return;
  }
  if (this->default_store_ == 0) {
    blob_write(this->store_, core_abi_id(), name, data, len, [this, name, done = std::move(done)](bool ok) {
      if (ok) {
        const StoreEntry *entry = this->store_.find(name);
        if (entry != nullptr)
          this->store_.sync_code(entry->offset, entry->length);
      }
      done(ok);
    });
    return;
  }
  FileStore *disk = this->default_store_ <= DISK_MAX ? this->disks_[this->default_store_ - 1] : nullptr;
  if (disk == nullptr || !disk->is_open()) {
    done(false);
    return;
  }
  blob_write(*disk, core_abi_id(), name, data, len, std::move(done));
}

bool PackageManager::set_enabled(const std::string &name, bool enabled) {
  Package *pkg = this->installed_or_refuse_(name);
  if (pkg == nullptr || this->update_refuses_())
    return false;
  if (this->installing_ && std::strncmp(this->pending_name_, pkg->name, sizeof(StoreEntry::name)) == 0)
    return this->refuse_("%s is being installed", pkg->name);
  if (!enabled && this->is_core_(*pkg, 0))
    return this->refuse_("%s is a corepackage: started at boot, never stopped", pkg->name);
  if (!enabled)
    return this->request_stop_(*pkg, AfterStop::DISABLE);
  if (this->held_always_ && std::strncmp(this->held_name_, pkg->name, sizeof(this->held_name_)) == 0) {
    this->held_name_[0] = '\0';
    this->held_always_ = false;
  }
  pkg->start_failed = false;
  this->enable_with_depends_(*pkg, 0);
  this->load();
  this->changed_();
  return true;
}

void PackageManager::enable_with_depends_(Package &pkg, uint8_t depth) {
  if (depth > DEPEND_DEPTH_MAX)
    return;
  if (depth > 0 && this->held_always_ && std::strncmp(this->held_name_, pkg.name, sizeof(this->held_name_)) == 0)
    return;
  if (!pkg.enabled) {
    pkg.enabled = 1;
    this->write_entry_(pkg);
  }
  Package *first = nullptr;
  bool any_on = false;
  this->each_dep_(pkg, [&](const DepRef &ref) {
    if (ref.first) {
      first = nullptr;
      any_on = false;
    }
    if (ref.pkg != nullptr) {
      if (first == nullptr)
        first = ref.pkg;
      if (ref.pkg->enabled) {
        any_on = true;
        this->enable_with_depends_(*ref.pkg, depth + 1);
      }
    }
    if (ref.last && !any_on && first != nullptr)
      this->enable_with_depends_(*first, depth + 1);
    return true;
  });
}

bool PackageManager::set_download_folder(const std::string &folder) {
  this->last_error_[0] = '\0';
  if (!folder.empty() && (folder[0] != '/' || folder.size() > FOLDER_MAX || folder.back() == '/'))
    return this->refuse_("'%s' is no download folder (an absolute path without a trailing '/', at most %u characters)",
                         folder.c_str(), static_cast<unsigned>(FOLDER_MAX));
  const bool same = folder.empty() ? this->download_folder_ == nullptr
                                   : this->download_folder_ != nullptr && folder == this->download_folder_;
  if (!folder.empty() && this->download_folder_ == nullptr) {
    this->download_folder_ = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(FOLDER_MAX + 1);
    if (this->download_folder_ == nullptr)
      return this->refuse_("No PSRAM for the download folder");
  }
  if (folder.empty() && this->download_folder_ != nullptr) {
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->download_folder_, FOLDER_MAX + 1);
    this->download_folder_ = nullptr;
  }
  if (this->download_folder_ != nullptr)
    copy_field(this->download_folder_, FOLDER_MAX + 1, folder.c_str());
  this->early_pref_(EARLY_FOLDER);
  if (same)
    return true;
  SavedFolder saved{};
  copy_field(saved.path, sizeof(saved.path), folder.c_str());
  this->folder_pref_.save(&saved);
  ESP_LOGI(TAG, "Download folder: %s", this->download_folder() != nullptr ? this->download_folder() : "none");
  this->changed_();
  return true;
}

static constexpr uint8_t META_TITLE = 1;
static constexpr uint8_t META_ICON = 2;
static constexpr uint8_t META_SECTION = 4;
static constexpr uint8_t META_SETTINGS = 8;
static constexpr uint8_t META_TILE = 16;
static constexpr uint8_t META_ALL = META_TITLE | META_ICON | META_SECTION | META_SETTINGS | META_TILE;

void PackageManager::title_load_(Package &pkg) {
  if ((pkg.meta_known & META_TITLE) != 0)
    return;
  storage::RamBuffer data;
  size_t size = 0;
  if (this->files_read_(pkg, TITLE_KEY, data, &size) && size > 0) {
    copy_field(pkg.title_cache, sizeof(pkg.title_cache), reinterpret_cast<const char *>(data.get()));
    pkg.meta_known |= META_TITLE;
  }
}

struct PackageMetaRead {
  char name[sizeof(StoreEntry::name)];
  char path[storage::STORAGE_VFS_PATH_MAX];
  storage::FileStat stat;
  storage::StreamHandle stream;
  char *text;
  uint32_t cap;
  uint32_t len;
  size_t got;
};

void PackageManager::meta_take_(Package &pkg, char *text, uint32_t len) {
  if (pkg.meta_text != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(pkg.meta_text, pkg.meta_len);
  pkg.meta_text = text;
  pkg.meta_len = text != nullptr ? len : 0;
}

bool PackageManager::meta_folder_(const Package &pkg, char *out, size_t len) const {
  const char *base = this->install_dir();
  if (base == nullptr || (pkg.recovery & FILE_BIT) == 0)
    return false;
  const int n = snprintf(out, len, "%s", base);
  return n > 0 && static_cast<size_t>(n) < len;
}

bool PackageManager::meta_loading_() const {
  if (this->meta_read_ != nullptr)
    return true;
  for (size_t i = 0; this->packages_ != nullptr && i < this->package_count_; i++) {
    const Package *p = this->packages_[i];
    if (p != nullptr && p->used && (p->meta_known & META_ALL) != META_ALL &&
        ((p->recovery & FILE_BIT) != 0 || this->store_open(p->store)))
      return true;
  }
  return false;
}

bool PackageManager::default_disk_coming_() {
  const uint8_t def = this->default_store_;
  return def != 0 && def <= DISK_MAX && this->disks_[def - 1] != nullptr && !this->disks_[def - 1]->is_open() &&
         this->disk_starting_(def);
}

bool PackageManager::disks_coming_() {
  for (uint8_t store = 1; store <= DISK_MAX; store++) {
    if (this->disks_[store - 1] != nullptr && !this->disks_[store - 1]->is_open() && this->disk_starting_(store))
      return true;
  }
  return false;
}

void PackageManager::meta_fetch_() {
#ifdef USE_STORAGE_WORKER
  if (this->meta_read_ != nullptr || this->packages_ == nullptr || storage::global_storage_worker == nullptr ||
      (this->default_disk_pending_() && !this->default_disk_unavailable_))
    return;
  Package *next = nullptr;
  for (size_t i = 0; i < this->package_count_ && next == nullptr; i++) {
    Package *p = this->packages_[i];
    if (p != nullptr && p->used && (p->meta_known & META_ALL) != META_ALL &&
        this->store_open(p->store))
      next = p;
  }
  if (next == nullptr)
    return;
  RAMAllocator<PackageMetaRead> allocator(RAMAllocator<PackageMetaRead>::ALLOC_EXTERNAL);
  PackageMetaRead *m = allocator.allocate(1);
  if (m == nullptr)
    return;
  new (m) PackageMetaRead{};
  copy_field(m->name, sizeof(m->name), next->name);
  this->meta_read_ = m;
  this->meta_region_read_(*next);
#endif
}

void PackageManager::meta_region_read_(Package &pkg) {
#ifdef USE_STORAGE_WORKER
  PackageMetaRead *r = this->meta_read_;
  const uint32_t position = meta_offset(pkg.length);
  if (r == nullptr || (pkg.length == 0 && (pkg.recovery & FILE_BIT) == 0) || pkg.size <= position + META_HEAD) {
    this->defer([this]() { this->meta_done_(StorageError::STORAGE_ERROR_NOT_FOUND); });
    return;
  }
  r->cap = pkg.size - position;
  r->text = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(r->cap);
  if (r->text == nullptr) {
    this->defer([this]() { this->meta_done_(StorageError::STORAGE_ERROR_NOT_FOUND); });
    return;
  }
  auto done = [this](bool ok) {
    PackageMetaRead *m = this->meta_read_;
    if (m == nullptr)
      return;
    uint32_t head[2] = {0, 0};
    if (ok)
      std::memcpy(head, m->text, META_HEAD);
    if (!ok || head[0] != META_MAGIC || head[1] > m->cap - META_HEAD) {
      this->meta_done_(StorageError::STORAGE_ERROR_NOT_FOUND);
      return;
    }
    const uint32_t len = META_HEAD + head[1];
    char *exact = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(len);
    if (exact == nullptr) {
      this->meta_done_(StorageError::STORAGE_ERROR_NOT_FOUND);
      return;
    }
    std::memcpy(exact, m->text, len);
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(m->text, m->cap);
    m->text = exact;
    m->cap = len;
    m->len = len;
    this->meta_done_(StorageError::STORAGE_ERROR_OK);
  };
  uint8_t *buf = reinterpret_cast<uint8_t *>(r->text);
  if (pkg.store == 0) {
    if (storage::global_storage_worker->async_raw_read_buffer(
            this->store_.raw(), static_cast<uint64_t>(pkg.offset) + position, buf, r->cap,
            [done](StorageError e) { done(e == StorageError::STORAGE_ERROR_OK); }) != StorageError::STORAGE_ERROR_OK)
      this->defer([done]() { done(false); });
    return;
  }
  FileStore *disk = pkg.store <= DISK_MAX ? this->disks_[pkg.store - 1] : nullptr;
  if (disk == nullptr || !disk->is_open()) {
    this->defer([done]() { done(false); });
    return;
  }
  if (!disk->read(pkg.offset, position, buf, r->cap, done)) {
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(r->text, r->cap);
    r->text = nullptr;
    r->cap = 0;
    App.scheduler.set_timeout(this, "pkg_meta_retry", 100, [this]() {
      PackageMetaRead *m = this->meta_read_;
      if (m == nullptr)
        return;
      Package *again = this->find_(m->name);
      if (again == nullptr) {
        this->meta_done_(StorageError::STORAGE_ERROR_NOT_FOUND);
        return;
      }
      this->meta_region_read_(*again);
    });
  }
#endif
}

void PackageManager::meta_chunk_() {
#ifdef USE_STORAGE_WORKER
  PackageMetaRead *r = this->meta_read_;
  if (r == nullptr)
    return;
  if (r->len >= r->cap) {
    this->meta_close_(StorageError::STORAGE_ERROR_OK);
    return;
  }
  if (storage::global_storage_worker->read_chunk(
          r->stream, reinterpret_cast<uint8_t *>(r->text + r->len), r->cap - r->len, &r->got,
          [this](StorageError e) {
            PackageMetaRead *m = this->meta_read_;
            if (m == nullptr)
              return;
            if (e != StorageError::STORAGE_ERROR_OK || m->got == 0) {
              this->meta_close_(e != StorageError::STORAGE_ERROR_OK ? e : StorageError::STORAGE_ERROR_OK);
              return;
            }
            m->len += static_cast<uint32_t>(m->got);
            this->defer([this]() { this->meta_chunk_(); });
          }) != StorageError::STORAGE_ERROR_OK)
    this->meta_close_(StorageError::STORAGE_ERROR_READ_ERROR);
#endif
}

void PackageManager::meta_close_(StorageError err) {
#ifdef USE_STORAGE_WORKER
  PackageMetaRead *r = this->meta_read_;
  if (r == nullptr)
    return;
  if (r->stream.generation == 0 ||
      storage::global_storage_worker->end_read(r->stream, [this, err](StorageError) { this->meta_done_(err); }) !=
          StorageError::STORAGE_ERROR_OK)
    this->meta_done_(err);
#endif
}

void PackageManager::meta_done_(StorageError err) {
  PackageMetaRead *m = this->meta_read_;
  this->meta_read_ = nullptr;
  if (m == nullptr)
    return;
  const bool ok = err == StorageError::STORAGE_ERROR_OK && m->text != nullptr && m->len == m->cap;
  for (size_t i = 0; this->packages_ != nullptr && i < this->package_count_; i++) {
    Package *p = this->packages_[i];
    if (p == nullptr || std::strcmp(p->name, m->name) != 0)
      continue;
    if (ok && p->meta_text == nullptr) {
      this->meta_take_(*p, m->text, m->cap);
      m->text = nullptr;
    }
    auto field = [p](const char *key, size_t *len) -> const char * {
      *len = 0;
      return meta_field(p->meta_text, p->meta_len, meta_key_index(key), len);
    };
    size_t len = 0;
    const char *text = field(TITLE_KEY, &len);
    if ((p->meta_known & META_TITLE) == 0 && text != nullptr && len > 0)
      copy_field(p->title_cache, sizeof(p->title_cache), text);
    text = field(SECTION_KEY, &len);
    if ((p->meta_known & META_SECTION) == 0)
      copy_field(p->section_cache, sizeof(p->section_cache), text != nullptr && len > 0 ? text : "Apps");
    text = field(ICON_KEY, &len);
    if ((p->meta_known & META_ICON) == 0 && text != nullptr && len > 0)
      copy_field(p->icon_cache, sizeof(p->icon_cache), text);
    text = field(SETTINGS_KEY, &len);
    if ((p->meta_known & META_SETTINGS) == 0 && text != nullptr && len > 0)
      copy_field(p->settings_cache, sizeof(p->settings_cache), text);
    text = field(TILE_KEY, &len);
    if ((p->meta_known & META_TILE) == 0 && text != nullptr && len > 0)
      copy_field(p->tile_cache, sizeof(p->tile_cache), text);
    text = field(CREDITS_KEY, &len);
    if (p->credits_cache == nullptr && text != nullptr && len > 0) {
      p->credits_cache = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(CREDITS_MAX);
      if (p->credits_cache != nullptr)
        copy_field(p->credits_cache, CREDITS_MAX, text);
    }
    text = field(PINS_KEY, &len);
    if (p->pins == 0 && p->claimed == 0 && text != nullptr && len > 0)
      p->pins = std::strtoull(text, nullptr, 16);
    p->meta_known = META_ALL;
    break;
  }
  if (m->text != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(m->text, m->cap);
  RAMAllocator<PackageMetaRead>(RAMAllocator<PackageMetaRead>::ALLOC_EXTERNAL).deallocate(m, 1);
  this->meta_fetch_();
  if (this->meta_read_ == nullptr)
    this->changed_();
}

std::string PackageManager::title(const Package &pkg) {
#ifdef USE_STORAGE_WORKER
  if ((pkg.meta_known & META_TITLE) == 0)
    this->meta_fetch_();
#else
  if (pkg.title_cache[0] == '\0' && (pkg.meta_known & META_TITLE) == 0) {
    storage::RamBuffer data;
    size_t size = 0;
    if (this->files_read_(pkg, TITLE_KEY, data, &size) && size > 0) {
      std::string stored(reinterpret_cast<const char *>(data.get()), size);
      copy_field(const_cast<Package &>(pkg).title_cache, sizeof(pkg.title_cache), stored.c_str());
    }
    const_cast<Package &>(pkg).meta_known |= META_TITLE;
  }
#endif
  if (pkg.title_cache[0] != '\0')
    return pkg.title_cache;
  std::string text = pkg.name;
  for (char &c : text)
    c = c == '_' ? ' ' : c;
  if (!text.empty())
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
  return text;
}

const char *PackageManager::credits(const Package &pkg) {
#ifdef USE_STORAGE_WORKER
  if ((pkg.meta_known & META_ALL) != META_ALL)
    this->meta_fetch_();
#endif
  return pkg.credits_cache != nullptr ? pkg.credits_cache : "";
}

std::string PackageManager::section(const Package &pkg) {
  if (pkg.section_cache[0] != '\0')
    return pkg.section_cache;
#ifdef USE_STORAGE_WORKER
  if ((pkg.meta_known & META_SECTION) == 0)
    this->meta_fetch_();
  return "Apps";
#else
  storage::RamBuffer data;
  size_t size = 0;
  std::string found = "Apps";
  if (this->files_read_(pkg, SECTION_KEY, data, &size) && size > 0)
    found.assign(reinterpret_cast<const char *>(data.get()), size);
  copy_field(const_cast<Package &>(pkg).section_cache, sizeof(pkg.section_cache), found.c_str());
  return found;
#endif
}

std::string PackageManager::settings_entry(const Package &pkg) {
#ifdef USE_STORAGE_WORKER
  if ((pkg.meta_known & META_SETTINGS) == 0)
    this->meta_fetch_();
  return pkg.settings_cache;
#else
  if ((pkg.meta_known & META_SETTINGS) == 0) {
    storage::RamBuffer data;
    size_t size = 0;
    std::string found;
    if (this->files_read_(pkg, SETTINGS_KEY, data, &size) && size > 0)
      found.assign(reinterpret_cast<const char *>(data.get()), size);
    copy_field(const_cast<Package &>(pkg).settings_cache, sizeof(pkg.settings_cache), found.c_str());
    const_cast<Package &>(pkg).meta_known |= META_SETTINGS;
  }
  return pkg.settings_cache;
#endif
}

std::string PackageManager::icon(const Package &pkg) {
  if (pkg.icon_cache[0] != '\0' || (pkg.meta_known & META_ICON) != 0)
    return pkg.icon_cache;
#ifdef USE_STORAGE_WORKER
  this->meta_fetch_();
  return pkg.icon_cache;
#else
  storage::RamBuffer data;
  size_t size = 0;
  std::string found;
  if (this->files_read_(pkg, ICON_KEY, data, &size) && size > 0)
    found.assign(reinterpret_cast<const char *>(data.get()), size);
  copy_field(const_cast<Package &>(pkg).icon_cache, sizeof(pkg.icon_cache), found.c_str());
  const_cast<Package &>(pkg).meta_known |= META_ICON;
  return found;
#endif
}

std::string PackageManager::tile(const Package &pkg) {
  if (pkg.tile_cache[0] != '\0' || (pkg.meta_known & META_TILE) != 0)
    return pkg.tile_cache;
#ifdef USE_STORAGE_WORKER
  this->meta_fetch_();
  return pkg.tile_cache;
#else
  storage::RamBuffer data;
  size_t size = 0;
  std::string found;
  if (this->files_read_(pkg, TILE_KEY, data, &size) && size > 0)
    found.assign(reinterpret_cast<const char *>(data.get()), size);
  copy_field(const_cast<Package &>(pkg).tile_cache, sizeof(pkg.tile_cache), found.c_str());
  const_cast<Package &>(pkg).meta_known |= META_TILE;
  return found;
#endif
}

std::string PackageManager::tile_picture(const Package &pkg) const {
  const char *mark = std::strrchr(pkg.tile_cache, ',');
  if (mark == nullptr || std::strcmp(mark + 1, "p") != 0 || pkg.size <= PICTURE_HEAD)
    return {};
  return std::string(TILE_PICTURE_SOURCE) + pkg.name;
}

bool PackageManager::set_install_dir(const std::string &dir) {
  this->last_error_[0] = '\0';
  if (!dir.empty() && (dir[0] != '/' || dir.size() > FOLDER_MAX || dir.back() == '/'))
    return this->refuse_("'%s' is no install folder (an absolute path without a trailing '/', at most %u characters)",
                         dir.c_str(), static_cast<unsigned>(FOLDER_MAX));
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  SavedFolder saved{};
  if (dir.empty()) {
    this->early_pref_(EARLY_INSTALL_DIR);
    if (this->install_dir_ != nullptr)
      chars.deallocate(this->install_dir_, FOLDER_MAX + 1);
    this->install_dir_ = nullptr;
    this->install_dir_pref_.save(&saved);
    this->changed_();
    return true;
  }
  if (this->install_dir_ == nullptr)
    this->install_dir_ = chars.allocate(FOLDER_MAX + 1);
  if (this->install_dir_ == nullptr)
    return this->refuse_("No PSRAM for the install folder");
  this->early_pref_(EARLY_INSTALL_DIR);
  copy_field(this->install_dir_, FOLDER_MAX + 1, dir.c_str());
  copy_field(saved.path, sizeof(saved.path), dir.c_str());
  this->install_dir_pref_.save(&saved);
  this->changed_();
  return true;
}

bool PackageManager::installed_file(const char *name, const char *file, char *out, size_t len) {
  if (!this->open_())
    return false;
  const Package *pkg = this->find_(name);
  if (pkg == nullptr || !(pkg->recovery & FILE_BIT))
    return false;
  storage::RamBuffer dir;
  size_t size = 0;
  if (!this->files_read_(*pkg, DIR_KEY, dir, &size) || size == 0)
    return false;
  const int n = snprintf(out, len, "%.*s/%s", static_cast<int>(size), reinterpret_cast<const char *>(dir.get()), file);
  return n > 0 && static_cast<size_t>(n) < len;
}

struct SavedDisks {
  char paths[DISK_MAX][64];
  uint8_t default_store;
};

static bool disk_path_ok(const char *path, bool must_exist) {
  if (path[0] == '/')
    return true;
  const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, path);
  if (part == nullptr)
    return !must_exist;
  return part->flash_chip != esp_flash_default_chip;
}

void PackageManager::disks_load_() {
  this->disks_pref_ = global_preferences->make_preference<SavedDisks>(fnv1_hash("package_manager.disks"), true);
  SavedDisks saved{};
  if (!this->disks_pref_.load(&saved))
    saved = SavedDisks{};
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    saved.paths[d][sizeof(saved.paths[d]) - 1] = '\0';
    if (saved.paths[d][0] == '\0' || !disk_path_ok(saved.paths[d], false))
      continue;
    void *mem = RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).allocate(1);
    if (mem == nullptr)
      continue;
    this->disks_[d] = new (mem) FileStore();
    const uint8_t store = d + 1;
    const std::string path = saved.paths[d];
    if (!this->disks_[d]->open(path.c_str(), [this, store](bool ok) { this->disk_opened_(store, ok); }))
      ESP_LOGI(TAG, "Package disk %s not available", path.c_str());
  }
  this->default_store_ = saved.default_store <= DISK_MAX ? saved.default_store : 0;
  if (this->default_store_ != 0 && this->disks_[this->default_store_ - 1] == nullptr)
    this->default_store_ = 0;
  if (this->default_store_ != 0)
    this->default_wait_arm_();
  if (storage::global_storage_registry != nullptr) {
    storage::global_storage_registry->add_on_scans_done_callback([this]() {
      this->queue_disk_resume_();
      if (this->default_store_ == 0) {
        this->boot_settle_();
        return;
      }
      this->disks_waited_ = true;
      this->load();
      this->default_store_check_();
    });
    storage::global_storage_registry->add_on_registered_callback(
        [this](storage::Storage *s) { this->storage_changed_(s, true); });
    storage::global_storage_registry->add_on_quiesce_callback(
        [this](storage::Storage *s) { this->storage_changed_(s, false); });
    this->mounts_watch_();
  }
}

void PackageManager::disks_save_() {
  SavedDisks saved{};
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] != nullptr)
      copy_field(saved.paths[d], sizeof(saved.paths[d]), this->disks_[d]->path());
  }
  saved.default_store = this->default_store_;
  this->disks_pref_.save(&saved);
}

void PackageManager::default_wait_arm_() {
  this->set_timeout(DEFAULT_STORE_WAIT_ID, DEFAULT_STORE_WAIT_MS, [this]() {
    if (storage::global_storage_registry != nullptr && !storage::global_storage_registry->removable_scans_done())
      return;
    this->disks_waited_ = true;
    this->load();
    this->default_store_check_();
  });
}

void PackageManager::enter_safe_mode_() {
#ifdef USE_SAFE_MODE_SPLIT
  if (safe_mode::global_safe_mode_component != nullptr && !safe_mode_active())
    safe_mode::global_safe_mode_component->switch_to_safe_mode();
#endif
}

bool PackageManager::is_required_(const char *name, uint8_t depth) {
  if (!each_depend(this->required_, [name](const char *required) { return std::strncmp(required, name, sizeof(StoreEntry::name)) != 0; }))
    return true;
  if (depth > DEPEND_DEPTH_MAX)
    return false;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &other = *this->packages_[i];
    if (!other.used || each_group(other.depends, std::strlen(other.depends), [name](const char *group, size_t len, bool soft) {
          return soft || len != std::strlen(name) || std::memcmp(group, name, len) != 0;
        }))
      continue;
    if (this->is_required_(other.name, depth + 1))
      return true;
  }
  return false;
}

bool PackageManager::disk_starting_(uint8_t store) {
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr || storage::global_storage_registry == nullptr)
    return false;
  FileStore *disk = this->disks_[store - 1];
  if (disk->busy())
    return true;
  const char *rel = nullptr;
  const storage::PathStorage *ps = storage::global_storage_registry->resolve_path(disk->path(), &rel);
  if (ps != nullptr)
    return !ps->is_failed() && !ps->mount_settled();
  char provider_name[sizeof(StoreEntry::name)];
  if (!this->mount_provider_(disk->path(), provider_name, sizeof(provider_name)))
    return false;
  const Package *provider = this->find_(provider_name);
  if (provider == nullptr || !provider->enabled || provider->start_failed)
    return false;
  if (!provider->module.ok())
    return true;
  return !storage::global_storage_registry->removable_scans_done();
}

bool PackageManager::install_dir_starting_() {
  const char *dir = this->install_dir();
  const char *rel = nullptr;
  if (dir == nullptr || storage::global_storage_registry == nullptr)
    return false;
  const storage::PathStorage *ps = storage::global_storage_registry->resolve_path(dir, &rel);
  if (ps != nullptr)
    return !ps->is_failed() && !ps->mount_settled();
  bool starting = this->start_wait_ || this->load_pkg_ != nullptr ||
                  !storage::global_storage_registry->removable_scans_done();
  for (size_t i = 0; i < this->package_count_ && !starting; i++) {
    const Package &pkg = *this->packages_[i];
    starting = pkg.used && (pkg.start_queued || pkg.code_loading || pkg.ready != nullptr);
  }
  return starting;
}

void PackageManager::mounts_watch_() {
  if (this->mounts_watched_ || storage::global_storage_registry == nullptr)
    return;
  this->mounts_watched_ = true;
  storage::global_storage_registry->add_on_dir_changed_callback([this](const std::string &dir) {
    if (!dir.empty() || xTaskGetCurrentTaskHandle() != registration_task)
      return;
    this->queue_disk_resume_();
    this->disks_mounted_();
  });
}

void PackageManager::disks_mounted_() {
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    FileStore *disk = this->disks_[d];
    if (disk == nullptr || disk->is_open() || disk->busy() || disk->path()[0] != '/')
      continue;
    const uint8_t store = d + 1;
    const std::string path = disk->path();
    disk->open(path.c_str(), [this, store](bool ok) { this->disk_opened_(store, ok); });
  }
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  this->setup_event_(SetupWait::STORAGE);
#endif
}

void PackageManager::boot_settle_() {
  if (this->boot_settled_ || this->boot_settling_ || !this->disks_waited_ || this->core_waiting_ || this->start_wait_ ||
      this->load_pkg_ != nullptr || this->disks_coming_())
    return;
  for (size_t i = 0; i < this->package_count_; i++) {
    if (this->packages_[i]->code_loading)
      return;
  }
  this->boot_settling_ = true;
  this->enable_loop();
}

void PackageManager::queue_disk_resume_() {
  if (!this->queue_disk_wait_)
    return;
  this->queue_disk_wait_ = false;
  this->defer([this]() { this->queue_next_(); });
}

void PackageManager::disk_opened_(uint8_t store, bool ok) {
  if (ok && store != 0 && store <= DISK_MAX)
    this->index_dirty_ &= static_cast<uint8_t>(~(1U << store));
  this->queue_disk_resume_();
  if (!ok && store == this->default_store_ && store != 0) {
    this->cancel_timeout(DEFAULT_STORE_WAIT_ID);
    if (!this->disks_waited_) {
      this->disks_waited_ = true;
      this->load();
    }
    this->default_store_check_();
    this->boot_settle_();
    return;
  }
  if (!ok)
    this->boot_settle_();
  if (!ok || this->packages_ == nullptr || store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr)
    return;
  if (store == this->default_store_)
    this->default_disk_unavailable_ = false;
  FileStore *disk = this->disks_[store - 1];
  if (clean_other_firmware(disk->index(), this, store) > 0)
    disk->commit([](bool) {});
  for (uint32_t s = 0; s < disk->index().entries.count; s++) {
    if (disk->index().entries[s].used && disk->index().entries[s].name[0] == '.')
      continue;
    Package *pkg = this->disk_package_(store, s, disk->index().entries[s].name);
    if (pkg == nullptr) {
      this->refuse_("No PSRAM for the package table");
      break;
    }
    if (pkg->module.ok() || pkg->stopping || pkg->code_loading)
      continue;
    if (std::strncmp(pkg->name, disk->index().entries[s].name, sizeof(pkg->name)) != 0) {
      pkg->title_cache[0] = '\0';
      pkg->section_cache[0] = '\0';
      pkg->icon_cache[0] = '\0';
      pkg->tile_cache[0] = '\0';
      pkg->settings_cache[0] = '\0';
      pkg->meta_known = 0;
      pkg->pins = 0;
      pkg->claimed = 0;
    }
    static_cast<StoreEntry &>(*pkg) = disk->index().entries[s];
    this->tree_bind_(*pkg);
    this->record_update_(*pkg);
  }
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if (pkg.store != store || pkg.slot != SLOT_UNPLACED || !pkg.used)
      continue;
    this->record_remove_(pkg.name);
    static_cast<StoreEntry &>(pkg) = StoreEntry{};
    this->tree_bind_(pkg);
  }
  this->meta_fetch_();
  this->changed_();
  this->load();
  if (this->restore_disk_ == 2 && store == this->default_store_)
    this->defer([this]() { this->restore_next_(); });
}

void PackageManager::disk_lost_(uint8_t store) {
  if (store == 0 || store > DISK_MAX || this->disks_[store - 1] == nullptr)
    return;
  ESP_LOGI(TAG, "Package disk %s removed", this->disks_[store - 1]->path());
  this->disks_[store - 1]->close();
  if (this->packages_ == nullptr)
    return;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if (pkg.store == store && pkg.module.ok() && !pkg.stopping)
      this->request_stop_(pkg, AfterStop::NONE);
  }
  this->changed_();
  if (store == this->default_store_)
    this->default_store_check_();
}

void PackageManager::storage_changed_(storage::Storage *storage, bool registered) {
  if (registered) {
    this->mounts_note_(storage);
    this->queue_disk_resume_();
  }
  if (registered && !this->disks_waited_ && this->default_store_ != 0 && storage->removable_media())
    this->default_wait_arm_();
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    FileStore *disk = this->disks_[d];
    if (disk == nullptr)
      continue;
    const char *rel = nullptr;
    storage::PathStorage *ps = storage::global_storage_registry->resolve_path(disk->path(), &rel);
    if (registered && !disk->is_open() && !disk->busy() && (ps == storage || disk->path()[0] != '/')) {
      const uint8_t store = d + 1;
      const std::string path = disk->path();
      disk->open(path.c_str(), [this, store](bool ok) { this->disk_opened_(store, ok); });
    } else if (!registered && disk->is_open() && ps == storage) {
      const uint8_t store = d + 1;
      this->defer([this, store]() { this->disk_lost_(store); });
    }
  }
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (registered)
    this->setup_event_(SetupWait::STORAGE);
#endif
}

bool PackageManager::disk_add(const std::string &path) {
  this->last_error_[0] = '\0';
  if (path.empty() || path.size() >= 64 || !disk_path_ok(path.c_str(), true))
    return this->refuse_("'%s' is no package disk path", path.c_str());
  int free_slot = -1;
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] != nullptr && path == this->disks_[d]->path())
      return this->refuse_("%s is a package disk already", path.c_str());
    if (this->disks_[d] == nullptr && free_slot < 0)
      free_slot = d;
  }
  if (free_slot < 0)
    return this->refuse_("%u package disks at most", static_cast<unsigned>(DISK_MAX));
  void *mem = RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return this->refuse_("No PSRAM for a package disk");
  FileStore *disk = new (mem) FileStore();
  const uint8_t store = static_cast<uint8_t>(free_slot + 1);
  if (!disk->open(path.c_str(), [this, store](bool ok) {
        if (!ok)
          this->refuse_("%s: not a package disk or not readable", this->store_path(store));
        this->disk_opened_(store, ok);
        this->changed_();
      })) {
    disk->~FileStore();
    RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).deallocate(disk, 1);
    return this->refuse_("%s: no storage for this path", path.c_str());
  }
  this->disks_[free_slot] = disk;
  this->disks_save_();
  return true;
}

bool PackageManager::disk_create(const std::string &path, uint32_t size_mb) {
  this->last_error_[0] = '\0';
  if (path.empty() || path.size() >= 64 || !disk_path_ok(path.c_str(), true))
    return this->refuse_("'%s' is no package disk path", path.c_str());
  if (size_mb < 1 || size_mb > UINT32_MAX / (1024 * 1024))
    return this->refuse_("A package disk has 1 to %u MB", static_cast<unsigned>(UINT32_MAX / (1024 * 1024)));
  int free_slot = -1;
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] != nullptr && path == this->disks_[d]->path())
      return this->refuse_("%s is a package disk already", path.c_str());
    if (this->disks_[d] == nullptr && free_slot < 0)
      free_slot = d;
  }
  if (free_slot < 0)
    return this->refuse_("%u package disks at most", static_cast<unsigned>(DISK_MAX));
  void *mem = RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return this->refuse_("No PSRAM for a package disk");
  FileStore *disk = new (mem) FileStore();
  const uint8_t store = static_cast<uint8_t>(free_slot + 1);
  if (!disk->create(path.c_str(), size_mb * 1024 * 1024, [this, store](bool ok) {
        if (!ok)
          this->refuse_("%s: package disk not created", this->store_path(store));
        this->disk_opened_(store, ok);
        this->changed_();
      })) {
    disk->~FileStore();
    RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).deallocate(disk, 1);
    return this->refuse_("%s: no storage for this path", path.c_str());
  }
  this->disks_[free_slot] = disk;
  this->disks_save_();
  return true;
}

bool PackageManager::disk_forget(const std::string &path) {
  this->last_error_[0] = '\0';
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    FileStore *disk = this->disks_[d];
    if (disk == nullptr || path != disk->path())
      continue;
    if (disk->busy())
      return this->refuse_("%s: busy", path.c_str());
    if (this->packages_ != nullptr) {
      for (size_t i = 0; i < this->package_count_; i++) {
        const Package &pkg = *this->packages_[i];
        if (pkg.store == d + 1 && (pkg.module.ok() || pkg.stopping || pkg.code_loading))
          return this->refuse_("%s: stop its packages first (%s)", path.c_str(), pkg.name);
      }
      for (size_t i = 0; i < this->package_count_; i++) {
        Package &pkg = *this->packages_[i];
        if (pkg.store != d + 1)
          continue;
        if (pkg.used)
          this->record_remove_(pkg.name);
        FileStore::free_code(pkg.code, pkg.length);
        pkg.code = nullptr;
        static_cast<StoreEntry &>(pkg) = StoreEntry{};
        this->tree_bind_(pkg);
        pkg.slot = SLOT_UNPLACED;
      }
    }
    disk->close();
    disk->~FileStore();
    RAMAllocator<FileStore>(RAMAllocator<FileStore>::ALLOC_EXTERNAL).deallocate(disk, 1);
    this->disks_[d] = nullptr;
    if (this->default_store_ == d + 1)
      this->default_store_ = 0;
    this->disks_save_();
    ESP_LOGI(TAG, "Package disk %s forgotten (the file stays)", path.c_str());
    this->changed_();
    return true;
  }
  return this->refuse_("%s is no package disk", path.c_str());
}

bool PackageManager::store_space(uint8_t store, uint32_t &free_bytes, uint32_t &total_bytes) {
  const uint8_t target = store == 0xFF ? this->default_store_ : store;
  if (!this->open_() || !this->store_open(target))
    return false;
  total_bytes = target == 0 ? this->store_.size() : this->disks_[target - 1]->size();
  uint64_t used = FIRST_REGION_SECTOR * STORE_SECTOR;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (pkg.used && pkg.store == target)
      used += static_cast<uint64_t>((pkg.size + STORE_SECTOR - 1) / STORE_SECTOR) * STORE_SECTOR;
  }
  free_bytes = used >= total_bytes ? 0 : static_cast<uint32_t>(total_bytes - used);
  return true;
}

bool PackageManager::reset_manager() {
  this->last_error_[0] = '\0';
  if (!safe_mode_active())
    return this->refuse_("Only in safe mode");
  if (this->installing_)
    return this->refuse_("An install is running");
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] == nullptr)
      continue;
    const std::string path = this->disks_[d]->path();
    if (!this->disk_forget(path))
      return false;
  }
  this->default_store_ = 0;
  this->disks_waited_ = false;
  this->disks_save_();
  this->set_download_folder("");
  this->set_install_dir("");
  if (this->packages_ != nullptr) {
    for (size_t i = 0; i < this->package_count_; i++)
      this->packages_[i]->start_failed = false;
  }
  ESP_LOGI(TAG, "Package manager reset");
  this->changed_();
  return true;
}

bool PackageManager::format_internal() {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (!safe_mode_active())
    return this->refuse_("Only in safe mode");
  if (this->installing_)
    return this->refuse_("An install is running");
  if (this->packages_ != nullptr) {
    for (size_t i = 0; i < this->package_count_; i++) {
      const Package &pkg = *this->packages_[i];
      if (pkg.store == 0 && (pkg.module.ok() || pkg.stopping || pkg.code_loading))
        return this->refuse_("Stop %s first", pkg.name);
    }
  }
  this->installing_ = true;
  this->formatting_ = true;
  this->changed_();
  this->store_.format([this](bool ok) {
    this->installing_ = false;
    this->formatting_ = false;
    if (!ok) {
      this->refuse_("Formatting the package partition failed");
      this->changed_();
      return;
    }
    if (this->packages_ != nullptr) {
      for (size_t i = 0; i < this->package_count_; i++) {
        Package &pkg = *this->packages_[i];
        if (pkg.store == 0) {
          static_cast<StoreEntry &>(pkg) = StoreEntry{};
          this->tree_bind_(pkg);
        }
      }
    }
    ESP_LOGI(TAG, "Package partition formatted");
    this->changed_();
  });
  return true;
}

bool PackageManager::set_default_store(uint8_t store) {
  this->last_error_[0] = '\0';
  if (store > DISK_MAX || (store > 0 && this->disks_[store - 1] == nullptr))
    return this->refuse_("No package store %u", static_cast<unsigned>(store));
  this->default_store_ = store;
  this->disks_save_();
  ESP_LOGI(TAG, "Packages install to %s by default", this->store_path(store));
  this->changed_();
  return true;
}

bool PackageManager::set_default_store(const std::string &path) {
  for (uint8_t d = 0; d < DISK_MAX; d++) {
    if (this->disks_[d] != nullptr && path == this->disks_[d]->path())
      return this->set_default_store(static_cast<uint8_t>(d + 1));
  }
  return this->refuse_("%s is no package disk", path.c_str());
}

void PackageManager::hold_start(const std::string &name, bool always) {
  copy_field(this->held_name_, sizeof(this->held_name_), name.c_str());
  this->held_always_ = always;
}

bool PackageManager::set_recovery(const std::string &name, bool recovery) {
  Package *pkg = this->installed_or_refuse_(name);
  if (pkg == nullptr || this->update_refuses_())
    return false;
  if (recovery && !(pkg->recovery & SAFE_BIT))
    return this->refuse_("%s cannot run in safe mode", pkg->name);
  pkg->recovery = static_cast<uint8_t>((pkg->recovery & ~RECOVERY_BIT) | (recovery ? RECOVERY_BIT : 0) | CHOSEN_BIT);
  if (!this->write_entry_(*pkg))
    return false;
  this->changed_();
  return true;
}

bool PackageManager::set_hold(const std::string &name, bool hold) {
  Package *pkg = this->installed_or_refuse_(name);
  if (pkg == nullptr || this->update_refuses_())
    return false;
  if (hold && this->is_core_(*pkg, 0))
    return this->refuse_("%s is a corepackage: not held", pkg->name);
  pkg->recovery = static_cast<uint8_t>((pkg->recovery & ~HOLD_BIT) | (hold ? HOLD_BIT : 0));
  if (!this->write_entry_(*pkg))
    return false;
  this->changed_();
  return true;
}

uint32_t PackageManager::firmware_id() const { return core_abi_id(); }

bool PackageManager::remove(const std::string &name) {
  Package *pkg = this->installed_or_refuse_(name);
  if (pkg == nullptr || this->update_refuses_())
    return false;
  if (this->installing_ && std::strncmp(this->pending_name_, pkg->name, sizeof(StoreEntry::name)) == 0)
    return this->refuse_("%s is being installed", pkg->name);
  if (this->is_core_(*pkg, 0))
    return this->refuse_("%s is a corepackage: not removable", pkg->name);
  for (uint8_t store = 1; store <= DISK_MAX; store++) {
    if (!this->store_open(store) || !this->backs_store_(pkg->name, store))
      continue;
    for (size_t i = 0; i < this->package_count_; i++) {
      const Package &other = *this->packages_[i];
      if (other.used && other.store == store)
        return this->refuse_("%s: %s needs it and holds %s", pkg->name, this->store_path(store), other.name);
    }
  }
  if (pkg->module.ok() && this->needed_by_(*pkg) != nullptr) {
    if (this->restart_target_ != nullptr)
      return this->refuse_("%s: not removed now, %s is being stopped", pkg->name, this->restart_target_->name);
    this->restart_target_ = pkg;
    this->restart_after_ = AfterStop::REMOVE;
    this->restart_pass_();
    return true;
  }
  return this->request_stop_(*pkg, AfterStop::REMOVE);
}

bool PackageManager::install(const std::string &source, const std::string &name, const std::string &version,
                             uint32_t abi, SettingsTarget settings, const std::string &target) {
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->queue_count_ > 0) {
    this->last_error_[0] = '\0';
    return this->refuse_("%s: not installed, %s is still being installed", name.c_str(), this->pending_name_);
  }
#endif
  return this->install_(source, name, version, abi, settings, target, nullptr);
}

struct ManualInstall {
  char source[FOLDER_MAX + 64];
  char name[sizeof(StoreEntry::name)];
  char version[sizeof(StoreEntry::version)];
  char target[FOLDER_MAX + 1];
  uint32_t abi;
};

bool PackageManager::install_with_deps(const std::string &source, const std::string &name, const std::string &version,
                                       uint32_t abi, const std::string &target) {
#ifdef USE_PACKAGE_MANAGER_HTTP
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (this->installing_ || this->queue_count_ > 0)
    return this->refuse_("%s: not installed, %s is still being installed", name.c_str(), this->pending_name_);
  if (source.empty())
    return this->install_from_repo(name);
  if (this->available_ == nullptr)
    return this->refuse_("%s: no repository index loaded, refresh first", name.c_str());
  if (source.size() >= sizeof(ManualInstall::source) || target.size() >= sizeof(ManualInstall::target) ||
      name.empty() || name.size() >= sizeof(ManualInstall::name) || version.size() >= sizeof(ManualInstall::version))
    return this->refuse_("%s: install refused, an argument is too long", name.c_str());
  char canonical[sizeof(StoreEntry::name)];
  copy_field(canonical, sizeof(canonical), name.c_str());
  for (char *c = canonical; *c != '\0'; c++)
    *c = *c == '-' ? '_' : *c;
  if (this->find_available_(canonical) == nullptr)
    return this->install(source, name, version, abi, SettingsTarget::PREFERENCES, target);
  if (!this->open_() || !this->queue_open_(canonical))
    return false;
  if (!this->queue_add_(canonical, 0)) {
    this->queue_end_();
    return false;
  }
  if (this->queue_count_ > 0 && std::strcmp(this->queue_[this->queue_count_ - 1], canonical) == 0)
    this->queue_count_--;
  ManualInstall *m = RAMAllocator<ManualInstall>(RAMAllocator<ManualInstall>::ALLOC_EXTERNAL).allocate(1);
  if (m == nullptr) {
    this->queue_end_();
    return this->refuse_("%s: no PSRAM for the install", name.c_str());
  }
  copy_field(m->source, sizeof(m->source), source.c_str());
  copy_field(m->name, sizeof(m->name), name.c_str());
  copy_field(m->version, sizeof(m->version), version.c_str());
  copy_field(m->target, sizeof(m->target), target.c_str());
  m->abi = abi;
  this->manual_ = m;
  this->queue_pos_ = 0;
  return this->queue_next_();
#else
  return this->install(source, name, version, abi, SettingsTarget::PREFERENCES, target);
#endif
}

void PackageManager::manual_start_() {
  ManualInstall *m = static_cast<ManualInstall *>(this->manual_);
  this->manual_ = nullptr;
  if (m == nullptr)
    return;
  const std::string source = m->source, name = m->name, version = m->version, target = m->target;
  const uint32_t abi = m->abi;
  RAMAllocator<ManualInstall>(RAMAllocator<ManualInstall>::ALLOC_EXTERNAL).deallocate(m, 1);
  if (!this->install_(source, name, version, abi, SettingsTarget::PREFERENCES, target, nullptr)) {
    this->index_flush_(AFTER_STARTS);
    this->changed_();
  }
}

void PackageManager::manual_drop_() {
  ManualInstall *m = static_cast<ManualInstall *>(this->manual_);
  this->manual_ = nullptr;
  if (m != nullptr)
    RAMAllocator<ManualInstall>(RAMAllocator<ManualInstall>::ALLOC_EXTERNAL).deallocate(m, 1);
}

bool PackageManager::install_(const std::string &source, const std::string &name, const std::string &version,
                              uint32_t abi, SettingsTarget settings, const std::string &target, const uint8_t *sha256) {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (this->installing_)
    return this->refuse_("%s: not installed, %s is still being installed", name.c_str(), this->pending_name_);
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->refreshing_)
    return this->refuse_("%s: not installed, the repositories are being refreshed", name.c_str());
#endif
  if (name.empty() || name.size() >= sizeof(StoreEntry::name) || name.find_first_of("/\t\r\n") != std::string::npos)
    return this->refuse_("Install refused: invalid package name '%s'", name.c_str());
  if (version.size() >= sizeof(StoreEntry::version))
    return this->refuse_("%s: install refused, version '%s' too long", name.c_str(), version.c_str());
  if (!target.empty() && target[0] != '/')
    return this->refuse_("%s: install refused, target '%s' is not an absolute path", name.c_str(), target.c_str());
  if (source.empty())
    return this->refuse_("%s: install refused, no source", name.c_str());
  if (!this->open_())
    return false;
  char canonical[sizeof(StoreEntry::name)];
  copy_field(canonical, sizeof(canonical), name.c_str());
  for (char *c = canonical; *c != '\0'; c++)
    *c = *c == '-' ? '_' : *c;
  if (!this->core_running_ && this->core_listed_(canonical) && !this->board_only_has_(canonical))
    return this->refuse_("%s is a corepackage: installed by the coreinstaller only", name.c_str());
  if (this->board_excluded_(canonical))
    return this->refuse_("%s: not for this board, it has its own (%s)", name.c_str(), this->board_only_.c_str());
  const Package *held = this->find_(canonical);
  if (held != nullptr && (held->recovery & HOLD_BIT))
    return this->refuse_("%s is held, not installed again", name.c_str());
  copy_field(this->pending_name_, sizeof(this->pending_name_), canonical);
  copy_field(this->pending_version_, sizeof(this->pending_version_), version.c_str());
  this->pending_abi_ = abi != 0 ? abi : core_abi_id();
  this->pending_settings_ = settings;
  this->download_temp_ = false;
  if (source.rfind("http://", 0) == 0 || source.rfind("https://", 0) == 0) {
#ifdef USE_PACKAGE_MANAGER_HTTP
    const char *dir = target.empty() ? this->download_dir_(this->pending_size_) : target.c_str();
    this->pending_size_ = 0;
    if (dir == nullptr)
      return this->refuse_("%s: no directory for the download", name.c_str());
    char file[sizeof(StoreEntry::name) + 4];
    snprintf(file, sizeof(file), "%s.ipk", name.c_str());
    char rel[REL_LEN];
    storage::PathStorage *dst = this->storage_at_(dir, rel, sizeof(rel), file);
    int n = snprintf(this->pending_file_, sizeof(this->pending_file_), "%s/%s", dir, file);
    if (dst == nullptr || n <= 0 || static_cast<size_t>(n) >= sizeof(this->pending_file_))
      return this->refuse_("%s: install refused, no storage for %s/%s", name.c_str(), dir, file);
    StorageError err = this->download_(source, dst, rel, sha256);
    if (err != StorageError::STORAGE_ERROR_OK)
      return this->refuse_("%s: download not started: %s", name.c_str(), storage::error_to_string(err));
    this->installing_ = true;
    this->changed_();
    return true;
#else
    return this->refuse_("%s: no http_request for a URL source", name.c_str());
#endif
  }
  if (source.size() >= sizeof(this->pending_file_))
    return this->refuse_("%s: install refused, source path too long", name.c_str());
  copy_field(this->pending_file_, sizeof(this->pending_file_), source.c_str());
  this->download_temp_ = source.rfind(RAMDISK_PATH, 0) == 0 && source.size() > std::strlen(RAMDISK_PATH) &&
                         source[std::strlen(RAMDISK_PATH)] == '/';
  this->installing_ = true;
  this->changed_();
  this->defer([this]() { this->installed_(StorageError::STORAGE_ERROR_OK); });
  return true;
}

#ifdef USE_PACKAGE_MANAGER_HTTP
static http_request::HttpReadLoopResult read_step(int n, uint32_t &last_data_time, uint32_t timeout_ms,
                                                  bool complete) {
  if (n > 0) {
    last_data_time = millis();
    return http_request::HttpReadLoopResult::DATA;
  }
  if (n < 0)
    return http_request::HttpReadLoopResult::ERROR;
  if (complete)
    return http_request::HttpReadLoopResult::COMPLETE;
  if (millis() - last_data_time >= timeout_ms)
    return http_request::HttpReadLoopResult::TIMEOUT;
  return http_request::HttpReadLoopResult::RETRY;
}

StorageError PackageManager::download_(const std::string &url, storage::PathStorage *dst, const char *rel,
                                       const uint8_t *sha256) {
  void *mem = RAMAllocator<PackageDownload>(RAMAllocator<PackageDownload>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr) {
    ESP_LOGE(TAG, "No PSRAM for the %u B download chunk", static_cast<unsigned>(sizeof(PackageDownload)));
    return StorageError::STORAGE_ERROR_NO_SPACE;
  }
  this->dl_ = new (mem) PackageDownload();
  this->dl_->dst = dst;
  copy_field(this->dl_->rel, sizeof(this->dl_->rel), rel);
  if (sha256 != nullptr) {
    std::memcpy(this->dl_->expected, sha256, sizeof(this->dl_->expected));
    this->dl_->check = true;
    this->dl_->sha.init();
  }
  this->http_begin_(url, &PackageManager::download_opened_);
  return StorageError::STORAGE_ERROR_OK;
}

void PackageManager::download_opened_(bool ok) {
  if (!ok) {
    this->download_done_(StorageError::STORAGE_ERROR_NOT_FOUND);
    return;
  }
  const StorageError err = storage::global_storage_worker->begin_write(
      this->dl_->dst, this->dl_->rel, &this->stream_, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->stream_ = storage::StreamHandle{};
          this->download_done_(e);
          return;
        }
        this->last_data_time_ = millis();
        this->defer([this]() { this->read_download_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->download_done_(err);
}

void PackageManager::read_download_() {
  if (this->cancel_) {
    this->download_done_(StorageError::STORAGE_ERROR_NOT_READY);
    return;
  }
  size_t want = sizeof(this->dl_->chunk);
  if (this->container_->content_length > 0) {
    const size_t left = this->container_->content_length - this->container_->get_bytes_read();
    if (left == 0) {
      this->download_done_(StorageError::STORAGE_ERROR_OK);
      return;
    }
    want = std::min<size_t>(want, left);
  }
  this->http_read_(this->dl_->chunk, want, &PackageManager::download_chunk_);
}

void PackageManager::download_chunk_(int n) {
  if (this->cancel_) {
    this->download_done_(StorageError::STORAGE_ERROR_NOT_READY);
    return;
  }
  const auto result =
      read_step(n, this->last_data_time_, this->http_->get_timeout(), this->container_->is_read_complete());
  if (result == http_request::HttpReadLoopResult::RETRY) {
    this->defer([this]() { this->read_download_(); });
    return;
  }
  if (result == http_request::HttpReadLoopResult::COMPLETE) {
    this->download_done_(StorageError::STORAGE_ERROR_OK);
    return;
  }
  if (result != http_request::HttpReadLoopResult::DATA) {
    this->download_done_(result == http_request::HttpReadLoopResult::TIMEOUT ? StorageError::STORAGE_ERROR_TIMEOUT
                                                                             : StorageError::STORAGE_ERROR_READ_ERROR);
    return;
  }
  if (this->dl_->check)
    this->dl_->sha.add(this->dl_->chunk, static_cast<size_t>(n));
  const int percent = this->download_progress();
  if (percent >= 0 && percent != this->progress_shown_) {
    this->progress_shown_ = static_cast<int8_t>(percent);
    this->on_progress_.call(percent);
  }
  StorageError err = storage::global_storage_worker->write_chunk(
      this->stream_, this->dl_->chunk, static_cast<size_t>(n), [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->download_done_(e);
          return;
        }
        this->defer([this]() { this->read_download_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->download_done_(err);
}

void PackageManager::download_done_(StorageError err) {
  if (!this->loading_ahead_ || err != StorageError::STORAGE_ERROR_OK)
    this->http_end_();
  const char *why = nullptr;
  this->progress_shown_ = -1;
  if (this->cancel_) {
    why = "cancelled";
    err = StorageError::STORAGE_ERROR_NOT_READY;
    this->cancel_ = false;
  }
  if (this->dl_ != nullptr) {
    if (err == StorageError::STORAGE_ERROR_OK && this->dl_->check) {
      this->dl_->sha.calculate();
      if (!this->dl_->sha.equals_bytes(this->dl_->expected)) {
        why = "checksum differs from the repository index";
        err = StorageError::STORAGE_ERROR_READ_ERROR;
      }
    }
    this->dl_->~PackageDownload();
    RAMAllocator<PackageDownload>(RAMAllocator<PackageDownload>::ALLOC_EXTERNAL).deallocate(this->dl_, 1);
    this->dl_ = nullptr;
  }
  if (err == StorageError::STORAGE_ERROR_OK && !this->loading_ahead_ && !this->download_only_) {
    if (this->restoring_)
      this->restore_fetched_++;
    this->changed_();
  }
  if (this->stream_.generation == 0) {
    this->installed_(err, why);
    return;
  }
  StorageError closed = storage::global_storage_worker->end_write(this->stream_, [this, err, why](StorageError e) {
    this->installed_(err != StorageError::STORAGE_ERROR_OK ? err : e, why);
  });
  this->stream_ = storage::StreamHandle{};
  if (closed != StorageError::STORAGE_ERROR_OK)
    this->installed_(err != StorageError::STORAGE_ERROR_OK ? err : closed, why);
}
#endif

void PackageManager::installed_(StorageError err, const char *why) {
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->download_only_) {
    this->download_only_ = false;
    this->installing_ = false;
    if (err != StorageError::STORAGE_ERROR_OK) {
      snprintf(this->last_error_, sizeof(this->last_error_), "%s: download failed: %s", this->pending_name_,
               why != nullptr ? why : storage::error_to_string(err));
      ESP_LOGW(TAG, "%s", this->last_error_);
    } else {
      ESP_LOGI(TAG, "%s saved to %s", this->pending_name_, this->pending_file_);
    }
    this->changed_();
    return;
  }
  if (this->loading_ahead_) {
    this->ahead_loaded_(err, why);
    return;
  }
#endif
  const char *rel = nullptr;
  storage::PathStorage *ps = err == StorageError::STORAGE_ERROR_OK
                                 ? storage::global_storage_registry->resolve_path(this->pending_file_, &rel)
                                 : nullptr;
  if (ps == nullptr || rel == nullptr) {
    if (why == nullptr && err == StorageError::STORAGE_ERROR_OK)
      why = "package file not readable";
    this->unpack_finish_(err != StorageError::STORAGE_ERROR_OK ? err : StorageError::STORAGE_ERROR_NOT_FOUND, why);
    return;
  }
  this->unpack_start_(ps, rel);
}

void PackageManager::unpack_start_(storage::PathStorage *ps, const char *rel) {
  void *mem = RAMAllocator<PackageUnpack>(RAMAllocator<PackageUnpack>::ALLOC_EXTERNAL).allocate(1);
  if (mem != nullptr)
    this->up_ = new (mem) PackageUnpack();
  if (this->up_ == nullptr || !this->up_->ipk.begin()) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_NO_SPACE, "no PSRAM to unpack");
    return;
  }
  if (!this->unpack_worker_.create(PackageManager::unpack_run_, "pkg_unpack", 8192, this, 1, true, xPortGetCoreID())) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_NO_SPACE, "no memory for the unpack task");
    return;
  }
  StoreEntry &entry = this->up_->entry;
  copy_field(entry.name, sizeof(entry.name), this->pending_name_);
  copy_field(entry.version, sizeof(entry.version), this->pending_version_);
  entry.abi = this->pending_abi_;
  entry.settings = this->pending_settings_;
  entry.used = 1;
  entry.enabled = 1;
  StorageError err = storage::global_storage_worker->begin_read(ps, rel, &this->up_->in_stream, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->up_->in_stream = storage::StreamHandle{};
      this->unpack_finish_(e, "package not readable");
      return;
    }
    this->defer([this]() { this->unpack_read_(); });
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->up_->in_stream = storage::StreamHandle{};
    this->unpack_finish_(err, "package not readable");
  }
}

void PackageManager::unpack_read_() {
  PackageUnpack *up = this->up_;
  StorageError err = storage::global_storage_worker->read_chunk(
      up->in_stream, up->read_buf, sizeof(up->read_buf), &up->read_len, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->unpack_finish_(e, "package read failed");
          return;
        }
        this->up_->read_end = this->up_->read_len < sizeof(this->up_->read_buf);
        this->up_->ipk.feed(this->up_->read_buf, this->up_->read_len, this->up_->read_end);
        this->defer([this]() { this->unpack_step_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->unpack_finish_(err, "package read failed");
}

static const char *data_file_name(const char *path) {
  if (std::strncmp(path, "./", 2) == 0)
    path += 2;
  if (path[0] == '\0' || std::strchr(path, '/') != nullptr || std::strstr(path, "..") != nullptr)
    return nullptr;
  return path;
}

static void files_from_sums(const char *sums, char *out, size_t cap) {
  size_t len = 0;
  out[0] = '\0';
  for (const char *line = sums; *line != '\0';) {
    const char *end = std::strchr(line, '\n');
    const size_t line_len = end != nullptr ? static_cast<size_t>(end - line) : std::strlen(line);
    const char *name = static_cast<const char *>(std::memchr(line, ' ', line_len));
    while (name != nullptr && name < line + line_len && *name == ' ')
      name++;
    if (name != nullptr && name < line + line_len) {
      if (std::strncmp(name, "./", 2) == 0)
        name += 2;
      const size_t n = static_cast<size_t>(line + line_len - name);
      if (n > 0 && len + n + 2 <= cap) {
        std::memcpy(out + len, name, n);
        len += n;
        out[len++] = '\n';
        out[len] = '\0';
      }
    }
    if (end == nullptr)
      break;
    line = end + 1;
  }
}

static bool is_shared_object(const char *path) {
  const char *name = data_file_name(path);
  const size_t len = name != nullptr ? std::strlen(name) : 0;
  return len > 3 && std::strcmp(name + len - 3, ".so") == 0;
}

void PackageManager::unpack_run_(void *arg) {
  auto *self = static_cast<PackageManager *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const IpkReader::Event event = self->unpack_work_();
    self->defer([self, event]() { self->unpack_event_(event); });
  }
}

void PackageManager::unpack_step_() {
  if (this->up_ != nullptr && this->unpack_worker_.is_created())
    xTaskNotifyGive(this->unpack_worker_.get_handle());
}

static bool unpack_failed(PackageUnpack *up, StorageError err, const char *why) {
  up->fail = why;
  up->fail_err = err;
  return false;
}

static bool sums_match(PackageUnpack *up) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  up->sha.calculate();
  char want[80];
  const int n = snprintf(want, sizeof(want), "  ./%s\n", data_file_name(up->ipk.path()));
  const char *line = n > 0 ? std::strstr(up->sums, want) : nullptr;
  return line != nullptr && line - up->sums >= 64 && up->sha.equals_hex(line - 64);
#else
  return true;
#endif
}

IpkReader::Event PackageManager::unpack_work_() {
  PackageUnpack *up = this->up_;
  while (true) {
    IpkReader::Event event = IpkReader::Event::FILE_DATA;
    if (up->chunk_waits) {
      up->chunk_waits = false;
    } else {
      event = up->ipk.next();
    }
    bool done = false;
    if (event == IpkReader::Event::NEED_INPUT) {
      done = this->unpack_fill_();
    } else if (event == IpkReader::Event::FILE_DATA) {
      done = up->ipk.member() == IpkReader::Member::CONTROL ? this->unpack_control_() : this->unpack_data_();
    } else if (event == IpkReader::Event::FILE_END) {
      done = this->unpack_file_end_();
    }
    if (up->fail != nullptr)
      return IpkReader::Event::ERROR;
    if (!done)
      return event;
  }
}

bool PackageManager::unpack_fill_() {
  PackageUnpack *up = this->up_;
  if (up->in_stream.generation == 0)
    return unpack_failed(up, StorageError::STORAGE_ERROR_CORRUPT, "package truncated");
#ifdef USE_STORAGE_WORKER_TASK
  StorageError result = StorageError::STORAGE_ERROR_OK;
  if (storage::global_storage_worker->read_chunk_direct(up->in_stream, up->read_buf, sizeof(up->read_buf),
                                                        &up->read_len, &result, xTaskGetCurrentTaskHandle()) !=
      StorageError::STORAGE_ERROR_OK)
    return false;
  ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
  if (result != StorageError::STORAGE_ERROR_OK)
    return unpack_failed(up, result, "package read failed");
  up->read_end = up->read_len < sizeof(up->read_buf);
  up->ipk.feed(up->read_buf, up->read_len, up->read_end);
  return true;
#else
  return false;
#endif
}

bool PackageManager::unpack_control_() {
  PackageUnpack *up = this->up_;
  const char *path = up->ipk.path();
  char *dst = nullptr;
  size_t *len = nullptr;
  size_t cap = 0;
  if (std::strcmp(path, "./needs") == 0 || std::strcmp(path, "./ids") == 0)
    return false;
  if (std::strcmp(path, "./control") == 0) {
    dst = up->control;
    len = &up->control_len;
    cap = sizeof(up->control);
  } else if (std::strcmp(path, "./sha256sums") == 0) {
    dst = up->sums;
    len = &up->sums_len;
    cap = sizeof(up->sums);
  } else if (std::strcmp(path, "./options") == 0) {
    if (up->options == nullptr) {
      const size_t want = static_cast<size_t>(up->ipk.file_size()) + 1;
      up->options = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(want);
      if (up->options == nullptr)
        return unpack_failed(up, StorageError::STORAGE_ERROR_NO_SPACE, "no PSRAM for the package options");
      up->options_cap = want;
    }
    dst = up->options;
    len = &up->options_len;
    cap = up->options_cap;
  } else if (std::strcmp(path, "./tile.jpg") == 0 && up->ipk.file_size() < TILE_PICTURE_MAX) {
    if (up->picture == nullptr) {
      const size_t want = picture_room(static_cast<uint32_t>(up->ipk.file_size()) + 1);
      up->picture = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(want);
      up->picture_cap = up->picture != nullptr ? want : 0;
    }
    dst = up->picture;
    len = &up->picture_len;
    cap = up->picture_cap;
  }
  if (dst == nullptr)
    return true;
  if (*len + up->ipk.chunk_len() >= cap)
    return unpack_failed(up, StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE, "control file too large");
  std::memcpy(dst + *len, up->ipk.chunk(), up->ipk.chunk_len());
  *len += up->ipk.chunk_len();
  dst[*len] = '\0';
  return true;
}

bool PackageManager::unpack_data_() {
  PackageUnpack *up = this->up_;
  const size_t len = up->ipk.chunk_len();
  if (up->file_kind ? data_file_name(up->ipk.path()) == nullptr : !is_shared_object(up->ipk.path()))
    return true;
  if (up->out_open) {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    up->sha.add(up->ipk.chunk(), len);
#endif
#ifdef USE_STORAGE_WORKER_TASK
    StorageError result = StorageError::STORAGE_ERROR_OK;
    if (storage::global_storage_worker->write_chunk_direct(up->out_stream, up->ipk.chunk(), len, &result,
                                                           xTaskGetCurrentTaskHandle()) ==
        StorageError::STORAGE_ERROR_OK) {
      ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      if (result != StorageError::STORAGE_ERROR_OK)
        return unpack_failed(up, result, "package file write failed");
      up->written += len;
      return true;
    }
#endif
    return false;
  }
  if (up->block == nullptr)
    return false;
  if (up->written + len > up->block_size)
    return unpack_failed(up, StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE, "package code larger than it reports");
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
  up->sha.add(up->ipk.chunk(), len);
#endif
  std::memcpy(up->block + up->written, up->ipk.chunk(), len);
  up->written += len;
  return true;
}

bool PackageManager::unpack_file_end_() {
  PackageUnpack *up = this->up_;
  if (up->ipk.member() == IpkReader::Member::CONTROL)
    return up->line_kind == 0 && std::strcmp(up->ipk.path(), "./control") != 0;
  if ((!up->out_open && up->block == nullptr) || (!up->file_kind && !is_shared_object(up->ipk.path())))
    return true;
  if (!sums_match(up))
    return unpack_failed(up, StorageError::STORAGE_ERROR_VERIFY_MISMATCH, "checksum mismatch");
  return false;
}

void PackageManager::unpack_event_(IpkReader::Event event) {
  PackageUnpack *up = this->up_;
  if (up == nullptr)
    return;
  const bool control = up->ipk.member() == IpkReader::Member::CONTROL;
  switch (event) {
    case IpkReader::Event::NEED_INPUT:
      this->unpack_read_();
      return;
    case IpkReader::Event::ERROR:
      this->unpack_finish_(up->fail != nullptr ? up->fail_err : StorageError::STORAGE_ERROR_CORRUPT,
                           up->fail != nullptr ? up->fail : up->ipk.error());
      return;
    case IpkReader::Event::DONE: {
      if (!up->data_done) {
        this->unpack_finish_(StorageError::STORAGE_ERROR_INVALID_ARGS, "no package code in the .ipk");
        return;
      }
      if (up->in_stream.generation == 0) {
        this->unpack_finish_(StorageError::STORAGE_ERROR_OK, nullptr);
        return;
      }
      const StorageError err = storage::global_storage_worker->end_read(up->in_stream, [this](StorageError) {
        this->up_->in_stream = storage::StreamHandle{};
        this->unpack_finish_(StorageError::STORAGE_ERROR_OK, nullptr);
      });
      if (err != StorageError::STORAGE_ERROR_OK) {
        up->in_stream = storage::StreamHandle{};
        this->unpack_finish_(StorageError::STORAGE_ERROR_OK, nullptr);
      }
      return;
    }
    case IpkReader::Event::FILE_DATA:
      if (!control) {
        this->unpack_open_();
        return;
      }
      up->line_kind = std::strcmp(up->ipk.path(), "./needs") == 0 ? 1 : 2;
      this->need_lines_(up->ipk.chunk(), up->ipk.chunk_len(), false);
      break;
    case IpkReader::Event::FILE_END:
      if (!control) {
        if (up->file_kind) {
          this->file_close_();
        } else {
          this->unpack_store_();
        }
        return;
      }
      if (std::strcmp(up->ipk.path(), "./control") == 0 && !this->control_check_()) {
        this->unpack_finish_(StorageError::STORAGE_ERROR_INVALID_ARGS,
                             up->why[0] != '\0' ? up->why : "package does not fit this device");
        return;
      }
      if (up->line_kind != 0) {
        this->need_lines_(nullptr, 0, true);
        up->line_kind = 0;
      }
      break;
  }
  this->unpack_step_();
}

void PackageManager::unpack_open_() {
  PackageUnpack *up = this->up_;
  if (up->out_open) {
    up->chunk = up->ipk.chunk();
    up->chunk_left = up->ipk.chunk_len();
    this->file_write_();
    return;
  }
  if (!up->file_kind && up->flash == 0) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_INVALID_ARGS, "data before control");
    return;
  }
  if (up->missing != 0) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_INVALID_ARGS, "the core lacks what the package needs");
    return;
  }
  if (!up->file_kind && up->data_done) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_INVALID_ARGS, "more than one package code file");
    return;
  }
  if (up->entry.size == 0 && !this->region_allocate_()) {
    if (!up->room_tried && (this->index_dirty_ != 0 || this->flushing_)) {
      up->room_tried = true;
      this->index_flush_(AFTER_ROOM);
      return;
    }
    this->unpack_finish_(StorageError::STORAGE_ERROR_NO_SPACE, "no room in the package store");
    return;
  }
  if (up->file_kind) {
    this->file_open_();
    return;
  }
  if (up->ipk.file_size() > up->entry.size) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_TRANSFER_TOO_LARGE, "package code larger than it reports");
    return;
  }
  up->sha.init();
  FileStore *disk = this->pending_store_ != 0 ? this->disks_[this->pending_store_ - 1] : nullptr;
  if (disk != nullptr && !disk->on_partition()) {
    const size_t len = up->ipk.chunk_len();
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
    up->sha.add(up->ipk.chunk(), len);
#endif
    if (!disk->write(up->entry.offset, 0, up->ipk.chunk(), len, [this, disk, len](bool ok) {
          if (this->up_ == nullptr)
            return;
          if (!ok) {
            snprintf(this->up_->line, sizeof(this->up_->line), "package disk write failed: %s", disk->last_error());
            this->unpack_finish_(StorageError::STORAGE_ERROR_WRITE_ERROR, this->up_->line);
            return;
          }
          this->up_->written += len;
          this->up_->out_stream = disk->hold_stream();
          this->up_->out_open = true;
          this->unpack_step_();
        }))
      this->unpack_finish_(StorageError::STORAGE_ERROR_WRITE_ERROR, "package disk not writable");
    return;
  }
  up->block_size = static_cast<size_t>(up->ipk.file_size());
  up->block = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(up->block_size);
  if (up->block == nullptr) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_NO_SPACE, "no PSRAM to unpack");
    return;
  }
  up->chunk_waits = true;
  this->unpack_step_();
}

void PackageManager::unpack_store_() {
  PackageUnpack *up = this->up_;
  up->entry.length = up->written;
  if (up->read_end && up->in_stream.generation != 0) {
    storage::global_storage_worker->end_read(up->in_stream, [](StorageError) {});
    up->in_stream = storage::StreamHandle{};
  }
  if (up->out_open) {
    up->out_open = false;
    up->out_stream = storage::StreamHandle{};
    up->data_done = true;
    this->disks_[this->pending_store_ - 1]->let_stream_go();
    this->unpack_step_();
    return;
  }
  auto stored = [this](bool ok) {
    PackageUnpack *up = this->up_;
    if (up == nullptr)
      return;
    if (!ok && this->pending_store_ != 0) {
      snprintf(up->line, sizeof(up->line), "package disk write failed: %s",
               this->disks_[this->pending_store_ - 1]->last_error());
      this->unpack_finish_(StorageError::STORAGE_ERROR_WRITE_ERROR, up->line);
      return;
    }
    if (!ok) {
      this->unpack_finish_(StorageError::STORAGE_ERROR_WRITE_ERROR, "packages partition write failed");
      return;
    }
    up->free_block();
    up->data_done = true;
    this->unpack_step_();
  };
  if (this->pending_store_ == 0) {
    this->store_.write(up->entry.offset, 0, up->block, up->written, std::move(stored));
    return;
  }
  FileStore *disk = this->disks_[this->pending_store_ - 1];
  if (disk == nullptr || !disk->write(up->entry.offset, 0, up->block, up->written, std::move(stored)))
    this->unpack_finish_(StorageError::STORAGE_ERROR_WRITE_ERROR, "package disk not writable");
}

void PackageManager::need_lines_(const uint8_t *data, size_t len, bool end) {
  PackageUnpack *up = this->up_;
  auto check = [this, up]() {
    up->line[up->line_len] = '\0';
    up->line_len = 0;
    if (up->line[0] == '\0')
      return;
    bool found;
    if (up->line_kind == 1) {
      found = (component_as_lib_find_symbol != nullptr && component_as_lib_find_symbol(up->line) != 0) ||
              this->find_symbol(up->line) != 0;
    } else {
      char *type = std::strchr(up->line, ' ');
      if (type != nullptr)
        *type++ = '\0';
      found = type != nullptr && query(up->line, strtoul(type, nullptr, 10)) != nullptr;
    }
    if (!found && up->deps_unloaded)
      return;
    if (!found && up->missing++ < 8)
      ESP_LOGE(TAG, "%s: the core has no %s %s", this->pending_name_, up->line_kind == 1 ? "symbol" : "id", up->line);
  };
  for (size_t i = 0; i < len; i++) {
    const char ch = static_cast<char>(data[i]);
    if (ch == '\n') {
      check();
    } else if (up->line_len + 1 < sizeof(up->line)) {
      up->line[up->line_len++] = ch;
    }
  }
  if (end && up->line_len > 0)
    check();
}

static bool assign_depends(StoreText &depends, char *value) {
  size_t j = 0;
  for (const char *c = value; *c != '\0'; c++) {
    if (*c != ' ')
      value[j++] = *c == '-' ? '_' : *c;
  }
  value[j] = '\0';
  return depends.assign(value, j);
}

bool PackageManager::control_check_() {
  StoreEntry &entry = this->up_->entry;
  char package[sizeof(StoreEntry::name)];
  size_t i = 0;
  for (; this->pending_name_[i] != '\0' && i + 1 < sizeof(package); i++) {
    const char c = this->pending_name_[i];
    package[i] = c == '_' ? '-' : static_cast<char>(tolower(static_cast<unsigned char>(c)));
  }
  package[i] = '\0';
  bool package_ok = false;
  bool arch_ok = false;
  uint32_t flash = 0;
  char *save = nullptr;
  for (char *line = strtok_r(this->up_->control, "\n", &save); line != nullptr; line = strtok_r(nullptr, "\n", &save)) {
    char *value = std::strchr(line, ':');
    if (value == nullptr)
      continue;
    *value++ = '\0';
    while (*value == ' ')
      value++;
    if (std::strcmp(line, "Package") == 0) {
      package_ok = std::strcmp(value, package) == 0;
    } else if (std::strcmp(line, "Architecture") == 0) {
      arch_ok = std::strcmp(value, CONFIG_IDF_TARGET) == 0;
    } else if (std::strcmp(line, "Version") == 0) {
      copy_field(entry.version, sizeof(entry.version), value);
    } else if (std::strcmp(line, "Depends") == 0) {
      if (!assign_depends(entry.depends, value)) {
        ESP_LOGE(TAG, "%s: no PSRAM for its dependencies", this->pending_name_);
        return false;
      }
    } else if (std::strcmp(line, "ESPHome-ABI") == 0) {
      entry.abi = strtoul(value, nullptr, 10);
    } else if (std::strcmp(line, "ESPHome-Flash") == 0) {
      flash = strtoul(value, nullptr, 10);
    } else if (std::strcmp(line, "ESPHome-PSRAM") == 0) {
      entry.psram = strtoul(value, nullptr, 10);
    } else if (std::strcmp(line, "ESPHome-IRAM") == 0) {
      entry.iram = strtoul(value, nullptr, 10);
    } else if (std::strcmp(line, "ESPHome-Install") == 0) {
      this->up_->file_kind = std::strcmp(value, "file") == 0;
    } else if (std::strcmp(line, "Section") == 0) {
      copy_field(this->up_->section, sizeof(this->up_->section), value);
    } else if (std::strcmp(line, "ESPHome-Load") == 0) {
      if (std::strcmp(value, "on-demand") == 0)
        entry.recovery |= DEMAND_BIT;
    } else if (std::strcmp(line, "ESPHome-Safe") == 0) {
      if (std::strcmp(value, "yes") == 0)
        entry.recovery |= SAFE_BIT;
    } else if (std::strcmp(line, "ESPHome-Keep") == 0) {
      if (std::strcmp(value, "yes") == 0)
        entry.recovery |= RECOVERY_BIT;
    } else if (std::strcmp(line, "ESPHome-Icon") == 0) {
      const uint32_t code = strtoul(value, nullptr, 16);
      if (code >= 0x10000 && code <= 0x10FFFF) {
        this->up_->icon[0] = static_cast<char>(0xF0 | (code >> 18));
        this->up_->icon[1] = static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        this->up_->icon[2] = static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        this->up_->icon[3] = static_cast<char>(0x80 | (code & 0x3F));
      }
    } else if (std::strcmp(line, "ESPHome-Tile") == 0) {
      copy_field(this->up_->tile, sizeof(this->up_->tile), value);
    } else if (std::strcmp(line, "ESPHome-Settings") == 0) {
      copy_field(this->up_->settings, sizeof(this->up_->settings), value);
    } else if (std::strcmp(line, "ESPHome-Features") == 0) {
      this->up_->features = value;
    } else if (std::strcmp(line, "ESPHome-Core") == 0 && std::strcmp(value, "yes") == 0 && !this->core_running_) {
      snprintf(this->up_->why, sizeof(PackageUnpack::why), "a corepackage: installed only by the coreinstaller");
    } else if (std::strcmp(line, "ESPHome-Core") == 0) {
      this->up_->board = std::strcmp(value, "board") == 0;
    }
  }
  const char *name = this->pending_name_;
  if (this->up_->why[0] != '\0') {
    ESP_LOGE(TAG, "%s: %s", name, this->up_->why);
    return false;
  }
  if (!package_ok || !arch_ok) {
    ESP_LOGE(TAG, "%s: package %s, architecture %s", name, package_ok ? "ok" : "differs", arch_ok ? "ok" : "differs");
    return false;
  }
  if (entry.abi != core_abi_id()) {
    ESP_LOGE(TAG, "%s: built for ABI %" PRIu32 ", core has %" PRIu32, name, entry.abi, core_abi_id());
    return false;
  }
  if (flash == 0 && !this->up_->file_kind) {
    ESP_LOGE(TAG, "%s: the package reports no flash size", name);
    return false;
  }
  if (entry.iram != 0) {
    ESP_LOGE(TAG, "%s: needs %" PRIu32 " bytes of internal RAM sections, the loader places none", name, entry.iram);
    return false;
  }
  const size_t psram = ((entry.psram + DATA_PAGE - 1) / DATA_PAGE + 1) * DATA_PAGE;
  if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < psram) {
    ESP_LOGE(TAG, "%s: needs %u bytes of PSRAM, %u free", name, static_cast<unsigned>(psram),
             static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return false;
  }
  each_group(entry.depends, std::strlen(entry.depends), [this](const char *group, size_t len, bool soft) {
    if (soft)
      return true;
    char dep[sizeof(StoreEntry::name)];
    const size_t n = std::min<size_t>(len, sizeof(dep) - 1);
    std::memcpy(dep, group, n);
    dep[n] = '\0';
    const Package *installed = this->find_(dep);
    if (installed != nullptr && !installed->module.ok())
      this->up_->deps_unloaded = true;
    return true;
  });
  char *why = this->up_->why;
  why[0] = '\0';
  each_group(entry.depends, std::strlen(entry.depends), [this, why](const char *group, size_t len, bool soft) {
    if (soft || this->group_installed_(group, len))
      return true;
    const size_t used = std::strlen(why);
    snprintf(why + used, sizeof(PackageUnpack::why) - used, "%s%.*s", used == 0 ? "needs " : ", ",
             static_cast<int>(len), group);
    return true;
  });
  if (why[0] != '\0') {
    const size_t used = std::strlen(why);
    snprintf(why + used, sizeof(PackageUnpack::why) - used, " installed first (install with deps)");
    ESP_LOGE(TAG, "%s: %s", name, why);
    return false;
  }
  if (const char *holder = this->up_->board ? this->port_holder_(name, entry.depends) : nullptr) {
    snprintf(why, sizeof(PackageUnpack::why), "%s is on the same port and only one fits it", holder);
    ESP_LOGE(TAG, "%s: %s", name, why);
    return false;
  }
  if (this->up_->features != nullptr) {
    storage::RamBuffer stored;
    size_t stored_size = 0;
    const char *selection = this->selection_text_(name, stored, &stored_size);
    if (!this->features_merge_(name, this->up_->features, selection, entry.depends))
      return false;
  }
  if (this->up_->file_kind) {
    if (this->install_dir() == nullptr) {
      snprintf(why, sizeof(PackageUnpack::why), "no folder to install its files into (a mounted storage is needed)");
      ESP_LOGE(TAG, "%s: %s", name, why);
      return false;
    }
    entry.offset = 0;
    entry.size = 0;
    entry.recovery |= FILE_BIT;
    this->pending_store_ = 0;
    return true;
  }
  uint8_t store = this->install_store_ != 0xFF ? this->install_store_ : this->default_store_;
  const bool disk_driver = this->disk_driver_(name);
  if (store != 0 && !this->store_open(store) && !disk_driver)
    store = this->default_store_;
  if (store != 0 && disk_driver) {
    store = 0;
  } else if (!this->store_open(store)) {
    ESP_LOGE(TAG, "%s: package disk %s is not available", name, this->store_path(store));
    return false;
  }
  this->pending_store_ = store;
  if (flash == 0) {
    ESP_LOGE(TAG, "%s: its control file gives no code size", name);
    return false;
  }
  this->up_->flash = flash;
  return true;
}

bool PackageManager::region_allocate_() {
  PackageUnpack *up = this->up_;
  StoreEntry &entry = up->entry;
  const uint8_t store = this->pending_store_;
  const size_t features_len = up->features != nullptr ? std::strlen(up->features) : 0;
  const uint32_t need = meta_offset(up->flash) + META_HEAD + static_cast<uint32_t>(up->options_len + features_len) +
                        static_cast<uint32_t>(FILES_MAX) + META_FIELDS_ROOM +
                        (up->picture != nullptr ? picture_room(static_cast<uint32_t>(up->picture_len)) : 0);
  uint32_t offset = 0;
  const bool room = store == 0 ? this->store_.allocate(need, offset)
                               : store <= DISK_MAX && this->disks_[store - 1] != nullptr &&
                                     this->disks_[store - 1]->allocate(need, offset);
  if (!room) {
    ESP_LOGE(TAG, "%s: needs %" PRIu32 " bytes, no room in %s", entry.name, need, this->store_path(store));
    return false;
  }
  entry.offset = offset;
  entry.size = (need + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
  return true;
}

struct TilePictureSave {
  char *data;
  size_t len;
  size_t cap;
  storage::StreamHandle stream;
  char path[storage::STORAGE_VFS_PATH_MAX];
};

static void tile_picture_free(TilePictureSave *save) {
  RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(save->data, save->cap);
  RAMAllocator<TilePictureSave>(RAMAllocator<TilePictureSave>::ALLOC_EXTERNAL).deallocate(save, 1);
}

static void tile_picture_end(TilePictureSave *save) {
  if (storage::global_storage_worker->end_write(save->stream, [save](StorageError) { tile_picture_free(save); }) !=
      StorageError::STORAGE_ERROR_OK)
    tile_picture_free(save);
}

static void tile_picture_write(TilePictureSave *save) {
  const StorageError err = storage::global_storage_worker->write_chunk(
      save->stream, reinterpret_cast<const uint8_t *>(save->data), save->len,
      [save](StorageError) { tile_picture_end(save); });
  if (err != StorageError::STORAGE_ERROR_OK)
    tile_picture_end(save);
}

static void tile_picture_open(TilePictureSave *save) {
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry->resolve_path(save->path, &rel);
  if (ps == nullptr || rel == nullptr) {
    tile_picture_free(save);
    return;
  }
  const StorageError err = storage::global_storage_worker->begin_write(ps, rel, &save->stream, [save](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      save->stream = storage::StreamHandle{};
      tile_picture_free(save);
      return;
    }
    tile_picture_write(save);
  });
  if (err != StorageError::STORAGE_ERROR_OK)
    tile_picture_free(save);
}

static void tile_picture_save(const char *dir, const char *name, const char *file, char *data, size_t len,
                              size_t cap) {
  TilePictureSave *save = RAMAllocator<TilePictureSave>(RAMAllocator<TilePictureSave>::ALLOC_EXTERNAL).allocate(1);
  const int n = save != nullptr ? snprintf(save->path, sizeof(save->path), "%s/%s/%s", dir, name, file) : -1;
  if (save == nullptr || storage::global_storage_worker == nullptr || n <= 0 ||
      static_cast<size_t>(n) >= sizeof(save->path)) {
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(data, cap);
    if (save != nullptr)
      RAMAllocator<TilePictureSave>(RAMAllocator<TilePictureSave>::ALLOC_EXTERNAL).deallocate(save, 1);
    return;
  }
  save->data = data;
  save->len = len;
  save->cap = cap;
  save->stream = storage::StreamHandle{};
  if (storage::browse::make_dir(dir, name, [save](StorageError) { tile_picture_open(save); }) !=
      StorageError::STORAGE_ERROR_OK)
    tile_picture_open(save);
}

void PackageManager::meta_store_(InstallTail *tail) {
  Package &pkg = *tail->pkg;
  const uint32_t position = meta_offset(pkg.length);
  auto next = [this, tail](bool ok) {
    if (!ok)
      ESP_LOGE(TAG, "%s: its install data was not written into the package store", tail->pkg->name);
    this->defer([this, tail]() {
      if (tail->picture != nullptr) {
        this->picture_store_(tail);
        return;
      }
      this->install_tail_(tail);
    });
  };
  if (pkg.meta_text == nullptr || position + pkg.meta_len + picture_room(tail->picture_len) > pkg.size) {
    ESP_LOGE(TAG, "%s: its install data (%" PRIu32 " bytes) does not fit its store region", pkg.name, pkg.meta_len);
    next(true);
    return;
  }
  const uint8_t *data = reinterpret_cast<const uint8_t *>(pkg.meta_text);
  if (pkg.store == 0) {
    this->store_.write(pkg.offset, position, data, pkg.meta_len, std::move(next));
    return;
  }
  if (pkg.store > DISK_MAX || this->disks_[pkg.store - 1] == nullptr ||
      !this->disks_[pkg.store - 1]->write(pkg.offset, position, data, pkg.meta_len, next))
    next(false);
}

void PackageManager::picture_store_(InstallTail *tail) {
  const uint32_t room = picture_room(tail->picture_len);
  auto next = [this, tail](bool ok) {
    if (!ok)
      ESP_LOGE(TAG, "%s: its tile picture was not written into the package store", tail->pkg->name);
    this->defer([this, tail]() {
      RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(tail->picture, tail->picture_cap);
      tail->picture = nullptr;
      this->install_tail_(tail);
    });
  };
  if (room == 0 || room > tail->size || tail->picture_cap < room) {
    next(false);
    return;
  }
  uint8_t *data = reinterpret_cast<uint8_t *>(tail->picture);
  std::memset(data + tail->picture_len, 0, room - tail->picture_len);
  const uint32_t head[4] = {PICTURE_MAGIC, tail->picture_len, esp_rom_crc32_le(0, data, tail->picture_len),
                            fnv1_hash(tail->pkg->name)};
  std::memcpy(data + room - PICTURE_HEAD, head, PICTURE_HEAD);
  const uint32_t position = tail->size - room;
  if (tail->store == 0) {
    this->store_.write(tail->offset, position, data, room, std::move(next));
    return;
  }
  if (tail->store > DISK_MAX || this->disks_[tail->store - 1] == nullptr ||
      !this->disks_[tail->store - 1]->write(tail->offset, position, data, room, next))
    next(false);
}

bool PackageManager::region_read_(const Package &pkg, uint32_t position, uint8_t *data, size_t len,
                                  std::function<void(bool)> &&done) {
#ifdef USE_STORAGE_WORKER
  if (storage::global_storage_worker == nullptr || len == 0)
    return false;
  if (pkg.store == 0) {
    auto finish = std::move(done);
    return storage::global_storage_worker->async_raw_read_buffer(
               this->store_.raw(), static_cast<uint64_t>(pkg.offset) + position, data, len,
               [finish](StorageError e) { finish(e == StorageError::STORAGE_ERROR_OK); }) ==
           StorageError::STORAGE_ERROR_OK;
  }
  FileStore *disk = pkg.store <= DISK_MAX ? this->disks_[pkg.store - 1] : nullptr;
  return disk != nullptr && disk->is_open() && disk->read(pkg.offset, position, data, len, std::move(done));
#else
  return false;
#endif
}

void PackageManager::tile_picture_read(const std::string &name, uint8_t *data, size_t cap,
                                       std::function<void(size_t)> &&done) {
  this->picture_step_(name, data, cap, std::move(done), 0, 0, PICTURE_TRIES);
}

void PackageManager::picture_step_(const std::string &name, uint8_t *data, size_t cap,
                                   std::function<void(size_t)> &&done, uint32_t len, uint32_t crc, uint8_t tries) {
  const Package *pkg = this->find_(name.c_str());
  const uint32_t room = len == 0 ? PICTURE_HEAD : picture_room(len);
  if (pkg == nullptr || !pkg->used || this->tile_picture(*pkg).empty() || data == nullptr || cap < PICTURE_HEAD ||
      len > cap || room > pkg->size) {
    this->defer([done]() { done(0); });
    return;
  }
  const uint32_t position = len == 0 ? pkg->size - PICTURE_HEAD : pkg->size - room;
  auto got = [this, name, data, cap, done, len, crc](bool ok) {
    if (!ok) {
      this->defer([done]() { done(0); });
      return;
    }
    if (len == 0) {
      uint32_t head[4];
      std::memcpy(head, data, PICTURE_HEAD);
      if (head[0] != PICTURE_MAGIC || head[1] == 0 || head[1] > cap || head[3] != fnv1_hash(name)) {
        this->defer([done]() { done(0); });
        return;
      }
      const uint32_t want = head[1];
      const uint32_t sum = head[2];
      this->defer([this, name, data, cap, done, want, sum]() {
        auto again = done;
        this->picture_step_(name, data, cap, std::move(again), want, sum, PICTURE_TRIES);
      });
      return;
    }
    const size_t shown = esp_rom_crc32_le(0, data, len) == crc ? len : 0;
    this->defer([done, shown]() { done(shown); });
  };
  if (this->region_read_(*pkg, position, data, len == 0 ? PICTURE_HEAD : len, std::move(got)))
    return;
  if (tries == 0) {
    this->defer([done]() { done(0); });
    return;
  }
  this->set_timeout(100, [this, name, data, cap, done, len, crc, tries]() {
    auto again = done;
    this->picture_step_(name, data, cap, std::move(again), len, crc, static_cast<uint8_t>(tries - 1));
  });
}

void PackageManager::meta_save_(const Package &pkg) {
  char folder[FOLDER_MAX + 1];
  if (pkg.meta_text == nullptr || pkg.meta_len == 0)
    return;
  if (!this->meta_folder_(pkg, folder, sizeof(folder))) {
    ESP_LOGW(TAG, "%s: no install folder, its install data is kept for this boot only", pkg.name);
    return;
  }
  char *copy = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(pkg.meta_len);
  if (copy == nullptr) {
    ESP_LOGE(TAG, "%s: no PSRAM to save its install data", pkg.name);
    return;
  }
  std::memcpy(copy, pkg.meta_text, pkg.meta_len);
  tile_picture_save(folder, pkg.name, META_FILE, copy, pkg.meta_len, pkg.meta_len);
}

void PackageManager::file_open_() { this->file_folder_(1); }

void PackageManager::file_folder_(size_t from) {
  const std::string path = storage::browse::join(this->install_dir(), this->up_->entry.name);
  const size_t end = path.find('/', from);
  auto next = [this, end](StorageError) {
    if (this->up_ == nullptr)
      return;
    if (end == std::string::npos) {
      this->file_begin_();
    } else {
      this->file_folder_(end + 1);
    }
  };
  std::string rel;
  storage::PathStorage *ps = storage::browse::resolve(path.substr(0, end), &rel);
  if (ps == nullptr || rel == "/" ||
      storage::global_storage_worker->async_mkdir(ps, rel.c_str(), next) != StorageError::STORAGE_ERROR_OK)
    next(StorageError::STORAGE_ERROR_OK);
}

void PackageManager::file_begin_() {
  PackageUnpack *up = this->up_;
  const char *dir = this->install_dir();
  const char *file = data_file_name(up->ipk.path());
  const int n = snprintf(up->out_path, sizeof(up->out_path), "%s/%s/%s", dir, up->entry.name, file);
  const char *rel = nullptr;
  storage::PathStorage *ps = n > 0 && static_cast<size_t>(n) < sizeof(up->out_path)
                                 ? storage::global_storage_registry->resolve_path(up->out_path, &rel)
                                 : nullptr;
  if (ps == nullptr || rel == nullptr) {
    this->unpack_finish_(StorageError::STORAGE_ERROR_NOT_FOUND, "no storage for the package files");
    return;
  }
  up->sha.init();
  const StorageError err = storage::global_storage_worker->begin_write(ps, rel, &up->out_stream, [this](StorageError e) {
    if (this->up_ == nullptr)
      return;
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->up_->out_stream = storage::StreamHandle{};
      this->unpack_finish_(e, "package file not writable");
      return;
    }
    this->up_->out_open = true;
    this->up_->chunk_waits = true;
    this->unpack_step_();
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    up->out_stream = storage::StreamHandle{};
    this->unpack_finish_(err, "package file not writable");
  }
}

void PackageManager::file_write_() {
  PackageUnpack *up = this->up_;
  if (up->chunk_left == 0) {
    this->unpack_step_();
    return;
  }
  const StorageError err =
      storage::global_storage_worker->write_chunk(up->out_stream, up->chunk, up->chunk_left, [this](StorageError e) {
        if (this->up_ == nullptr)
          return;
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->unpack_finish_(e, "package file write failed");
          return;
        }
        this->up_->written += this->up_->chunk_left;
        this->up_->chunk_left = 0;
        this->defer([this]() { this->unpack_step_(); });
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->unpack_finish_(err, "package file write failed");
}

void PackageManager::file_close_() {
  const StorageError err = storage::global_storage_worker->end_write(this->up_->out_stream, [this](StorageError e) {
    if (this->up_ == nullptr)
      return;
    this->up_->out_open = false;
    this->up_->out_stream = storage::StreamHandle{};
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->unpack_finish_(e, "package file not closed");
      return;
    }
    this->up_->data_done = true;
    this->defer([this]() { this->unpack_step_(); });
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->up_->out_open = false;
    this->up_->out_stream = storage::StreamHandle{};
    this->unpack_finish_(err, "package file not closed");
  }
}

void PackageManager::unpack_finish_(StorageError err, const char *why) {
  if (this->pending_store_ != 0 && this->pending_store_ <= DISK_MAX && this->disks_[this->pending_store_ - 1] != nullptr) {
    if (this->up_ != nullptr && this->up_->out_open) {
      this->up_->out_open = false;
      this->up_->out_stream = storage::StreamHandle{};
      this->disks_[this->pending_store_ - 1]->let_stream_go();
    }
    this->disks_[this->pending_store_ - 1]->release_stream();
  }
  if (this->up_ != nullptr && this->up_->out_open) {
    storage::global_storage_worker->end_write(this->up_->out_stream, [](StorageError) {});
    this->up_->out_open = false;
    this->up_->out_stream = storage::StreamHandle{};
  }
  if (this->up_ != nullptr && this->up_->in_stream.generation != 0) {
    storage::global_storage_worker->end_read(this->up_->in_stream, [](StorageError) {});
    this->up_->in_stream = storage::StreamHandle{};
  }
  if (this->up_ != nullptr && err == StorageError::STORAGE_ERROR_OK && this->up_->data_done) {
    Package *old = this->find_(this->up_->entry.name);
    if (old != nullptr && (old->module.ok() || old->stopping)) {
      if (this->request_stop_(*old, AfterStop::REPLACE))
        return;
      why = "the installed version keeps running";
      err = StorageError::STORAGE_ERROR_NOT_READY;
    } else {
      this->commit_install_();
      return;
    }
  }
  snprintf(this->last_error_, sizeof(this->last_error_), "%s: install failed: %s", this->pending_name_,
           why != nullptr ? why : storage::error_to_string(err));
  ESP_LOGE(TAG, "%s", this->last_error_);
  this->unpack_free_();
  this->installing_ = false;
  this->install_ended_(false);
}

void PackageManager::unpack_free_() {
  this->unpack_worker_.deallocate();
  if (this->up_ != nullptr) {
    this->up_->ipk.end();
    this->up_->~PackageUnpack();
    RAMAllocator<PackageUnpack>(RAMAllocator<PackageUnpack>::ALLOC_EXTERNAL).deallocate(this->up_, 1);
    this->up_ = nullptr;
  }
}

void PackageManager::commit_install_() {
  if (this->up_ == nullptr)
    return;
  StoreEntry entry = std::move(this->up_->entry);
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  char *files = chars.allocate(FILES_MAX);
  if (files != nullptr)
    files_from_sums(this->up_->sums, files, FILES_MAX);
  char title_text[64] = "";
  if (const char *found = std::strstr(this->up_->control, "\nDescription: ")) {
    found += std::strlen("\nDescription: ");
    size_t n = 0;
    while (found[n] != '\0' && found[n] != '\n' && found[n] != '\r' && n + 1 < sizeof(title_text))
      n++;
    std::memcpy(title_text, found, n);
    title_text[n] = '\0';
  }
  char *credits = nullptr;
  if (const char *found = std::strstr(this->up_->control, "\nESPHome-Credits: ")) {
    found += std::strlen("\nESPHome-Credits: ");
    size_t n = 0;
    while (found[n] != '\0' && found[n] != '\n' && found[n] != '\r' && n + 1 < CREDITS_MAX)
      n++;
    credits = n > 0 ? chars.allocate(CREDITS_MAX) : nullptr;
    if (credits != nullptr) {
      std::memcpy(credits, found, n);
      credits[n] = '\0';
    }
  }
  const size_t options_len = this->up_->options_len;
  char *options = options_len > 0 ? chars.allocate(options_len + 1) : nullptr;
  if (options != nullptr) {
    std::memcpy(options, this->up_->options, options_len);
    options[options_len] = '\0';
  }
  const char *features_source = this->up_->features;
  const bool picked = features_source != nullptr && this->choice_ != nullptr &&
                      std::strncmp(this->choice_->name, entry.name, sizeof(entry.name)) == 0;
  const PendingText *kept_selection =
      features_source != nullptr && !picked ? this->parked_value_(entry.name, SELECTION_KEY) : nullptr;
  const bool chosen = picked || kept_selection != nullptr;
  const char *selection_text = picked ? this->choice_->text : kept_selection != nullptr ? kept_selection->c_str() : "";
  const size_t features_len = features_source != nullptr ? std::strlen(features_source) : 0;
  const size_t selection_len = chosen ? std::strlen(selection_text) : 0;
  const size_t features_size = features_source != nullptr ? features_len + selection_len + 2 : 0;
  char *features = features_size > 0 ? chars.allocate(features_size) : nullptr;
  if (features != nullptr) {
    std::memcpy(features, features_source, features_len + 1);
    std::memcpy(features + features_len + 1, selection_text, selection_len + 1);
  }
  char section[sizeof(PackageUnpack::section)];
  copy_field(section, sizeof(section), this->up_->section);
  char icon[sizeof(PackageUnpack::icon)];
  copy_field(icon, sizeof(icon), this->up_->icon);
  char tile[sizeof(PackageUnpack::tile)];
  copy_field(tile, sizeof(tile), this->up_->tile);
  char *picture = this->up_->picture;
  const size_t picture_len = this->up_->picture_len;
  const size_t picture_cap = this->up_->picture_cap;
  this->up_->picture = nullptr;
  if (picture != nullptr && picture_len > 0 && tile[0] != '\0' && std::strlen(tile) + 2 < sizeof(tile) &&
      entry.size > picture_room(static_cast<uint32_t>(picture_len)) &&
      picture_cap >= picture_room(static_cast<uint32_t>(picture_len))) {
    std::strcat(tile, ",p");
  } else if (picture != nullptr) {
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(picture, picture_cap);
    picture = nullptr;
  }
  auto picture_drop = [&picture, picture_cap]() {
    if (picture != nullptr)
      RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(picture, picture_cap);
    picture = nullptr;
  };
  char settings[sizeof(PackageUnpack::settings)];
  copy_field(settings, sizeof(settings), this->up_->settings);
  const bool file_kind = this->up_->file_kind;
  this->unpack_free_();
  const uint8_t keep = (entry.recovery & SAFE_BIT) != 0 ? (entry.recovery & RECOVERY_BIT) : 0;
  entry.recovery &= static_cast<uint8_t>(~RECOVERY_BIT);
  Package *pkg = this->find_(entry.name);
  const bool unchosen = pkg == nullptr || (pkg->recovery & (RECOVERY_BIT | CHOSEN_BIT)) == 0;
  const uint8_t store = this->pending_store_;
  if (pkg != nullptr && pkg->store != store) {
    entry.recovery = static_cast<uint8_t>((pkg->recovery & ~SAFE_BIT) | (entry.recovery & SAFE_BIT));
    if (pkg->store != 0)
      this->record_remove_(pkg->name);
    static_cast<StoreEntry &>(*pkg) = StoreEntry{};
    this->tree_bind_(*pkg);
    this->write_entry_(*pkg);
    pkg = nullptr;
  } else if (pkg != nullptr) {
    entry.recovery = static_cast<uint8_t>((pkg->recovery & ~SAFE_BIT) | (entry.recovery & SAFE_BIT));
  }
  StoreIndex *index = store == 0                                               ? &this->store_.index()
                      : store <= DISK_MAX && this->disks_[store - 1] != nullptr ? &this->disks_[store - 1]->index()
                                                                                : nullptr;
  if (pkg == nullptr) {
    for (size_t i = 0; i < this->package_count_ && pkg == nullptr; i++) {
      Package *free_pkg = this->packages_[i];
      if (free_pkg->store == store && !free_pkg->used && free_pkg->slot != SLOT_UNPLACED && index != nullptr &&
          free_pkg->slot < index->entries.count && !index->entries[free_pkg->slot].used)
        pkg = free_pkg;
    }
  }
  if (pkg == nullptr) {
    const int slot = index != nullptr ? index->add() : -1;
    if (slot >= 0)
      pkg = this->slot_package_(store, static_cast<uint32_t>(slot));
  }
  if (pkg == nullptr) {
    ESP_LOGE(TAG, "%s: no PSRAM for its package entry", entry.name);
    picture_drop();
    if (files != nullptr)
      chars.deallocate(files, FILES_MAX);
    if (options != nullptr)
      chars.deallocate(options, options_len + 1);
    if (features != nullptr)
      chars.deallocate(features, features_size);
    if (credits != nullptr)
      chars.deallocate(credits, CREDITS_MAX);
    this->install_ended_(false);
    return;
  }
  const bool named = this->held_name_[0] != '\0' && std::strncmp(this->held_name_, entry.name, sizeof(entry.name)) == 0;
  bool editable = options_len > 0 && options == nullptr;
  for (size_t i = 1; options != nullptr && !editable && i < options_len; i++)
    editable = (options[i] == '1' || options[i] == '2') && options[i - 1] == '\t' &&
               (i + 1 == options_len || options[i + 1] == '\n');
  const bool held = named && (editable || this->held_always_);
  if (named && !this->held_always_)
    this->held_name_[0] = '\0';
  if (held)
    entry.enabled = 0;
  if (unchosen)
    entry.recovery |= keep;
  for (size_t i = 0; i < this->restore_count_; i++) {
    if (std::strncmp(this->restore_list_[i].name, entry.name, sizeof(entry.name)) != 0)
      continue;
    if (this->restore_list_[i].marked && (entry.recovery & SAFE_BIT))
      entry.recovery |= RECOVERY_BIT;
    if (this->restore_list_[i].declined)
      entry.recovery = static_cast<uint8_t>((entry.recovery & ~RECOVERY_BIT) | CHOSEN_BIT);
  }
  if (std::strncmp(pkg->name, entry.name, sizeof(entry.name)) != 0) {
    pkg->title_cache[0] = '\0';
    pkg->section_cache[0] = '\0';
    pkg->icon_cache[0] = '\0';
    pkg->tile_cache[0] = '\0';
    pkg->settings_cache[0] = '\0';
    pkg->meta_known = 0;
    this->meta_take_(*pkg, nullptr, 0);
    pkg->pins = 0;
    pkg->claimed = 0;
  }
  static_cast<StoreEntry &>(*pkg) = entry;
  this->tree_bind_(*pkg);
  if (!this->write_entry_(*pkg)) {
    picture_drop();
    if (files != nullptr)
      chars.deallocate(files, FILES_MAX);
    if (options != nullptr)
      chars.deallocate(options, options_len + 1);
    if (features != nullptr)
      chars.deallocate(features, features_size);
    if (credits != nullptr)
      chars.deallocate(credits, CREDITS_MAX);
    this->install_ended_(false);
    return;
  }
  InstallTail *tail = RAMAllocator<InstallTail>(RAMAllocator<InstallTail>::ALLOC_EXTERNAL).allocate(1);
  if (tail == nullptr) {
    picture_drop();
    if (files != nullptr)
      chars.deallocate(files, FILES_MAX);
    if (options != nullptr)
      chars.deallocate(options, options_len + 1);
    if (features != nullptr)
      chars.deallocate(features, features_size);
    if (credits != nullptr)
      chars.deallocate(credits, CREDITS_MAX);
    ESP_LOGE(TAG, "%s: no PSRAM to finish the install", entry.name);
    this->install_ended_(false);
    return;
  }
  new (tail) InstallTail();
  tail->pkg = pkg;
  tail->files = files;
  tail->options = options;
  tail->options_len = options_len;
  tail->features = features;
  tail->features_size = features_size;
  tail->selection = features != nullptr && chosen ? features + features_len + 1 : nullptr;
  tail->credits = credits;
  copy_field(tail->title, sizeof(tail->title), title_text);
  copy_field(tail->section, sizeof(tail->section), section);
  copy_field(tail->icon, sizeof(tail->icon), icon);
  copy_field(tail->tile, sizeof(tail->tile), tile);
  copy_field(tail->settings, sizeof(tail->settings), settings);
  if (file_kind)
    snprintf(tail->dir, sizeof(tail->dir), "%s/%s", this->install_dir(), pkg->name);
  tail->picture = picture;
  tail->picture_len = static_cast<uint32_t>(picture_len);
  tail->picture_cap = picture_cap;
  picture = nullptr;
  tail->held = held;
  tail->file_kind = file_kind;
  tail->store = store;
  tail->offset = entry.offset;
  tail->size = entry.size;
  this->install_tail_(tail);
}

void PackageManager::install_tail_(InstallTail *tail) {
  if (!tail->parked_checked) {
    tail->parked_checked = true;
    if (this->parked_read_(tail))
      return;
  }
  if (!tail->meta_checked) {
    tail->meta_checked = true;
    if (tail->pins != 0)
      snprintf(tail->pin_mask, sizeof(tail->pin_mask), "%" PRIx64, tail->pins);
    const char *values[META_KEY_COUNT] = {tail->files, tail->options, tail->title, tail->section,
                                          tail->dir,   tail->features, tail->icon, tail->settings,
                                          tail->tile,  tail->credits,  tail->pin_mask};
    size_t meta_len = META_HEAD;
    for (size_t i = 0; i < META_KEY_COUNT; i++)
      meta_len += (values[i] != nullptr ? std::strlen(values[i]) : 0) + 1;
    char *meta = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(meta_len);
    if (meta == nullptr) {
      ESP_LOGE(TAG, "%s: no PSRAM for its install data", tail->pkg->name);
    } else {
      const uint32_t head[2] = {META_MAGIC, static_cast<uint32_t>(meta_len - META_HEAD)};
      std::memcpy(meta, head, META_HEAD);
      size_t at = META_HEAD;
      for (size_t i = 0; i < META_KEY_COUNT; i++) {
        const size_t n = values[i] != nullptr ? std::strlen(values[i]) : 0;
        if (n > 0)
          std::memcpy(meta + at, values[i], n);
        meta[at + n] = '\0';
        at += n + 1;
      }
      this->meta_take_(*tail->pkg, meta, static_cast<uint32_t>(meta_len));
      this->meta_store_(tail);
      return;
    }
  }
  if (tail->selection != nullptr && tail->selection[0] != '\0')
    tail->items[tail->count++] = storage::KvItem{SELECTION_KEY, tail->selection};
  if (tail->count == 0) {
    this->install_done_(tail);
    return;
  }
  this->tail_store_(tail);
}

void PackageManager::tail_store_(InstallTail *tail) {
  char ns[NVS_NS_NAME_MAX_SIZE];
  settings_namespace(*tail->pkg, ns, sizeof(ns));
  if (this->kv_batch_(ns, tail->items, tail->count, [this, tail](StorageError err) {
        if (err != StorageError::STORAGE_ERROR_OK)
          ESP_LOGW(TAG, "%s: its feature selection was not stored", tail->pkg->name);
        this->install_done_(tail);
      }))
    return;
  if (this->kv_waits_()) {
    this->defer([this, tail]() { this->tail_store_(tail); });
    return;
  }
  nvs_handle_t handle = 0;
  esp_err_t err = settings_open(ns, true, &handle);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "%s: its feature selection was not stored: %s", tail->pkg->name, esp_err_to_name(err));
    this->install_done_(tail);
    return;
  }
  for (uint8_t i = 0; i < tail->count; i++) {
    err = nvs_set_str(handle, tail->items[i].key, tail->items[i].value);
    if (err != ESP_OK)
      ESP_LOGW(TAG, "%s: its %s was not stored: %s", tail->pkg->name, tail->items[i].key, esp_err_to_name(err));
  }
  err = nvs_commit(handle);
  nvs_close(handle);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "%s: its feature selection was not stored: %s", tail->pkg->name, esp_err_to_name(err));
  this->install_done_(tail);
}

void PackageManager::install_done_(InstallTail *tail) {
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  Package *pkg = tail->pkg;
  copy_field(pkg->title_cache, sizeof(pkg->title_cache), tail->title);
  copy_field(pkg->section_cache, sizeof(pkg->section_cache), tail->section);
  copy_field(pkg->icon_cache, sizeof(pkg->icon_cache), tail->icon);
  copy_field(pkg->tile_cache, sizeof(pkg->tile_cache), tail->tile);
  copy_field(pkg->settings_cache, sizeof(pkg->settings_cache), tail->settings);
  if (pkg->credits_cache != nullptr)
    chars.deallocate(pkg->credits_cache, CREDITS_MAX);
  pkg->credits_cache = tail->credits;
  tail->credits = nullptr;
  pkg->meta_known = META_ALL;
  pkg->pins = tail->pins;
  if (tail->files != nullptr)
    chars.deallocate(tail->files, FILES_MAX);
  if (tail->options != nullptr)
    chars.deallocate(tail->options, tail->options_len + 1);
  if (tail->features != nullptr)
    chars.deallocate(tail->features, tail->features_size);
  if (tail->picture != nullptr) {
    chars.deallocate(tail->picture, tail->picture_cap);
    tail->picture = nullptr;
  }
  if (tail->parked != nullptr) {
    RAMAllocator<ParkedOption>(RAMAllocator<ParkedOption>::ALLOC_EXTERNAL).deallocate(tail->parked, tail->parked_count);
    RAMAllocator<storage::KvRead>(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL)
        .deallocate(tail->parked_reads, tail->parked_count);
    if (tail->stored_reads != nullptr)
      RAMAllocator<storage::KvRead>(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL)
          .deallocate(tail->stored_reads, tail->parked_count);
    tail->stored_reads = nullptr;
    RAMAllocator<storage::KvItem>(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL)
        .deallocate(tail->parked_items, tail->parked_count * 2);
    tail->parked = nullptr;
  }
  if (!tail->file_kind && tail->store == 0)
    this->store_.sync_code(tail->offset, tail->size);
  if (this->board_only_has_(pkg->name))
    this->board_options_(pkg->name, nullptr, nullptr);
  char count[20];
  ESP_LOGI(TAG, "%s %s installed %s %s%s%s", pkg->name, pkg->version, tail->file_kind ? "as files in" : "on",
           tail->file_kind ? tail->dir : this->store_path(tail->store), tail->held ? ", starts when enabled" : "",
           this->restore_count_text_(count, sizeof(count), this->restore_installed_ + 1));
  this->restore_forget_(pkg->name);
  if (!tail->held)
    pkg->start_failed = false;
#ifdef USE_SAFE_MODE_SPLIT
  const bool starts = !safe_mode_active() || this->kept_in_safe_(*pkg, 0);
#else
  const bool starts = true;
#endif
  if (!tail->held && starts) {
    bool later = this->core_running_ && !this->core_waiting_;
#ifdef USE_PACKAGE_MANAGER_HTTP
    later = later || this->queue_count_ > 0;
#endif
    if (later) {
      pkg->start_queued = true;
    } else {
      this->enable_with_depends_(*pkg, 0);
      this->load();
    }
  }
  tail->~InstallTail();
  RAMAllocator<InstallTail>(RAMAllocator<InstallTail>::ALLOC_EXTERNAL).deallocate(tail, 1);
  if (pkg->code_loading) {
    this->install_wait_ = pkg;
    return;
  }
  this->install_ended_(true);
}

void PackageManager::start_queued_() {
  bool start = false;
  Package *web = this->find_("web_server");
  const bool web_running = web != nullptr && web->module.ok();
  bool web_users = false;
  for (size_t i = 0; this->packages_ != nullptr && i < this->package_count_; i++) {
    Package *pkg = this->packages_[i];
    if (pkg == nullptr || !pkg->start_queued)
      continue;
    pkg->start_queued = false;
    if (!pkg->used)
      continue;
    this->enable_with_depends_(*pkg, 0);
    start = true;
    if (web_running && pkg != web)
      web_users = web_users || !each_group(pkg->depends, std::strlen(pkg->depends), [](const char *group, size_t len, bool) {
                    return len != 10 || std::memcmp(group, "web_server", 10) != 0;
                  });
  }
  bool more = false;
#ifdef USE_PACKAGE_MANAGER_HTTP
  more = this->restoring_ && this->restore_queue_ != nullptr && this->restore_queue_[this->restore_pos_] != '\0';
#endif
  if (web_users || (start && this->web_restart_pending_)) {
    this->web_restart_pending_ = more;
    if (!more && web_running)
      this->restart_with_users_(*web);
  }
  if (start)
    this->load();
}

void PackageManager::install_ended_(bool ok) {
  this->installing_ = false;
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->queue_count_ == 0 && !this->core_running_)
    this->index_flush_(AFTER_STARTS);
#endif
  if (this->download_temp_) {
    this->download_temp_ = false;
    const char *rel = nullptr;
    storage::PathStorage *ps = storage::global_storage_registry != nullptr
                                   ? storage::global_storage_registry->resolve_path(this->pending_file_, &rel)
                                   : nullptr;
    const bool core = this->core_running_;
    if (ps == nullptr || rel == nullptr ||
        storage::global_storage_worker->async_remove(ps, rel, [this, core, ok](StorageError) {
          if (core)
            this->core_next_(ok);
        }) != StorageError::STORAGE_ERROR_OK) {
      if (core)
        this->core_next_(ok);
    }
  } else if (this->core_running_) {
    this->core_next_(ok);
  }
  if (ok && this->restoring_)
    this->restore_installed_++;
  this->changed_();
#ifndef USE_PACKAGE_MANAGER_HTTP
  this->on_install_end_.call();
#endif
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->queue_count_ == 0) {
    this->on_install_end_.call();
    return;
  }
  if (!ok) {
    this->queue_end_();
    return;
  }
  this->defer([this]() { this->queue_next_(); });
#endif
}

#ifdef USE_PACKAGE_MANAGER_HTTP
static void free_features(AvailablePackage &e) {
  if (e.features != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(e.features, std::strlen(e.features) + 1);
  e.features = nullptr;
}

bool PackageManager::repos_alloc_() {
  if (this->repos_ != nullptr)
    return true;
  Repository *repos = RAMAllocator<Repository>(RAMAllocator<Repository>::ALLOC_EXTERNAL).allocate(REPO_MAX);
  if (repos == nullptr)
    return this->refuse_("No PSRAM for the repository list");
  for (size_t i = 0; i < REPO_MAX; i++)
    repos[i] = Repository{};
  this->repos_ = repos;
  return true;
}

Repository *PackageManager::find_repo_(const char *name) {
  for (size_t i = 0; this->repos_ != nullptr && i < REPO_MAX; i++) {
    if (this->repos_[i].used && std::strncmp(this->repos_[i].name, name, sizeof(Repository::name)) == 0)
      return &this->repos_[i];
  }
  return nullptr;
}

Repository *PackageManager::free_repo_() {
  for (size_t i = 0; this->repos_ != nullptr && i < REPO_MAX; i++) {
    if (!this->repos_[i].used)
      return &this->repos_[i];
  }
  return nullptr;
}

static bool parse_public_key(const std::string &text, uint8_t *key) {
  size_t end = text.find_last_not_of(" \t\r\n");
  if (end == std::string::npos)
    return false;
  size_t start = text.find_last_of('\n', end);
  start = start == std::string::npos ? 0 : start + 1;
  uint8_t raw[2 + 40];
  if (base64_decode(reinterpret_cast<const uint8_t *>(text.data() + start), end + 1 - start, raw, sizeof(raw)) !=
          sizeof(raw) ||
      raw[0] != 'E' || raw[1] != 'd')
    return false;
  std::memcpy(key, raw + 2, 40);
  return true;
}

void PackageManager::add_repository(const char *name, const char *url, const char *public_key_hex) {
  Repository *repo = this->repos_alloc_() ? this->free_repo_() : nullptr;
  if (repo == nullptr)
    return;
  copy_field(repo->name, sizeof(repo->name), name);
  copy_field(repo->url, sizeof(repo->url), url);
  repo->has_key = public_key_hex[0] != '\0' && parse_hex(public_key_hex, repo->key, sizeof(repo->key)) ? 1 : 0;
  repo->used = 1;
  repo->enabled = 1;
  repo->builtin = 1;
}

void PackageManager::load_repositories_() {
  this->repos_pref_ =
      global_preferences->make_preference<SavedRepositories>(fnv1_hash("package_manager.repositories"), true);
  if (!this->repos_alloc_())
    return;
  void *mem = RAMAllocator<SavedRepositories>(RAMAllocator<SavedRepositories>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return;
  SavedRepositories *saved = static_cast<SavedRepositories *>(mem);
  std::memset(saved, 0, sizeof(SavedRepositories));
  if (this->repos_pref_.load(saved)) {
    for (const SavedRepository &item : saved->items) {
      if (item.name[0] == '\0' || this->find_repo_(item.name) != nullptr)
        continue;
      Repository *repo = this->free_repo_();
      if (repo == nullptr)
        break;
      copy_field(repo->name, sizeof(repo->name), item.name);
      copy_field(repo->url, sizeof(repo->url), item.url);
      std::memcpy(repo->key, item.key, sizeof(repo->key));
      repo->has_key = item.has_key;
      repo->used = 1;
      repo->enabled = item.enabled;
    }
  }
  RAMAllocator<SavedRepositories>(RAMAllocator<SavedRepositories>::ALLOC_EXTERNAL).deallocate(saved, 1);
}

bool PackageManager::save_repositories_() {
  void *mem = RAMAllocator<SavedRepositories>(RAMAllocator<SavedRepositories>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr)
    return this->refuse_("No PSRAM to save the repositories");
  SavedRepositories *saved = static_cast<SavedRepositories *>(mem);
  std::memset(saved, 0, sizeof(SavedRepositories));
  size_t n = 0;
  for (size_t i = 0; i < REPO_MAX; i++) {
    const Repository &repo = this->repos_[i];
    if (!repo.used || repo.builtin)
      continue;
    SavedRepository &item = saved->items[n++];
    copy_field(item.name, sizeof(item.name), repo.name);
    copy_field(item.url, sizeof(item.url), repo.url);
    std::memcpy(item.key, repo.key, sizeof(item.key));
    item.has_key = repo.has_key;
    item.enabled = repo.enabled;
  }
  const bool ok = this->repos_pref_.save(saved);
  RAMAllocator<SavedRepositories>(RAMAllocator<SavedRepositories>::ALLOC_EXTERNAL).deallocate(saved, 1);
  return ok || this->refuse_("The repositories were not saved");
}

bool PackageManager::repo_add(const std::string &name, const std::string &url, const std::string &public_key) {
  this->last_error_[0] = '\0';
  if (name.empty() || name.size() >= sizeof(Repository::name) || name.find_first_of("\t\r\n") != std::string::npos)
    return this->refuse_("Repository refused: invalid name '%s'", name.c_str());
  size_t len = url.size();
  while (len > 0 && url[len - 1] == '/')
    len--;
  if ((url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) || len >= sizeof(Repository::url))
    return this->refuse_("%s: repository refused, the URL must start with http:// or https:// (at most %u characters)",
                         name.c_str(), static_cast<unsigned>(sizeof(Repository::url) - 1));
  uint8_t key[sizeof(Repository::key)];
  const bool has_key = public_key.find_first_not_of(" \t\r\n") != std::string::npos;
  if (has_key && !parse_public_key(public_key, key))
    return this->refuse_("%s: repository refused, the public key is not a usign / signify Ed25519 key", name.c_str());
  if (this->refreshing_)
    return this->refuse_("%s: not added, the repositories are being refreshed", name.c_str());
  if (!this->repos_alloc_())
    return false;
  if (this->find_repo_(name.c_str()) != nullptr)
    return this->refuse_("Repository %s exists already", name.c_str());
  Repository *repo = this->free_repo_();
  if (repo == nullptr)
    return this->refuse_("%s: not added, %u repositories at most", name.c_str(), static_cast<unsigned>(REPO_MAX));
  *repo = Repository{};
  copy_field(repo->name, sizeof(repo->name), name.c_str());
  std::memcpy(repo->url, url.data(), len);
  repo->url[len] = '\0';
  if (has_key)
    std::memcpy(repo->key, key, sizeof(repo->key));
  repo->has_key = has_key ? 1 : 0;
  repo->used = 1;
  repo->enabled = 1;
  if (!this->save_repositories_()) {
    *repo = Repository{};
    return false;
  }
  ESP_LOGI(TAG, "Repository %s added", repo->name);
  this->changed_();
  return true;
}

bool PackageManager::repo_delete(const std::string &name) {
  this->last_error_[0] = '\0';
  Repository *repo = this->find_repo_(name.c_str());
  if (repo == nullptr)
    return this->refuse_("Repository %s does not exist", name.c_str());
  if (repo->builtin)
    return this->refuse_("Repository %s is built in, it can only be disabled", name.c_str());
  if (this->refreshing_)
    return this->refuse_("%s: not deleted, the repositories are being refreshed", name.c_str());
  *repo = Repository{};
  this->drop_available_(static_cast<uint8_t>(repo - this->repos_));
  if (!this->save_repositories_())
    return false;
  ESP_LOGI(TAG, "Repository %s deleted", name.c_str());
  this->changed_();
  return true;
}

bool PackageManager::repo_enable(const std::string &name, bool enabled) {
  this->last_error_[0] = '\0';
  Repository *repo = this->find_repo_(name.c_str());
  if (repo == nullptr)
    return this->refuse_("Repository %s does not exist", name.c_str());
  if (this->refreshing_)
    return this->refuse_("%s: not changed, the repositories are being refreshed", name.c_str());
  repo->enabled = enabled ? 1 : 0;
  if (!enabled) {
    repo->state = RepoState::NONE;
    repo->count = 0;
    this->drop_available_(static_cast<uint8_t>(repo - this->repos_));
  }
  if (!repo->builtin && !this->save_repositories_())
    return false;
  this->changed_();
  return true;
}

bool PackageManager::refresh() {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (this->http_ == nullptr)
    return this->refuse_("No http_request for the repositories");
  if (this->refreshing_)
    return this->refuse_("The repositories are being refreshed");
  if (this->installing_ || this->queue_count_ > 0)
    return this->refuse_("Not refreshed, %s is being installed", this->pending_name_);
  bool any = false;
  for (size_t i = 0; this->repos_ != nullptr && i < REPO_MAX; i++)
    any = any || (this->repos_[i].used && this->repos_[i].enabled);
  if (!any)
    return this->refuse_("No repository enabled");
  if (this->available_ == nullptr) {
    AvailablePackage *list =
        RAMAllocator<AvailablePackage>(RAMAllocator<AvailablePackage>::ALLOC_EXTERNAL).allocate(AVAILABLE_STEP);
    if (list == nullptr)
      return this->refuse_("No PSRAM for the package list");
    for (size_t i = 0; i < AVAILABLE_STEP; i++)
      new (&list[i]) AvailablePackage{};
    this->available_ = list;
    this->available_cap_ = AVAILABLE_STEP;
  }
  void *mem = RAMAllocator<IndexReader>(RAMAllocator<IndexReader>::ALLOC_EXTERNAL).allocate(1);
  if (mem == nullptr) {
    this->keep_available_();
    return this->refuse_("No PSRAM for the repository index");
  }
  this->reader_ = static_cast<IndexReader *>(mem);
  std::memset(this->reader_, 0, sizeof(IndexReader));
  for (size_t i = 0; i < this->available_cap_; i++) {
    free_features(this->available_[i]);
    this->available_[i].depends.clear();
  }
  this->available_count_ = 0;
  this->available_[0] = AvailablePackage{};
  for (size_t i = 0; i < REPO_MAX; i++) {
    this->repos_[i].state = RepoState::NONE;
    this->repos_[i].count = 0;
  }
  this->cancel_timeout(AVAILABLE_TIMEOUT);
  this->refreshing_ = true;
  this->refresh_repo_ = 0;
  this->changed_();
  this->defer([this]() { this->refresh_next_(); });
  return true;
}

void PackageManager::refresh_next_() {
  while (this->refresh_repo_ < REPO_MAX &&
         !(this->repos_[this->refresh_repo_].used && this->repos_[this->refresh_repo_].enabled))
    this->refresh_repo_++;
  if (this->refresh_repo_ >= REPO_MAX) {
    this->refresh_done_();
    return;
  }
  this->reader_->reading_signature = false;
  this->reader_->checking = false;
  const Repository &repo = this->repos_[this->refresh_repo_];
  if (this->reader_->signature == nullptr) {
    void *mem = RAMAllocator<IndexSignature>(RAMAllocator<IndexSignature>::ALLOC_EXTERNAL).allocate(1);
    if (mem != nullptr)
      this->reader_->signature = new (mem) IndexSignature();
  }
  IndexSignature *s = this->reader_->signature;
  if (s == nullptr) {
    this->open_repo_index_();
    return;
  }
  s->has_key = repo.has_key != 0;
  if (s->has_key)
    std::memcpy(s->key, repo.key, sizeof(s->key));
  if (s->has_key) {
    this->open_signature_();
    return;
  }
  this->open_small_(std::string(repo.url) + "/signing.pub", FETCH_KEY);
}

void PackageManager::http_begin_(const std::string &url, HttpDone done) {
  this->http_done_ = done;
  if (this->loading_ahead_)
    this->http_opened_ = std::move(this->container_);
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  this->http_url_ = chars.allocate(url.size() + 1);
  this->http_url_size_ = url.size() + 1;
  if (this->http_url_ != nullptr) {
    std::memcpy(this->http_url_, url.c_str(), this->http_url_size_);
    if (this->http_worker_.is_created() ||
        this->http_worker_.create(PackageManager::http_run_, "pkg_http", 8192, this, 1, true, xPortGetCoreID())) {
      this->http_reading_ = false;
      xTaskNotifyGive(this->http_worker_.get_handle());
      return;
    }
    chars.deallocate(this->http_url_, this->http_url_size_);
    this->http_url_ = nullptr;
  }
  ESP_LOGE(TAG, "No memory for the download task");
  this->defer([this]() { (this->*this->http_done_)(false); });
}

void PackageManager::http_read_(uint8_t *buf, size_t len, HttpRead done) {
  this->http_read_done_ = done;
  this->http_buf_ = buf;
  this->http_len_ = len;
  this->http_reading_ = true;
  xTaskNotifyGive(this->http_worker_.get_handle());
}

void PackageManager::http_run_(void *arg) {
  auto *self = static_cast<PackageManager *>(arg);
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    const uint32_t timeout = self->http_->get_timeout();
    if (self->http_reading_) {
      if (self->pack_ != nullptr) {
        const PackStep step = self->pack_read_();
        self->defer([self, step]() { self->pack_step_(step); });
        continue;
      }
      const uint32_t start = millis();
      int n = self->container_->read(self->http_buf_, self->http_len_);
      if (n < 0 && millis() - start >= timeout)
        n = 0;
      self->defer([self, n]() { (self->*self->http_read_done_)(n); });
      continue;
    }
    std::shared_ptr<http_request::HttpContainer> container = std::move(self->http_opened_);
    if (self->pack_ != nullptr) {
      const std::vector<http_request::Header> headers{{"Content-Type", "application/x-git-upload-pack-request"},
                                                      {"Accept", "application/x-git-upload-pack-result"},
                                                      {"Git-Protocol", "version=2"}};
      container = self->http_->post(static_cast<const char *>(self->http_url_), self->pack_->request, headers);
    } else if (container == nullptr || !container->reopen(self->http_url_) || container->status_code != 200) {
      if (container != nullptr)
        container->end();
      container = self->http_->get(self->http_url_);
    }
    const bool ok = container != nullptr && container->status_code == 200;
    if (!ok && container != nullptr) {
      ESP_LOGD(TAG, "HTTP %d", container->status_code);
      container->end();
      container.reset();
    }
    self->http_opened_ = std::move(container);
    self->defer([self, ok]() { self->http_finish_(ok); });
  }
}

void PackageManager::http_finish_(bool ok) {
  RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->http_url_, this->http_url_size_);
  this->http_url_ = nullptr;
  this->container_ = std::move(this->http_opened_);
  if (!ok)
    this->http_worker_.deallocate();
  (this->*this->http_done_)(ok);
}

void PackageManager::http_end_() {
  if (this->container_ != nullptr) {
    this->container_->end();
    this->container_.reset();
  }
  if (this->http_opened_ != nullptr) {
    this->http_opened_->end();
    this->http_opened_.reset();
  }
  this->http_worker_.deallocate();
}

void PackageManager::open_signature_() {
  char build[12];
  snprintf(build, sizeof(build), "/%08" PRIx32, core_abi_id());
  std::string url = this->repos_[this->refresh_repo_].url;
  url += build;
  url += "/Packages.sig";
  this->open_small_(url, FETCH_SIGNATURE);
}

void PackageManager::open_repo_index_() { this->open_index_(true); }

void PackageManager::open_small_(const std::string &url, uint8_t what) {
  IndexReader *r = this->reader_;
  r->signature->len = 0;
  r->fetching = what;
  this->http_begin_(url, &PackageManager::small_opened_);
}

void PackageManager::small_opened_(bool ok) {
  if (!ok) {
    this->open_repo_index_();
    return;
  }
  this->reader_->reading_signature = true;
  this->last_data_time_ = millis();
  this->defer([this]() { this->read_index_(); });
}

bool PackageManager::signature_read_() {
  IndexSignature *s = this->reader_->signature;
  const Repository &repo = this->repos_[this->refresh_repo_];
  s->text[s->len] = '\0';
  const char *line = std::strchr(s->text, '\n');
  if (line == nullptr)
    return false;
  line++;
  size_t len = 0;
  while (line[len] != '\0' && line[len] != '\n' && line[len] != '\r')
    len++;
  if (!s->has_key)
    return false;
  uint8_t raw[2 + 8 + 64];
  if (base64_decode(reinterpret_cast<const uint8_t *>(line), len, raw, sizeof(raw)) != sizeof(raw) || raw[0] != 'E' ||
      raw[1] != 'd' || std::memcmp(raw + 2, s->key, 8) != 0)
    return false;
  std::memcpy(s->signature, raw + 10, sizeof(s->signature));
  s->sha.init();
  return true;
}

bool PackageManager::signature_ok_() {
  IndexSignature *s = this->reader_->signature;
  uint8_t digest[32];
  s->sha.calculate();
  s->sha.get_bytes(digest);
  return crypto_sign_ed25519_verify_detached(s->signature, digest, sizeof(digest), s->key + 8) == 0;
}

void PackageManager::open_index_(bool gz) {
  IndexReader *r = this->reader_;
  r->in_len = 0;
  r->line_len = 0;
  r->arch_ok = false;
  r->gz_state = gz ? GZ_HEADER : GZ_NONE;
  char build[12];
  snprintf(build, sizeof(build), "/%08" PRIx32, core_abi_id());
  std::string url = this->repos_[this->refresh_repo_].url;
  url += build;
  url += gz ? "/Packages.gz" : "/Packages";
  this->http_begin_(url, &PackageManager::index_opened_);
}

void PackageManager::index_opened_(bool ok) {
  IndexReader *r = this->reader_;
  const bool gz = r->gz_state != GZ_NONE;
  if (ok && gz && r->inflate == nullptr) {
    void *mem = RAMAllocator<IndexInflate>(RAMAllocator<IndexInflate>::ALLOC_EXTERNAL).allocate(1);
    if (mem == nullptr) {
      this->refuse_("No PSRAM to inflate the repository index");
      this->http_end_();
      ok = false;
    } else {
      r->inflate = static_cast<IndexInflate *>(mem);
    }
  }
  if (!ok) {
    if (gz) {
      this->open_index_(false);
      return;
    }
    this->index_read_(false);
    return;
  }
  if (gz) {
    tinfl_init(&r->inflate->decompressor);
    r->inflate->window_pos = 0;
  }
  this->last_data_time_ = millis();
  this->defer([this]() { this->read_index_(); });
}

void PackageManager::read_index_() {
  IndexReader *r = this->reader_;
  if (r->reading_signature) {
    IndexSignature *s = r->signature;
    const bool all = this->container_->content_length > 0 &&
                     this->container_->get_bytes_read() >= this->container_->content_length;
    const size_t room = sizeof(s->text) - 1 - s->len;
    if (!all && room > 0) {
      this->http_read_(reinterpret_cast<uint8_t *>(s->text + s->len), room, &PackageManager::signature_chunk_);
      return;
    }
    this->signature_end_(all);
    return;
  }
  if (this->container_->content_length > 0 &&
      this->container_->get_bytes_read() >= this->container_->content_length) {
    this->index_read_(this->index_input_(true));
    return;
  }
  this->http_read_(r->in + r->in_len, INDEX_IN_SIZE - r->in_len, &PackageManager::index_chunk_);
}

void PackageManager::signature_chunk_(int n) {
  IndexSignature *s = this->reader_->signature;
  const auto result =
      read_step(n, this->last_data_time_, this->http_->get_timeout(), this->container_->is_read_complete());
  if (result == http_request::HttpReadLoopResult::RETRY || result == http_request::HttpReadLoopResult::DATA) {
    if (result == http_request::HttpReadLoopResult::DATA)
      s->len += static_cast<size_t>(n);
    this->defer([this]() { this->read_index_(); });
    return;
  }
  this->signature_end_(result == http_request::HttpReadLoopResult::COMPLETE);
}

void PackageManager::signature_end_(bool readable) {
  IndexReader *r = this->reader_;
  IndexSignature *s = r->signature;
  this->http_end_();
  r->reading_signature = false;
  if (r->fetching == FETCH_KEY) {
    s->text[s->len] = '\0';
    s->has_key = readable && parse_public_key(s->text, s->key);
    if (s->has_key) {
      this->open_signature_();
      return;
    }
    this->open_repo_index_();
    return;
  }
  r->checking = readable && this->signature_read_();
  this->open_repo_index_();
}

void PackageManager::index_chunk_(int n) {
  IndexReader *r = this->reader_;
  const auto result =
      read_step(n, this->last_data_time_, this->http_->get_timeout(), this->container_->is_read_complete());
  if (result == http_request::HttpReadLoopResult::RETRY) {
    this->defer([this]() { this->read_index_(); });
    return;
  }
  if (result == http_request::HttpReadLoopResult::COMPLETE) {
    this->index_read_(this->index_input_(true));
    return;
  }
  if (result != http_request::HttpReadLoopResult::DATA) {
    this->index_read_(false);
    return;
  }
  r->in_len += static_cast<size_t>(n);
  if (!this->index_input_(false)) {
    this->index_read_(false);
    return;
  }
  this->defer([this]() { this->read_index_(); });
}

static size_t gzip_header_length(const uint8_t *data, size_t len) {
  if (len < 10)
    return 0;
  if (data[0] != 0x1F || data[1] != 0x8B || data[2] != 8)
    return SIZE_MAX;
  const uint8_t flags = data[3];
  size_t pos = 10;
  if (flags & 0x04) {
    if (pos + 2 > len)
      return 0;
    pos += 2 + (data[pos] | (data[pos + 1] << 8));
  }
  for (const uint8_t text : {static_cast<uint8_t>(0x08), static_cast<uint8_t>(0x10)}) {
    if (!(flags & text))
      continue;
    while (pos < len && data[pos] != 0)
      pos++;
    if (pos >= len)
      return 0;
    pos++;
  }
  if (flags & 0x02)
    pos += 2;
  return pos <= len ? pos : 0;
}

bool PackageManager::index_input_(bool final) {
  IndexReader *r = this->reader_;
  if (r->gz_state == GZ_NONE) {
    this->index_bytes_(r->in, r->in_len);
    r->in_len = 0;
  } else {
    size_t pos = 0;
    if (r->gz_state == GZ_HEADER) {
      const size_t header = gzip_header_length(r->in, r->in_len);
      if (header == SIZE_MAX)
        return false;
      if (header == 0)
        return !final && r->in_len < INDEX_IN_SIZE;
      pos = header;
      r->gz_state = GZ_INFLATE;
    }
    IndexInflate *z = r->inflate;
    while (r->gz_state == GZ_INFLATE) {
      size_t in_size = r->in_len - pos;
      size_t out_size = TINFL_LZ_DICT_SIZE - z->window_pos;
      const tinfl_status status =
          tinfl_decompress(&z->decompressor, r->in + pos, &in_size, z->window, z->window + z->window_pos, &out_size,
                           final ? 0 : TINFL_FLAG_HAS_MORE_INPUT);
      pos += in_size;
      this->index_bytes_(z->window + z->window_pos, out_size);
      z->window_pos = (z->window_pos + out_size) & (TINFL_LZ_DICT_SIZE - 1);
      if (status == TINFL_STATUS_DONE) {
        r->gz_state = GZ_DONE;
        pos = r->in_len;
      } else if (status < 0) {
        return false;
      } else if (status == TINFL_STATUS_NEEDS_MORE_INPUT || (in_size == 0 && out_size == 0)) {
        break;
      }
    }
    std::memmove(r->in, r->in + pos, r->in_len - pos);
    r->in_len -= pos;
  }
  if (final) {
    if (r->line_len > 0)
      this->index_line_();
    this->end_paragraph_(r->arch_ok, this->refresh_repo_);
    r->arch_ok = false;
  }
  return true;
}

void PackageManager::index_bytes_(const uint8_t *data, size_t len) {
  IndexReader *r = this->reader_;
  if (len > 0 && r->checking)
    r->signature->sha.add(data, len);
  for (size_t i = 0; i < len; i++) {
    if (data[i] == '\n') {
      this->index_line_();
    } else if (r->line_len + 1 < INDEX_LINE_SIZE) {
      r->line[r->line_len++] = static_cast<char>(data[i]);
    }
  }
}

void PackageManager::index_read_(bool ok) {
  this->http_end_();
  Repository &repo = this->repos_[this->refresh_repo_];
  repo.signed_ok = ok && this->reader_->checking && this->signature_ok_() ? 1 : 0;
  if (ok) {
    repo.state = RepoState::OK;
  } else {
    repo.state = RepoState::FAILED;
    this->refuse_("Repository %s: index not loaded", repo.name);
  }
  this->refresh_repo_++;
  this->defer([this]() { this->refresh_next_(); });
}

void PackageManager::free_reader_() {
  if (this->reader_ == nullptr)
    return;
  if (this->reader_->inflate != nullptr)
    RAMAllocator<IndexInflate>(RAMAllocator<IndexInflate>::ALLOC_EXTERNAL).deallocate(this->reader_->inflate, 1);
  if (this->reader_->signature != nullptr) {
    this->reader_->signature->~IndexSignature();
    RAMAllocator<IndexSignature>(RAMAllocator<IndexSignature>::ALLOC_EXTERNAL).deallocate(this->reader_->signature, 1);
  }
  RAMAllocator<IndexReader>(RAMAllocator<IndexReader>::ALLOC_EXTERNAL).deallocate(this->reader_, 1);
  this->reader_ = nullptr;
}

static bool copy_whole(char *dst, size_t len, const char *src) {
  if (std::strlen(src) >= len) {
    dst[0] = '\0';
    return false;
  }
  std::strcpy(dst, src);
  return true;
}

static void index_field(AvailablePackage &e, bool &arch_ok, char *line) {
  char *value = std::strchr(line, ':');
  if (value == nullptr)
    return;
  *value++ = '\0';
  while (*value == ' ')
    value++;
  if (std::strcmp(line, "Package") == 0) {
    if (copy_whole(e.name, sizeof(e.name), value)) {
      for (char *c = e.name; *c != '\0'; c++)
        *c = *c == '-' ? '_' : *c;
    }
  } else if (std::strcmp(line, "Version") == 0) {
    copy_whole(e.version, sizeof(e.version), value);
  } else if (std::strcmp(line, "Architecture") == 0) {
    arch_ok = std::strcmp(value, CONFIG_IDF_TARGET) == 0;
  } else if (std::strcmp(line, "Depends") == 0) {
    if (!assign_depends(e.depends, value))
      e.name[0] = '\0';
  } else if (std::strcmp(line, "Section") == 0) {
    copy_whole(e.section, sizeof(e.section), value);
  } else if (std::strcmp(line, "ESPHome-Features") == 0) {
    free_features(e);
    const size_t size = std::strlen(value) + 1;
    e.features = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(size);
    if (e.features != nullptr)
      std::memcpy(e.features, value, size);
  } else if (std::strcmp(line, "ESPHome-Install") == 0) {
    e.file = std::strcmp(value, "file") == 0 ? 1 : 0;
  } else if (std::strcmp(line, "ESPHome-Core") == 0) {
    e.core = std::strcmp(value, "yes") == 0 ? 1 : 0;
    e.board = std::strcmp(value, "board") == 0 ? 1 : 0;
  } else if (std::strcmp(line, "Filename") == 0) {
    copy_whole(e.filename, sizeof(e.filename), value);
  } else if (std::strcmp(line, "Size") == 0) {
    e.size = strtoul(value, nullptr, 10);
  } else if (std::strcmp(line, "SHA256sum") == 0) {
    e.has_sha256 = std::strlen(value) == 2 * sizeof(e.sha256) && parse_hex(value, e.sha256, sizeof(e.sha256)) ? 1 : 0;
  } else if (std::strcmp(line, "Git-Blob") == 0) {
    e.has_blob = std::strlen(value) == 2 * sizeof(e.blob) && parse_hex(value, e.blob, sizeof(e.blob)) ? 1 : 0;
  } else if (std::strcmp(line, "Description") == 0) {
    copy_field(e.description, sizeof(e.description), value);
  } else if (std::strcmp(line, "ESPHome-ABI") == 0) {
    e.abi = strtoul(value, nullptr, 10);
  } else if (std::strcmp(line, "ESPHome-Flash") == 0) {
    e.flash = strtoul(value, nullptr, 10);
  } else if (std::strcmp(line, "ESPHome-PSRAM") == 0) {
    e.psram = strtoul(value, nullptr, 10);
  }
}

void PackageManager::index_line_() {
  IndexReader *r = this->reader_;
  size_t len = r->line_len;
  r->line_len = 0;
  if (len > 0 && r->line[len - 1] == '\r')
    len--;
  r->line[len] = '\0';
  if (len == 0) {
    this->end_paragraph_(r->arch_ok, this->refresh_repo_);
    r->arch_ok = false;
    return;
  }
  if (r->line[0] == ' ' || r->line[0] == '\t')
    return;
  AvailablePackage *slot = this->index_slot_();
  if (slot != nullptr)
    index_field(*slot, r->arch_ok, r->line);
}

AvailablePackage *PackageManager::index_slot_() {
  if (this->available_count_ < this->available_cap_)
    return &this->available_[this->available_count_];
  const size_t cap = this->available_cap_ + AVAILABLE_STEP;
  AvailablePackage *grown = RAMAllocator<AvailablePackage>(RAMAllocator<AvailablePackage>::ALLOC_EXTERNAL)
                                .reallocate(this->available_, cap);
  if (grown == nullptr)
    return nullptr;
  for (size_t i = this->available_cap_; i < cap; i++)
    new (&grown[i]) AvailablePackage{};
  this->available_ = grown;
  this->available_cap_ = static_cast<uint16_t>(cap);
  return &this->available_[this->available_count_];
}

void PackageManager::end_paragraph_(bool arch_ok, uint8_t repo) {
  if (this->available_count_ >= this->available_cap_)
    return;
  AvailablePackage &e = this->available_[this->available_count_];
  if (arch_ok && e.name[0] != '\0' && e.filename[0] != '\0' && this->find_available_(e.name) == nullptr) {
    e.repo = repo;
    if (e.description[0] == '\0') {
      copy_field(e.description, sizeof(e.description), e.name);
      for (char *c = e.description; *c != '\0'; c++)
        *c = *c == '_' ? ' ' : *c;
      e.description[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(e.description[0])));
    }
    this->available_count_++;
    this->repos_[repo].count++;
    if (this->available_count_ < this->available_cap_)
      this->available_[this->available_count_] = AvailablePackage{};
    return;
  }
  free_features(e);
  e = AvailablePackage{};
}

void PackageManager::refresh_done_() {
  this->free_reader_();
  this->refreshing_ = false;
  ESP_LOGI(TAG, "Repositories refreshed: %u packages", static_cast<unsigned>(this->available_count_));
  this->keep_available_();
  const bool restoring = this->restoring_;
  this->changed_();
  if (restoring && !this->restore_busy_) {
    this->defer([this]() { this->restore_next_(); });
  } else if (!restoring && !this->restoring_ && !this->restore_refresh_tried_ &&
             (this->restore_marked_ != 0 || this->restore_auto_ == AUTO_PENDING)) {
    this->restore_refresh_tried_ = true;
    this->defer([this]() { this->restore_marked_start_(); });
  }
}

void PackageManager::clear_chain() {
  if (this->chain_ != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->chain_, this->chain_size_);
  this->chain_ = nullptr;
  this->chain_size_ = 0;
}

bool PackageManager::restore(const std::string &names) {
  if (this->update_refuses_())
    return false;
  if (this->restoring_ || this->installing_ || this->queue_count_ > 0 || this->refreshing_)
    return this->refuse_("Restore refused: the package manager is busy");
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  this->restore_queue_len_ = names.size() + 1;
  this->restore_queue_ = chars.allocate(this->restore_queue_len_);
  if (this->restore_queue_ == nullptr)
    return this->refuse_("Restore refused: no PSRAM");
  std::memcpy(this->restore_queue_, names.c_str(), this->restore_queue_len_);
  this->restore_pos_ = 0;
  this->restore_total_ = 0;
  this->restore_installed_ = 0;
  this->restore_fetched_ = 0;
  this->restore_failed_ = 0;
  this->starting_ = false;
  this->restoring_ = true;
  this->changed_();
  if (!this->refresh()) {
    this->restore_finish_();
    return false;
  }
  if (this->first_install_ == FIRST_INSTALL_LISTED) {
    this->first_install_ = FIRST_INSTALL_STARTED;
    this->restore_save_();
  }
  return true;
}

uint16_t PackageManager::restore_total() const { return std::max(this->restore_total_, this->restore_installed_); }

uint16_t PackageManager::restore_done() const { return this->restore_installed_; }

const char *PackageManager::restore_count_text_(char *out, size_t size, uint16_t done) const {
  out[0] = '\0';
  if (this->restoring_)
    snprintf(out, size, " (%u of %u)", static_cast<unsigned>(done),
             static_cast<unsigned>(std::max(done, this->restore_total())));
  return out;
}

const char *PackageManager::restoring_name() const {
  return this->installing_ || this->restore_installed_ > 0 ? this->pending_name_ : "";
}

bool PackageManager::index_complete_() const {
  for (size_t i = 0; this->repos_ != nullptr && i < REPO_MAX; i++) {
    if (this->repos_[i].used && this->repos_[i].enabled && this->repos_[i].state != RepoState::OK)
      return false;
  }
  return this->available_count_ > 0;
}

void PackageManager::restore_next_() {
  if (!this->restoring_ || this->restore_busy_ || (this->after_flush_ & AFTER_RESTORE) != 0)
    return;
  if (this->restore_pos_ == 0 && this->restore_total_ == 0) {
    this->restore_first_();
    const std::string plan = this->plan_install(this->restore_queue_, "", nullptr, true);
    this->restore_total_ = plan.empty() ? 0 : static_cast<uint16_t>(std::count(plan.begin(), plan.end(), ',') + 1);
    if (this->restore_total_ != 0)
      ESP_LOGI(TAG, "Package restore: %u packages to install", static_cast<unsigned>(this->restore_total_));
  }
  if (this->restore_internal_ == 0 && this->restore_disk_ != 0) {
    const uint8_t store = this->default_store_;
    if (store != 0 && store <= DISK_MAX && this->disks_[store - 1] != nullptr && !this->store_open(store)) {
      if (this->restore_disk_ == 1) {
        this->restore_disk_ = 2;
        this->set_timeout(RESTORE_DISK_WAIT_ID, DEFAULT_STORE_WAIT_MS, [this]() {
          this->restore_disk_ = 0;
          this->restore_next_();
        });
      }
      if (this->restore_disk_ == 2)
        return;
    }
    this->cancel_timeout(RESTORE_DISK_WAIT_ID);
    this->restore_disk_ = 0;
  }
  char *text = this->restore_queue_ + this->restore_pos_;
  if (*text == '\0') {
    this->index_flush_(AFTER_RESTORE);
    return;
  }
  char *comma = std::strchr(text, ',');
  const std::string name = comma != nullptr ? std::string(text, comma - text) : std::string(text);
  this->restore_pos_ += name.size() + (comma != nullptr ? 1 : 0);
  const bool first = this->restore_internal_ > 0;
  if (first)
    this->restore_internal_--;
  this->restore_early_ = first;
  const Package *have = this->find_(name.c_str());
  const AvailablePackage *offered = this->find_available_(name.c_str());
  if ((have != nullptr && offered != nullptr &&
       std::strncmp(have->version, offered->version, sizeof(have->version)) == 0) ||
      (offered == nullptr && this->available_ != nullptr && !this->refreshing_)) {
    if (offered != nullptr || this->index_complete_())
      this->restore_forget_(name.c_str());
    this->defer([this]() { this->restore_next_(); });
    return;
  }
  this->install_store_ = first ? 0xFF : this->restore_store_(name.c_str());
  this->restore_busy_ = true;
  if (!this->install_from_repo(name) && this->restore_busy_) {
    this->restore_busy_ = false;
    this->defer([this]() { this->restore_next_(); });
  }
}

void PackageManager::restore_finish_() {
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  const bool ran = this->restoring_ && this->restore_queue_ != nullptr && this->restore_queue_[this->restore_pos_] == '\0';
  if (ran) {
    this->starting_total_ = this->start_left_();
    this->starting_done_ = 0;
    this->starting_ = this->starting_total_ != 0;
    this->starting_first_ = this->first_install_ != FIRST_INSTALL_NONE;
  }
  if (ran && this->first_install_ != FIRST_INSTALL_NONE)
    this->first_install_end_();
  if (this->restore_queue_ != nullptr)
    chars.deallocate(this->restore_queue_, this->restore_queue_len_);
  this->restore_queue_ = nullptr;
  this->restoring_ = false;
  this->cancel_timeout(RESTORE_DISK_WAIT_ID);
  this->restore_disk_ = 0;
  this->restore_internal_ = 0;
  this->restore_early_ = false;
  this->loaded_.clear();
  this->ahead_for_[0] = '\0';
  this->ramdisk_release_();
  if (this->web_restart_pending_) {
    this->web_restart_pending_ = false;
    Package *web = this->find_("web_server");
    if (web != nullptr && web->module.ok())
      this->restart_with_users_(*web);
  }
  if (ran && this->restore_count_ > 0) {
    ESP_LOGI(TAG, "Package restore finished, %u still in the saved list", static_cast<unsigned>(this->restore_count_));
  } else if (ran) {
    ESP_LOGI(TAG, "Package restore finished");
  }
  if (ran && !this->starting_)
    ESP_LOGI(TAG, "Package start finished");
  this->index_flush_(AFTER_STARTS);
  this->changed_();
  if (ran && this->disks_waited_)
    this->default_store_check_();
}

void PackageManager::first_install_end_() {
  uint16_t failed = 0;
  each_group(this->restore_queue_, std::strlen(this->restore_queue_), [this, &failed](const char *group, size_t len, bool) {
    char name[sizeof(StoreEntry::name)];
    if (len == 0 || len >= sizeof(name))
      return true;
    for (size_t i = 0; i < len; i++)
      name[i] = group[i] == '-' ? '_' : group[i];
    name[len] = '\0';
    if (this->find_(name) == nullptr)
      failed++;
    return true;
  });
  bool left = false;
  for (size_t i = 0; i < this->restore_count_; i++)
    left = left || !this->restore_list_[i].declined;
  this->restore_failed_ = failed;
  this->first_install_resume_ = false;
  if (failed != 0) {
    this->first_install_ = FIRST_INSTALL_LISTED;
  } else if (!left) {
    this->first_install_ = FIRST_INSTALL_NONE;
    this->restore_free_();
  }
  this->restore_save_();
}

void PackageManager::restore_marked_start_() {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (!this->setup_text_.empty()) {
    this->setup_next_();
    return;
  }
#endif
  const bool automatic = this->restore_by_itself_();
  if (!automatic || this->restoring_ || this->installing_ || this->queue_count_ > 0 || this->refreshing_ ||
      this->core_waiting_)
    return;
#ifdef USE_NETWORK
  if (!network::is_connected())
    return;
#endif
  std::string names;
  for (size_t i = 0; i < this->restore_count_; i++) {
    if (this->first_install_ != FIRST_INSTALL_NONE && this->restore_list_[i].declined)
      continue;
    if (!names.empty())
      names += ',';
    names += this->restore_list_[i].name;
  }
  if (names.empty())
    return;
  ESP_LOGI(TAG, "Installing the selected packages: %s", names.c_str());
  if (!this->restore(names))
    return;
  this->restore_auto_ = AUTO_STARTED;
}

#ifdef USE_PACKAGE_MANAGER_NETWORK_RESTORE
void PackageManager::on_active_interface(network::NetworkInterface interface) {
  bool wanted = this->restore_marked_ != 0 || this->restore_auto_ == AUTO_PENDING;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  wanted = wanted || !this->setup_text_.empty();
  if (this->setup_wait_ == SetupWait::NETWORK)
    this->setup_wait_ = SetupWait::NONE;
#endif
  if (interface != network::NetworkInterface::NETWORK_INTERFACE_NONE && wanted)
    this->defer([this]() { this->restore_marked_start_(); });
}
#endif

AvailablePackage *PackageManager::find_available_(const char *name) {
  if (this->board_excluded_(name))
    return nullptr;
  for (size_t i = 0; this->available_ != nullptr && i < this->available_count_; i++) {
    if (std::strncmp(this->available_[i].name, name, sizeof(AvailablePackage::name)) == 0)
      return &this->available_[i];
  }
  return nullptr;
}

void PackageManager::drop_available_(uint8_t repo) {
  if (this->available_ == nullptr)
    return;
  size_t kept = 0;
  for (size_t i = 0; i < this->available_count_; i++) {
    if (this->available_[i].repo != repo) {
      if (kept != i)
        this->available_[kept] = this->available_[i];
      kept++;
    } else {
      free_features(this->available_[i]);
    }
  }
  for (size_t i = kept; i < this->available_count_; i++)
    this->available_[i] = AvailablePackage{};
  this->available_count_ = static_cast<uint16_t>(kept);
}

void PackageManager::keep_available_() {
  if (this->available_ == nullptr || this->refreshing_ || this->queue_count_ > 0)
    return;
  this->set_timeout(AVAILABLE_TIMEOUT, AVAILABLE_KEEP_MS, [this]() { this->release_available_(); });
}

void PackageManager::release_available_() {
  if (this->available_ == nullptr || this->refreshing_ || this->queue_count_ > 0)
    return;
  for (size_t i = 0; i < this->available_cap_; i++) {
    free_features(this->available_[i]);
    this->available_[i].depends.clear();
  }
  RAMAllocator<AvailablePackage>(RAMAllocator<AvailablePackage>::ALLOC_EXTERNAL).deallocate(this->available_,
                                                                                              this->available_cap_);
  this->available_ = nullptr;
  this->available_count_ = 0;
  this->available_cap_ = 0;
}

bool PackageManager::queued_(const char *name) {
  for (size_t i = 0; i < this->queue_count_; i++) {
    if (std::strncmp(this->queue_[i], name, sizeof(this->queue_[i])) == 0)
      return true;
  }
  return false;
}

enum class GroupPick : uint8_t { PRESENT, PICK, MISSING };

template<typename P, typename A>
static GroupPick pick_alternative(const char *group, size_t len, const char *prefer, P &&present, A &&available,
                                  char *pick, size_t pick_size) {
  bool found = false;
  bool preferred = false;
  pick[0] = '\0';
  each_alternative(group, len, [&](const char *alt) {
    if (present(alt)) {
      found = true;
      return false;
    }
    if (!preferred && available(alt)) {
      const bool wanted = name_listed(prefer, std::strlen(prefer), alt, std::strlen(alt));
      if (pick[0] == '\0' || wanted) {
        copy_field(pick, pick_size, alt);
        preferred = wanted;
      }
    }
    return true;
  });
  if (found)
    return GroupPick::PRESENT;
  return pick[0] != '\0' ? GroupPick::PICK : GroupPick::MISSING;
}

bool PackageManager::chosen_(const char *name, const char *prefer, bool own) const {
  const auto picked = [this, prefer](const char *wanted) {
    return name_listed(prefer, std::strlen(prefer), wanted, std::strlen(wanted)) || this->selected_(wanted);
  };
  if (picked(name) || (own && this->board_only_has_(name)))
    return true;
  for (size_t i = 0; this->available_ != nullptr && i < this->available_count_; i++) {
    const AvailablePackage &pkg = this->available_[i];
    if (pkg.board && !this->board_excluded_(pkg.name) && hard_listed(pkg.depends, name, std::strlen(name)) && picked(pkg.name))
      return true;
  }
  return false;
}

bool PackageManager::group_choice_(const char *group, size_t len) {
  if (std::memchr(group, '|', len) == nullptr)
    return false;
  return !each_alternative(group, len, [this](const char *alt) {
    const AvailablePackage *pkg = this->find_available_(alt);
    return pkg == nullptr || pkg->board == 0;
  });
}

bool PackageManager::group_held_(const char *group, size_t len, const char *prefer) {
  return !each_alternative(group, len, [this, prefer](const char *alt) {
    return this->find_(alt) == nullptr && !this->queued_(alt) &&
           (this->find_available_(alt) == nullptr || !this->chosen_(alt, prefer, false));
  });
}

bool PackageManager::group_open_(const char *group, size_t len, const char *prefer, bool nested) {
  const bool choice = this->group_choice_(group, len);
  bool covered = false;
  bool offered = false;
  each_alternative(group, len, [&](const char *alt) {
    covered = this->find_(alt) != nullptr || this->queued_(alt);
    const AvailablePackage *pkg = covered ? nullptr : this->find_available_(alt);
    if (pkg == nullptr)
      return !covered;
    offered = true;
    covered = (!choice || this->chosen_(alt, prefer)) &&
              (!nested ||
               each_group(pkg->depends, std::strlen(pkg->depends), [this, prefer](const char *dep, size_t dep_len, bool soft) {
                 return soft || !this->group_open_(dep, dep_len, prefer, false);
               }));
    return !covered;
  });
  return !covered && offered;
}

bool PackageManager::feature_open_(const PackageFeature &feature, const char *prefer) {
  return !each_group(feature.depends, feature.depends_len, [this, prefer](const char *group, size_t len, bool) {
    return !this->group_open_(group, len, prefer, true);
  });
}

bool PackageManager::queue_group_(const char *owner, const char *group, size_t len, const char *selection,
                                  uint16_t depth) {
  const bool choice = this->group_choice_(group, len);
  const bool held = choice && this->group_held_(group, len, selection_prefer(selection));
  bool covered = false;
  bool open = false;
  bool ok = true;
  each_alternative(group, len, [&](const char *alt) {
    if (this->find_(alt) != nullptr || this->queued_(alt)) {
      covered = true;
      return true;
    }
    const AvailablePackage *pkg = this->find_available_(alt);
    if (pkg == nullptr)
      return true;
    if (choice && !this->chosen_(alt, selection_prefer(selection), !held)) {
      open = true;
      return true;
    }
    covered = true;
    if (choice && pkg->board && this->port_holder_(pkg->name, pkg->depends) != nullptr)
      return true;
    ok = this->queue_add_(alt, depth + 1);
    return ok;
  });
  if (!ok)
    return false;
  if (!covered && open)
    return this->refuse_("%s: choose what it needs first: %.*s", owner, static_cast<int>(len), group);
  if (!covered)
    return this->refuse_("%s needs %.*s, which is not in the repositories", owner, static_cast<int>(len), group);
  return true;
}

bool PackageManager::queue_add_(const char *name, uint16_t depth) {
  if (depth >= this->queue_cap_)
    return this->refuse_("%s: dependency loop", name);
  const AvailablePackage *pkg = this->find_available_(name);
  if (pkg == nullptr)
    return this->refuse_("%s is not in the repositories", name);
  if (const char *holder = pkg->board ? this->port_holder_(pkg->name, pkg->depends) : nullptr)
    return this->refuse_("%s: not installed, %s is on the same port and only one fits it", name, holder);
  storage::RamBuffer stored;
  size_t stored_size = 0;
  const bool picked = this->choice_ != nullptr && std::strncmp(this->choice_->name, name, sizeof(this->choice_->name)) == 0;
  const char *selection =
      pkg->features != nullptr || picked ? this->selection_text_(name, stored, &stored_size) : nullptr;
  auto queue_features = [&](bool back_edges) {
    bool ok = true;
    each_feature(pkg->features, [&](const PackageFeature &feature) {
      if (!feature_active(pkg->features, feature, selection) ||
          this->feature_open_(feature, selection_prefer(selection)))
        return true;
      ok = each_group(feature.depends, feature.depends_len, [&](const char *group, size_t len, bool) {
        if (this->depends_back_(group, len, name) != back_edges)
          return true;
        return this->queue_group_(name, group, len, selection, depth);
      });
      return ok;
    });
    return ok;
  };
  if (!queue_features(false))
    return false;
  if (!each_group(pkg->depends, std::strlen(pkg->depends), [this, name, selection, depth](const char *group, size_t len, bool soft) {
        return soft || this->queue_group_(name, group, len, selection, depth);
      }))
    return false;
  if (!this->queued_(name)) {
    if (this->queue_count_ >= this->queue_cap_)
      return this->refuse_("%s: dependency loop", name);
    copy_field(this->queue_[this->queue_count_++], sizeof(this->queue_[0]), name);
  }
  return queue_features(true);
}

struct PlanList {
  char (*names)[sizeof(StoreEntry::name)]{nullptr};
  size_t count{0};
  size_t cap{0};
  bool missing{false};
  bool roots{false};
};

void PackageManager::plan_group_(const char *group, size_t len, const char *prefer, PlanList &plan, uint16_t depth) {
  const bool choice = this->group_choice_(group, len);
  bool held = choice && this->group_held_(group, len, prefer);
  if (choice && !held) {
    held = !each_alternative(group, len, [&plan](const char *alt) {
      for (size_t i = 0; i < plan.count; i++) {
        if (std::strncmp(plan.names[i], alt, sizeof(plan.names[i])) == 0)
          return false;
      }
      return true;
    });
  }
  bool covered = false;
  each_alternative(group, len, [&](const char *alt) {
    bool present = this->find_(alt) != nullptr;
    for (size_t i = 0; !present && i < plan.count; i++)
      present = std::strncmp(plan.names[i], alt, sizeof(plan.names[i])) == 0;
    if (present) {
      covered = true;
      return true;
    }
    const AvailablePackage *pkg = this->find_available_(alt);
    if (pkg == nullptr || (choice && !this->chosen_(alt, prefer, !held)))
      return true;
    covered = true;
    this->plan_add_(alt, plan, depth + 1);
    return true;
  });
  if (!covered)
    plan.missing = true;
}

void PackageManager::plan_add_(const char *name, PlanList &plan, uint16_t depth) {
  if (depth >= plan.cap)
    return;
  const AvailablePackage *pkg = this->find_available_(name);
  if (pkg == nullptr) {
    plan.missing = true;
    return;
  }
  auto plan_features = [&](bool back_edges) {
    each_feature(pkg->features, [&](const PackageFeature &feature) {
      if (feature.on && !this->feature_open_(feature, "")) {
        each_group(feature.depends, feature.depends_len, [&](const char *group, size_t len, bool) {
          if (this->depends_back_(group, len, name) == back_edges)
            this->plan_group_(group, len, "", plan, depth);
          return true;
        });
      }
      return true;
    });
  };
  plan_features(false);
  each_group(pkg->depends, std::strlen(pkg->depends), [&](const char *group, size_t len, bool soft) {
    if (!soft)
      this->plan_group_(group, len, "", plan, depth);
    return true;
  });
  bool listed = false;
  for (size_t i = 0; !listed && i < plan.count; i++)
    listed = std::strncmp(plan.names[i], name, sizeof(plan.names[i])) == 0;
  if (!listed && plan.count < plan.cap)
    copy_field(plan.names[plan.count++], sizeof(plan.names[0]), name);
  plan_features(true);
}

std::string PackageManager::plan_install(const std::string &depends, const std::string &prefer, bool *unavailable,
                                         bool roots) {
  if (unavailable != nullptr)
    *unavailable = false;
  std::string out;
  if (this->available_ == nullptr || !this->open_())
    return out;
  using PlanName = char[sizeof(StoreEntry::name)];
  RAMAllocator<PlanName> names(RAMAllocator<PlanName>::ALLOC_EXTERNAL);
  PlanList plan;
  plan.roots = roots;
  plan.cap = this->available_count_ > 0 ? this->available_count_ : 1;
  plan.names = names.allocate(plan.cap);
  if (plan.names == nullptr)
    return out;
  each_group(depends.c_str(), depends.size(), [&](const char *group, size_t len, bool) {
    this->plan_group_(group, len, prefer.c_str(), plan, 0);
    return true;
  });
  for (size_t i = 0; i < plan.count; i++) {
    if (i > 0)
      out += ',';
    out += plan.names[i];
  }
  names.deallocate(plan.names, plan.cap);
  if (unavailable != nullptr)
    *unavailable = plan.missing;
  return out;
}

bool PackageManager::queue_open_(const char *name) {
  using QueueName = char[sizeof(StoreEntry::name)];
  this->queue_cap_ = this->available_count_ > 0 ? this->available_count_ : 1;
  this->queue_ = RAMAllocator<QueueName>(RAMAllocator<QueueName>::ALLOC_EXTERNAL).allocate(this->queue_cap_);
  if (this->queue_ == nullptr)
    return this->refuse_("%s: no PSRAM for the install queue", name);
  this->clear_chain();
  this->chain_size_ = this->queue_cap_ * sizeof(QueueName);
  this->chain_ = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(this->chain_size_);
  if (this->chain_ != nullptr) {
    this->chain_[0] = '\0';
  } else {
    this->chain_size_ = 0;
  }
  return true;
}

bool PackageManager::install_selected(const std::string &name, const std::string &features, const std::string &prefer) {
  if (!this->choice_set_(name, features, prefer))
    return false;
  const bool ok = this->install_from_repo(name);
  if (!ok)
    this->choice_free_();
  return ok;
}

bool PackageManager::install_from_repo(const std::string &name) {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (this->installing_ || this->queue_count_ > 0)
    return this->refuse_("%s: not installed, %s is still being installed", name.c_str(), this->pending_name_);
  if (this->refreshing_)
    return this->refuse_("%s: not installed, the repositories are being refreshed", name.c_str());
  if (this->available_ == nullptr)
    return this->refuse_("%s: no repository index loaded, refresh first", name.c_str());
  if (name.empty() || name.size() >= sizeof(AvailablePackage::name))
    return this->refuse_("Install refused: invalid package name '%s'", name.c_str());
  if (!this->open_())
    return false;
  const AvailablePackage *core = this->find_available_(name.c_str());
  if (core != nullptr && core->core)
    return this->refuse_("%s is a corepackage: installed only by the coreinstaller", name.c_str());
  if (!this->queue_open_(name.c_str()))
    return false;
  if (!this->queue_add_(name.c_str(), 0)) {
    this->queue_end_();
    return false;
  }
  this->queue_pos_ = 0;
  this->cancel_timeout(AVAILABLE_TIMEOUT);
  return this->queue_next_();
}

bool PackageManager::download(const std::string &name, const std::string &requested) {
  this->last_error_[0] = '\0';
  const std::string folder =
      requested.empty() && this->download_folder() != nullptr ? std::string(this->download_folder()) : requested;
  if (this->installing_ || this->queue_count_ > 0)
    return this->refuse_("%s: not downloaded, %s is being installed", name.c_str(), this->pending_name_);
  if (this->refreshing_)
    return this->refuse_("%s: not downloaded, the repositories are being refreshed", name.c_str());
  if (folder.empty() || folder[0] != '/')
    return this->refuse_("%s: download refused, '%s' is not an absolute folder", name.c_str(), folder.c_str());
  const AvailablePackage *pkg = this->find_available_(name.c_str());
  if (pkg == nullptr)
    return this->refuse_("%s is not in the repositories", name.c_str());
  char rel[REL_LEN];
  storage::PathStorage *dst = this->storage_at_(folder.c_str(), rel, sizeof(rel), pkg->filename);
  const int n = snprintf(this->pending_file_, sizeof(this->pending_file_), "%s/%s", folder.c_str(), pkg->filename);
  if (dst == nullptr || n <= 0 || static_cast<size_t>(n) >= sizeof(this->pending_file_))
    return this->refuse_("%s: no storage for %s", name.c_str(), folder.c_str());
  copy_field(this->pending_name_, sizeof(this->pending_name_), name.c_str());
  StorageError err = this->download_(this->package_url_(*pkg), dst, rel, pkg->has_sha256 ? pkg->sha256 : nullptr);
  if (err != StorageError::STORAGE_ERROR_OK)
    return this->refuse_("%s: download not started: %s", name.c_str(), storage::error_to_string(err));
  this->download_only_ = true;
  this->installing_ = true;
  this->changed_();
  return true;
}

template<typename T> static void name_erase(T &names, const char *name) {
  for (size_t at = 0; at < names.size();) {
    const size_t end = names.find(',', at);
    if (names.compare(at, end - at, name) == 0) {
      names.erase(at, end + 1 - at);
      return;
    }
    at = end + 1;
  }
}

bool PackageManager::queue_next_() {
  if (this->queue_pos_ >= this->queue_count_) {
    if (this->choice_ != nullptr && this->choice_->apply)
      this->features_commit_();
    void *manual = this->manual_;
    this->manual_ = nullptr;
    this->manual_follows_ = manual != nullptr;
    this->queue_end_();
    if (manual != nullptr) {
      this->manual_ = manual;
      this->defer([this]() { this->manual_start_(); });
    }
    return true;
  }
  const char *name = this->queue_[this->queue_pos_++];
  const AvailablePackage *pkg = this->find_available_(name);
  if (pkg == nullptr) {
    this->refuse_("%s is not in the repositories", name);
    this->queue_end_();
    return false;
  }
  const uint8_t target = this->install_store_ != 0xFF ? this->install_store_ : this->default_store_;
  const bool disk_starts = pkg->file == 0 && target != 0 && !this->store_open(target) &&
                           !this->disk_driver_(name) && this->disk_starting_(target);
  if (disk_starts || (pkg->file != 0 && this->install_dir_starting_())) {
    this->queue_pos_--;
    this->queue_disk_wait_ = true;
    this->mounts_watch_();
    if (disk_starts) {
      ESP_LOGI(TAG, "%s waits until %s is open", name, this->store_path(target));
    } else {
      ESP_LOGD(TAG, "%s goes on when %s is mounted", name, this->install_dir());
    }
    this->index_flush_(AFTER_STARTS);
    this->changed_();
    return true;
  }
  const bool loaded = name_listed(this->loaded_.data(), this->loaded_.size(), name, std::strlen(name));
  if (!loaded && std::strncmp(this->ahead_for_, name, sizeof(this->ahead_for_)) != 0) {
    this->queue_pos_--;
    if (this->ahead_start_())
      return true;
    this->queue_pos_++;
  }
  if (this->chain_ != nullptr) {
    const size_t used = std::strlen(this->chain_);
    snprintf(this->chain_ + used, this->chain_size_ - used, "%s%s", used == 0 ? "" : ",", name);
  }
  std::string source;
  if (loaded) {
    source = std::string(RAMDISK_PATH) + "/" + name + ".ipk";
    name_erase(this->loaded_, name);
  } else {
    source = this->package_url_(*pkg);
  }
  this->pending_size_ = loaded ? 0 : pkg->size;
  const uint32_t kb = (pkg->size + 1023) / 1024;
  if (!this->install_(source, name, pkg->version, pkg->abi, SettingsTarget::PREFERENCES, "",
                      pkg->has_sha256 && !loaded ? pkg->sha256 : nullptr)) {
    this->queue_end_();
    return false;
  }
  char fetch[20];
  if (!loaded)
    ESP_LOGI(TAG, "%s: downloading, %" PRIu32 " KB%s", this->pending_name_, kb,
             this->restore_count_text_(fetch, sizeof(fetch), this->restore_fetched_ + 1));
  return true;
}

std::string PackageManager::package_url_(const AvailablePackage &pkg) const {
  char build[12];
  snprintf(build, sizeof(build), "/%08" PRIx32 "/", core_abi_id());
  std::string url = this->repos_[pkg.repo].url;
  url += build;
  url += pkg.filename;
  return url;
}

bool PackageManager::ahead_start_() {
  if (this->download_override_ && !this->download_folder_missing())
    return false;
  std::string plan;
  for (size_t i = this->queue_pos_; i < this->queue_count_; i++)
    plan.append(this->queue_[i]).append(",");
  if (this->restoring_ && !this->restore_early_ && this->restore_queue_ != nullptr)
    plan += this->plan_install(this->restore_queue_ + this->restore_pos_, "", nullptr, true);
  if (!this->loaded_.empty() && !each_group(plan.c_str(), plan.size(), [this](const char *group, size_t len, bool) {
        return !name_listed(this->loaded_.data(), this->loaded_.size(), group, len);
      }))
    return false;
  this->loaded_.clear();
  uint32_t biggest = 0;
  uint32_t install = 0;
  for (size_t i = 0; i < this->available_count_; i++) {
    biggest = std::max<uint32_t>(biggest, this->available_[i].size);
    install = std::max<uint32_t>(install, this->available_[i].flash + this->available_[i].psram + 2 * DATA_PAGE);
  }
  const uint32_t half = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 2;
  if (half < install || half < biggest + RAMDISK_HEADROOM + RAMDISK_ALIGN)
    return false;
  uint32_t bytes = 0;
  unsigned count = 0;
  for (uint32_t room = half - biggest - RAMDISK_HEADROOM - RAMDISK_ALIGN;; room /= 2) {
    bytes = 0;
    count = 0;
    this->ahead_.clear();
    each_group(plan.c_str(), plan.size(), [&](const char *group, size_t len, bool) {
      char name[sizeof(StoreEntry::name)];
      const size_t n = std::min<size_t>(len, sizeof(name) - 1);
      std::memcpy(name, group, n);
      name[n] = '\0';
      const AvailablePackage *pkg = n > 0 ? this->find_available_(name) : nullptr;
      if (pkg == nullptr || name_listed(this->ahead_.data(), this->ahead_.size(), name, n))
        return true;
      const uint32_t need = (pkg->size / STORE_SECTOR + 2) * STORE_SECTOR;
      if (pkg->size == 0 || need > room - bytes)
        return false;
      bytes += need;
      count++;
      this->ahead_.append(name).append(",");
      return true;
    });
    if (count < 2) {
      this->ahead_.clear();
      return false;
    }
    this->ramdisk_release_();
    if (this->ramdisk_open_(bytes + biggest) != nullptr)
      break;
  }
  copy_field(this->ahead_for_, sizeof(this->ahead_for_), this->queue_[this->queue_pos_]);
  ESP_LOGI(TAG, "Loading %u packages into PSRAM first, %" PRIu32 " KB", count, bytes / 1024);
  this->ahead_failures_ = 0;
  this->loading_ahead_ = true;
  this->installing_ = true;
  if (this->index_dirty_ != 0)
    this->index_flush_(0);
  if (!this->pack_start_())
    this->ahead_next_();
  return true;
}

static std::string git_pack_url(const char *url) {
  static const char RAW[] = "https://raw.githubusercontent.com/";
  if (std::strncmp(url, RAW, sizeof(RAW) - 1) != 0)
    return {};
  const char *owner = url + sizeof(RAW) - 1;
  const char *name = std::strchr(owner, '/');
  if (name == nullptr)
    return {};
  const char *end = std::strchr(name + 1, '/');
  const size_t len = end != nullptr ? static_cast<size_t>(end - owner) : std::strlen(owner);
  return "https://github.com/" + std::string(owner, len) + ".git/git-upload-pack";
}

bool PackageManager::pack_start_() {
  std::string url;
  std::string wants;
  uint8_t repo = 0;
  uint32_t cap = 0;
  unsigned count = 0;
  each_group(this->ahead_.data(), this->ahead_.size(), [&](const char *group, size_t len, bool) {
    char name[sizeof(StoreEntry::name)];
    const size_t n = std::min<size_t>(len, sizeof(name) - 1);
    std::memcpy(name, group, n);
    name[n] = '\0';
    const AvailablePackage *pkg = this->find_available_(name);
    if (pkg == nullptr || !pkg->has_blob || !pkg->has_sha256)
      return true;
    if (url.empty()) {
      url = git_pack_url(this->repos_[pkg->repo].url);
      repo = pkg->repo;
    }
    if (url.empty() || pkg->repo != repo)
      return true;
    char blob[2 * sizeof(pkg->blob) + 1];
    format_hex_to(blob, pkg->blob, sizeof(pkg->blob));
    wants.append("0032want ").append(blob).append("\n");
    cap = std::max<uint32_t>(cap, pkg->size);
    count++;
    return true;
  });
  if (count < 2)
    return false;
  void *mem = RAMAllocator<GitPack>(RAMAllocator<GitPack>::ALLOC_EXTERNAL).allocate(1);
  uint8_t *data = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(cap);
  if (mem == nullptr || data == nullptr) {
    if (mem != nullptr)
      RAMAllocator<GitPack>(RAMAllocator<GitPack>::ALLOC_EXTERNAL).deallocate(static_cast<GitPack *>(mem), 1);
    if (data != nullptr)
      RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(data, cap);
    return false;
  }
  this->pack_ = new (mem) GitPack();
  this->pack_->data = data;
  this->pack_->cap = cap;
  this->pack_->request = "0011command=fetch0001000fno-progress" + wants + "0009done\n0000";
  copy_field(this->pending_name_, sizeof(this->pending_name_), this->ahead_for_);
  this->changed_();
  this->http_begin_(url, &PackageManager::pack_opened_);
  return true;
}

void PackageManager::pack_opened_(bool ok) {
  if (!ok) {
    this->pack_end_(false);
    return;
  }
  this->http_reading_ = true;
  xTaskNotifyGive(this->http_worker_.get_handle());
}

void PackageManager::pack_next_() {
  if (this->pack_->objects == 0) {
    this->pack_end_(true);
    return;
  }
  this->http_reading_ = true;
  xTaskNotifyGive(this->http_worker_.get_handle());
}

PackStep PackageManager::pack_read_() {
  GitPack &p = *this->pack_;
  while (true) {
    const PackStep step = this->pack_parse_();
    if (step == PackStep::PACKAGE) {
      sha256::SHA256 sha;
      sha.init();
      sha.add(p.data, p.size);
      sha.calculate();
      sha.get_bytes(p.digest);
    }
    if (step != PackStep::MORE)
      return step;
    if (this->cancel_)
      return PackStep::FAILED;
    const int n = this->container_->read(p.in, sizeof(p.in));
    if (n <= 0)
      return PackStep::FAILED;
    p.pos = 0;
    p.len = static_cast<size_t>(n);
  }
}

PackStep PackageManager::pack_parse_() {
  static const char SECTION[] = "packfile\n";
  GitPack &p = *this->pack_;
  while (p.pos < p.len) {
    if (p.line == 0) {
      p.mark[p.mark_len++] = static_cast<char>(p.in[p.pos++]);
      if (p.mark_len < sizeof(p.mark))
        continue;
      p.mark_len = 0;
      uint8_t size[2];
      if (parse_hex(p.mark, sizeof(p.mark), size, sizeof(size)) != sizeof(p.mark))
        return PackStep::FAILED;
      p.line = static_cast<uint32_t>(size[0]) << 8 | size[1];
      if (p.line < sizeof(p.mark))
        return PackStep::FAILED;
      p.line -= sizeof(p.mark);
      p.band = 0;
      continue;
    }
    if (p.part == PACK_SECTION) {
      if (p.head_len >= sizeof(SECTION) - 1 || p.in[p.pos] != static_cast<uint8_t>(SECTION[p.head_len]))
        return PackStep::FAILED;
      p.pos++;
      p.line--;
      if (++p.head_len == sizeof(SECTION) - 1) {
        p.head_len = 0;
        p.part = PACK_HEAD;
      }
      continue;
    }
    if (p.band == 0) {
      p.band = p.in[p.pos++];
      p.line--;
      if (p.band == 0 || p.band >= PACK_BAND_ERROR)
        return PackStep::FAILED;
      continue;
    }
    size_t n = std::min<size_t>(p.line, p.len - p.pos);
    if (p.band != PACK_BAND_DATA) {
      p.pos += n;
      p.line -= n;
      continue;
    }
    if (p.part == PACK_DATA) {
      size_t out = p.size - p.have;
      const tinfl_status status = tinfl_decompress(
          &p.inflate, p.in + p.pos, &n, p.data, p.data + p.have, &out,
          TINFL_FLAG_PARSE_ZLIB_HEADER | TINFL_FLAG_HAS_MORE_INPUT | TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
      p.pos += n;
      p.line -= n;
      p.have += out;
      if (status == TINFL_STATUS_DONE && p.have == p.size) {
        p.part = PACK_OBJECT;
        p.objects--;
        return PackStep::PACKAGE;
      }
      if (status != TINFL_STATUS_NEEDS_MORE_INPUT)
        return PackStep::FAILED;
      continue;
    }
    const uint8_t byte = p.in[p.pos++];
    p.line--;
    if (p.part == PACK_HEAD) {
      p.head[p.head_len++] = byte;
      if (p.head_len < sizeof(p.head))
        continue;
      p.head_len = 0;
      p.objects = encode_uint32(p.head[8], p.head[9], p.head[10], p.head[11]);
      if (std::memcmp(p.head, "PACK", 4) != 0 || p.objects == 0)
        return PackStep::FAILED;
      p.part = PACK_OBJECT;
      continue;
    }
    if (p.head_len == 0) {
      if (((byte >> 4) & 0x07) != PACK_BLOB)
        return PackStep::FAILED;
      p.size = byte & 0x0F;
    } else if (p.head_len <= 4) {
      p.size |= static_cast<uint32_t>(byte & 0x7F) << (7 * p.head_len - 3);
    } else {
      return PackStep::FAILED;
    }
    p.head_len++;
    if ((byte & 0x80) != 0)
      continue;
    if (p.size > p.cap)
      return PackStep::FAILED;
    tinfl_init(&p.inflate);
    p.head_len = 0;
    p.have = 0;
    p.part = PACK_DATA;
  }
  return PackStep::MORE;
}

void PackageManager::pack_step_(PackStep step) {
  if (this->cancel_ || step != PackStep::PACKAGE) {
    this->pack_end_(false);
    return;
  }
  const GitPack &p = *this->pack_;
  const AvailablePackage *pkg = nullptr;
  for (size_t i = 0; pkg == nullptr && i < this->available_count_; i++) {
    const AvailablePackage &e = this->available_[i];
    if (e.has_sha256 && e.size == p.size && std::memcmp(e.sha256, p.digest, sizeof(p.digest)) == 0 &&
        name_listed(this->ahead_.data(), this->ahead_.size(), e.name, std::strlen(e.name)))
      pkg = &e;
  }
  if (pkg == nullptr) {
    this->pack_next_();
    return;
  }
  copy_field(this->pending_name_, sizeof(this->pending_name_), pkg->name);
  char fetch[20];
  ESP_LOGI(TAG, "%s: downloading, %" PRIu32 " KB%s", this->pending_name_, (pkg->size + 1023) / 1024,
           this->restore_count_text_(fetch, sizeof(fetch), this->restore_fetched_ + 1));
  char file[sizeof(StoreEntry::name) + 4];
  snprintf(file, sizeof(file), "%s.ipk", this->pending_name_);
  char rel[REL_LEN];
  storage::PathStorage *dst = this->storage_at_(RAMDISK_PATH, rel, sizeof(rel), file);
  if (dst == nullptr) {
    this->pack_written_(StorageError::STORAGE_ERROR_NOT_FOUND);
    return;
  }
  const StorageError err = storage::global_storage_worker->begin_write(dst, rel, &this->stream_, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->stream_ = storage::StreamHandle{};
      this->pack_written_(e);
      return;
    }
    const StorageError w = storage::global_storage_worker->write_chunk(
        this->stream_, this->pack_->data, this->pack_->size, [this](StorageError we) {
          if (we != StorageError::STORAGE_ERROR_OK) {
            this->pack_written_(we);
            return;
          }
          const StorageError c = storage::global_storage_worker->end_write(
              this->stream_, [this](StorageError ce) { this->pack_written_(ce); });
          this->stream_ = storage::StreamHandle{};
          if (c != StorageError::STORAGE_ERROR_OK)
            this->pack_written_(c);
        });
    if (w != StorageError::STORAGE_ERROR_OK)
      this->pack_written_(w);
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->stream_ = storage::StreamHandle{};
    this->pack_written_(err);
  }
}

void PackageManager::pack_written_(StorageError err) {
  if (this->stream_.generation != 0) {
    storage::global_storage_worker->end_write(this->stream_, [](StorageError) {});
    this->stream_ = storage::StreamHandle{};
  }
  if (err != StorageError::STORAGE_ERROR_OK) {
    ESP_LOGW(TAG, "%s: not loaded: %s", this->pending_name_, storage::error_to_string(err));
    this->pack_end_(false);
    return;
  }
  name_erase(this->ahead_, this->pending_name_);
  this->loaded_.append(this->pending_name_).append(",");
  if (this->restoring_)
    this->restore_fetched_++;
  this->changed_();
  this->pack_next_();
}

void PackageManager::pack_end_(bool ok) {
  this->http_end_();
  RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->pack_->data, this->pack_->cap);
  this->pack_->~GitPack();
  RAMAllocator<GitPack>(RAMAllocator<GitPack>::ALLOC_EXTERNAL).deallocate(this->pack_, 1);
  this->pack_ = nullptr;
  if (!ok && !this->cancel_)
    ESP_LOGW(TAG, "One request for all packages failed, the rest is loaded one by one");
  this->defer([this]() { this->ahead_next_(); });
}

void PackageManager::ahead_next_() {
  if (this->cancel_) {
    this->cancel_ = false;
    this->ahead_loaded_(StorageError::STORAGE_ERROR_NOT_READY, "cancelled");
    return;
  }
  if (this->ahead_.empty()) {
    this->changed_();
    this->loading_ahead_ = false;
    this->installing_ = false;
    this->http_end_();
    this->queue_next_();
    return;
  }
  const size_t end = this->ahead_.find(',');
  copy_field(this->pending_name_, std::min<size_t>(sizeof(this->pending_name_), end + 1), this->ahead_.c_str());
  this->ahead_.erase(0, end + 1);
  const AvailablePackage *pkg = this->find_available_(this->pending_name_);
  char file[sizeof(StoreEntry::name) + 4];
  snprintf(file, sizeof(file), "%s.ipk", this->pending_name_);
  char rel[REL_LEN];
  storage::PathStorage *dst = this->storage_at_(RAMDISK_PATH, rel, sizeof(rel), file);
  if (pkg == nullptr || dst == nullptr) {
    this->ahead_loaded_(StorageError::STORAGE_ERROR_NOT_FOUND, nullptr);
    return;
  }
  char fetch[20];
  ESP_LOGI(TAG, "%s: downloading, %" PRIu32 " KB%s", this->pending_name_, (pkg->size + 1023) / 1024,
           this->restore_count_text_(fetch, sizeof(fetch), this->restore_fetched_ + 1));
  this->changed_();
  const StorageError err =
      this->download_(this->package_url_(*pkg), dst, rel, pkg->has_sha256 ? pkg->sha256 : nullptr);
  if (err != StorageError::STORAGE_ERROR_OK)
    this->ahead_loaded_(err, nullptr);
}

void PackageManager::ahead_loaded_(StorageError err, const char *why) {
  if (err == StorageError::STORAGE_ERROR_OK) {
    this->ahead_failures_ = 0;
    this->loaded_.append(this->pending_name_).append(",");
    if (this->restoring_)
      this->restore_fetched_++;
  } else {
    this->refuse_("%s: not loaded: %s", this->pending_name_, why != nullptr ? why : storage::error_to_string(err));
    if (why != nullptr && std::strcmp(why, "cancelled") == 0) {
      this->ahead_.clear();
      this->loading_ahead_ = false;
      this->installing_ = false;
      this->http_end_();
      this->queue_end_();
      return;
    }
    if (++this->ahead_failures_ >= 2)
      this->ahead_.clear();
  }
  this->defer([this]() { this->ahead_next_(); });
}

int PackageManager::download_progress() const {
  if (!this->installing_ || this->container_ == nullptr || this->container_->content_length == 0)
    return -1;
  return static_cast<int>(static_cast<uint64_t>(this->container_->get_bytes_read()) * 100 /
                          this->container_->content_length);
}

bool PackageManager::cancel_install() {
  this->last_error_[0] = '\0';
  if (!this->installing_ && this->queue_count_ == 0)
    return this->refuse_("Nothing is being installed");
  this->queue_count_ = this->queue_pos_;
  if (this->queue_disk_wait_) {
    this->queue_end_();
    return true;
  }
  if (!this->loading_ahead_ &&
      ((this->container_ == nullptr && !this->http_worker_.is_created()) || this->dl_ == nullptr))
    return this->refuse_("%s: being written, it finishes", this->pending_name_);
  this->cancel_ = true;
  return true;
}

void PackageManager::queue_end_() {
  this->queue_count_ = 0;
  this->queue_pos_ = 0;
  this->queue_disk_wait_ = false;
  const bool follows = this->manual_follows_;
  if (follows)
    this->manual_follows_ = false;
  else if (!this->restoring_ || this->restore_early_)
    this->index_flush_(AFTER_STARTS);
  this->manual_drop_();
  this->install_store_ = 0xFF;
  if (!this->restoring_) {
    this->loaded_.clear();
    this->ahead_for_[0] = '\0';
    this->ramdisk_release_();
  }
  if (this->queue_ != nullptr) {
    using QueueName = char[sizeof(StoreEntry::name)];
    RAMAllocator<QueueName>(RAMAllocator<QueueName>::ALLOC_EXTERNAL).deallocate(this->queue_, this->queue_cap_);
    this->queue_ = nullptr;
  }
  this->choice_free_();
  this->keep_available_();
  if (!follows)
    this->changed_();
  this->on_install_end_.call();
  if (this->restoring_ && this->restore_busy_) {
    this->restore_busy_ = false;
    this->defer([this]() { this->restore_next_(); });
  }
}
#endif

static esp_err_t settings_open(const char *ns, bool write, nvs_handle_t *handle) {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  return preferences::open_namespace(ns, write, handle);
#else
  return nvs_open(ns, write ? NVS_READWRITE : NVS_READONLY, handle);
#endif
}

static const char *const RESTORE_NS = "pm_restore";
static const char *const RESTORE_KEY = "list";
static const char *const CORE_KEY = "core";
static const char *const ONLY_KEY = "only";
static const char *const ONLY_OPTIONS_KEY = "only_opts";
static const char *const FIRST_START_KEY = "first_start";
static const char *const FIRST_TRIES_KEY = "first_tries";
static const char *const SETUP_KEY = "first_setup";
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
// Its line between what runs before and after the corepackages
static const char *const SETUP_CORE = "\n-\n";
#endif
static const char *const PARKED_KEY = "parked";
static constexpr uint16_t RESTORE_FIRST = 32;

void PackageManager::restore_free_() {
  if (this->restore_list_ != nullptr)
    RAMAllocator<RestoreEntry>(RAMAllocator<RestoreEntry>::ALLOC_EXTERNAL).deallocate(this->restore_list_,
                                                                                     this->restore_cap_);
  this->restore_list_ = nullptr;
  this->restore_cap_ = 0;
  this->restore_count_ = 0;
  this->restore_marked_ = 0;
  this->restore_auto_ = AUTO_NONE;
}

static int restore_text(const char *name, uint8_t store, bool marked, bool declined, char *out, size_t size) {
  char on[6] = "";
  if (store != 0xFF)
    snprintf(on, sizeof(on), "@%u", static_cast<unsigned>(store));
  return snprintf(out, size, "%s%s%s", name, on, marked ? "!" : declined ? "~" : "");
}

void PackageManager::restore_forget_(const char *name) {
  for (size_t i = 0; i < this->restore_count_; i++) {
    if (std::strncmp(this->restore_list_[i].name, name, sizeof(RestoreName)) != 0)
      continue;
    if (this->restore_list_[i].marked)
      this->restore_marked_--;
    if (this->index_dirty_ != 0 || this->flushing_) {
      char text[sizeof(RestoreName) + 6];
      restore_text(this->restore_list_[i].name, this->restore_list_[i].store, this->restore_list_[i].marked,
                   this->restore_list_[i].declined, text, sizeof(text));
      this->restore_held_.append(text).append(",");
    }
    std::memmove(&this->restore_list_[i], &this->restore_list_[i + 1],
                 (this->restore_count_ - i - 1) * sizeof(RestoreEntry));
    this->restore_count_--;
    if (this->restore_count_ == 0)
      this->restore_free_();
    if (this->index_dirty_ == 0 && !this->flushing_)
      this->restore_save_();
    return;
  }
}

const char *PackageManager::restore_name(size_t index) const {
  return index < this->restore_count_ ? this->restore_list_[index].name : "";
}

bool PackageManager::is_corepackage(const char *name) {
  char canonical[sizeof(StoreEntry::name)];
  copy_field(canonical, sizeof(canonical), name);
  for (char *c = canonical; *c != '\0'; c++)
    *c = *c == '-' ? '_' : *c;
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->available_ != nullptr) {
    this->keep_available_();
    const AvailablePackage *p = this->find_available_(canonical);
    if (p != nullptr && p->core)
      return true;
  }
#endif
  return this->core_listed_(canonical) && !this->board_only_has_(canonical);
}

std::string PackageManager::restore_title(size_t index) {
  const char *name = this->restore_name(index);
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (const AvailablePackage *p = this->find_available_(name); p != nullptr && p->description[0] != '\0')
    return p->description;
#endif
  if (this->open_()) {
    if (const Package *pkg = this->find_(name))
      return this->title(*pkg);
  }
  std::string text = name;
  for (char &c : text)
    c = c == '_' ? ' ' : c;
  if (!text.empty())
    text[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(text[0])));
  return text;
}

void PackageManager::restore_note(const char *name, bool marked, bool declined, uint8_t store) {
  if (name[0] == '.' || std::strncmp(name, "lib_", 4) == 0 || std::strncmp(name, "comp_", 5) == 0 ||
      this->core_listed_(name))
    return;
  size_t index = 0;
  while (index < this->restore_count_ && std::strcmp(this->restore_list_[index].name, name) != 0)
    index++;
  const bool added = index == this->restore_count_;
  if (!this->restore_loading_ && this->first_install_ != FIRST_INSTALL_NONE) {
    if (store != 0)
      return;
    this->first_install_ = FIRST_INSTALL_NONE;
    this->first_install_resume_ = false;
  }
  if (added && this->restore_count_ == this->restore_cap_) {
    if (this->restore_cap_ > UINT16_MAX / 2)
      return;
    const uint16_t cap = this->restore_cap_ == 0 ? RESTORE_FIRST : static_cast<uint16_t>(this->restore_cap_ * 2);
    RAMAllocator<RestoreEntry> entries(RAMAllocator<RestoreEntry>::ALLOC_EXTERNAL);
    RestoreEntry *grown = entries.allocate(cap);
    if (grown == nullptr) {
      this->refuse_("%s: not kept in the package list, PSRAM full", name);
      return;
    }
    if (this->restore_list_ != nullptr) {
      std::memcpy(grown, this->restore_list_, this->restore_count_ * sizeof(RestoreEntry));
      entries.deallocate(this->restore_list_, this->restore_cap_);
    }
    this->restore_list_ = grown;
    this->restore_cap_ = cap;
  }
  RestoreEntry &entry = this->restore_list_[index];
  if (added) {
    snprintf(entry.name, sizeof(RestoreName), "%s", name);
    entry.marked = false;
    entry.declined = false;
    entry.store = 0xFF;
    this->restore_count_++;
  }
  const bool was_marked = entry.marked;
  const bool was_declined = entry.declined;
  const bool store_changed = store != 0xFF && entry.store != store;
  if (store_changed)
    entry.store = store;
  if (marked) {
    entry.marked = true;
    entry.declined = false;
  } else if (declined && !entry.marked) {
    entry.declined = true;
  }
  if (entry.marked && !was_marked)
    this->restore_marked_++;
  const bool changed = added || store_changed || entry.marked != was_marked || entry.declined != was_declined;
  if (!changed || this->restore_loading_)
    return;
  this->restore_save_();
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (marked) {
    this->restore_marked_ran_ = false;
    this->defer([this]() { this->restore_marked_start_(); });
  }
#endif
}

uint8_t PackageManager::restore_store_(const char *name) const {
  for (size_t i = 0; i < this->restore_count_; i++) {
    if (std::strcmp(this->restore_list_[i].name, name) == 0)
      return this->restore_list_[i].store;
  }
  return 0xFF;
}

void PackageManager::restore_save_(const std::function<void(bool)> &done) {
  const size_t text_size = this->restore_count_ > 0 || !this->restore_held_.empty()
                               ? this->restore_count_ * (sizeof(RestoreName) + 6) + 4 + this->restore_held_.size()
                               : 0;
  const size_t size = sizeof(storage::KvItem) + text_size;
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *block = bytes.allocate(size);
  if (block == nullptr) {
    if (done)
      done(false);
    return;
  }
  char *text = text_size > 0 ? reinterpret_cast<char *>(block + sizeof(storage::KvItem)) : nullptr;
  if (text != nullptr) {
    const char *head = this->restore_auto_ == AUTO_NONE                ? ""
                       : this->first_install_ == FIRST_INSTALL_LISTED  ? "*1,"
                       : this->first_install_ == FIRST_INSTALL_STARTED ? "*2,"
                                                                       : "*,";
    size_t used = static_cast<size_t>(snprintf(text, text_size, "%s%s", head, this->restore_held_.c_str()));
    for (size_t i = 0; i < this->restore_count_; i++) {
      const RestoreEntry &entry = this->restore_list_[i];
      if (i > 0)
        text[used++] = ',';
      used += static_cast<size_t>(
          restore_text(entry.name, entry.store, entry.marked, entry.declined, text + used, text_size - used));
    }
  }
  auto *item = new (block) storage::KvItem{RESTORE_KEY, text};
  if (this->kv_batch_(RESTORE_NS, item, 1, [block, size, done](StorageError err) {
        RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(block, size);
        if (done)
          done(err == StorageError::STORAGE_ERROR_OK);
      }))
    return;
  nvs_handle_t handle = 0;
  bool ok = settings_open(RESTORE_NS, true, &handle) == ESP_OK;
  if (ok) {
    if (text != nullptr) {
      ok = nvs_set_str(handle, RESTORE_KEY, text) == ESP_OK;
    } else {
      nvs_erase_key(handle, RESTORE_KEY);
    }
    ok = nvs_commit(handle) == ESP_OK && ok;
    nvs_close(handle);
  }
  bytes.deallocate(block, size);
  if (done)
    done(ok);
}

#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
bool PackageManager::busy_() const {
  return this->installing_ || this->restoring_ || this->refreshing_ || this->queue_count_ != 0 || this->core_waiting_ ||
         this->load_pkg_ != nullptr || this->core_names_ != nullptr || this->tree_buf_ != nullptr;
}

bool PackageManager::update_ready_() {
  this->last_error_[0] = '\0';
  if (this->busy_())
    return this->refuse_("Firmware update refused: the package manager is busy");
  return this->open_();
}

UpdateChain *PackageManager::update_chain_get_() {
  if (this->update_chain_ == nullptr)
    this->update_chain_ = new UpdateChain(this);
  return this->update_chain_;
}

bool PackageManager::firmware_update(const FirmwareOffer &offer) {
  return this->update_ready_() && this->update_chain_get_()->start(offer);
}

bool PackageManager::firmware_update_file(const std::string &path) {
  return this->update_ready_() && this->update_chain_get_()->start_file(path);
}

bool PackageManager::firmware_file_check(const std::string &path, UpdateChain::FileChecked &&done) {
  this->last_error_[0] = '\0';
  return this->open_() && this->update_chain_get_()->check_file(path, std::move(done));
}

void PackageManager::on_shutdown() { ota::set_update_file_handler(nullptr); }

void PackageManager::set_update_listener(UpdateChain::Listener &&listener) {
  this->update_chain_get_()->set_listener(std::move(listener));
}

void PackageManager::core_roots_(const std::function<void(const char *name, const char *selected)> &fn) {
  if (this->core_list_ == nullptr || std::strcmp(this->core_list_, CORE_NONE) == 0)
    return;
  each_group(this->core_list_, std::strlen(this->core_list_), [this, &fn](const char *group, size_t len, bool) {
    char name[sizeof(StoreEntry::name)];
    if (len == 0 || len >= sizeof(name))
      return true;
    std::memcpy(name, group, len);
    name[len] = '\0';
    const Package *pkg = this->find_(name);
    if (std::strncmp(name, "lib_", 4) == 0 || std::strncmp(name, "comp_", 5) == 0 ||
        (pkg == nullptr && this->board_only_has_(name)))
      return true;
    const char *selected = pkg != nullptr ? std::strchr(pkg->depends, ';') : nullptr;
    fn(name, selected != nullptr ? selected + 1 : "");
    return true;
  });
}

void PackageManager::restore_for_update_(const std::function<void(bool)> &done) {
  this->restore_loading_ = true;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &p = *this->packages_[i];
    if (p.used && !this->is_core_(p, 0))
      this->restore_note(p.name, (p.recovery & RECOVERY_BIT) != 0,
                         (p.recovery & (RECOVERY_BIT | CHOSEN_BIT)) == CHOSEN_BIT, p.store);
  }
  this->restore_loading_ = false;
  this->undo_first_install_ = this->first_install_;
  this->undo_restore_auto_ = this->restore_auto_;
  this->first_install_ = FIRST_INSTALL_NONE;
  if (this->restore_count_ > 0)
    this->restore_auto_ = AUTO_PENDING;
  this->restore_save_(done);
}

void PackageManager::restore_update_undo_() {
  size_t kept = 0;
  for (size_t i = 0; i < this->restore_count_; i++) {
    const RestoreEntry entry = this->restore_list_[i];
    if (this->find_(entry.name) == nullptr) {
      this->restore_list_[kept++] = entry;
    } else if (entry.marked) {
      this->restore_marked_--;
    }
  }
  this->restore_count_ = static_cast<uint16_t>(kept);
  this->first_install_ = this->undo_first_install_;
  this->restore_auto_ = this->undo_restore_auto_;
  if (kept == 0)
    this->restore_free_();
  this->restore_save_();
  this->first_start_drop_();
}

bool PackageManager::first_start_note_(const FirstStartNote &note, const std::string &names) {
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  const size_t size = sizeof(note) + names.size() + 1;
  uint8_t *block = names.size() <= CORE_NAMES_MAX ? bytes.allocate(size) : nullptr;
  if (block == nullptr)
    return false;
  std::memcpy(block, &note, sizeof(note));
  std::memcpy(block + sizeof(note), names.c_str(), names.size() + 1);
  nvs_handle_t handle = 0;
  bool ok = settings_open(RESTORE_NS, true, &handle) == ESP_OK;
  if (ok) {
    nvs_erase_key(handle, FIRST_TRIES_KEY);
    ok = nvs_set_blob(handle, FIRST_START_KEY, block, size) == ESP_OK;
    ok = nvs_commit(handle) == ESP_OK && ok;
    nvs_close(handle);
  }
  bytes.deallocate(block, size);
  return ok;
}

bool PackageManager::setup_save_(const char *text, size_t size) {
  nvs_handle_t handle = 0;
  if (size == 0)
    return true;
  if (settings_open(RESTORE_NS, true, &handle) != ESP_OK)
    return false;
  const bool ok = nvs_set_blob(handle, SETUP_KEY, text, size) == ESP_OK && nvs_commit(handle) == ESP_OK;
  nvs_close(handle);
  return ok;
}

void PackageManager::setup_load_(bool from_start) {
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, false, &handle) != ESP_OK)
    return;
  size_t length = 0;
  if (nvs_get_blob(handle, SETUP_KEY, nullptr, &length) == ESP_OK && length != 0) {
    this->setup_text_.resize(length);
    if (nvs_get_blob(handle, SETUP_KEY, this->setup_text_.data(), &length) != ESP_OK)
      this->setup_text_.clear();
  }
  nvs_close(handle);
  const size_t core = this->setup_text_.find(SETUP_CORE);
  this->setup_pos_ = from_start || core == PendingText::npos ? 0 : core + std::strlen(SETUP_CORE);
}

bool PackageManager::setup_ready_(const std::string &name) const {
  if (this->core_waiting_)
    return this->first_step_ == FirstStartStep::SETUP;
  if (!this->boot_settled_ || safe_mode_active() || this->busy_())
    return false;
  for (const FileStore *disk : this->disks_) {
    if (disk != nullptr && disk->busy())
      return false;
  }
#ifdef USE_NETWORK
  if (name == "package_repo_add" || name == "package_restore")
    return network::is_connected();
#endif
  return true;
}

PackageManager::SetupResult PackageManager::setup_result_(const std::string &name, std::string_view args,
                                                          std::string &value) {
  const bool create = name == "package_disk_create";
  if (!create && name != "package_restore")
    return SetupResult::NO_WAIT;
  JsonDocument document = json::parse_json(reinterpret_cast<const uint8_t *>(args.data()), args.size());
  value = document[create ? "path" : "names"] | "";
  if (create) {
    for (const FileStore *disk : this->disks_) {
      if (disk != nullptr && value == disk->path())
        return disk->is_open() ? SetupResult::DONE : SetupResult::LEFT_OVER;
    }
    return SetupResult::MISSING;
  }
  const bool all = each_group(value.c_str(), value.size(), [this](const char *group, size_t len, bool) {
    return this->find_(std::string(group, len).c_str()) != nullptr;
  });
  return all ? SetupResult::DONE : SetupResult::MISSING;
}

void PackageManager::setup_next_() {
  if (this->setup_text_.empty() || this->setup_state_ != SetupState::IDLE)
    return;
  while (this->setup_pos_ < this->setup_text_.size()) {
    const size_t end = std::min(this->setup_text_.find('\n', this->setup_pos_), this->setup_text_.size());
    const std::string_view line(this->setup_text_.data() + this->setup_pos_, end - this->setup_pos_);
    const size_t tab = std::min(line.find('\t'), line.size());
    const std::string name(line.substr(0, tab));
    const std::string_view args = line.substr(std::min(tab + 1, line.size()));
    if (!this->setup_ready_(name)) {
      this->setup_rest_();
      return;
    }
    if (name == "-") {
      this->setup_pos_ = end + 1;
      if (this->first_step_ == FirstStartStep::SETUP) {
        this->first_start_next_(true);
        return;
      }
      continue;
    }
    if (name == "improv") {
      this->setup_pos_ = end + 1;
#ifdef USE_IMPROV_SERIAL
      std::vector<uint8_t> frame(args.size() / 2);
      if (improv_serial::global_improv_serial_component != nullptr &&
          parse_hex(args.data(), args.size(), frame.data(), frame.size()) != 0)
        improv_serial::global_improv_serial_component->take_frame(frame.data(), frame.size());
#endif
      continue;
    }
    std::string value;
    const SetupResult result = this->setup_result_(name, args, value);
    if (result == SetupResult::DONE) {
      this->setup_pos_ = end + 1;
      this->setup_wait_ = SetupWait::NONE;
      continue;
    }
    if (this->setup_wait_ != SetupWait::NONE) {
      this->setup_rest_();
      return;
    }
    if (result != SetupResult::NO_WAIT)
      this->setup_wait_ = name == "package_restore" ? SetupWait::NETWORK : SetupWait::STORAGE;
    this->setup_state_ = SetupState::CALLING;
    if (result == SetupResult::LEFT_OVER)
      this->disk_forget(value);
    global_commands.call(name.c_str(), args.data(), args.size(), &PackageManager::setup_answer_, this);
    if (this->setup_state_ != SetupState::ANSWERED) {
      this->setup_state_ = SetupState::WAITING;
      return;
    }
    this->setup_state_ = SetupState::IDLE;
  }
  if (this->first_step_ == FirstStartStep::SETUP) {
    this->first_start_next_(true);
  } else if (this->setup_ready_("")) {
    this->setup_end_();
  }
}

void PackageManager::setup_event_(SetupWait what) {
  if (this->setup_wait_ == what)
    this->setup_wait_ = SetupWait::NONE;
  this->setup_next_();
}

void PackageManager::setup_answer_(void *context, bool success, const char *error, const uint8_t *, size_t) {
  auto *self = static_cast<PackageManager *>(context);
  const PendingText &text = self->setup_text_;
  const size_t end = std::min(text.find('\n', self->setup_pos_), text.size());
  const std::string name(text.data() + self->setup_pos_, std::min(text.find('\t', self->setup_pos_), end) - self->setup_pos_);
  if (success) {
    ESP_LOGI(TAG, "Setup: %s done", name.c_str());
  } else {
    ESP_LOGW(TAG, "Setup: %s: %s", name.c_str(), error);
  }
  // These two stay until setup_result_() sees what they made
  if (name != "package_disk_create" && name != "package_restore")
    self->setup_pos_ = end + 1;
  if (self->setup_state_ == SetupState::CALLING) {
    self->setup_state_ = SetupState::ANSWERED;
    return;
  }
  self->setup_state_ = SetupState::IDLE;
  self->setup_next_();
}

void PackageManager::setup_rest_() {
  if (this->core_waiting_ || this->setup_pos_ == 0 || this->setup_pos_ >= this->setup_text_.size())
    return;
  this->setup_text_.erase(0, this->setup_pos_);
  this->setup_pos_ = 0;
  this->setup_store_();
}

void PackageManager::setup_store_() {
  const size_t text_size = this->setup_text_.size();
  const size_t size = sizeof(storage::KvItem) + text_size;
  uint8_t *block = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(size);
  if (block == nullptr)
    return;
  char *data = text_size == 0 ? nullptr : reinterpret_cast<char *>(block + sizeof(storage::KvItem));
  if (data != nullptr)
    std::memcpy(data, this->setup_text_.data(), text_size);
  auto *item = new (block) storage::KvItem{SETUP_KEY, data, storage::KV_BLOB, text_size};
  auto release = [block, size](StorageError) {
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(block, size);
  };
  if (!this->kv_batch_(RESTORE_NS, item, 1, release))
    release(StorageError::STORAGE_ERROR_OK);
}

void PackageManager::setup_end_() {
  this->setup_text_ = PendingText();
  this->setup_pos_ = 0;
  this->setup_store_();
  this->bundle_release();
  bool source = false;
  for (size_t i = 0; this->repos_ != nullptr && i < REPO_MAX; i++)
    source = source || (this->repos_[i].used && this->repos_[i].enabled);
  if (!source || this->restore_count_ == 0 || this->first_install_ == FIRST_INSTALL_NONE)
    return;
  this->first_install_ = FIRST_INSTALL_STARTED;
  this->first_install_resume_ = true;
  this->restore_auto_ = AUTO_PENDING;
  this->restore_save_();
  this->restore_marked_start_();
}
#endif

void PackageManager::restore_load_() {
  if (this->restore_loaded_)
    return;
  this->restore_loaded_ = true;
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, false, &handle) != ESP_OK)
    return;
  size_t length = 0;
  if (nvs_get_str(handle, RESTORE_KEY, nullptr, &length) == ESP_OK && length > 1) {
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    char *text = chars.allocate(length);
    if (text != nullptr) {
      if (nvs_get_str(handle, RESTORE_KEY, text, &length) == ESP_OK) {
        this->restore_loading_ = true;
        const bool noted = this->restore_count_ > 0;
        for (char *name = text; name != nullptr && *name != '\0';) {
          char *comma = std::strchr(name, ',');
          if (comma != nullptr)
            *comma++ = '\0';
          const size_t name_len = std::strlen(name);
          const bool marked = name_len > 0 && name[name_len - 1] == '!';
          const bool declined = name_len > 0 && name[name_len - 1] == '~';
          if (marked || declined)
            name[name_len - 1] = '\0';
          uint8_t store = 0xFF;
          if (char *at = std::strchr(name, '@')) {
            *at = '\0';
            const unsigned long value = std::strtoul(at + 1, nullptr, 10);
            if (value <= DISK_MAX)
              store = static_cast<uint8_t>(value);
          }
          if (name[0] == '*') {
            this->restore_auto_ = AUTO_PENDING;
            if (!noted && (name[1] == '1' || name[1] == '2'))
              this->first_install_ = name[1] == '1' ? FIRST_INSTALL_LISTED : FIRST_INSTALL_STARTED;
          } else {
            this->restore_note(name, marked, declined, store);
          }
          name = comma;
        }
        this->restore_loading_ = false;
        if (this->restore_count_ == 0) {
          this->restore_auto_ = AUTO_NONE;
          this->first_install_ = FIRST_INSTALL_NONE;
        }
        this->first_install_resume_ = this->first_install_ == FIRST_INSTALL_STARTED;
      }
      chars.deallocate(text, length);
    }
  }
  nvs_close(handle);
}

static const char *const MOUNTS_KEY = "mounts";

void PackageManager::mounts_load_() {
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, false, &handle) != ESP_OK)
    return;
  size_t length = 0;
  if (nvs_get_str(handle, MOUNTS_KEY, nullptr, &length) == ESP_OK && length > 1) {
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    char *text = chars.allocate(length);
    if (text != nullptr && nvs_get_str(handle, MOUNTS_KEY, text, &length) == ESP_OK) {
      this->mounts_ = text;
      this->mounts_cap_ = length;
    } else if (text != nullptr) {
      chars.deallocate(text, length);
    }
  }
  nvs_close(handle);
}

void PackageManager::mounts_save_() {
  const size_t text_size = std::strlen(this->mounts_) + 1;
  const size_t size = sizeof(storage::KvItem) + text_size;
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *block = bytes.allocate(size);
  if (block == nullptr)
    return;
  char *text = reinterpret_cast<char *>(block + sizeof(storage::KvItem));
  std::memcpy(text, this->mounts_, text_size);
  auto *item = new (block) storage::KvItem{MOUNTS_KEY, text};
  if (this->kv_batch_(RESTORE_NS, item, 1, [block, size](StorageError) {
        RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(block, size);
      }))
    return;
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, true, &handle) == ESP_OK) {
    nvs_set_str(handle, MOUNTS_KEY, text);
    nvs_commit(handle);
    nvs_close(handle);
  }
  bytes.deallocate(block, size);
}

void PackageManager::mounts_note_(storage::Storage *storage) {
  const storage::StorageType type = storage->get_storage_type();
  if (this->packages_ == nullptr ||
      (type != storage::StorageType::STORAGE_TYPE_FILESYSTEM && type != storage::StorageType::STORAGE_TYPE_NETWORK))
    return;
  const char *mount = static_cast<storage::PathStorage *>(storage)->get_mount_path();
  if (mount == nullptr || mount[0] != '/')
    return;
  const char *owner = nullptr;
  for (size_t i = 0; i < this->package_count_ && owner == nullptr; i++) {
    const Package &pkg = *this->packages_[i];
    if (!pkg.used)
      continue;
    for (uint16_t j = 0; j < pkg.registration_count; j++) {
      if (pkg.registrations[j].first == storage) {
        owner = pkg.name;
        break;
      }
    }
  }
  if (owner == nullptr)
    return;
  const size_t mount_len = std::strlen(mount);
  const size_t owner_len = std::strlen(owner);
  const size_t old_len = this->mounts_ != nullptr ? std::strlen(this->mounts_) : 0;
  const size_t cap = old_len + mount_len + owner_len + 3;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  char *text = chars.allocate(cap);
  if (text == nullptr)
    return;
  size_t used = 0;
  bool same = false;
  for (const char *p = this->mounts_; p != nullptr && *p != '\0';) {
    const char *end = std::strchr(p, ',');
    const size_t len = end != nullptr ? static_cast<size_t>(end - p) : std::strlen(p);
    const char *eq = static_cast<const char *>(std::memchr(p, '=', len));
    if (eq != nullptr && static_cast<size_t>(eq - p) == mount_len && std::strncmp(p, mount, mount_len) == 0) {
      same = len - mount_len - 1 == owner_len && std::strncmp(eq + 1, owner, owner_len) == 0;
    } else if (len > 0) {
      if (used > 0)
        text[used++] = ',';
      std::memcpy(text + used, p, len);
      used += len;
    }
    p = end != nullptr ? end + 1 : p + len;
  }
  if (same) {
    chars.deallocate(text, cap);
    return;
  }
  snprintf(text + used, cap - used, "%s%s=%s", used > 0 ? "," : "", mount, owner);
  if (this->mounts_ != nullptr)
    chars.deallocate(this->mounts_, this->mounts_cap_);
  this->mounts_ = text;
  this->mounts_cap_ = cap;
  ESP_LOGI(TAG, "%s is provided by %s", mount, owner);
  this->mounts_save_();
}

bool PackageManager::mount_provider_(const char *path, char *out, size_t out_size) const {
  size_t best = 0;
  for (const char *p = this->mounts_; p != nullptr && *p != '\0';) {
    const char *end = std::strchr(p, ',');
    const size_t len = end != nullptr ? static_cast<size_t>(end - p) : std::strlen(p);
    const char *eq = static_cast<const char *>(std::memchr(p, '=', len));
    if (eq != nullptr) {
      const size_t mount_len = static_cast<size_t>(eq - p);
      if (mount_len > best && std::strncmp(path, p, mount_len) == 0 &&
          (path[mount_len] == '/' || path[mount_len] == '\0')) {
        best = mount_len;
        snprintf(out, out_size, "%.*s", static_cast<int>(len - mount_len - 1), eq + 1);
      }
    }
    p = end != nullptr ? end + 1 : p + len;
  }
  return best > 0;
}

bool PackageManager::download_folder_missing() const {
  const char *folder = this->download_folder();
  const char *rel = nullptr;
  return folder == nullptr || storage::global_storage_registry == nullptr ||
         storage::global_storage_registry->resolve_path(folder, &rel) == nullptr;
}

bool PackageManager::set_auto_restore(bool enabled) {
  this->auto_restore_ = enabled;
  uint8_t saved = enabled ? 1 : 0;
  this->early_pref_(EARLY_AUTO_RESTORE);
  this->auto_restore_pref_.save(&saved);
  ESP_LOGI(TAG, "Automatic restore after a flash: %s", enabled ? "on" : "off");
  this->changed_();
  return true;
}

bool PackageManager::set_download_override(bool enabled, bool keep) {
  this->download_override_ = enabled;
  this->download_keep_ = keep;
  SavedDownload saved{static_cast<uint8_t>(enabled), static_cast<uint8_t>(keep)};
  this->early_pref_(EARLY_DOWNLOAD);
  this->download_pref_.save(&saved);
  ESP_LOGI(TAG, "Downloads: %s", enabled ? (keep ? "download folder, files kept" : "download folder, files removed")
                                         : "RAM disk");
  this->changed_();
  return true;
}

const char *PackageManager::download_dir_(uint32_t size) {
  if (this->download_override_ && !this->download_folder_missing()) {
    this->download_temp_ = !this->download_keep_;
    return this->download_folder();
  }
  this->download_temp_ = true;
  const char *path = this->ramdisk_open_(size);
  if (path != nullptr || storage::global_storage_registry == nullptr)
    return path;
  const char *found = nullptr;
  storage::global_storage_registry->for_each_filesystem(
      [](storage::FilesystemStorage *fs, void *ctx) {
        auto *out = static_cast<const char **>(ctx);
        if (*out == nullptr && fs->mount_settled() && fs->get_mount_path() != nullptr)
          *out = fs->get_mount_path();
      },
      &found);
  return found;
}

const char *PackageManager::ramdisk_open_(uint32_t size) {
#ifdef USE_BINARY_STORAGE_PSRAM
  if (this->ramdisk_fs_ == nullptr) {
    void *dev_mem = RAMAllocator<binary_storage::PsramDisk>(RAMAllocator<binary_storage::PsramDisk>::ALLOC_EXTERNAL)
                        .allocate(1);
    void *fs_mem =
        RAMAllocator<binary_storage::LittleFSMount>(RAMAllocator<binary_storage::LittleFSMount>::ALLOC_EXTERNAL)
            .allocate(1);
    if (dev_mem == nullptr || fs_mem == nullptr) {
      if (dev_mem != nullptr)
        RAMAllocator<binary_storage::PsramDisk>(RAMAllocator<binary_storage::PsramDisk>::ALLOC_EXTERNAL)
            .deallocate(static_cast<binary_storage::PsramDisk *>(dev_mem), 1);
      if (fs_mem != nullptr)
        RAMAllocator<binary_storage::LittleFSMount>(RAMAllocator<binary_storage::LittleFSMount>::ALLOC_EXTERNAL)
            .deallocate(static_cast<binary_storage::LittleFSMount *>(fs_mem), 1);
      ESP_LOGE(TAG, "No PSRAM for the download RAM disk");
      return nullptr;
    }
    uint32_t biggest = size;
    for (size_t i = 0; this->available_ != nullptr && i < this->available_count_; i++)
      biggest = std::max<uint32_t>(biggest, this->available_[i].size);
    const uint32_t bytes = (biggest + RAMDISK_HEADROOM + RAMDISK_ALIGN - 1) / RAMDISK_ALIGN * RAMDISK_ALIGN;
    ESP_LOGI(TAG, "Download RAM disk: %" PRIu32 " KB (biggest package %" PRIu32 " KB)", bytes / 1024, biggest / 1024);
    auto *dev = new (dev_mem) binary_storage::PsramDisk();
    dev->set_capacity(bytes);
    dev->set_raw_enabled(false);
    auto *fs = new (fs_mem) binary_storage::LittleFSMount();
    fs->set_storage_device(dev);
    fs->set_mount_path(RAMDISK_PATH);
    this->ramdisk_dev_ = dev;
    this->ramdisk_fs_ = fs;
    fs->setup();
    if (fs->is_failed() || fs->mount() != storage::StorageError::STORAGE_ERROR_OK) {
      ESP_LOGE(TAG, "Download RAM disk not mounted");
      this->ramdisk_release_();
      return nullptr;
    }
  }
  storage::StorageInfo info{};
  if (this->ramdisk_fs_->get_info(&info) != storage::StorageError::STORAGE_ERROR_OK || info.free_bytes < size) {
    ESP_LOGE(TAG, "%" PRIu32 " bytes do not fit the download RAM disk (%" PRIu64 " free)", size, info.free_bytes);
    this->ramdisk_release_();
    return nullptr;
  }
  return RAMDISK_PATH;
#else
  return nullptr;
#endif
}

void PackageManager::ramdisk_release_() {
#ifdef USE_BINARY_STORAGE_PSRAM
  if (this->ramdisk_fs_ == nullptr || this->bundle_hold_)
    return;
  binary_storage::LittleFSMount *fs = this->ramdisk_fs_;
  binary_storage::PsramDisk *dev = this->ramdisk_dev_;
  this->ramdisk_fs_ = nullptr;
  this->ramdisk_dev_ = nullptr;
  fs->unmount();
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->unregister_storage(fs);
  fs->~LittleFSMount();
  RAMAllocator<binary_storage::LittleFSMount>(RAMAllocator<binary_storage::LittleFSMount>::ALLOC_EXTERNAL)
      .deallocate(fs, 1);
  dev->fs_release();
  dev->~PsramDisk();
  RAMAllocator<binary_storage::PsramDisk>(RAMAllocator<binary_storage::PsramDisk>::ALLOC_EXTERNAL).deallocate(dev, 1);
#endif
}

void PackageManager::restore_first_() {
  this->restore_internal_ = 0;
  this->restore_disk_ = 0;
  if (storage::global_storage_registry == nullptr || this->restore_queue_ == nullptr)
    return;
  const uint8_t store = this->default_store_;
  const char *disk_path = store != 0 && store <= DISK_MAX && this->disks_[store - 1] != nullptr && !this->store_open(store)
                              ? this->disks_[store - 1]->path()
                              : nullptr;
  const char *download = this->download_override_ ? this->download_folder() : nullptr;
  const char *paths[3] = {disk_path, download, this->install_dir()};
  std::string providers;
  char name[sizeof(StoreEntry::name)];
  bool download_missing = false;
  for (const char *path : paths) {
    const char *rel = nullptr;
    if (path == nullptr || storage::global_storage_registry->resolve_path(path, &rel) != nullptr)
      continue;
    if (path == download)
      download_missing = true;
    if (!this->mount_provider_(path, name, sizeof(name)) || this->find_(name) != nullptr)
      continue;
    if (!providers.empty())
      providers += ',';
    providers += name;
  }
  if (providers.empty())
    return;
  const std::string first = this->plan_install(providers.c_str(), "", nullptr);
  if (first.empty())
    return;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  const size_t len = first.size() + 1 + this->restore_queue_len_;
  char *queue = chars.allocate(len);
  if (queue == nullptr)
    return;
  size_t used = static_cast<size_t>(snprintf(queue, len, "%s", first.c_str()));
  uint16_t count = 1;
  for (char c : first)
    count += c == ',' ? 1 : 0;
  for (const char *p = this->restore_queue_; *p != '\0';) {
    const char *end = std::strchr(p, ',');
    const size_t n = end != nullptr ? static_cast<size_t>(end - p) : std::strlen(p);
    bool listed = false;
    for (const char *f = first.c_str(); *f != '\0' && !listed;) {
      const char *f_end = std::strchr(f, ',');
      const size_t f_n = f_end != nullptr ? static_cast<size_t>(f_end - f) : std::strlen(f);
      listed = f_n == n && std::strncmp(f, p, n) == 0;
      f = f_end != nullptr ? f_end + 1 : f + f_n;
    }
    if (!listed && n > 0)
      used += static_cast<size_t>(snprintf(queue + used, len - used, ",%.*s", static_cast<int>(n), p));
    p = end != nullptr ? end + 1 : p + n;
  }
  chars.deallocate(this->restore_queue_, this->restore_queue_len_);
  this->restore_queue_ = queue;
  this->restore_queue_len_ = len;
  this->restore_internal_ = count;
  this->restore_disk_ = disk_path != nullptr ? 1 : 0;
  ESP_LOGI(TAG, "Installing first, internal, for %s%s%s: %s", disk_path != nullptr ? disk_path : "",
           disk_path != nullptr && download_missing ? " and " : "", download_missing ? download : "", first.c_str());
}

void PackageManager::restore_seen() {
  this->restore_failed_ = 0;
  if (this->restore_count_ == 0 && !this->restoring_)
    this->first_install_ = FIRST_INSTALL_NONE;
}

void PackageManager::restore_dismiss() {
  this->first_install_ = FIRST_INSTALL_NONE;
  this->first_install_resume_ = false;
  this->restore_failed_ = 0;
  this->restore_free_();
  this->restore_save_();
  this->changed_();
}

bool PackageManager::selected_(const char *name) const {
  for (size_t i = 0; i < this->restore_count_; i++) {
    if (std::strncmp(this->restore_list_[i].name, name, sizeof(RestoreName)) == 0)
      return true;
  }
  const size_t name_len = std::strlen(name);
  for (const char *at = this->restoring_ ? this->restore_queue_ : nullptr; at != nullptr && *at != '\0';) {
    const char *comma = std::strchr(at, ',');
    const size_t len = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
    if (len == name_len && std::strncmp(at, name, len) == 0)
      return true;
    at = comma != nullptr ? comma + 1 : nullptr;
  }
#ifdef USE_PACKAGE_MANAGER_HTTP
  for (size_t i = this->queue_pos_; this->queue_ != nullptr && i < this->queue_count_; i++) {
    if (std::strncmp(this->queue_[i], name, sizeof(this->queue_[i])) == 0)
      return true;
  }
#endif
  return false;
}

bool PackageManager::restore_by_itself_() const {
  const bool wanted = this->first_install_ == FIRST_INSTALL_NONE ? this->auto_restore_ : this->first_install_resume_;
  return wanted && this->restore_auto_ == AUTO_PENDING && !safe_mode_active();
}

bool PackageManager::restore_pending() const {
#ifdef USE_PACKAGE_MANAGER_HTTP
  return this->restoring_ || this->restore_by_itself_();
#else
  return this->restoring_;
#endif
}

static size_t list_name(const char *text, size_t len, char *name, size_t size, bool *marked, bool *declined) {
  while (len > 0 && *text == ' ') {
    text++;
    len--;
  }
  while (len > 0 && text[len - 1] == ' ')
    len--;
  *marked = len > 0 && text[len - 1] == '!';
  *declined = len > 0 && text[len - 1] == '~';
  if (*marked || *declined)
    len--;
  if (len >= size)
    return SIZE_MAX;
  std::memcpy(name, text, len);
  name[len] = '\0';
  for (char *c = name; *c != '\0'; c++)
    *c = *c == '-' ? '_' : *c;
  return len;
}

bool PackageManager::restore_set_(const char *names, size_t len) {
  if (this->restoring_)
    return this->refuse_("Package list not taken: a restore is running");
  if (!this->open_())
    return false;
  char name[sizeof(RestoreName)];
  bool marked = false;
  bool declined = false;
  for (size_t start = 0, i = 0; i <= len; i++) {
    if (i < len && names[i] != ',')
      continue;
    const size_t n = list_name(names + start, i - start, name, sizeof(name), &marked, &declined);
    start = i + 1;
    if (n == SIZE_MAX)
      return this->refuse_("Package list not taken: a name has more than %u characters",
                           static_cast<unsigned>(sizeof(RestoreName) - 1));
  }
  this->restore_load_();
  const bool first = this->core_waiting_ && (this->first_install_ != FIRST_INSTALL_NONE || this->restore_count_ == 0);
  this->restore_free_();
  this->restore_marked_ran_ = false;
  this->restore_loading_ = true;
  for (size_t start = 0, i = 0; i <= len; i++) {
    if (i < len && names[i] != ',')
      continue;
    const size_t n = list_name(names + start, i - start, name, sizeof(name), &marked, &declined);
    start = i + 1;
    if (n == 0 || name[0] == '*' || this->find_(name) != nullptr)
      continue;
    this->restore_note(name, marked, declined);
  }
  this->restore_loading_ = false;
  this->restore_auto_ = this->restore_count_ > 0 ? AUTO_PENDING : AUTO_NONE;
  this->first_install_ = first && this->restore_count_ > 0 ? FIRST_INSTALL_LISTED : FIRST_INSTALL_NONE;
  this->first_install_resume_ = false;
  this->restore_failed_ = 0;
  this->restore_save_();
  this->changed_();
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->restore_auto_ != AUTO_NONE)
    this->defer([this]() { this->restore_marked_start_(); });
#endif
  return true;
}

bool PackageManager::set_defaults(const std::string &names, bool override) {
  this->last_error_[0] = '\0';
  this->restore_load_();
  if (!override && this->restore_count_ > 0)
    return this->refuse_("Default packages not taken: the saved list holds %u names",
                         static_cast<unsigned>(this->restore_count_));
  return this->restore_set_(names.c_str(), names.size());
}

bool PackageManager::core_select(const std::string &names, uint32_t files) {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (names.empty() || names.size() > CORE_NAMES_MAX)
    return this->refuse_("Corepackages not taken: %s", names.empty() ? "no names" : "list too long");
  if (this->core_names_ != nullptr || this->installing_ || this->restoring_
#ifdef USE_PACKAGE_MANAGER_HTTP
      || this->queue_count_ != 0
#endif
  )
    return this->refuse_("Corepackages not taken: an install, restore or corepackage queue is running");
  if (names == CORE_NONE) {
    nvs_handle_t handle = 0;
    if (settings_open(RESTORE_NS, true, &handle) != ESP_OK)
      return this->refuse_("Corepackages not taken: settings not writable");
    const esp_err_t err = nvs_set_str(handle, CORE_KEY, CORE_NONE);
    if (err == ESP_OK)
      nvs_commit(handle);
    nvs_close(handle);
    if (err != ESP_OK)
      return this->refuse_("Corepackages not taken: settings not writable");
    this->core_list_set_(CORE_NONE);
    core_mark_set(true);
    this->core_marked_ = true;
    if (this->first_note_.magic != 0)
      this->first_start_drop_();
    ESP_LOGI(TAG, "Corepackages: none for this board");
    this->changed_();
    return true;
  }
  char name[sizeof(RestoreName)];
  bool marked = false;
  bool declined = false;
  for (size_t start = 0, i = 0; i <= names.size(); i++) {
    if (i < names.size() && names[i] != ',')
      continue;
    const size_t n = list_name(names.c_str() + start, i - start, name, sizeof(name), &marked, &declined);
    start = i + 1;
    if (n == SIZE_MAX)
      return this->refuse_("Corepackages not taken: a name is too long");
  }
  if (this->ramdisk_open_(files) == nullptr)
    return this->refuse_("Corepackages not taken: no RAM disk for %" PRIu32 " bytes", files);
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  this->core_names_ = chars.allocate(names.size() + 1);
  this->core_len_ = names.size();
  this->core_pos_ = 0;
  this->put_buf_ = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(PUT_CHUNK_MAX);
  if (this->core_names_ == nullptr || this->put_buf_ == nullptr) {
    this->core_end_(false);
    return this->refuse_("Corepackages not taken: no PSRAM for the queue");
  }
  std::memcpy(this->core_names_, names.c_str(), names.size() + 1);
  const size_t size = sizeof(storage::KvItem) + names.size() + 1;
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *block = bytes.allocate(size);
  if (block == nullptr) {
    this->core_end_(false);
    return this->refuse_("Corepackages not taken: no PSRAM");
  }
  char *text = reinterpret_cast<char *>(block + sizeof(storage::KvItem));
  std::memcpy(text, names.c_str(), names.size() + 1);
  auto *item = new (block) storage::KvItem{CORE_KEY, text};
  if (!this->kv_batch_(RESTORE_NS, item, 1, [block, size](StorageError) {
        RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(block, size);
      })) {
    nvs_handle_t handle = 0;
    if (settings_open(RESTORE_NS, true, &handle) == ESP_OK) {
      nvs_set_str(handle, CORE_KEY, text);
      nvs_commit(handle);
      nvs_close(handle);
    }
    bytes.deallocate(block, size);
  }
  this->core_list_set_(names.c_str());
  ESP_LOGI(TAG, "Corepackages: %s (%" PRIu32 " bytes)", names.c_str(), files);
  this->changed_();
  return true;
}

void PackageManager::core_list_set_(const char *names) {
  this->core_dirty_ = true;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  if (this->core_list_ != nullptr)
    chars.deallocate(this->core_list_, this->core_list_size_);
  this->core_list_ = nullptr;
  this->core_list_size_ = 0;
  const size_t size = std::strlen(names) + 1;
  if (size < 2)
    return;
  this->core_list_ = chars.allocate(size);
  if (this->core_list_ == nullptr)
    return;
  std::memcpy(this->core_list_, names, size);
  this->core_list_size_ = size;
}

void PackageManager::core_list_load_() {
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, false, &handle) != ESP_OK)
    return;
  size_t length = 0;
  if (nvs_get_str(handle, CORE_KEY, nullptr, &length) == ESP_OK && length > 1 && length <= CORE_NAMES_MAX + 1) {
    RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
    char *text = chars.allocate(length);
    if (text != nullptr && nvs_get_str(handle, CORE_KEY, text, &length) == ESP_OK) {
      this->core_list_ = text;
      this->core_list_size_ = length;
    } else if (text != nullptr) {
      chars.deallocate(text, length);
    }
  }
  length = 0;
  if (nvs_get_str(handle, ONLY_KEY, nullptr, &length) == ESP_OK && length > 1 && length <= CORE_NAMES_MAX + 1) {
    this->board_only_.resize(length);
    if (nvs_get_str(handle, ONLY_KEY, this->board_only_.data(), &length) != ESP_OK)
      length = 1;
    this->board_only_.resize(length - 1);
  }
  PendingText kept;
  length = 0;
  if (nvs_get_str(handle, ONLY_OPTIONS_KEY, nullptr, &length) == ESP_OK && length > 1 && length <= CORE_NAMES_MAX + 1) {
    kept.resize(length);
    if (nvs_get_str(handle, ONLY_OPTIONS_KEY, kept.data(), &length) != ESP_OK)
      length = 1;
    kept.resize(length - 1);
  }
  this->parked_load_(handle);
  nvs_close(handle);
  for (size_t start = 0; start < kept.size();) {
    const size_t end = std::min(kept.find('\n', start), kept.size());
    const size_t path = kept.find('\t', start);
    const size_t value = path < end ? kept.find('\t', path + 1) : PendingText::npos;
    if (value < end) {
      const PendingText name(kept, start, path - start);
      const PendingText key(kept, path + 1, value - path - 1);
      const PendingText text(kept, value + 1, end - value - 1);
      if (key == SELECTION_KEY) {
        this->selection_park_(name.c_str(), text.c_str());
      } else {
        this->option_park_(name.c_str(), key.c_str(), text.c_str());
      }
    }
    start = end + 1;
  }
}

void PackageManager::board_options_(const char *name, const char *path, const char *value) {
  nvs_handle_t handle = 0;
  if (!this->board_only_has_(name) || settings_open(RESTORE_NS, true, &handle) != ESP_OK)
    return;
  PendingText kept;
  size_t length = 0;
  if (nvs_get_str(handle, ONLY_OPTIONS_KEY, nullptr, &length) == ESP_OK && length > 1) {
    kept.resize(length);
    if (nvs_get_str(handle, ONLY_OPTIONS_KEY, kept.data(), &length) != ESP_OK)
      length = 1;
    kept.resize(length - 1);
  }
  PendingText left;
  for (size_t start = 0; start < kept.size();) {
    const size_t end = std::min(kept.find('\n', start), kept.size());
    const std::string_view line(kept.data() + start, end - start);
    const size_t tab = line.find('\t');
    const size_t next = tab != std::string_view::npos ? line.find('\t', tab + 1) : std::string_view::npos;
    start = end + 1;
    if (next == std::string_view::npos ||
        (line.substr(0, tab) == name && (path == nullptr || line.substr(tab + 1, next - tab - 1) == path)))
      continue;
    left.append(line.data(), line.size()).append("\n");
  }
  if (path != nullptr && value[0] != '\0')
    left.append(name).append("\t").append(path).append("\t").append(value).append("\n");
  if (left.size() > CORE_NAMES_MAX) {
    ESP_LOGW(TAG, "%s: too many options to keep over a restart", name);
  } else if (left != kept) {
    if (left.empty()) {
      nvs_erase_key(handle, ONLY_OPTIONS_KEY);
    } else {
      nvs_set_str(handle, ONLY_OPTIONS_KEY, left.c_str());
    }
    nvs_commit(handle);
  }
  nvs_close(handle);
}

bool PackageManager::core_listed_(const char *name) const {
  if (this->core_list_ == nullptr)
    return false;
  const size_t len = std::strlen(name);
  for (const char *p = this->core_list_; *p != '\0';) {
    while (*p == ',' || *p == ' ')
      p++;
    const char *end = p;
    while (*end != '\0' && *end != ',')
      end++;
    size_t n = static_cast<size_t>(end - p);
    while (n > 0 && p[n - 1] == ' ')
      n--;
    bool same = n == len;
    for (size_t i = 0; same && i < n; i++)
      same = (p[i] == '-' ? '_' : p[i]) == name[i];
    if (same)
      return true;
    p = end;
  }
  return false;
}

bool PackageManager::core_missing_() {
  if (this->core_list_ == nullptr || std::strcmp(this->core_list_, CORE_NONE) == 0)
    return false;
  char name[sizeof(RestoreName)];
  bool marked = false;
  bool declined = false;
  const size_t len = std::strlen(this->core_list_);
  for (size_t start = 0, i = 0; i <= len; i++) {
    if (i < len && this->core_list_[i] != ',')
      continue;
    const size_t n = list_name(this->core_list_ + start, i - start, name, sizeof(name), &marked, &declined);
    start = i + 1;
    if (n > 0 && n != SIZE_MAX && !this->board_only_has_(name) && this->find_(name) == nullptr)
      return true;
  }
  return false;
}

void PackageManager::board_only_set_(const char *text, size_t len) {
  this->board_only_.assign(text, len);
  this->core_dirty_ = true;
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, true, &handle) != ESP_OK)
    return;
  nvs_erase_key(handle, ONLY_OPTIONS_KEY);
  if (len != 0) {
    nvs_set_str(handle, ONLY_KEY, this->board_only_.c_str());
  } else {
    nvs_erase_key(handle, ONLY_KEY);
  }
  nvs_commit(handle);
  nvs_close(handle);
}

bool PackageManager::board_only_has_(const char *name) const {
  return name_listed(this->board_only_.data(), this->board_only_.size(), name, std::strlen(name));
}

bool PackageManager::board_excluded_(const char *name) const {
  const char *mark = std::strchr(name, '_');
  if (this->board_only_.empty() || mark == nullptr || this->board_only_has_(name))
    return false;
  const size_t prefix = static_cast<size_t>(mark - name) + 1;
  return !each_group(this->board_only_.data(), this->board_only_.size(), [name, prefix](const char *own, size_t len, bool) {
    return len < prefix || std::memcmp(own, name, prefix) != 0;
  });
}

bool PackageManager::is_core_(const Package &pkg, uint8_t depth) const {
  if (this->core_list_ == nullptr || !pkg.used)
    return false;
  if (this->core_dirty_)
    this->core_mark_();
  return pkg.core_dep;
}

void PackageManager::core_mark_() const {
  this->core_dirty_ = false;
  for (size_t i = 0; i < this->package_count_; i++)
    this->packages_[i]->core_dep = false;
  if (this->core_list_ == nullptr)
    return;
  for (size_t i = 0; i < this->package_count_; i++) {
    Package &pkg = *this->packages_[i];
    if (pkg.used && !pkg.core_dep && this->core_listed_(pkg.name) && !this->board_only_has_(pkg.name))
      this->core_mark_from_(pkg, 0);
  }
}

void PackageManager::core_mark_from_(Package &pkg, uint8_t depth) const {
  pkg.core_dep = true;
  if (depth > DEPEND_DEPTH_MAX)
    return;
  this->each_dep_(pkg, [this, depth](const DepRef &ref) {
    if (!ref.soft && ref.first && ref.last && ref.pkg != nullptr && !ref.pkg->core_dep)
      this->core_mark_from_(*ref.pkg, depth + 1);
    return true;
  });
}

bool PackageManager::core_install(uint32_t call_id) {
  this->last_error_[0] = '\0';
  if (this->core_names_ == nullptr)
    return this->refuse_("Corepackages not installed: no corepackage queue (package_core first)");
  if (this->core_running_ || this->put_busy_ || this->put_stream_.generation != 0)
    return this->refuse_("Corepackages not installed: the queue is still %s",
                         this->core_running_ ? "installing" : "receiving");
  this->core_running_ = true;
  this->core_call_ = call_id;
  this->core_pos_ = 0;
  this->core_next_(true);
  return true;
}

void PackageManager::core_next_(bool ok) {
  if (!ok) {
    this->core_finish_(false);
    return;
  }
  while (this->core_pos_ < this->core_len_ &&
         (this->core_names_[this->core_pos_] == ',' || this->core_names_[this->core_pos_] == ' '))
    this->core_pos_++;
  if (this->core_pos_ >= this->core_len_) {
    this->core_finish_(true);
    return;
  }
  size_t end = this->core_pos_;
  while (end < this->core_len_ && this->core_names_[end] != ',')
    end++;
  char name[sizeof(RestoreName)];
  bool marked = false;
  bool declined = false;
  const size_t n = list_name(this->core_names_ + this->core_pos_, end - this->core_pos_, name, sizeof(name), &marked,
                             &declined);
  this->core_pos_ = end;
  if (n == 0 || n == SIZE_MAX) {
    this->core_next_(true);
    return;
  }
  char path[sizeof(RestoreName) + 16];
  snprintf(path, sizeof(path), "%s/%s.ipk", RAMDISK_PATH, name);
  ESP_LOGI(TAG, "Corepackage install: %s", name);
  this->install_store_ = 0;
  if (!this->install_(path, name, "", 0, SettingsTarget::PREFERENCES, "", nullptr))
    this->core_finish_(false);
}

void PackageManager::core_finish_(bool ok) {
  this->core_ok_ = ok;
  this->index_flush_(AFTER_CORE);
}

void PackageManager::core_end_(bool ok) {
  const bool answer = this->core_running_;
  this->core_running_ = false;
  if (answer)
    this->install_store_ = 0xFF;
  if (ok)
    ESP_LOGI(TAG, "Corepackages installed");
  else if (answer)
    ESP_LOGE(TAG, "Corepackage queue stopped: %s", this->last_error_);
  this->put_close_();
  if (this->put_buf_ != nullptr)
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->put_buf_, PUT_CHUNK_MAX);
  this->put_buf_ = nullptr;
  if (this->core_names_ != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->core_names_, this->core_len_ + 1);
  this->core_names_ = nullptr;
  this->core_len_ = 0;
  this->core_pos_ = 0;
  this->ramdisk_release_();
  if (answer)
    global_commands.respond(this->core_call_, ok, ok ? "" : this->last_error_);
  if (ok) {
    core_mark_set(true);
    this->core_marked_ = true;
    if (this->first_note_.magic != 0)
      this->first_start_drop_();
  }
  if (answer)
    this->first_start_next_(ok);
}

static constexpr uint8_t FIRST_START_TRIES = 3;

static constexpr uint32_t whole_sectors(uint32_t size) {
  return (size + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
}

bool PackageManager::first_start_load_() {
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, false, &handle) != ESP_OK)
    return false;
  size_t length = 0;
  if (nvs_get_blob(handle, FIRST_START_KEY, nullptr, &length) != ESP_OK) {
    nvs_close(handle);
    return false;
  }
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  const size_t size = length;
  uint8_t *block = size > sizeof(FirstStartNote) + 1 && size <= sizeof(FirstStartNote) + CORE_NAMES_MAX + 1
                       ? bytes.allocate(size)
                       : nullptr;
  FirstStartNote note{};
  bool ok = block != nullptr && nvs_get_blob(handle, FIRST_START_KEY, block, &length) == ESP_OK &&
            block[size - 1] == '\0';
  if (ok) {
    std::memcpy(&note, block, sizeof(note));
    this->first_names_.assign(reinterpret_cast<const char *>(block + sizeof(note)));
  }
  if (block != nullptr)
    bytes.deallocate(block, size);
  this->first_tries_ = 0;
  nvs_get_u8(handle, FIRST_TRIES_KEY, &this->first_tries_);
  nvs_close(handle);
  const uint32_t tail = whole_sectors(note.tree) + whole_sectors(note.bundle);
  if (!ok || note.magic != FIRST_START_MAGIC || note.abi != core_abi_id()) {
    ESP_LOGW(TAG, "First start: the note belongs to another firmware");
  } else if (this->first_tries_ >= FIRST_START_TRIES) {
    ESP_LOGE(TAG, "First start: corepackages not installed in %u starts, waiting for the coreinstaller",
             static_cast<unsigned>(FIRST_START_TRIES));
  } else if (note.tree == 0 || note.bundle == 0 || this->first_names_ == CORE_NONE || !this->store_.open() || !this->store_.tail_ok(tail, note.sha256)) {
    ESP_LOGE(TAG, "First start: the corepackage bundle in the packages partition is damaged");
  } else if (!this->store_.start_empty(tail)) {
    ESP_LOGE(TAG, "First start: no PSRAM for the package index");
    return false;
  } else {
    this->first_note_ = note;
    return true;
  }
  this->first_start_drop_();
  return false;
}

void PackageManager::first_start_drop_() {
  this->first_note_ = FirstStartNote{};
  this->first_names_ = PendingText();
  this->store_.keep_tail(0);
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, true, &handle) != ESP_OK)
    return;
  nvs_erase_key(handle, FIRST_START_KEY);
  nvs_erase_key(handle, FIRST_TRIES_KEY);
  nvs_commit(handle);
  nvs_close(handle);
}

void PackageManager::first_start_run_() {
  nvs_handle_t handle = 0;
  if (settings_open(RESTORE_NS, true, &handle) == ESP_OK) {
    nvs_set_u8(handle, FIRST_TRIES_KEY, this->first_tries_ + 1);
    nvs_commit(handle);
    nvs_close(handle);
  }
  ESP_LOGI(TAG, "First start of this firmware: installing its corepackages");
  this->first_step_ = FirstStartStep::TREE;
  const uint32_t tail = whole_sectors(this->first_note_.tree) + whole_sectors(this->first_note_.bundle);
  const char *tree = reinterpret_cast<const char *>(this->store_.code_base() + (this->store_.size() - tail));
  if (!this->core_select(std::string(this->first_names_.data(), this->first_names_.size()), this->first_note_.files) ||
      !this->tree_store(std::string(tree, this->first_note_.tree), 0))
    this->first_start_next_(false);
}

void PackageManager::first_start_next_(bool ok) {
  const FirstStartStep step = this->first_step_;
  if (step == FirstStartStep::NONE)
    return;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (ok && step == FirstStartStep::TREE && this->setup_text_.find(SETUP_CORE) != PendingText::npos) {
    this->first_step_ = FirstStartStep::SETUP;
    this->setup_next_();
    return;
  }
#endif
  if (ok && (step == FirstStartStep::TREE || step == FirstStartStep::SETUP)) {
    this->first_step_ = FirstStartStep::BUNDLE;
    if (this->core_bundle(this->first_note_.bundle, 0))
      return;
  } else if (ok && step == FirstStartStep::BUNDLE) {
    this->first_step_ = FirstStartStep::INSTALL;
    if (this->core_install(0))
      return;
  }
  this->first_step_ = FirstStartStep::NONE;
  if (step != FirstStartStep::INSTALL)
    this->core_end_(false);
  bool last = true;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  last = this->setup_text_.empty();
#endif
  const bool installed = ok && step == FirstStartStep::INSTALL;
  // The corepackages take their files from it when they start
  this->bundle_last_ = last && installed;
  if (last && !installed)
    this->bundle_release();
  if (step != FirstStartStep::INSTALL || !ok)
    ESP_LOGE(TAG, "First start: corepackages not installed: %s", this->last_error_);
}

bool PackageManager::put_accept_(const std::string &name, uint32_t size, uint32_t offset) {
  if (this->core_names_ == nullptr || this->put_buf_ == nullptr)
    return this->refuse_("%s: not received, no corepackage queue (package_core first)", name.c_str());
  if (this->core_running_)
    return this->refuse_("%s: not received, the corepackage queue is installing", name.c_str());
  if (this->put_busy_)
    return this->refuse_("%s: not received, a chunk is still being written", name.c_str());
  if (name.empty() || name.size() >= sizeof(this->put_name_) || name.find_first_of("/\t\r\n") != std::string::npos)
    return this->refuse_("Package file refused: invalid name '%s'", name.c_str());
  if (offset == 0) {
    this->put_close_();
    copy_field(this->put_name_, sizeof(this->put_name_), name.c_str());
    this->put_size_ = size;
    this->put_have_ = 0;
  } else if (this->put_stream_.generation == 0 || offset != this->put_have_ ||
             std::strncmp(this->put_name_, name.c_str(), sizeof(this->put_name_)) != 0) {
    return this->refuse_("%s: chunk at %" PRIu32 " not expected (have %" PRIu32 ")", name.c_str(), offset,
                         this->put_have_);
  }
  return true;
}

bool PackageManager::put_chunk(const std::string &name, uint32_t size, uint32_t offset, const std::string &data,
                               uint32_t call_id) {
  this->last_error_[0] = '\0';
  if (data.size() > PUT_CHUNK_MAX / 3 * 4)
    return this->refuse_("%s: chunk at %" PRIu32 " larger than %u bytes", name.c_str(), offset,
                         static_cast<unsigned>(PUT_CHUNK_MAX));
  if (!this->put_accept_(name, size, offset))
    return false;
  const size_t n = base64_decode(reinterpret_cast<const uint8_t *>(data.data()), data.size(), this->put_buf_,
                                 PUT_CHUNK_MAX);
  return this->put_begin_(name, offset, n, call_id);
}

static constexpr const char *TREE_BLOB = ".tree";

bool PackageManager::tree_store(const std::string &text, uint32_t call_id) {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  if (text.empty() || !this->open_())
    return this->refuse_("Dependency tree refused: %s", text.empty() ? "no text" : "no package store");
  if (this->tree_buf_ != nullptr)
    return this->refuse_("Dependency tree refused: the last one is still being written");
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  this->tree_buf_ = bytes.allocate(text.size());
  if (this->tree_buf_ == nullptr)
    return this->refuse_("Dependency tree refused: no PSRAM for %u bytes", static_cast<unsigned>(text.size()));
  std::memcpy(this->tree_buf_, text.data(), text.size());
  this->tree_len_ = text.size();
  blob_write(this->store_, core_abi_id(), TREE_BLOB, this->tree_buf_, this->tree_len_, [this, call_id](bool ok) {
    if (ok) {
      const StoreEntry *entry = this->store_.find(TREE_BLOB);
      if (entry != nullptr)
        this->store_.sync_code(entry->offset, entry->length);
      this->tree_dirty_ = true;
      ESP_LOGI(TAG, "Dependency tree: %" PRIu32 " bytes stored", this->tree_len_);
    }
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(this->tree_buf_, this->tree_len_);
    this->tree_buf_ = nullptr;
    this->tree_len_ = 0;
    global_commands.respond(call_id, ok, ok ? "" : "Dependency tree not written to the package store");
    if (this->first_step_ == FirstStartStep::TREE) {
      if (!ok)
        this->refuse_("Dependency tree not written to the package store");
      this->first_start_next_(ok);
    }
  });
  return true;
}

void PackageManager::tree_free_() {
  for (size_t i = 0; i < this->package_count_; i++) {
    this->packages_[i]->tree_node = TREE_NONE;
    this->packages_[i]->start_rank = UINT32_MAX;
  }
  if (this->tree_text_ != nullptr)
    RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(this->tree_text_, this->tree_text_len_);
  if (this->tree_nodes_ != nullptr)
    RAMAllocator<TreeNode>(RAMAllocator<TreeNode>::ALLOC_EXTERNAL).deallocate(this->tree_nodes_, this->tree_node_cap_);
  if (this->tree_edges_ != nullptr)
    RAMAllocator<uint16_t>(RAMAllocator<uint16_t>::ALLOC_EXTERNAL).deallocate(this->tree_edges_, this->tree_edge_cap_);
  this->tree_text_ = nullptr;
  this->tree_text_len_ = 0;
  this->tree_nodes_ = nullptr;
  this->tree_node_count_ = 0;
  this->tree_node_cap_ = 0;
  this->tree_lines_ = 0;
  this->tree_edges_ = nullptr;
  this->tree_edge_cap_ = 0;
}

int PackageManager::tree_find_(const char *name, size_t len) const {
  for (uint16_t i = 0; i < this->tree_node_count_; i++) {
    const TreeNode &node = this->tree_nodes_[i];
    if (node.name_len == len && std::memcmp(this->tree_text_ + node.name, name, len) == 0)
      return i;
  }
  return -1;
}

void PackageManager::tree_read_() {
  this->tree_dirty_ = false;
  this->tree_free_();
  const StoreEntry *entry = this->store_.is_open() ? this->store_.find(TREE_BLOB) : nullptr;
  if (entry == nullptr || entry->length == 0)
    return;
  const uint32_t len = entry->length;
  uint32_t lines = 0;
  uint32_t items = 0;
  {
    const char *src = reinterpret_cast<const char *>(this->store_.code_base() + entry->offset);
    bool in_name = true;
    bool in_item = false;
    for (uint32_t i = 0; i < len; i++) {
      const char c = src[i];
      if (c == '\n') {
        lines++;
        in_name = true;
        in_item = false;
      } else if (in_name) {
        in_name = c != '\t';
      } else if (c == ',' || c == ';' || c == '|') {
        in_item = false;
      } else if (!in_item) {
        in_item = true;
        items++;
      }
    }
    if (len > 0 && src[len - 1] != '\n')
      lines++;
  }
  if (lines + items > EDGE_NODE || items > UINT16_MAX) {
    ESP_LOGE(TAG, "Dependency tree too large: %" PRIu32 " packages, %" PRIu32 " dependencies", lines, items);
    return;
  }
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  RAMAllocator<TreeNode> nodes(RAMAllocator<TreeNode>::ALLOC_EXTERNAL);
  RAMAllocator<uint16_t> words(RAMAllocator<uint16_t>::ALLOC_EXTERNAL);
  this->tree_text_ = chars.allocate(len);
  this->tree_text_len_ = len;
  this->tree_node_cap_ = static_cast<uint16_t>(lines + items);
  this->tree_nodes_ = nodes.allocate(this->tree_node_cap_);
  this->tree_edge_cap_ = static_cast<uint16_t>(items > 0 ? items : 1);
  this->tree_edges_ = words.allocate(this->tree_edge_cap_);
  if (this->tree_text_ == nullptr || this->tree_nodes_ == nullptr || this->tree_edges_ == nullptr) {
    ESP_LOGE(TAG, "Dependency tree: no PSRAM for %" PRIu32 " bytes", len);
    this->tree_free_();
    return;
  }
  std::memcpy(this->tree_text_, this->store_.code_base() + entry->offset, len);
  const char *text = this->tree_text_;
  struct Line {
    uint32_t at;
    uint32_t len;
    uint32_t tab;
  };
  auto line_at = [text, len](uint32_t at) {
    const char *end = static_cast<const char *>(std::memchr(text + at, '\n', len - at));
    const uint32_t line_len = end != nullptr ? static_cast<uint32_t>(end - (text + at)) : len - at;
    const char *tab = static_cast<const char *>(std::memchr(text + at, '\t', line_len));
    return Line{at, line_len, tab != nullptr ? static_cast<uint32_t>(tab - (text + at)) : line_len};
  };
  for (uint32_t at = 0; at < len;) {
    const Line line = line_at(at);
    if (line.tab > 0 && line.tab <= UINT8_MAX)
      this->tree_nodes_[this->tree_node_count_++] =
          TreeNode{nullptr, line.at, static_cast<uint8_t>(line.tab), 0, 0, 0, 0};
    at += line.len + 1;
  }
  this->tree_lines_ = this->tree_node_count_;
  uint16_t edge = 0;
  uint16_t node_index = 0;
  for (uint32_t at = 0; at < len;) {
    const Line line = line_at(at);
    at += line.len + 1;
    if (line.tab == 0 || line.tab > UINT8_MAX)
      continue;
    TreeNode &node = this->tree_nodes_[node_index++];
    node.first = edge;
    node.soft = UINT16_MAX;
    node.after = UINT16_MAX;
    const char *deps = text + line.at + line.tab + 1;
    const uint32_t deps_len = line.tab < line.len ? line.len - line.tab - 1 : 0;
    uint32_t start = 0;
    for (uint32_t i = 0; i <= deps_len; i++) {
      const char c = i < deps_len ? deps[i] : ',';
      if (c != ',' && c != ';' && c != '|')
        continue;
      const uint32_t name_len = i - start;
      if (name_len > 0 && name_len <= UINT8_MAX) {
        int found = this->tree_find_(deps + start, name_len);
        if (found < 0 && this->tree_node_count_ < this->tree_node_cap_) {
          found = this->tree_node_count_;
          this->tree_nodes_[this->tree_node_count_++] = TreeNode{
              nullptr, static_cast<uint32_t>(deps + start - text), static_cast<uint8_t>(name_len), 0, 0, 0, 0};
        }
        if (found >= 0 && edge < this->tree_edge_cap_)
          this->tree_edges_[edge++] = static_cast<uint16_t>(found) | (c == '|' ? 0 : EDGE_LAST);
      } else if (c != '|' && edge > node.first) {
        this->tree_edges_[edge - 1] |= EDGE_LAST;
      }
      if (c == ';' && node.soft == UINT16_MAX)
        node.soft = edge;
      else if (c == ';' && node.after == UINT16_MAX)
        node.after = edge;
      start = i + 1;
    }
    node.end = edge;
    if (node.soft == UINT16_MAX)
      node.soft = edge;
    if (node.after == UINT16_MAX)
      node.after = edge;
  }
  for (size_t i = 0; i < this->package_count_; i++)
    this->tree_bind_(*this->packages_[i]);
  this->order_dirty_ = true;
  ESP_LOGI(TAG, "Dependency tree: %u packages, %u dependencies", static_cast<unsigned>(this->tree_lines_),
           static_cast<unsigned>(edge));
}

void PackageManager::tree_bind_(Package &pkg) {
  if (pkg.tree_node < this->tree_node_count_) {
    TreeNode &old = this->tree_nodes_[pkg.tree_node];
    if (old.pkg == &pkg) {
      old.pkg = nullptr;
      for (size_t i = 0; i < this->package_count_; i++) {
        Package *other = this->packages_[i];
        if (other != &pkg && other->used && other->tree_node == pkg.tree_node) {
          old.pkg = other;
          break;
        }
      }
    }
  }
  pkg.tree_node = TREE_NONE;
  pkg.start_rank = UINT32_MAX;
  this->order_dirty_ = true;
  this->core_dirty_ = true;
  if (!pkg.used || this->tree_nodes_ == nullptr)
    return;
  const int found = this->tree_find_(pkg.name, strnlen(pkg.name, sizeof(pkg.name)));
  if (found < 0)
    return;
  TreeNode &node = this->tree_nodes_[found];
  node.pkg = &pkg;
  pkg.tree_node = static_cast<uint16_t>(found);
  if (found >= this->tree_lines_)
    return;
  pkg.start_rank = static_cast<uint32_t>(found);
  const char *selected = std::strchr(pkg.depends, ';');
  const size_t selected_len = selected != nullptr ? std::strlen(selected) : 0;
  uint16_t group = node.soft;
  bool on = false;
  for (uint16_t e = node.soft; e < node.after; e++) {
    const TreeNode &dep = this->tree_nodes_[this->tree_edges_[e] & EDGE_NODE];
    if (!on && selected != nullptr) {
      on = !each_group(selected + 1, selected_len - 1, [&](const char *known, size_t known_len, bool) {
        for (size_t s = 0; s <= known_len; s++) {
          size_t t = s;
          while (t < known_len && known[t] != '|')
            t++;
          if (t - s == dep.name_len && std::memcmp(known + s, this->tree_text_ + dep.name, dep.name_len) == 0)
            return false;
          s = t;
        }
        return true;
      });
    }
    if ((this->tree_edges_[e] & EDGE_LAST) != 0) {
      for (uint16_t g = group; g <= e; g++)
        this->tree_edges_[g] = on ? (this->tree_edges_[g] | EDGE_SELECTED) : (this->tree_edges_[g] & ~EDGE_SELECTED);
      group = e + 1;
      on = false;
    }
  }
}

void PackageManager::tree_order_() {
  this->order_dirty_ = false;
  if (this->tree_nodes_ == nullptr)
    return;
  auto before = [](const Package *a, const Package *b) {
    const bool a_disk = a->store != 0;
    const bool b_disk = b->store != 0;
    return a_disk != b_disk ? !a_disk : a->start_rank < b->start_rank;
  };
  RegistrationLock lock;
  for (size_t i = 1; i < this->package_count_; i++) {
    Package *moving = this->packages_[i];
    size_t j = i;
    while (j > 0 && before(moving, this->packages_[j - 1])) {
      this->packages_[j] = this->packages_[j - 1];
      j--;
    }
    this->packages_[j] = moving;
  }
}

static constexpr uint32_t BUNDLE_HEAD = sizeof(StoreEntry::name) + sizeof(uint32_t);

const uint8_t *PackageManager::bundle_base_() {
  const uint32_t room = (this->put_size_ + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
  return this->store_.code_base() + (this->store_.size() - room);
}

bool PackageManager::core_bundle(uint32_t size, uint32_t call_id) {
  this->last_error_[0] = '\0';
  const uint32_t room = (size + STORE_SECTOR - 1) / STORE_SECTOR * STORE_SECTOR;
  if (this->store_.code_base() == nullptr || size < BUNDLE_HEAD || room > this->store_.size())
    return this->refuse_("Corepackage bundle refused: %" PRIu32 " bytes are no bundle in the packages partition", size);
  if (this->core_names_ == nullptr || this->put_buf_ == nullptr)
    return this->refuse_("Corepackage bundle refused: no corepackage queue (package_core first)");
  if (this->core_running_ || this->put_busy_ || this->put_stream_.generation != 0)
    return this->refuse_("Corepackage bundle refused: the queue is busy");
  this->put_size_ = size;
  this->put_have_ = 0;
  this->put_call_ = call_id;
  this->put_busy_ = true;
  this->bundle_hold_ = false;
  this->bundle_next_();
  return true;
}

void PackageManager::bundle_release() {
  if (!this->bundle_hold_)
    return;
  this->bundle_hold_ = false;
  if (this->core_running_ || this->put_busy_)
    return;
  this->ramdisk_release_();
  ESP_LOGI(TAG, "Bundle files on %s released", RAMDISK_PATH);
}

void PackageManager::bundle_end_(bool ok) {
  this->put_busy_ = false;
  if (ok) {
    ESP_LOGI(TAG, "Corepackage bundle: %" PRIu32 " bytes taken into %s%s", this->put_size_, RAMDISK_PATH,
             this->bundle_hold_ ? ", its other files stay until package_bundle_release" : "");
  } else {
    this->put_close_();
    ESP_LOGE(TAG, "%s", this->last_error_);
  }
  global_commands.respond(this->put_call_, ok, ok ? "" : this->last_error_);
  if (this->first_step_ == FirstStartStep::BUNDLE)
    this->first_start_next_(ok);
}

void PackageManager::bundle_next_() {
  if (this->put_have_ == this->put_size_) {
    this->bundle_end_(true);
    return;
  }
  const uint8_t *entry = this->bundle_base_() + this->put_have_;
  uint32_t len = 0;
  if (this->put_size_ - this->put_have_ < BUNDLE_HEAD) {
    snprintf(this->last_error_, sizeof(this->last_error_), "Corepackage bundle: entry at %" PRIu32 " cut off",
             this->put_have_);
    this->bundle_end_(false);
    return;
  }
  std::memcpy(this->put_name_, entry, sizeof(this->put_name_));
  this->put_name_[sizeof(this->put_name_) - 1] = '\0';
  std::memcpy(&len, entry + sizeof(StoreEntry::name), sizeof(len));
  if (this->put_name_[0] == '\0' || std::strpbrk(this->put_name_, "/\t\r\n") != nullptr || len == 0 ||
      len > this->put_size_ - this->put_have_ - BUNDLE_HEAD) {
    snprintf(this->last_error_, sizeof(this->last_error_), "Corepackage bundle: entry at %" PRIu32 " is invalid",
             this->put_have_);
    this->bundle_end_(false);
    return;
  }
  this->put_len_ = len;
  char file[sizeof(StoreEntry::name) + 4];
  const bool named = std::strchr(this->put_name_, '.') != nullptr;
  snprintf(file, sizeof(file), named ? "%s" : "%s.ipk", this->put_name_);
  if (named)
    this->bundle_hold_ = true;
  char rel[REL_LEN];
  storage::PathStorage *ps = this->storage_at_(RAMDISK_PATH, rel, sizeof(rel), file);
  if (ps == nullptr) {
    snprintf(this->last_error_, sizeof(this->last_error_), "%s: the RAM disk is not reachable", this->put_name_);
    this->bundle_end_(false);
    return;
  }
  const StorageError err = storage::global_storage_worker->begin_write(ps, rel, &this->put_stream_, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->put_stream_ = storage::StreamHandle{};
      this->bundle_written_(e);
      return;
    }
    const uint8_t *data = this->bundle_base_() + this->put_have_ + BUNDLE_HEAD;
    const StorageError w = storage::global_storage_worker->write_chunk(
        this->put_stream_, data, this->put_len_, [this](StorageError we) {
          if (we != StorageError::STORAGE_ERROR_OK) {
            this->bundle_written_(we);
            return;
          }
          const StorageError c = storage::global_storage_worker->end_write(
              this->put_stream_, [this](StorageError ce) { this->bundle_written_(ce); });
          this->put_stream_ = storage::StreamHandle{};
          if (c != StorageError::STORAGE_ERROR_OK)
            this->bundle_written_(c);
        });
    if (w != StorageError::STORAGE_ERROR_OK)
      this->bundle_written_(w);
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->put_stream_ = storage::StreamHandle{};
    this->bundle_written_(err);
  }
}

void PackageManager::bundle_written_(StorageError err) {
  if (err != StorageError::STORAGE_ERROR_OK) {
    snprintf(this->last_error_, sizeof(this->last_error_), "%s: package file write failed: %s", this->put_name_,
             storage::error_to_string(err));
    this->bundle_end_(false);
    return;
  }
  ESP_LOGI(TAG, "%s received: %s/%s.ipk, %" PRIu32 " bytes", this->put_name_, RAMDISK_PATH, this->put_name_,
           static_cast<uint32_t>(this->put_len_));
  this->put_have_ += BUNDLE_HEAD + static_cast<uint32_t>(this->put_len_);
  this->bundle_next_();
}

bool PackageManager::put_begin_(const std::string &name, uint32_t offset, size_t n, uint32_t call_id) {
  if (n == 0 || this->put_have_ + n > this->put_size_) {
    this->put_close_();
    return this->refuse_("%s: chunk at %" PRIu32 " not decodable or past the size", name.c_str(), offset);
  }
  this->put_len_ = n;
  this->put_call_ = call_id;
  this->put_busy_ = true;
  if (offset != 0) {
    this->put_write_();
    return true;
  }
  char file[sizeof(StoreEntry::name) + 4];
  snprintf(file, sizeof(file), "%s.ipk", this->put_name_);
  char rel[REL_LEN];
  storage::PathStorage *ps = this->storage_at_(RAMDISK_PATH, rel, sizeof(rel), file);
  if (ps == nullptr) {
    this->put_busy_ = false;
    return this->refuse_("%s: the RAM disk is not reachable", name.c_str());
  }
  const StorageError err = storage::global_storage_worker->begin_write(ps, rel, &this->put_stream_, [this](StorageError e) {
    if (e != StorageError::STORAGE_ERROR_OK) {
      this->put_stream_ = storage::StreamHandle{};
      this->put_done_(e);
      return;
    }
    this->put_write_();
  });
  if (err != StorageError::STORAGE_ERROR_OK) {
    this->put_stream_ = storage::StreamHandle{};
    this->put_busy_ = false;
    return this->refuse_("%s: package file not writable: %s", name.c_str(), storage::error_to_string(err));
  }
  return true;
}

void PackageManager::put_write_() {
  const StorageError err =
      storage::global_storage_worker->write_chunk(this->put_stream_, this->put_buf_, this->put_len_, [this](StorageError e) {
        if (e != StorageError::STORAGE_ERROR_OK) {
          this->put_done_(e);
          return;
        }
        this->put_have_ += static_cast<uint32_t>(this->put_len_);
        if (this->put_have_ < this->put_size_) {
          this->put_done_(StorageError::STORAGE_ERROR_OK);
          return;
        }
        const StorageError closed = storage::global_storage_worker->end_write(
            this->put_stream_, [this](StorageError c) { this->put_done_(c); });
        this->put_stream_ = storage::StreamHandle{};
        if (closed != StorageError::STORAGE_ERROR_OK)
          this->put_done_(closed);
      });
  if (err != StorageError::STORAGE_ERROR_OK)
    this->put_done_(err);
}

void PackageManager::put_done_(StorageError err) {
  this->put_busy_ = false;
  const bool ok = err == StorageError::STORAGE_ERROR_OK;
  if (!ok) {
    snprintf(this->last_error_, sizeof(this->last_error_), "%s: package file write failed: %s", this->put_name_,
             storage::error_to_string(err));
    ESP_LOGE(TAG, "%s", this->last_error_);
  } else if (this->put_have_ == this->put_size_) {
    ESP_LOGI(TAG, "%s received: %s/%s.ipk, %" PRIu32 " bytes", this->put_name_, RAMDISK_PATH, this->put_name_,
             this->put_size_);
  }
  if (!ok)
    this->put_close_();
  global_commands.respond(this->put_call_, ok, ok ? "" : this->last_error_);
}

void PackageManager::put_close_() {
  if (this->put_stream_.generation != 0) {
    storage::global_storage_worker->end_write(this->put_stream_, [](StorageError) {});
    this->put_stream_ = storage::StreamHandle{};
  }
  this->put_busy_ = false;
}

bool PackageManager::kv_batch_(const char *ns, const storage::KvItem *items, size_t count,
                               std::function<void(StorageError)> &&done) {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  return storage::global_storage_worker != nullptr &&
         storage::global_storage_worker->async_kv_batch(preferences::settings_store(), ns, items, count,
                                                        std::move(done)) == StorageError::STORAGE_ERROR_OK;
#else
  return false;
#endif
}

static const storage::KvItem ERASED_KEYS[] = {{DIR_KEY, nullptr},
                                              {FILES_KEY, nullptr},
                                              {OPTIONS_KEY, nullptr},
                                              {TITLE_KEY, nullptr},
                                              {SECTION_KEY, nullptr},
                                              {ICON_KEY, nullptr},
                                              {TILE_KEY, nullptr},
                                              {FEATURES_KEY, nullptr},
                                              {SELECTION_KEY, nullptr},
                                              {CREDITS_KEY, nullptr},
                                              {PINS_KEY, nullptr}};

void PackageManager::files_erase_(const Package &pkg, bool with_dir) {
  this->option_pending_drop(pkg.name);
#ifdef USE_JSON
  this->options_cache_drop();
#endif
  char ns[NVS_NS_NAME_MAX_SIZE];
  settings_namespace(pkg, ns, sizeof(ns));
  char folder[FOLDER_MAX + 1];
  if (this->meta_folder_(pkg, folder, sizeof(folder)))
    storage::browse::delete_entry(std::string(folder) + "/" + pkg.name + "/" + META_FILE, [](StorageError) {});
  const storage::KvItem *items = with_dir ? ERASED_KEYS : ERASED_KEYS + 1;
  const size_t count = sizeof(ERASED_KEYS) / sizeof(ERASED_KEYS[0]) - (with_dir ? 0 : 1);
  if (this->kv_batch_(ns, items, count, [](StorageError) {}))
    return;
  nvs_handle_t handle = 0;
  if (settings_open(ns, true, &handle) != ESP_OK)
    return;
  for (size_t i = 0; i < count; i++)
    nvs_erase_key(handle, items[i].key);
  nvs_commit(handle);
  nvs_close(handle);
}

bool PackageManager::files_read_(const Package &pkg, const char *key, storage::RamBuffer &data, size_t *size) {
  return this->text_read_(pkg.name, key, data, size);
}

bool PackageManager::text_read_(const char *name, const char *key, storage::RamBuffer &data, size_t *size) {
  *size = 0;
  const int meta_index = meta_key_index(key);
  if (meta_index >= 0) {
    const Package *pkg = this->find_(name);
    size_t len = 0;
    const char *text = pkg != nullptr ? meta_field(pkg->meta_text, pkg->meta_len, meta_index, &len) : nullptr;
    if (text == nullptr || len == 0)
      return false;
    uint8_t *buf = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(len + 1);
    if (buf == nullptr)
      return false;
    std::memcpy(buf, text, len);
    buf[len] = '\0';
    data = storage::RamBuffer(buf, storage::RamBufferDeleter{len + 1});
    *size = len;
    return true;
  }
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(name, ns, sizeof(ns));
  nvs_handle_t handle = 0;
  if (settings_open(ns, false, &handle) != ESP_OK)
    return false;
  size_t len = 0;
  bool ok = nvs_get_str(handle, key, nullptr, &len) == ESP_OK && len > 0;
  if (ok) {
    uint8_t *buf = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(len);
    data = storage::RamBuffer(buf, storage::RamBufferDeleter{len});
    ok = buf != nullptr && nvs_get_str(handle, key, reinterpret_cast<char *>(buf), &len) == ESP_OK;
  }
  nvs_close(handle);
  if (ok)
    *size = len - 1;
  return ok;
}

static size_t next_line(const char *text, size_t len, size_t pos, size_t *end) {
  const char *nl = static_cast<const char *>(std::memchr(text + pos, '\n', len - pos));
  *end = nl != nullptr ? static_cast<size_t>(nl - text) : len;
  return *end + 1;
}

static size_t split_tabs(const char *line, size_t len, const char **fields, size_t *lens, size_t max) {
  size_t count = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len && count < max; i++) {
    if (i == len || line[i] == '\t') {
      fields[count] = line + start;
      lens[count] = i - start;
      count++;
      start = i + 1;
    }
  }
  return count;
}

int PackageManager::option_line_(const Package &pkg, const char *path, char *line, size_t len) {
  storage::RamBuffer data;
  size_t size = 0;
  if (!this->files_read_(pkg, OPTIONS_KEY, data, &size))
    return -1;
  const char *text = reinterpret_cast<const char *>(data.get());
  const size_t path_len = std::strlen(path);
  int index = 0;
  for (size_t pos = 0, end = 0; pos < size; pos = next_line(text, size, pos, &end), index++) {
    next_line(text, size, pos, &end);
    if (end - pos > path_len && text[pos + path_len] == '\t' && std::memcmp(text + pos, path, path_len) == 0) {
      const size_t n = std::min<size_t>(end - pos, len - 1);
      std::memcpy(line, text + pos, n);
      line[n] = '\0';
      return index;
    }
  }
  return -1;
}

static bool option_allowed(const char *kind, size_t kind_len, const char *allowed, size_t allowed_len,
                           const char *value) {
  auto is = [&](const char *name) { return kind_len == std::strlen(name) && std::memcmp(kind, name, kind_len) == 0; };
  const size_t value_len = std::strlen(value);
  if (value_len == 0 || value_len > SETTING_VALUE_MAX || std::strchr(value, '\n') != nullptr)
    return false;
  if (is("bool"))
    return std::strcmp(value, "true") == 0 || std::strcmp(value, "false") == 0;
  if (is("int") || is("float")) {
    char *stop = nullptr;
    const double number = std::strtod(value, &stop);
    if (stop == value || *stop != '\0' || (is("int") && std::strchr(value, '.') != nullptr))
      return false;
    const char *dots = allowed_len > 0 ? static_cast<const char *>(std::memchr(allowed, '.', allowed_len)) : nullptr;
    if (dots == nullptr || dots + 1 >= allowed + allowed_len || dots[1] != '.')
      return true;
    if (dots > allowed && number < std::strtod(std::string(allowed, dots - allowed).c_str(), nullptr))
      return false;
    if (dots + 2 < allowed + allowed_len &&
        number > std::strtod(std::string(dots + 2, allowed + allowed_len - dots - 2).c_str(), nullptr))
      return false;
    return true;
  }
  PinHub *hub = nullptr;
  int hub_pin = -1;
  const bool hub_pins = is("pin") && allowed_len > 0 && allowed[allowed_len - 1] == PIN_HUB_MARK;
  if (is("pin") && pin_hub_parse(value, &hub, &hub_pin))
    return hub_pins;
  // The mark is no entry of the list: a list of the mark alone is empty
  if (hub_pins)
    allowed_len -= std::min<size_t>(allowed_len, 2);
  if (is("pin") && allowed_len == 0) {
    // "-" = the board has no such pin
    if (!hub_pins && std::strcmp(value, "-") == 0)
      return true;
    const char *digits = std::strncmp(value, "GPIO", 4) == 0 ? value + 4 : value;
    return *digits != '\0' && std::strspn(digits, "0123456789") == std::strlen(digits);
  }
  if (is("enum") || is("pin")) {
    size_t start = 0;
    for (size_t i = 0; i <= allowed_len; i++) {
      if (i == allowed_len || allowed[i] == ',') {
        if (i - start == value_len && std::memcmp(allowed + start, value, value_len) == 0)
          return true;
        start = i + 1;
      }
    }
    return false;
  }
  return true;
}

static bool is_secret(const char *kind, size_t kind_len) {
  return kind_len == 6 && std::memcmp(kind, "secret", 6) == 0;
}

void PackageManager::pins_board_set_(const char *text, size_t len) {
  uint64_t mask = 0;
  size_t start = 0;
  for (size_t i = 0; i <= len; i++) {
    if (i != len && text[i] != ',')
      continue;
    mask |= pin_bit(pin_number(text + start, i - start));
    start = i + 1;
  }
  this->pins_board_ = mask;
  this->early_pref_(EARLY_PINS);
  this->pins_board_pref_.save(&mask);
}

bool PackageManager::set_option(const std::string &name, const std::string &path, const std::string &value) {
  this->last_error_[0] = '\0';
#ifdef USE_JSON
  this->options_cache_drop();
#endif
  if (!this->open_())
    return false;
  Package *pkg = this->find_(name.c_str());
  if (pkg != nullptr && this->is_core_(*pkg, 0) && this->core_names_ == nullptr)
    return this->refuse_("%s is a corepackage: its options come from the board (coreinstaller)", pkg->name);
  if (pkg != nullptr)
    return this->option_store_(*pkg, path.c_str(), value.c_str(), true);
  if (!this->selected_(name.c_str()))
    return this->refuse_("%s is not installed", name.c_str());
  return this->option_park_(name.c_str(), path.c_str(), value.c_str());
}

bool PackageManager::option_store_(Package &pkg, const char *path, const char *value, bool restart) {
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  char *line = chars.allocate(OPTIONS_MAX);
  if (line == nullptr)
    return this->refuse_("%s: no memory for its options", pkg.name);
  const int index = this->option_line_(pkg, path, line, OPTIONS_MAX);
  const char *fields[5];
  size_t lens[5];
  const size_t count = index < 0 ? 0 : split_tabs(line, std::strlen(line), fields, lens, 5);
  const bool editable = count == 5 && lens[4] == 1 && (fields[4][0] == '1' || fields[4][0] == '2');
  const bool secret = count == 5 && is_secret(fields[1], lens[1]);
  const bool pin_kind = count == 5 && lens[1] == 3 && std::memcmp(fields[1], "pin", 3) == 0;
  const bool erase = value[0] == '\0';
  const bool ok = editable && (erase || option_allowed(fields[1], lens[1], fields[3], lens[3], value));
  chars.deallocate(line, OPTIONS_MAX);
  if (index < 0)
    return this->refuse_("%s has no option %s", pkg.name, path);
  if (!editable)
    return this->refuse_("%s: %s cannot be changed on the device", pkg.name, path);
  if (!ok && secret)
    return this->refuse_("%s: no valid value for %s", pkg.name, path);
  if (!ok)
    return this->refuse_("%s: %s is no valid value for %s", pkg.name, value, path);
  if (pin_kind && !erase) {
    const int pin = pin_number(value, std::strlen(value));
    const char *detail = nullptr;
    const char *holder =
        pin >= 0 && (pkg.pins & pin_bit(pin)) == 0 ? this->pin_holder_(&pkg, pin, false, &detail) : nullptr;
    if (holder != nullptr)
      return this->refuse_("%s: GPIO%d (%s) is in use by %s%s%s", pkg.name, pin, path, holder,
                           detail != nullptr ? " " : "", detail != nullptr ? detail : "");
  }
  char key[SETTING_KEY_MAX + 1];
  value_key(path, std::strlen(path), key, sizeof(key));
  uint64_t pin_before = 0;
  if (pin_kind) {
    char before[12];
    if (this->setting_get(pkg, key, before, sizeof(before)) > 0)
      pin_before = pin_bit(pin_number(before, std::strlen(before)));
  }
  if (!this->name_setting_(pkg.name, key, erase ? nullptr : value))
    return this->refuse_("%s: option %s not saved", pkg.name, path);
  if (pin_kind) {
    pkg.pins = (pkg.pins & ~pin_before) | (erase ? 0 : pin_bit(pin_number(value, std::strlen(value))));
    char mask[20];
    snprintf(mask, sizeof(mask), "%" PRIx64, pkg.pins);
    this->name_setting_(pkg.name, PINS_KEY, pkg.pins != 0 ? mask : nullptr);
  }
  if (erase) {
    ESP_LOGI(TAG, "%s: %s cleared", pkg.name, path);
  } else if (secret) {
    ESP_LOGI(TAG, "%s: %s set", pkg.name, path);
  } else {
    ESP_LOGI(TAG, "%s: %s = %s", pkg.name, path, value);
  }
  auto live = pkg.module.ok() && !pkg.stopping
                  ? reinterpret_cast<module_option_fn>(pkg.module.symbol(MODULE_SYM_OPTION))
                  : nullptr;
  if (restart && live != nullptr && live(key) != 0)
    ESP_LOGI(TAG, "%s: %s applied", pkg.name, path);
  else if (restart && pkg.enabled && this->needed_by_(pkg) == nullptr)
    this->request_stop_(pkg, AfterStop::RESTART);
  else if (restart && pkg.enabled)
    ESP_LOGI(TAG, "%s: taken at its next start", pkg.name);
  return true;
}

bool PackageManager::option_park_(const char *name, const char *path, const char *value) {
  const size_t path_len = std::strlen(path);
  if (path_len == 0 || std::strpbrk(path, "\t\r\n=") != nullptr)
    return this->refuse_("%s has no option %s", name, path);
  if (std::strlen(value) > SETTING_VALUE_MAX || std::strpbrk(value, "\r\n") != nullptr)
    return this->refuse_("%s: no valid value for %s", name, path);
  char key[PARKED_KEY_SIZE];
  parked_key(path, path_len, key, sizeof(key));
  this->parked_set_(name, key, value);
  ESP_LOGI(TAG, "%s: %s %s", name, path, value[0] != '\0' ? "kept for its install" : "cleared");
  return true;
}

bool PackageManager::selection_park_(const char *name, const char *text) {
  if (std::strlen(text) > SELECTION_MAX || std::strpbrk(text, "\r\n") != nullptr ||
      (text[0] != '\0' && (std::strchr(text, ';') == nullptr || std::strchr(text, ';') != std::strrchr(text, ';'))))
    return this->refuse_("%s: invalid feature selection", name);
  this->parked_set_(name, SELECTION_KEY, text);
  if (text[0] != '\0') {
    ESP_LOGI(TAG, "%s: features %s, taken at its install", name, text);
  } else {
    ESP_LOGI(TAG, "%s: feature selection cleared", name);
  }
  return true;
}

const PackageManager::PendingText *PackageManager::parked_value_(const char *name, const char *key) const {
  for (const OptionPending &p : this->parked_values_) {
    if (std::string_view(p.name) == name && std::string_view(p.path) == key)
      return &p.value;
  }
  return nullptr;
}

void PackageManager::parked_set_(const char *name, const char *key, const char *value) {
  for (size_t i = 0; i < this->parked_values_.size(); i++) {
    OptionPending &p = this->parked_values_[i];
    if (std::string_view(p.name) != name || std::string_view(p.path) != key)
      continue;
    if (value[0] == '\0') {
      this->parked_values_.erase(this->parked_values_.begin() + i);
    } else {
      p.value.assign(value);
    }
    return;
  }
  if (value[0] != '\0')
    this->parked_values_.push_back(OptionPending{PendingText(name), PendingText(key), PendingText(value)});
}

void PackageManager::parked_drop_(const char *name) {
  for (size_t i = this->parked_values_.size(); i-- > 0;) {
    if (std::string_view(this->parked_values_[i].name) == name)
      this->parked_values_.erase(this->parked_values_.begin() + i);
  }
  if (this->parked_values_.empty())
    this->parked_values_.shrink_to_fit();
}

void PackageManager::parked_load_(uint32_t handle) {
  size_t length = 0;
  if (nvs_get_blob(handle, PARKED_KEY, nullptr, &length) != ESP_OK || length == 0)
    return;
  PendingText text;
  text.resize(length);
  if (nvs_get_blob(handle, PARKED_KEY, text.data(), &length) != ESP_OK)
    return;
  this->parked_sum_ = fnv1_hash(text.c_str());
  for (size_t start = 0; start < text.size();) {
    const size_t end = std::min(text.find('\n', start), text.size());
    const size_t key = text.find('\t', start);
    const size_t value = key < end ? text.find('\t', key + 1) : PendingText::npos;
    if (value < end)
      this->parked_set_(text.substr(start, key - start).c_str(), text.substr(key + 1, value - key - 1).c_str(),
                        text.substr(value + 1, end - value - 1).c_str());
    start = end + 1;
  }
}

void PackageManager::parked_keep_() {
  if (this->parked_sum_ == 0 && this->parked_values_.empty())
    return;
  if (!this->open_())
    return;
  PendingText text;
  for (const OptionPending &p : this->parked_values_) {
    if (this->find_(p.name.c_str()) == nullptr)
      text.append(p.name).append("\t").append(p.path).append("\t").append(p.value).append("\n");
  }
  const uint32_t sum = text.empty() ? 0 : fnv1_hash(text.c_str());
  if (sum == this->parked_sum_)
    return;
  this->parked_sum_ = sum;
  const size_t size = sizeof(storage::KvItem) + text.size();
  uint8_t *block = RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).allocate(size);
  if (block == nullptr)
    return;
  char *data = text.empty() ? nullptr : reinterpret_cast<char *>(block + sizeof(storage::KvItem));
  if (data != nullptr)
    std::memcpy(data, text.data(), text.size());
  auto *item = new (block) storage::KvItem{PARKED_KEY, data, storage::KV_BLOB, text.size()};
  auto release = [block, size](StorageError) {
    RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL).deallocate(block, size);
  };
  if (!this->kv_batch_(RESTORE_NS, item, 1, release))
    release(StorageError::STORAGE_ERROR_OK);
}

bool PackageManager::parked_read_(InstallTail *tail) {
  const char *text = tail->options;
  const size_t size = tail->options_len;
  if (text == nullptr || size == 0) {
    this->parked_drop_(tail->pkg->name);
    return false;
  }
  size_t count = 0;
  for (size_t pos = 0, end = 0; pos < size; pos = next_line(text, size, pos, &end))
    count++;
  RAMAllocator<ParkedOption> options(RAMAllocator<ParkedOption>::ALLOC_EXTERNAL);
  RAMAllocator<storage::KvRead> reads(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL);
  RAMAllocator<storage::KvItem> items(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL);
  ParkedOption *parked = options.allocate(count);
  storage::KvRead *parked_reads = reads.allocate(count);
  storage::KvItem *parked_items = items.allocate(count * 2);
  if (parked == nullptr || parked_reads == nullptr || parked_items == nullptr) {
    if (parked != nullptr)
      options.deallocate(parked, count);
    if (parked_reads != nullptr)
      reads.deallocate(parked_reads, count);
    if (parked_items != nullptr)
      items.deallocate(parked_items, count * 2);
    ESP_LOGE(TAG, "%s: no PSRAM to take over the values kept for its install", tail->pkg->name);
    return false;
  }
  size_t index = 0;
  for (size_t pos = 0, end = 0; pos < size && index < count; pos = next_line(text, size, pos, &end), index++) {
    next_line(text, size, pos, &end);
    ParkedOption &option = parked[index];
    const char *tab = static_cast<const char *>(std::memchr(text + pos, '\t', end - pos));
    option.line = text + pos;
    option.line_len = static_cast<uint16_t>(end - pos);
    option.path_len = static_cast<uint16_t>(tab != nullptr ? tab - (text + pos) : end - pos);
    parked_key(option.line, option.path_len, option.key, sizeof(option.key));
    option.stored = false;
    option.target[0] = '\0';
    option.value[0] = '\0';
    parked_reads[index] = storage::KvRead{option.key, option.value, sizeof(option.value), 0};
  }
  tail->parked = parked;
  tail->parked_reads = parked_reads;
  tail->parked_items = parked_items;
  tail->parked_count = count;
  for (size_t i = 0; i < count; i++) {
    const PendingText *kept = this->parked_value_(tail->pkg->name, parked[i].key);
    if (kept == nullptr || kept->empty() || kept->size() >= sizeof(parked[i].value))
      continue;
    std::memcpy(parked[i].value, kept->data(), kept->size());
    parked[i].value[kept->size()] = '\0';
    parked_reads[i].len = kept->size();
  }
  this->parked_drop_(tail->pkg->name);
  if (!this->pins_stored_read_(tail))
    this->parked_apply_(tail);
  return true;
}

static bool pin_line(const ParkedOption &option, const char **fields, size_t *lens) {
  return split_tabs(option.line, option.line_len, fields, lens, 5) == 5 && lens[1] == 3 &&
         std::memcmp(fields[1], "pin", 3) == 0 && lens[4] == 1 && (fields[4][0] == '1' || fields[4][0] == '2');
}

bool PackageManager::pins_stored_read_(InstallTail *tail) {
  RAMAllocator<storage::KvRead> reads(RAMAllocator<storage::KvRead>::ALLOC_EXTERNAL);
  tail->stored_reads = reads.allocate(tail->parked_count);
  if (tail->stored_reads == nullptr)
    return false;
  size_t count = 0;
  for (size_t i = 0; i < tail->parked_count; i++) {
    ParkedOption &option = tail->parked[i];
    const char *fields[5];
    size_t lens[5];
    if (tail->parked_reads[i].len != 0 || !pin_line(option, fields, lens))
      continue;
    option.stored = true;
    value_key(option.line, option.path_len, option.target, sizeof(option.target));
    tail->stored_reads[count++] = storage::KvRead{option.target, option.value, sizeof(option.value), 0};
  }
  if (count == 0)
    return false;
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(tail->pkg->name, ns, sizeof(ns));
#ifdef USE_ESP32_PREFERENCES_STORAGE
  if (storage::global_storage_worker != nullptr &&
      storage::global_storage_worker->async_kv_read(preferences::settings_store(), ns, tail->stored_reads, count,
                                                    [this, tail](StorageError) { this->parked_apply_(tail); }) ==
          StorageError::STORAGE_ERROR_OK)
    return true;
#endif
  for (size_t i = 0; i < count; i++) {
    if (!settings_read_str(ns, tail->stored_reads[i].key, tail->stored_reads[i].out, tail->stored_reads[i].cap))
      tail->stored_reads[i].out[0] = '\0';
  }
  return false;
}

void PackageManager::parked_apply_(InstallTail *tail) {
  Package &pkg = *tail->pkg;
  bool pin_lines = false;
  uint64_t taken = 0;
  for (size_t i = 0; i < tail->parked_count; i++) {
    ParkedOption &option = tail->parked[i];
    const char *fields[5];
    size_t lens[5];
    if (split_tabs(option.line, option.line_len, fields, lens, 5) != 5 || lens[1] != 3 ||
        std::memcmp(fields[1], "pin", 3) != 0)
      continue;
    const bool settable = lens[4] == 1 && (fields[4][0] == '1' || fields[4][0] == '2');
    pin_lines = pin_lines || settable;
    if (settable && tail->parked_reads[i].len != 0)
      continue;
    option.stored = option.stored && option.value[0] != '\0' &&
                    option_allowed(fields[1], lens[1], fields[3], lens[3], option.value);
    if (option.stored)
      continue;
    if (lens[2] != 1 || fields[2][0] != '?')
      taken |= pin_bit(pin_number(fields[2], lens[2]));
  }
  size_t count = 0;
  for (size_t i = 0; i < tail->parked_count; i++) {
    ParkedOption &option = tail->parked[i];
    if (tail->parked_reads[i].len == 0)
      continue;
    const char *fields[5];
    size_t lens[5];
    const bool editable = split_tabs(option.line, option.line_len, fields, lens, 5) == 5 && lens[4] == 1 &&
                          (fields[4][0] == '1' || fields[4][0] == '2');
    if (editable && option_allowed(fields[1], lens[1], fields[3], lens[3], option.value)) {
      value_key(option.line, option.path_len, option.target, sizeof(option.target));
      tail->parked_items[count++] = storage::KvItem{option.target, option.value};
      if (lens[1] == 3 && std::memcmp(fields[1], "pin", 3) == 0)
        taken |= pin_bit(pin_number(option.value, std::strlen(option.value)));
    } else {
      ESP_LOGE(TAG, "%s: the value kept for %.*s is dropped, %s", tail->pkg->name, static_cast<int>(option.path_len),
               option.line, editable ? "it is no valid value" : "the option cannot be changed on the device");
    }
    tail->parked_items[count++] = storage::KvItem{option.key, nullptr};
  }
  for (size_t i = 0; pin_lines && i < tail->parked_count; i++) {
    ParkedOption &option = tail->parked[i];
    const char *fields[5];
    size_t lens[5];
    if (!option.stored || !pin_line(option, fields, lens))
      continue;
    const int pin = pin_number(option.value, std::strlen(option.value));
    if (lens[2] == 1 && fields[2][0] == '?' &&
        ((taken & pin_bit(pin)) != 0 || this->pin_holder_(&pkg, pin, false, nullptr) != nullptr)) {
      option.stored = false;
    } else {
      taken |= pin_bit(pin);
    }
  }
  for (size_t i = 0; pin_lines && this->pins_board_ != 0 && i < tail->parked_count; i++) {
    ParkedOption &option = tail->parked[i];
    const char *fields[5];
    size_t lens[5];
    if (tail->parked_reads[i].len != 0 || option.stored || !pin_line(option, fields, lens) || lens[2] != 1 ||
        fields[2][0] != '?')
      continue;
    value_key(option.line, option.path_len, option.target, sizeof(option.target));
    int pin = -1;
    size_t start = 0;
    for (size_t at = 0; at <= lens[3] && pin < 0; at++) {
      if (at != lens[3] && fields[3][at] != ',')
        continue;
      const int candidate = pin_number(fields[3] + start, at - start);
      start = at + 1;
      if (candidate >= 0 && (taken & pin_bit(candidate)) == 0 &&
          this->pin_holder_(&pkg, candidate, true, nullptr) == nullptr)
        pin = candidate;
    }
    if (pin < 0)
      continue;
    taken |= pin_bit(pin);
    snprintf(option.value, sizeof(option.value), "GPIO%d", pin);
    tail->parked_items[count++] = storage::KvItem{option.target, option.value};
    ESP_LOGI(TAG, "%s: %.*s = GPIO%d (assigned)", pkg.name, static_cast<int>(option.path_len), option.line, pin);
  }
  tail->pins = taken;
  tail->parked_write = count;
  this->parked_store_(tail);
}

bool PackageManager::kv_waits_() const {
#ifdef USE_ESP32_PREFERENCES_STORAGE
  return storage::global_storage_worker != nullptr && !storage::global_storage_worker->is_failed();
#else
  return false;
#endif
}

void PackageManager::parked_store_(InstallTail *tail) {
  if (tail->parked_write == 0) {
    this->install_tail_(tail);
    return;
  }
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(tail->pkg->name, ns, sizeof(ns));
  if (this->kv_batch_(ns, tail->parked_items, tail->parked_write, [this, tail](StorageError err) {
        if (err != StorageError::STORAGE_ERROR_OK)
          ESP_LOGW(TAG, "%s: its option values were not stored", tail->pkg->name);
        this->install_tail_(tail);
      }))
    return;
  if (this->kv_waits_()) {
    this->defer([this, tail]() { this->parked_store_(tail); });
    return;
  }
  nvs_handle_t handle = 0;
  esp_err_t err = settings_open(ns, true, &handle);
  if (err != ESP_OK) {
    ESP_LOGW(TAG, "%s: its option values were not stored: %s", tail->pkg->name, esp_err_to_name(err));
    this->install_tail_(tail);
    return;
  }
  for (size_t i = 0; i < tail->parked_write; i++) {
    const storage::KvItem &item = tail->parked_items[i];
    err = item.value != nullptr ? nvs_set_str(handle, item.key, item.value) : nvs_erase_key(handle, item.key);
    if (err != ESP_OK && !(item.value == nullptr && err == ESP_ERR_NVS_NOT_FOUND))
      ESP_LOGW(TAG, "%s: its option value %s was not stored: %s", tail->pkg->name, item.key, esp_err_to_name(err));
  }
  err = nvs_commit(handle);
  nvs_close(handle);
  if (err != ESP_OK)
    ESP_LOGW(TAG, "%s: its option values were not stored: %s", tail->pkg->name, esp_err_to_name(err));
  this->install_tail_(tail);
}

const char *PackageManager::port_holder_(const char *name, const char *depends) {
  const char *mark = std::strchr(name, '_');
  if (mark == nullptr)
    return nullptr;
  const size_t prefix = static_cast<size_t>(mark - name) + 1;
  auto shares = [name, depends, prefix](const char *other, const char *other_depends) {
    if (std::strcmp(other, name) == 0 || std::strncmp(other, name, prefix) != 0)
      return false;
    return !each_group(depends, std::strlen(depends), [&](const char *dep, size_t len, bool soft) {
      return soft || len < prefix || std::memcmp(dep, name, prefix) != 0 || !hard_listed(other_depends, dep, len);
    });
  };
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (pkg.used && shares(pkg.name, pkg.depends))
      return pkg.name;
  }
#ifdef USE_PACKAGE_MANAGER_HTTP
  for (size_t i = 0; this->queue_ != nullptr && i < this->queue_count_; i++) {
    const AvailablePackage *pkg = this->find_available_(this->queue_[i]);
    if (pkg != nullptr && shares(pkg->name, pkg->depends))
      return pkg->name;
  }
#endif
  return nullptr;
}

bool PackageManager::group_installed_(const char *group, size_t len) {
  bool found = false;
  each_alternative(group, len, [this, &found](const char *alt) {
    found = this->find_(alt) != nullptr;
    return !found;
  });
  return found;
}

bool PackageManager::depends_back_(const char *group, size_t len, const char *owner) {
  bool back = false;
  each_alternative(group, len, [this, owner, &back](const char *alt) {
    const char *deps = nullptr;
    const Package *installed = this->find_(alt);
    if (installed != nullptr) {
      deps = installed->depends;
    }
#ifdef USE_PACKAGE_MANAGER_HTTP
    else if (const AvailablePackage *available = this->find_available_(alt)) {
      deps = available->depends;
    }
#endif
    if (deps == nullptr)
      return true;
    each_group(deps, std::strlen(deps), [owner, &back](const char *dep, size_t dep_len, bool soft) {
      if (soft)
        return false;
      each_alternative(dep, dep_len, [owner, &back](const char *name) {
        back = std::strcmp(name, owner) == 0;
        return !back;
      });
      return !back;
    });
    return !back;
  });
  return back;
}

const char *PackageManager::selection_text_(const char *name, storage::RamBuffer &stored, size_t *size) {
  if (this->choice_ != nullptr && std::strncmp(this->choice_->name, name, sizeof(this->choice_->name)) == 0)
    return this->choice_->text;
  return this->text_read_(name, SELECTION_KEY, stored, size) ? reinterpret_cast<const char *>(stored.get()) : nullptr;
}

bool PackageManager::features_merge_(const char *name, const char *features, const char *selection,
                                     StoreText &depends) {
  // Every added group stands in the features text with its separator
  const size_t cap = depends.size() + std::strlen(features) + 2;
  char *text = RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).allocate(cap);
  if (text == nullptr) {
    ESP_LOGE(TAG, "%s: no PSRAM for its dependencies", name);
    return false;
  }
  std::memcpy(text, depends.c_str(), depends.size() + 1);
  char *soft = std::strchr(text, ';');
  if (soft != nullptr)
    *soft = '\0';
  const size_t base = std::strlen(text);
  size_t used = base;
  bool fits = true;
  each_feature(features, [&](const PackageFeature &feature) {
    if (!feature_active(features, feature, selection))
      return true;
    if (!each_group(feature.depends, feature.depends_len, [this, name](const char *group, size_t len, bool) {
          return this->depends_back_(group, len, name) || this->group_installed_(group, len);
        })) {
      ESP_LOGI(TAG, "%s: feature %.*s off, its packages are not installed", name, static_cast<int>(feature.id_len), feature.id);
      return true;
    }
    fits = each_group(feature.depends, feature.depends_len, [&](const char *group, size_t len, bool) {
      if (this->depends_back_(group, len, name))
        return true;
      const bool listed = !each_group(text, used, [group, len](const char *known, size_t known_len, bool) {
        return known_len != len || std::memcmp(known, group, len) != 0;
      });
      if (listed)
        return true;
      if (used + 1 + len >= cap)
        return false;
      text[used] = used == base ? ';' : ',';
      std::memcpy(text + used + 1, group, len);
      used += 1 + len;
      text[used] = '\0';
      return true;
    });
    return fits;
  });
  const bool ok = fits && depends.assign(text, used);
  RAMAllocator<char>(RAMAllocator<char>::ALLOC_EXTERNAL).deallocate(text, cap);
  if (!ok)
    ESP_LOGE(TAG, "%s: the dependencies of its features could not be stored", name);
  return ok;
}

void PackageManager::features_commit_() {
  Package *pkg = this->choice_ != nullptr ? this->find_(this->choice_->name) : nullptr;
  if (pkg == nullptr)
    return;
  storage::RamBuffer stored;
  size_t size = 0;
  if (!this->text_read_(pkg->name, FEATURES_KEY, stored, &size)) {
    this->refuse_("%s has no optional features", pkg->name);
    return;
  }
  StoreText depends = pkg->depends;
  if (depends.size() != pkg->depends.size() ||
      !this->features_merge_(pkg->name, reinterpret_cast<const char *>(stored.get()), this->choice_->text, depends)) {
    this->refuse_("%s: features not changed, no PSRAM", pkg->name);
    return;
  }
  const bool same = std::strcmp(depends, pkg->depends) == 0;
  storage::RamBuffer chosen;
  size_t chosen_size = 0;
  if (same &&
      this->text_read_(pkg->name, SELECTION_KEY, chosen, &chosen_size) &&
      std::strcmp(reinterpret_cast<const char *>(chosen.get()), this->choice_->text) == 0) {
    ESP_LOGI(TAG, "%s: features unchanged", pkg->name);
    return;
  }
  if (!same) {
    pkg->depends = std::move(depends);
    this->tree_bind_(*pkg);
    this->write_entry_(*pkg);
  }
  if (this->setting_set(*pkg, SELECTION_KEY, this->choice_->text) != 0) {
    this->refuse_("%s: feature selection not saved", pkg->name);
    return;
  }
  ESP_LOGI(TAG, "%s: features %s", pkg->name, this->choice_->text);
  if (pkg->enabled) {
    this->enable_with_depends_(*pkg, 0);
    this->restart_with_users_(*pkg);
    if (!safe_mode_active())
      this->load();
  }
}

bool PackageManager::choice_set_(const std::string &name, const std::string &features, const std::string &prefer) {
  this->last_error_[0] = '\0';
  if (this->update_refuses_())
    return false;
  bool busy = this->installing_ || this->choice_ != nullptr;
#ifdef USE_PACKAGE_MANAGER_HTTP
  busy = busy || this->queue_count_ > 0 || this->refreshing_;
#endif
  if (busy)
    return this->refuse_("%s: not changed, the package manager is busy", name.c_str());
  if (name.empty() || name.size() >= sizeof(StoreEntry::name) || features.size() + prefer.size() + 1 > SELECTION_MAX ||
      features.find_first_of(";\n") != std::string::npos || prefer.find_first_of(";\n") != std::string::npos)
    return this->refuse_("%s: invalid feature selection", name.c_str());
  std::string key = name;
  for (char &c : key)
    c = c == '-' ? '_' : c;
  if (!this->features_known_(key.c_str(), features))
    return false;
  InstallChoice *choice = RAMAllocator<InstallChoice>(RAMAllocator<InstallChoice>::ALLOC_EXTERNAL).allocate(1);
  if (choice == nullptr)
    return this->refuse_("%s: no PSRAM for the feature selection", name.c_str());
  copy_field(choice->name, sizeof(choice->name), name.c_str());
  for (char *c = choice->name; *c != '\0'; c++)
    *c = *c == '-' ? '_' : *c;
  snprintf(choice->text, sizeof(choice->text), "%s;%s", features.c_str(), prefer.c_str());
  choice->apply = false;
  this->choice_ = choice;
  return true;
}

bool PackageManager::features_known_(const char *name, const std::string &features) {
  if (features.empty())
    return true;
  storage::RamBuffer stored;
  size_t size = 0;
  const char *definition = nullptr;
  bool listed = this->find_(name) != nullptr;
  if (listed && this->text_read_(name, FEATURES_KEY, stored, &size) && size > 0)
    definition = reinterpret_cast<const char *>(stored.get());
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (definition == nullptr) {
    const AvailablePackage *pkg = this->available_ != nullptr ? this->find_available_(name) : nullptr;
    listed = listed || pkg != nullptr;
    definition = pkg != nullptr ? pkg->features : nullptr;
  }
#endif
  if (definition == nullptr)
    return listed ? this->refuse_("%s has no optional features", name) : true;
  bool known = true;
  each_group(features.c_str(), features.size(), [&](const char *id, size_t len, bool) {
    bool found = false;
    each_feature(definition, [&](const PackageFeature &feature) {
      found = feature.id_len == len && std::memcmp(feature.id, id, len) == 0;
      return !found;
    });
    if (!found)
      known = this->refuse_("%s has no feature %.*s", name, static_cast<int>(len), id);
    return known;
  });
  return known;
}

void PackageManager::choice_free_() {
  if (this->choice_ != nullptr)
    RAMAllocator<InstallChoice>(RAMAllocator<InstallChoice>::ALLOC_EXTERNAL).deallocate(this->choice_, 1);
  this->choice_ = nullptr;
}

bool PackageManager::set_features(const std::string &name, const std::string &features, const std::string &prefer) {
  this->last_error_[0] = '\0';
  if (!this->open_())
    return false;
  Package *pkg = this->find_(name.c_str());
  if (pkg == nullptr) {
    if (!this->selected_(name.c_str()))
      return this->refuse_("%s is not installed", name.c_str());
    if (features.find(';') != std::string::npos || prefer.find(';') != std::string::npos)
      return this->refuse_("%s: invalid feature selection", name.c_str());
    if (!this->features_known_(name.c_str(), features))
      return false;
    return this->selection_park_(name.c_str(), (features + ";" + prefer).c_str());
  }
  if (this->is_core_(*pkg, 0) && this->core_names_ == nullptr)
    return this->refuse_("%s is a corepackage: its features come from the board (coreinstaller)", pkg->name);
  storage::RamBuffer stored;
  size_t size = 0;
  if (!this->text_read_(pkg->name, FEATURES_KEY, stored, &size) || size == 0)
    return this->refuse_("%s has no optional features", pkg->name);
  if (!this->choice_set_(pkg->name, features, prefer))
    return false;
  this->choice_->apply = true;
  const char *definition = reinterpret_cast<const char *>(stored.get());
  bool missing = false;
  each_feature(definition, [&](const PackageFeature &feature) {
    if (!feature_active(definition, feature, this->choice_->text))
      return true;
    missing = !each_group(feature.depends, feature.depends_len,
                          [this](const char *group, size_t len, bool) { return this->group_installed_(group, len); });
    return !missing;
  });
  if (!missing) {
    this->features_commit_();
    this->choice_free_();
    return this->last_error_[0] == '\0';
  }
#ifdef USE_PACKAGE_MANAGER_HTTP
  if (this->available_ == nullptr) {
    this->choice_free_();
    return this->refuse_("%s: no repository index loaded, refresh first", pkg->name);
  }
  if (!this->queue_open_(pkg->name)) {
    this->choice_free_();
    return false;
  }
  bool ok = true;
  each_feature(definition, [&](const PackageFeature &feature) {
    if (!feature_active(definition, feature, this->choice_->text) ||
        this->feature_open_(feature, selection_prefer(this->choice_->text)))
      return true;
    ok = each_group(feature.depends, feature.depends_len, [&](const char *group, size_t len, bool) {
      return this->queue_group_(pkg->name, group, len, this->choice_->text, 0);
    });
    return ok;
  });
  if (!ok) {
    this->queue_end_();
    return false;
  }
  this->queue_pos_ = 0;
  this->cancel_timeout(AVAILABLE_TIMEOUT);
  return this->queue_next_();
#else
  this->choice_free_();
  return this->refuse_("%s: the packages of the selected features are not installed", pkg->name);
#endif
}

bool PackageManager::features_text(const std::string &name, std::string &definition, std::string &selection) {
  definition.clear();
  selection.clear();
  if (!this->open_())
    return false;
#ifdef USE_PACKAGE_MANAGER_HTTP
  const AvailablePackage *available = this->find_available_(name.c_str());
  if (available != nullptr && available->features != nullptr)
    definition = available->features;
#endif
  storage::RamBuffer data;
  size_t size = 0;
  if (definition.empty() && this->text_read_(name.c_str(), FEATURES_KEY, data, &size))
    definition.assign(reinterpret_cast<const char *>(data.get()), size);
  storage::RamBuffer chosen;
  if (this->text_read_(name.c_str(), SELECTION_KEY, chosen, &size))
    selection.assign(reinterpret_cast<const char *>(chosen.get()), size);
  return !definition.empty();
}

#ifdef USE_JSON
void PackageManager::dump_files(const std::string &name, JsonObject root) {
  root["name"] = name;
  JsonArray list = root["files"].to<JsonArray>();
  const Package *pkg = this->find_(name.c_str());
  root["installed"] = pkg != nullptr;
  if (pkg == nullptr)
    return;
  storage::RamBuffer data;
  size_t size = 0;
  if (!this->files_read_(*pkg, FILES_KEY, data, &size))
    return;
  const char *text = reinterpret_cast<const char *>(data.get());
  for (size_t pos = 0, end = 0; pos < size; pos = next_line(text, size, pos, &end)) {
    next_line(text, size, pos, &end);
    if (end > pos)
      list.add(std::string(text + pos, end - pos));
  }
}

void PackageManager::dump_options(const std::string &name, JsonObject root) {
  root["name"] = name;
  JsonArray list = root["options"].to<JsonArray>();
  const Package *pkg = this->find_(name.c_str());
  root["installed"] = pkg != nullptr;
  if (pkg == nullptr)
    return;
  this->dump_records_(*pkg, root["records"].to<JsonObject>());
  storage::RamBuffer data;
  size_t size = 0;
  if (!this->files_read_(*pkg, OPTIONS_KEY, data, &size))
    return;
  bool pins_listed = false;
  uint64_t pins_used = 0;
  const char *text = reinterpret_cast<const char *>(data.get());
  int index = 0;
  for (size_t pos = 0, end = 0; pos < size; pos = next_line(text, size, pos, &end), index++) {
    next_line(text, size, pos, &end);
    const char *fields[5];
    size_t lens[5];
    if (split_tabs(text + pos, end - pos, fields, lens, 5) != 5)
      continue;
    const bool secret = is_secret(fields[1], lens[1]);
    JsonObject option = list.add<JsonObject>();
    option["path"] = std::string(fields[0], lens[0]);
    option["type"] = std::string(fields[1], lens[1]);
    option["value"] = secret ? std::string() : std::string(fields[2], lens[2]);
    option["editable"] = lens[4] == 1 && (fields[4][0] == '1' || fields[4][0] == '2');
    option["basic"] = lens[4] == 1 && fields[4][0] == '2';
    char key[SETTING_KEY_MAX + 1];
    value_key(fields[0], lens[0], key, sizeof(key));
    char set[SETTING_VALUE_MAX + 1];
    const bool saved = this->setting_get(*pkg, key, set, sizeof(set)) > 0;
    const bool pin_kind = lens[1] == 3 && std::memcmp(fields[1], "pin", 3) == 0;
    if (pin_kind && !pins_listed) {
      pins_listed = true;
      for (int pin = 0; pin < 64; pin++) {
        if (this->pin_holder_(pkg, pin, true, nullptr) != nullptr)
          pins_used |= pin_bit(pin);
      }
    }
    const uint64_t own =
        pin_kind ? pin_bit(saved ? pin_number(set, std::strlen(set)) : pin_number(fields[2], lens[2])) : 0;
    JsonArray allowed = option["allowed"].to<JsonArray>();
    size_t start = 0;
    for (size_t i = 0; i <= lens[3]; i++) {
      if (i == lens[3] || fields[3][i] == ',') {
        if (i > start && !(pin_kind && fields[3][start] == PIN_HUB_MARK) &&
            (!pin_kind || (pin_bit(pin_number(fields[3] + start, i - start)) & pins_used & ~own) == 0))
          allowed.add(std::string(fields[3] + start, i - start));
        start = i + 1;
      }
    }
    if (pin_kind && lens[3] > 0 && fields[3][lens[3] - 1] == PIN_HUB_MARK) {
      for (const PinHub *hub = pin_hub_first(); hub != nullptr; hub = hub->next) {
        for (int pin = 0; pin < PIN_HUB_PINS_MAX; pin++) {
          const char *user = hub->has(pin) ? hub->holder(pin) : nullptr;
          if (hub->has(pin) && (user == nullptr || std::strcmp(user, pkg->name) == 0))
            allowed.add(str_sprintf("%s:%d", hub->name(), pin));
        }
      }
    }
    if (secret) {
      option["set"] = saved;
    } else if (saved) {
      option["set"] = set;
    }
  }
}
#endif

int PackageManager::setting_get(const Package &pkg, const char *key, char *out, size_t len) {
  if (key == nullptr || key[0] == '\0' || std::strlen(key) > SETTING_KEY_MAX || out == nullptr || len == 0)
    return -1;
  char ns[NVS_NS_NAME_MAX_SIZE];
  settings_namespace(pkg, ns, sizeof(ns));
  nvs_handle_t handle = 0;
  if (settings_open(ns, false, &handle) != ESP_OK)
    return -1;
  size_t size = len;
  esp_err_t err = nvs_get_str(handle, key, out, &size);
  nvs_close(handle);
  return err == ESP_OK ? static_cast<int>(size > 0 ? size - 1 : 0) : -1;
}

int PackageManager::setting_set(const Package &pkg, const char *key, const char *value) {
  return value != nullptr && this->name_setting_(pkg.name, key, value) ? 0 : -1;
}

bool PackageManager::name_setting_(const char *name, const char *key, const char *value) {
  if (key == nullptr || key[0] == '\0' || std::strlen(key) > SETTING_KEY_MAX || std::strchr(key, '=') != nullptr ||
      (value != nullptr && (std::strlen(value) > SETTING_VALUE_MAX || std::strchr(value, '\n') != nullptr)))
    return false;
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(name, ns, sizeof(ns));
  struct Pending {
    storage::KvItem item;
    char key[SETTING_KEY_MAX + 1];
    char value[SETTING_VALUE_MAX + 1];
  };
  RAMAllocator<Pending> allocator(RAMAllocator<Pending>::ALLOC_EXTERNAL);
  Pending *pending = allocator.allocate(1);
  if (pending != nullptr) {
    std::strcpy(pending->key, key);
    if (value != nullptr)
      std::strcpy(pending->value, value);
    pending->item = storage::KvItem{pending->key, value != nullptr ? pending->value : nullptr};
    if (this->kv_batch_(ns, &pending->item, 1, [this, pending](StorageError) {
          RAMAllocator<Pending>(RAMAllocator<Pending>::ALLOC_EXTERNAL).deallocate(pending, 1);
          this->changed_();
        }))
      return true;
    allocator.deallocate(pending, 1);
  }
  nvs_handle_t handle = 0;
  if (settings_open(ns, true, &handle) != ESP_OK)
    return false;
  esp_err_t err = value != nullptr ? nvs_set_str(handle, key, value) : nvs_erase_key(handle, key);
  if (value == nullptr && err == ESP_ERR_NVS_NOT_FOUND)
    err = ESP_OK;
  if (err == ESP_OK)
    err = nvs_commit(handle);
  nvs_close(handle);
  return err == ESP_OK;
}

static const char *const RECORD_LISTS_KEY = ".rl";
static constexpr size_t RECORD_PATH_MAX = 3 * (PackageManager::RECORD_NAME_MAX + 1) + 4;

static bool record_name_ok(const char *s, size_t len) {
  if (len == 0 || len > PackageManager::RECORD_NAME_MAX)
    return false;
  for (size_t i = 0; i < len; i++) {
    const char c = s[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
      return false;
  }
  return true;
}

static void record_key(char prefix, const char *text, char *out, size_t size) {
  parked_key(text, std::strlen(text), out, size);
  out[0] = prefix;
}

static bool csv_has(const char *csv, const char *name) {
  const size_t len = std::strlen(name);
  for (const char *at = csv; *at != '\0';) {
    const char *comma = std::strchr(at, ',');
    const size_t part = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
    if (part == len && std::memcmp(at, name, len) == 0)
      return true;
    if (comma == nullptr)
      break;
    at = comma + 1;
  }
  return false;
}

static bool csv_add(char *csv, size_t cap, const char *name) {
  if (csv_has(csv, name))
    return true;
  const size_t used = std::strlen(csv);
  const size_t len = std::strlen(name);
  if (used + (used != 0 ? 1 : 0) + len + 1 > cap)
    return false;
  if (used != 0)
    csv[used] = ',';
  std::memcpy(csv + used + (used != 0 ? 1 : 0), name, len + 1);
  return true;
}

static void csv_remove(char *csv, const char *name) {
  const size_t len = std::strlen(name);
  for (char *at = csv; *at != '\0';) {
    char *comma = std::strchr(at, ',');
    const size_t part = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
    if (part == len && std::memcmp(at, name, len) == 0) {
      if (comma != nullptr) {
        std::memmove(at, comma + 1, std::strlen(comma + 1) + 1);
      } else if (at != csv) {
        at[-1] = '\0';
      } else {
        at[0] = '\0';
      }
      return;
    }
    if (comma == nullptr)
      return;
    at = comma + 1;
  }
}

static bool settings_read_str(const char *ns, const char *key, char *out, size_t len) {
  out[0] = '\0';
  nvs_handle_t handle = 0;
  if (settings_open(ns, false, &handle) != ESP_OK)
    return false;
  size_t size = len;
  const bool ok = nvs_get_str(handle, key, out, &size) == ESP_OK;
  nvs_close(handle);
  if (!ok)
    out[0] = '\0';
  return ok;
}

struct PackageManager::RecordOp {
  char name[RECORD_NAME_MAX + 1];
  char list[RECORD_NAME_MAX + 1];
  char record[RECORD_NAME_MAX + 1];
  char field[RECORD_NAME_MAX + 1];
  char value[SETTING_VALUE_MAX + 1];
  bool remove;
  char ns[NVS_NS_NAME_MAX_SIZE];
  char lists[SETTING_VALUE_MAX + 1];
  char fields[SETTING_VALUE_MAX + 1];
  char count[8];
  char *names;
  size_t names_cap;
  char *chunks;
  size_t chunk_count;
  storage::KvItem *items;
  char (*keys)[SETTING_KEY_MAX + 1];
  size_t item_count;
  size_t item_cap;
};

static void record_op_free(PackageManager::RecordOp *op) {
  if (op == nullptr)
    return;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  if (op->names != nullptr)
    chars.deallocate(op->names, op->names_cap);
  if (op->chunks != nullptr)
    chars.deallocate(op->chunks, op->chunk_count * (SETTING_VALUE_MAX + 1));
  if (op->items != nullptr)
    RAMAllocator<storage::KvItem>(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL).deallocate(op->items, op->item_cap);
  if (op->keys != nullptr)
    chars.deallocate(reinterpret_cast<char *>(op->keys), op->item_cap * (SETTING_KEY_MAX + 1));
  RAMAllocator<PackageManager::RecordOp>(RAMAllocator<PackageManager::RecordOp>::ALLOC_EXTERNAL).deallocate(op, 1);
}

bool PackageManager::set_record(const std::string &name, const std::string &list, const std::string &record,
                                const std::string &field, const std::string &value) {
  this->last_error_[0] = '\0';
  if (!this->open_())
    return false;
  if (this->find_(name.c_str()) == nullptr && !this->selected_(name.c_str()))
    return this->refuse_("%s is not installed", name.c_str());
  return this->record_queue_(name.c_str(), list.c_str(), record.c_str(), field.c_str(), value.c_str(), false);
}

bool PackageManager::remove_record(const std::string &name, const std::string &list, const std::string &record) {
  this->last_error_[0] = '\0';
  if (!this->open_())
    return false;
  if (this->find_(name.c_str()) == nullptr && !this->selected_(name.c_str()))
    return this->refuse_("%s is not installed", name.c_str());
  return this->record_queue_(name.c_str(), list.c_str(), record.c_str(), "", "", true);
}

bool PackageManager::add_record_listener(const char *name, RecordListener fn, void *ctx) {
  if (name == nullptr || fn == nullptr || std::strlen(name) > RECORD_NAME_MAX)
    return false;
  RecordListenerEntry entry{};
  std::strcpy(entry.name, name);
  entry.fn = fn;
  entry.ctx = ctx;
  this->record_listeners_.push_back(entry);
  return true;
}

void PackageManager::remove_record_listener(RecordListener fn, void *ctx) {
  for (size_t i = 0; i < this->record_listeners_.size();) {
    if (this->record_listeners_[i].fn == fn && this->record_listeners_[i].ctx == ctx) {
      this->record_listeners_.erase(this->record_listeners_.begin() + i);
    } else {
      i++;
    }
  }
}

int PackageManager::record_names(const char *name, const char *list, char *out, size_t len) {
  if (out == nullptr || len == 0)
    return -1;
  out[0] = '\0';
  if (name == nullptr || list == nullptr || !record_name_ok(list, std::strlen(list)))
    return -1;
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(name, ns, sizeof(ns));
  char key[SETTING_KEY_MAX + 1];
  char count[8];
  record_key('n', list, key, sizeof(key));
  if (!settings_read_str(ns, key, count, sizeof(count)))
    return 0;
  const int chunks = std::atoi(count);
  size_t used = 0;
  for (int i = 0; i < chunks; i++) {
    char chunk[SETTING_VALUE_MAX + 1];
    char chunk_key[SETTING_KEY_MAX + 1];
    record_key('i', list, chunk_key, sizeof(chunk_key));
    snprintf(chunk_key + std::strlen(chunk_key), sizeof(chunk_key) - std::strlen(chunk_key), "%d", i);
    if (!settings_read_str(ns, chunk_key, chunk, sizeof(chunk)) || chunk[0] == '\0')
      continue;
    const size_t add = std::strlen(chunk);
    if (used + (used != 0 ? 1 : 0) + add + 1 > len)
      return -1;
    if (used != 0)
      out[used++] = ',';
    std::memcpy(out + used, chunk, add + 1);
    used += add;
  }
  return static_cast<int>(used);
}

int PackageManager::record_get(const char *name, const char *list, const char *record, const char *field, char *out,
                               size_t len) {
  if (out == nullptr || len == 0)
    return -1;
  out[0] = '\0';
  if (name == nullptr || list == nullptr || record == nullptr || field == nullptr)
    return -1;
  char path[RECORD_PATH_MAX];
  snprintf(path, sizeof(path), "%s[%s].%s", list, record, field);
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(name, ns, sizeof(ns));
  char key[SETTING_KEY_MAX + 1];
  value_key(path, std::strlen(path), key, sizeof(key));
  return settings_read_str(ns, key, out, len) ? static_cast<int>(std::strlen(out)) : -1;
}

#ifdef USE_JSON
void PackageManager::dump_records_(const Package &pkg, JsonObject root) {
  char ns[NVS_NS_NAME_MAX_SIZE];
  name_namespace(pkg.name, ns, sizeof(ns));
  char lists[SETTING_VALUE_MAX + 1];
  if (!settings_read_str(ns, RECORD_LISTS_KEY, lists, sizeof(lists)) || lists[0] == '\0')
    return;
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  const size_t cap = 16 * (SETTING_VALUE_MAX + 1);
  char *names = chars.allocate(cap);
  if (names == nullptr)
    return;
  for (const char *list = lists; *list != '\0';) {
    const char *list_end = std::strchr(list, ',');
    char list_name[RECORD_NAME_MAX + 1];
    snprintf(list_name, sizeof(list_name), "%.*s",
             static_cast<int>(list_end != nullptr ? list_end - list : std::strlen(list)), list);
    JsonArray records = root[std::string(list_name)].to<JsonArray>();
    if (this->record_names(pkg.name, list_name, names, cap) > 0) {
      for (const char *rec = names; *rec != '\0';) {
        const char *rec_end = std::strchr(rec, ',');
        char rec_name[RECORD_NAME_MAX + 1];
        snprintf(rec_name, sizeof(rec_name), "%.*s",
                 static_cast<int>(rec_end != nullptr ? rec_end - rec : std::strlen(rec)), rec);
        JsonObject record = records.add<JsonObject>();
        record["name"] = std::string(rec_name);
        JsonObject values = record["fields"].to<JsonObject>();
        char rec_path[RECORD_PATH_MAX];
        snprintf(rec_path, sizeof(rec_path), "%s[%s]", list_name, rec_name);
        char fields_key[SETTING_KEY_MAX + 1];
        record_key('f', rec_path, fields_key, sizeof(fields_key));
        char fields[SETTING_VALUE_MAX + 1];
        if (settings_read_str(ns, fields_key, fields, sizeof(fields))) {
          for (const char *field = fields; *field != '\0';) {
            const char *field_end = std::strchr(field, ',');
            char field_name[RECORD_NAME_MAX + 1];
            snprintf(field_name, sizeof(field_name), "%.*s",
                     static_cast<int>(field_end != nullptr ? field_end - field : std::strlen(field)), field);
            char value[SETTING_VALUE_MAX + 1];
            const bool saved = this->record_get(pkg.name, list_name, rec_name, field_name, value, sizeof(value)) > 0;
            if (std::strcmp(field_name, "secret") == 0 || std::strcmp(field_name, "password") == 0) {
              values[std::string(field_name)] = saved;
            } else {
              values[std::string(field_name)] = saved ? std::string(value) : std::string();
            }
            if (field_end == nullptr)
              break;
            field = field_end + 1;
          }
        }
        if (rec_end == nullptr)
          break;
        rec = rec_end + 1;
      }
    }
    if (list_end == nullptr)
      break;
    list = list_end + 1;
  }
  chars.deallocate(names, cap);
}
#endif

bool PackageManager::record_queue_(const char *name, const char *list, const char *record, const char *field,
                                   const char *value, bool remove) {
  if (name == nullptr || name[0] == '\0' || std::strlen(name) >= sizeof(StoreEntry::name) ||
      std::strlen(name) > RECORD_NAME_MAX)
    return this->refuse_("no package name");
  if (!record_name_ok(list, std::strlen(list)) || !record_name_ok(record, std::strlen(record)) ||
      (!remove && !record_name_ok(field, std::strlen(field))))
    return this->refuse_("%s: names of lists, records and fields are letters, digits, '_' and '-', up to %u",
                         name, static_cast<unsigned>(RECORD_NAME_MAX));
  if (std::strlen(value) > SETTING_VALUE_MAX || std::strpbrk(value, "\r\n") != nullptr)
    return this->refuse_("%s: no valid value for %s[%s].%s", name, list, record, field);
  RecordOp *op = RAMAllocator<RecordOp>(RAMAllocator<RecordOp>::ALLOC_EXTERNAL).allocate(1);
  if (op == nullptr)
    return this->refuse_("%s: no memory for the record", name);
  std::memset(op, 0, sizeof(RecordOp));
  std::strcpy(op->name, name);
  std::strcpy(op->list, list);
  std::strcpy(op->record, record);
  std::strcpy(op->field, field);
  std::strcpy(op->value, value);
  op->remove = remove;
  this->record_ops_.push_back(op);
  if (this->record_ops_.size() == 1)
    this->record_next_();
  return true;
}

void PackageManager::record_next_() {
  while (!this->record_ops_.empty()) {
    RecordOp *op = this->record_ops_.front();
    if (this->record_apply_(op))
      return;
    ESP_LOGE(TAG, "%s: record %s[%s] not saved", op->name, op->list, op->record);
    this->record_ops_.erase(this->record_ops_.begin());
    record_op_free(op);
  }
}

bool PackageManager::record_apply_(RecordOp *op) {
  RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
  name_namespace(op->name, op->ns, sizeof(op->ns));
  char rec_path[RECORD_PATH_MAX];
  snprintf(rec_path, sizeof(rec_path), "%s[%s]", op->list, op->record);
  char fields_key[SETTING_KEY_MAX + 1];
  char count_key[SETTING_KEY_MAX + 1];
  char chunk_base[SETTING_KEY_MAX + 1];
  record_key('f', rec_path, fields_key, sizeof(fields_key));
  record_key('n', op->list, count_key, sizeof(count_key));
  record_key('i', op->list, chunk_base, sizeof(chunk_base));
  settings_read_str(op->ns, RECORD_LISTS_KEY, op->lists, sizeof(op->lists));
  settings_read_str(op->ns, fields_key, op->fields, sizeof(op->fields));
  settings_read_str(op->ns, count_key, op->count, sizeof(op->count));
  const size_t old_chunks = static_cast<size_t>(std::max(0, std::atoi(op->count)));
  op->names_cap = (old_chunks + 1) * (SETTING_VALUE_MAX + 1) + RECORD_NAME_MAX + 2;
  op->names = chars.allocate(op->names_cap);
  if (op->names == nullptr)
    return false;
  op->names[0] = '\0';
  for (size_t i = 0; i < old_chunks; i++) {
    char key[SETTING_KEY_MAX + 1];
    snprintf(key, sizeof(key), "%s%u", chunk_base, static_cast<unsigned>(i));
    char chunk[SETTING_VALUE_MAX + 1];
    if (settings_read_str(op->ns, key, chunk, sizeof(chunk)) && chunk[0] != '\0') {
      const size_t used = std::strlen(op->names);
      if (used != 0)
        op->names[used] = ',';
      std::strcpy(op->names + used + (used != 0 ? 1 : 0), chunk);
    }
  }
  const size_t field_count = op->fields[0] == '\0' ? 0 : static_cast<size_t>(std::count(op->fields, op->fields + std::strlen(op->fields), ',')) + 1;
  op->item_cap = field_count + 2 * (old_chunks + 1) + 8;
  op->items = RAMAllocator<storage::KvItem>(RAMAllocator<storage::KvItem>::ALLOC_EXTERNAL).allocate(op->item_cap);
  op->keys = reinterpret_cast<char (*)[SETTING_KEY_MAX + 1]>(chars.allocate(op->item_cap * (SETTING_KEY_MAX + 1)));
  if (op->items == nullptr || op->keys == nullptr)
    return false;
  auto add = [op](const char *key, const char *value) {
    if (op->item_count >= op->item_cap)
      return false;
    std::strcpy(op->keys[op->item_count], key);
    op->items[op->item_count] = storage::KvItem{op->keys[op->item_count], value};
    op->item_count++;
    return true;
  };
  if (op->remove) {
    for (const char *at = op->fields; *at != '\0';) {
      const char *comma = std::strchr(at, ',');
      const size_t part = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
      char path[RECORD_PATH_MAX];
      snprintf(path, sizeof(path), "%s.%.*s", rec_path, static_cast<int>(part), at);
      char key[SETTING_KEY_MAX + 1];
      value_key(path, std::strlen(path), key, sizeof(key));
      if (!add(key, nullptr))
        return false;
      if (comma == nullptr)
        break;
      at = comma + 1;
    }
    if (!add(fields_key, nullptr))
      return false;
    csv_remove(op->names, op->record);
  } else {
    char path[RECORD_PATH_MAX];
    snprintf(path, sizeof(path), "%s.%s", rec_path, op->field);
    char key[SETTING_KEY_MAX + 1];
    value_key(path, std::strlen(path), key, sizeof(key));
    if (!add(key, op->value[0] != '\0' ? op->value : nullptr))
      return false;
    if (!csv_add(op->fields, sizeof(op->fields), op->field)) {
      this->refuse_("%s: record %s has too many fields", op->name, rec_path);
      return false;
    }
    if (!add(fields_key, op->fields))
      return false;
    if (!csv_add(op->names, op->names_cap, op->record))
      return false;
  }
  const size_t names_len = std::strlen(op->names);
  op->chunk_count = names_len == 0 ? 0 : names_len / (SETTING_VALUE_MAX / 2) + 1;
  if (op->chunk_count != 0) {
    op->chunks = chars.allocate(op->chunk_count * (SETTING_VALUE_MAX + 1));
    if (op->chunks == nullptr)
      return false;
  }
  size_t written = 0;
  const char *at = op->names;
  while (*at != '\0' && written < op->chunk_count) {
    char *chunk = op->chunks + written * (SETTING_VALUE_MAX + 1);
    chunk[0] = '\0';
    while (*at != '\0') {
      const char *comma = std::strchr(at, ',');
      const size_t part = comma != nullptr ? static_cast<size_t>(comma - at) : std::strlen(at);
      const size_t used = std::strlen(chunk);
      if (used + (used != 0 ? 1 : 0) + part > SETTING_VALUE_MAX)
        break;
      if (used != 0)
        chunk[used] = ',';
      std::memcpy(chunk + used + (used != 0 ? 1 : 0), at, part);
      chunk[used + (used != 0 ? 1 : 0) + part] = '\0';
      at = comma != nullptr ? comma + 1 : at + part;
    }
    char key[SETTING_KEY_MAX + 1];
    snprintf(key, sizeof(key), "%s%u", chunk_base, static_cast<unsigned>(written));
    if (!add(key, chunk))
      return false;
    written++;
  }
  for (size_t i = written; i < old_chunks; i++) {
    char key[SETTING_KEY_MAX + 1];
    snprintf(key, sizeof(key), "%s%u", chunk_base, static_cast<unsigned>(i));
    if (!add(key, nullptr))
      return false;
  }
  snprintf(op->count, sizeof(op->count), "%u", static_cast<unsigned>(written));
  if (!add(count_key, written != 0 ? op->count : nullptr))
    return false;
  if (written != 0) {
    if (!csv_add(op->lists, sizeof(op->lists), op->list))
      return false;
  } else {
    csv_remove(op->lists, op->list);
  }
  if (!add(RECORD_LISTS_KEY, op->lists[0] != '\0' ? op->lists : nullptr))
    return false;
  return this->kv_batch_(op->ns, op->items, op->item_count,
                         [this, op](StorageError err) { this->record_done_(op, err == StorageError::STORAGE_ERROR_OK); });
}

void PackageManager::record_done_(RecordOp *op, bool ok) {
  if (ok) {
    ESP_LOGI(TAG, "%s: record %s[%s]%s%s %s", op->name, op->list, op->record, op->remove ? "" : ".",
             op->remove ? "" : op->field, op->remove ? "removed" : "saved");
    for (size_t i = 0; i < this->record_listeners_.size(); i++) {
      const RecordListenerEntry entry = this->record_listeners_[i];
      if (std::strcmp(entry.name, op->name) == 0)
        entry.fn(entry.ctx, op->list, op->record);
    }
    this->changed_();
  } else {
    ESP_LOGE(TAG, "%s: record %s[%s] not saved", op->name, op->list, op->record);
  }
  if (!this->record_ops_.empty() && this->record_ops_.front() == op)
    this->record_ops_.erase(this->record_ops_.begin());
  record_op_free(op);
  this->record_next_();
}

bool PackageManager::record_line_(const char *name, const char *key, size_t key_len, const char *value) {
  const char *open = static_cast<const char *>(std::memchr(key, '[', key_len));
  const char *close = open != nullptr ? static_cast<const char *>(std::memchr(open, ']', key_len - (open - key)))
                                      : nullptr;
  if (open == nullptr || close == nullptr)
    return this->refuse_("%s: %.*s is no record line", name, static_cast<int>(key_len), key);
  char list[RECORD_NAME_MAX + 2];
  char record[RECORD_NAME_MAX + 2];
  char field[RECORD_NAME_MAX + 2];
  const size_t list_len = static_cast<size_t>(open - key);
  const size_t record_len = static_cast<size_t>(close - open - 1);
  const size_t rest = key_len - static_cast<size_t>(close + 1 - key);
  if (list_len > RECORD_NAME_MAX || record_len > RECORD_NAME_MAX || (rest != 0 && (close[1] != '.' ||
                                                                                   rest - 1 > RECORD_NAME_MAX)))
    return this->refuse_("%s: %.*s is no record line", name, static_cast<int>(key_len), key);
  std::memcpy(list, key, list_len);
  list[list_len] = '\0';
  std::memcpy(record, open + 1, record_len);
  record[record_len] = '\0';
  if (rest == 0)
    return this->record_queue_(name, list, record, "", "", true);
  std::memcpy(field, close + 2, rest - 1);
  field[rest - 1] = '\0';
  return this->record_queue_(name, list, record, field, value, false);
}

#ifdef USE_PREFERENCES_BACKUP
static void append_json_text(std::string &out, const char *text, size_t len) {
  for (size_t i = 0; i < len; i++) {
    const char c = text[i];
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (static_cast<uint8_t>(c) < 0x20) {
      char code[8];
      snprintf(code, sizeof(code), "\\u%04x", static_cast<unsigned>(static_cast<uint8_t>(c)));
      out += code;
    } else {
      out += c;
    }
  }
}

void PackageManager::section_write(bool options, std::string &out, bool json) {
  if (!this->open_())
    return;
  if (!options) {
    out += json ? "\"packages\":{\"list\":\"" : "[packages]\nlist=";
    bool first = true;
    for (size_t i = 0; i < this->package_count_; i++) {
      const Package &pkg = *this->packages_[i];
      if (!pkg.used || std::strncmp(pkg.name, "lib_", 4) == 0 || std::strncmp(pkg.name, "comp_", 5) == 0)
        continue;
      if (!first)
        out += ',';
      first = false;
      append_json_text(out, pkg.name, std::strlen(pkg.name));
      if ((pkg.recovery & RECOVERY_BIT) != 0) {
        out += '!';
      } else if ((pkg.recovery & CHOSEN_BIT) != 0) {
        out += '~';
      }
    }
    out += json ? "\"}" : "\n";
    return;
  }
  if (json)
    out += "\"package_settings\":{";
  bool any = false;
  for (size_t i = 0; i < this->package_count_; i++) {
    const Package &pkg = *this->packages_[i];
    if (!pkg.used)
      continue;
    char ns[NVS_NS_NAME_MAX_SIZE];
    name_namespace(pkg.name, ns, sizeof(ns));
    nvs_handle_t handle = 0;
    if (settings_open(ns, false, &handle) != ESP_OK)
      continue;
    bool open = false;
    auto pair = [&](const char *key, size_t key_len, const char *value) {
      if (!json && std::strpbrk(value, "\r\n") != nullptr)
        return;
      if (!open && json) {
        if (any)
          out += ',';
        out += '"';
        append_json_text(out, pkg.name, std::strlen(pkg.name));
        out += "\":{";
      } else if (!open) {
        out += "[package ";
        out += pkg.name;
        out += "]\n";
      } else if (json) {
        out += ',';
      }
      open = true;
      any = true;
      if (json) {
        out += '"';
        append_json_text(out, key, key_len);
        out += "\":\"";
        append_json_text(out, value, std::strlen(value));
        out += '"';
      } else {
        out.append(key, key_len);
        out += '=';
        out += value;
        out += '\n';
      }
    };
    char value[SETTING_VALUE_MAX + 1];
    size_t len = sizeof(value);
    if (nvs_get_str(handle, SELECTION_KEY, value, &len) == ESP_OK && len > 1)
      pair(SELECTION_KEY, std::strlen(SELECTION_KEY), value);
    storage::RamBuffer data;
    size_t size = 0;
    if (this->files_read_(pkg, OPTIONS_KEY, data, &size)) {
      const char *text = reinterpret_cast<const char *>(data.get());
      int index = 0;
      for (size_t pos = 0, end = 0; pos < size; pos = next_line(text, size, pos, &end), index++) {
        next_line(text, size, pos, &end);
        const char *tab = static_cast<const char *>(std::memchr(text + pos, '\t', end - pos));
        if (tab == nullptr)
          continue;
        char key[SETTING_KEY_MAX + 1];
        value_key(text + pos, static_cast<size_t>(tab - (text + pos)), key, sizeof(key));
        len = sizeof(value);
        if (nvs_get_str(handle, key, value, &len) == ESP_OK && len > 1)
          pair(text + pos, static_cast<size_t>(tab - (text + pos)), value);
      }
    }
    char lists[SETTING_VALUE_MAX + 1];
    len = sizeof(lists);
    if (nvs_get_str(handle, RECORD_LISTS_KEY, lists, &len) == ESP_OK && len > 1) {
      RAMAllocator<char> chars(RAMAllocator<char>::ALLOC_EXTERNAL);
      const size_t cap = 16 * (SETTING_VALUE_MAX + 1);
      char *names = chars.allocate(cap);
      for (const char *list = lists; names != nullptr && *list != '\0';) {
        const char *list_end = std::strchr(list, ',');
        char list_name[RECORD_NAME_MAX + 1];
        snprintf(list_name, sizeof(list_name), "%.*s",
                 static_cast<int>(list_end != nullptr ? list_end - list : std::strlen(list)), list);
        if (this->record_names(pkg.name, list_name, names, cap) > 0) {
          for (const char *rec = names; *rec != '\0';) {
            const char *rec_end = std::strchr(rec, ',');
            char rec_path[RECORD_PATH_MAX];
            snprintf(rec_path, sizeof(rec_path), "%s[%.*s]", list_name,
                     static_cast<int>(rec_end != nullptr ? rec_end - rec : std::strlen(rec)), rec);
            char fields_key[SETTING_KEY_MAX + 1];
            record_key('f', rec_path, fields_key, sizeof(fields_key));
            char fields[SETTING_VALUE_MAX + 1];
            len = sizeof(fields);
            if (nvs_get_str(handle, fields_key, fields, &len) == ESP_OK) {
              for (const char *field = fields; *field != '\0';) {
                const char *field_end = std::strchr(field, ',');
                char path[RECORD_PATH_MAX];
                snprintf(path, sizeof(path), "%s.%.*s", rec_path,
                         static_cast<int>(field_end != nullptr ? field_end - field : std::strlen(field)), field);
                char key[SETTING_KEY_MAX + 1];
                value_key(path, std::strlen(path), key, sizeof(key));
                len = sizeof(value);
                if (nvs_get_str(handle, key, value, &len) == ESP_OK && len > 1)
                  pair(path, std::strlen(path), value);
                if (field_end == nullptr)
                  break;
                field = field_end + 1;
              }
            }
            if (rec_end == nullptr)
              break;
            rec = rec_end + 1;
          }
        }
        if (list_end == nullptr)
          break;
        list = list_end + 1;
      }
      if (names != nullptr)
        chars.deallocate(names, cap);
    }
    nvs_close(handle);
    if (open && json)
      out += '}';
  }
  if (json)
    out += '}';
}

bool PackageManager::section_read(const char *section, const char *key, size_t key_len, const char *value,
                                  size_t value_len) {
  this->last_error_[0] = '\0';
  if (std::strcmp(section, "packages") == 0) {
    if (key_len == 10 && std::memcmp(key, "board_pins", 10) == 0) {
      this->pins_board_set_(value, value_len);
      return true;
    }
    if (key_len == 10 && std::memcmp(key, "board_only", 10) == 0 && value_len <= CORE_NAMES_MAX) {
      this->board_only_set_(value, value_len);
      return true;
    }
    return key_len == 4 && std::memcmp(key, "list", 4) == 0 && this->restore_set_(value, value_len);
  }
  if (std::strncmp(section, "package ", 8) != 0)
    return false;
  const char *name = section + 8;
  char path[128];
  char text[SETTING_VALUE_MAX + 1];
  if (name[0] == '\0' || std::strlen(name) >= sizeof(StoreEntry::name) || key_len == 0 || key_len >= sizeof(path) ||
      value_len >= sizeof(text) || !this->open_())
    return false;
  std::memcpy(path, key, key_len);
  path[key_len] = '\0';
  std::memcpy(text, value, value_len);
  text[value_len] = '\0';
  if (std::memchr(key, '[', key_len) != nullptr)
    return this->record_line_(name, key, key_len, text);
  const bool selection = std::strcmp(path, SELECTION_KEY) == 0;
  Package *pkg = this->find_(name);
  if (pkg == nullptr) {
    if (!(selection ? this->selection_park_(name, text) : this->option_park_(name, path, text)))
      return false;
    this->board_options_(name, path, text);
    return true;
  }
  if (!selection)
    return this->option_store_(*pkg, path, text, false);
  storage::RamBuffer stored;
  size_t size = 0;
  const char *now =
      this->text_read_(pkg->name, SELECTION_KEY, stored, &size) ? reinterpret_cast<const char *>(stored.get()) : "";
  if (std::strcmp(now, text) == 0)
    return true;
  if (text[0] == '\0')
    return this->name_setting_(pkg->name, SELECTION_KEY, nullptr);
  const char *split = std::strchr(text, ';');
  return this->set_features(pkg->name, split != nullptr ? std::string(text, split - text) : std::string(text),
                            split != nullptr ? std::string(split + 1) : std::string());
}
#endif

}

#endif
