#if defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4)
#include "esp32_hosted_update.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include <esp_image_format.h>
#include <esp_app_desc.h>
#include <esp_hosted.h>
#include <esp_hosted_host_fw_ver.h>
#include <esp_system.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <strings.h>
#include <utility>

#ifdef USE_ESP32_HOSTED_MANIFEST
#include "esphome/components/json/json_util.h"
#endif

#ifdef USE_ESP32_HOSTED_SERIAL
#include "esphome/components/preferences/nvs_slots.h"
#include <driver/gpio.h>
#include <nvs.h>
#include <soc/uart_pins.h>
#endif

extern "C" {
#include <esp_hosted_ota.h>
}

namespace esphome::esp32_hosted {

ESPHOME_LOG_TAG(TAG, "esp32_hosted.update");

// The host rejects writes above its per-RPC payload limit before they reach the coprocessor
constexpr size_t STOCK_SDIO_PACKET = 1536;
constexpr size_t CHUNK_SIZE = EH_HOST_CP_OTA_CHUNK_MAX - (ESP_TRANSPORT_SDIO_MAX_BUF_SIZE - STOCK_SDIO_PACKET);
constexpr size_t LOAD_PART = 64 * 1024;
constexpr size_t LOAD_CHUNK = 4096;
constexpr uint32_t LOAD_TASK_STACK = 8192;
constexpr uint32_t FILE_LIMIT = 4 * 1024 * 1024;
constexpr size_t LIST_LIMIT = 256 * 1024;
constexpr uint32_t SLOT_MSG_COMMAND = 0x42545070;
constexpr uint32_t SLOT_MSG_STATE = 0x42545071;
constexpr uint8_t SLOT_QUERY = 0;
constexpr uint8_t SLOT_BOOT_OTHER = 1;
constexpr uint8_t SLOT_BOOT_MAIN = 2;
constexpr uint8_t SLOT_BOOT_MINIMAL = 3;
constexpr uint8_t SLOT_CLONE = 4;
constexpr uint8_t SLOT_TABLE = 5;
constexpr uint8_t SLOT_TABLE_OURS = 1;
constexpr uint8_t SLOT_TABLE_STOCK = 2;
constexpr uint32_t STOCK_APP_SIZE = 0x1C0000;
// App slot of the stock firmware on a coprocessor with 2 MB of flash
constexpr uint32_t STOCK_2MB_APP_SIZE = 0xF0000;
constexpr uint32_t SLOT_CLONE_MS = 120000;
constexpr uint32_t SLOT_TABLE_MS = 30000;
constexpr size_t SLOT_STATE_MIN = 6;
constexpr uint32_t SLOT_ANSWER_MS = 3000;
constexpr uint32_t UPDATE_TASK_STACK = 6144;
constexpr UBaseType_t UPDATE_TASK_PRIORITY = 5;
constexpr uint32_t UPDATE_FREE_RETRY_MS = 10;
constexpr uint32_t UPDATE_NOTICE_MS = 3000;
constexpr uint8_t PROGRESS_STEP = 5;
constexpr uint8_t LOADED_PERCENT = 99;
constexpr size_t BUS_TAIL_MAX = BUS_BLOCK_ALIGN - 1 + BUS_BLOCK_SIZE;
// 2024-01-01, below it the clock is not set
constexpr time_t CLOCK_SET = 1704067200;
#ifdef USE_ESP32_HOSTED_SERIAL
constexpr uint32_t SERIAL_LOG_STACK = 4096;
constexpr UBaseType_t SERIAL_LOG_PRIORITY = 2;
#endif

#if defined(CONFIG_ESP_HOSTED_CP_TARGET_ESP32C6)
constexpr uint16_t COPROCESSOR_CHIP = ESP_CHIP_ID_ESP32C6;
static const char *const COPROCESSOR_NAME = "esp32c6";
#elif defined(CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5)
constexpr uint16_t COPROCESSOR_CHIP = ESP_CHIP_ID_ESP32C5;
static const char *const COPROCESSOR_NAME = "esp32c5";
#else
constexpr uint16_t COPROCESSOR_CHIP = ESP_CHIP_ID_INVALID;
static const char *const COPROCESSOR_NAME = "";
#endif

static RAMAllocator<uint8_t> psram() { return RAMAllocator<uint8_t>(RAMAllocator<uint8_t>::ALLOC_EXTERNAL); }

#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
// An ESP32-C5 that came with ESP-Hosted 2.x has its partition table at 0xc000. Firmware built for
// another offset, such as a stock 3.x build, does not start there.
static bool esp32c5_partition_table_at_risk(const update::UpdateInfo &info) {
  return info.current_version.starts_with("2.") && !info.latest_version.empty() &&
         !info.latest_version.starts_with("2.");
}

static void warn_esp32c5_partition_table(const update::UpdateInfo &info) {
  if (!esp32c5_partition_table_at_risk(info)) {
    return;
  }
  ESP_LOGW(TAG,
           "ESP32-C5 coprocessor on %s: firmware %s must be built for a partition table at 0xc000, or the "
           "coprocessor will not start again",
           info.current_version.c_str(), info.latest_version.c_str());
}
#endif

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
// Interval/timeout IDs (uint32_t to avoid string comparison)
constexpr uint32_t INITIAL_CHECK_INTERVAL_ID = 0;
#endif

// Compile-time version string from esp_hosted_host_fw_ver.h macros
#define STRINGIFY_(x) #x
#define STRINGIFY(x) STRINGIFY_(x)
static const char *const ESP_HOSTED_VERSION_STR = STRINGIFY(ESP_HOSTED_VERSION_MAJOR_1) "." STRINGIFY(
    ESP_HOSTED_VERSION_MINOR_1) "." STRINGIFY(ESP_HOSTED_VERSION_PATCH_1);
static const char *const OFFLOAD_MARK = "+xbt.";
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
// Comes with the corepackages, over USB and in an update file
static const char *const STAGED_MANIFEST = "/ramdisk/c6.json";
#endif

struct Version {
  int major{0};
  int minor{0};
  int patch{0};
  int build{0};
};

// Parse an integer from str, advancing ptr past the number
// Returns false if no digits were parsed
static bool parse_int(const char *&ptr, int &value) {
  char *end;
  value = static_cast<int>(strtol(ptr, &end, 10));
  if (end == ptr)
    return false;
  ptr = end;
  return true;
}

// Parse version string "major.minor.patch" into components
// Returns true if at least major.minor was parsed
static bool parse_version(const char *text, Version &version) {
  version = {};
  const char *ptr = text;
  if (!parse_int(ptr, version.major) || *ptr != '.')
    return false;
  ++ptr;
  if (!parse_int(ptr, version.minor))
    return false;
  if (*ptr == '.')
    parse_int(++ptr, version.patch);
  if (const char *mark = std::strstr(text, OFFLOAD_MARK); mark != nullptr) {
    mark += std::strlen(OFFLOAD_MARK);
    parse_int(mark, version.build);
  }
  return true;
}

// Compare two versions, returns:
//  -1 if v1 < v2
//   0 if v1 == v2
//   1 if v1 > v2
static int compare_versions(const Version &a, const Version &b) {
  if (a.major != b.major)
    return a.major < b.major ? -1 : 1;
  if (a.minor != b.minor)
    return a.minor < b.minor ? -1 : 1;
  if (a.patch != b.patch)
    return a.patch < b.patch ? -1 : 1;
  return 0;
}

static CoprocessorFirmware running_firmware() {
  return global_esp32_hosted != nullptr ? global_esp32_hosted->get_firmware() : CoprocessorFirmware::UNKNOWN;
}

static bool coprocessor_ready() { return global_esp32_hosted != nullptr && global_esp32_hosted->is_ready(); }

static bool takes_offload() { return global_esp32_hosted != nullptr && global_esp32_hosted->takes_offload(); }

const char *Esp32HostedUpdate::running_version_() const {
  return global_esp32_hosted != nullptr ? global_esp32_hosted->get_firmware_version() : "";
}

void Esp32HostedUpdate::version_take_() {
  const char *version = this->running_version_();
  this->update_info_.current_version = version[0] != '\0' ? version : "unknown";
  ESP_LOGD(TAG, "Coprocessor version: %s", this->update_info_.current_version.c_str());
}

void Esp32HostedUpdate::slot_ask_() {
  if (this->flash_task_.create(slot_boot_task_, "c6_slot", UPDATE_TASK_STACK, this, UPDATE_TASK_PRIORITY, true))
    return;
  ESP_LOGE(TAG, "No task for the coprocessor's state");
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
  this->staged_ = Staged::NONE;
#endif
}

#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
storage::PathStorage *Esp32HostedUpdate::staged_disk_(const char **rel) {
  return storage::global_storage_registry != nullptr
             ? storage::global_storage_registry->resolve_path(STAGED_MANIFEST, rel)
             : nullptr;
}

void Esp32HostedUpdate::staged_look_() {
  const char *rel = nullptr;
  storage::PathStorage *ps = staged_disk_(&rel);
  if (!this->releases_ || ps == nullptr || rel == nullptr || storage::global_storage_worker == nullptr ||
      !coprocessor_ready())
    return;
  this->staged_ = Staged::LOOK;
  const storage::StorageError err =
      storage::global_storage_worker->async_stat(ps, rel, &this->stat_, [this](storage::StorageError e) {
        if (this->staged_ != Staged::LOOK)
          return;
        if (e == storage::StorageError::STORAGE_ERROR_OK) {
          this->staged_ = Staged::FOUND;
          this->staged_next_();
          return;
        }
        // The way back to the main firmware still holds the setup
        this->staged_ = this->busy_ ? Staged::RUNS : Staged::NONE;
        if (this->slot_known_ && !this->busy_)
          this->slot_checked_(false);
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->staged_ = Staged::NONE;
}

void Esp32HostedUpdate::staged_next_() {
  if (this->busy_ || !this->slot_known_)
    return;
  if (this->staged_ == Staged::FOUND) {
    ESP_LOGI(TAG, "Coprocessor firmware beside the corepackages: update before Wi-Fi");
    this->staged_ = Staged::RUNS;
    this->set_storage_path(STAGED_MANIFEST);
    this->perform(false);
  } else if (this->staged_ == Staged::RUNS) {
    const std::string summary = this->update_info_.summary;
    this->set_storage_path("");
    this->update_info_.summary = summary;
    this->publish_state();
    this->staged_ = Staged::NONE;
  }
}
#endif

void Esp32HostedUpdate::hosted_ready_() {
  this->version_take_();
  if (!this->busy_ && !this->slot_known_)
    this->slot_ask_();
#ifdef USE_ESP32_HOSTED_EMBEDDED_UPDATE
  if (this->method_ != UpdateMethod::EMBEDDED)
    return;
  const int app_desc_offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  if (this->firmware_size_ >= app_desc_offset + sizeof(esp_app_desc_t)) {
    esp_app_desc_t *app_desc = (esp_app_desc_t *) (this->firmware_data_ + app_desc_offset);
    if (app_desc->magic_word == ESP_APP_DESC_MAGIC_WORD) {
      ESP_LOGD(TAG,
               "ESP32 Hosted firmware:\n"
               "  Firmware version: %s\n"
               "  Project name: %s\n"
               "  Build date: %s\n"
               "  Build time: %s\n"
               "  IDF version: %s",
               app_desc->version, app_desc->project_name, app_desc->date, app_desc->time, app_desc->idf_ver);
      this->update_info_.latest_version = app_desc->version;
      if (this->update_info_.latest_version != this->update_info_.current_version) {
        this->state_ = update::UPDATE_STATE_AVAILABLE;
#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
        warn_esp32c5_partition_table(this->update_info_);
#endif
      } else {
        this->state_ = update::UPDATE_STATE_NO_UPDATE;
      }
    } else {
      ESP_LOGW(TAG, "Invalid app description magic word: 0x%08" PRIx32 " (expected 0x%08" PRIx32 ")",
               app_desc->magic_word, static_cast<uint32_t>(ESP_APP_DESC_MAGIC_WORD));
      this->state_ = update::UPDATE_STATE_NO_UPDATE;
    }
  } else {
    ESP_LOGW(TAG, "Firmware too small to contain app description");
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
  }
  this->status_clear_error();
  this->publish_state();
#endif
}

void Esp32HostedUpdate::setup() {
  this->update_info_.title = "ESP32 Hosted Coprocessor";

#ifdef USE_ESP32_HOSTED_SERIAL
  this->serial_wire_load();
#endif
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_) {
    this->pref_ = global_preferences->make_preference<Saved>(fnv1_hash("esp32_hosted.update"), true);
    Saved saved{};
    if (this->pref_.load(&saved) && saved.kind <= static_cast<uint8_t>(CoprocessorFirmware::OFFLOAD) &&
        saved.check <= static_cast<uint8_t>(UpdateCheck::WEEKLY) &&
        saved.channel <= static_cast<uint8_t>(UpdateChannel::DEV))
      this->saved_ = saved;
    this->flash_size_take_(this->saved_.flash_mb);
    this->poller_set_();
#ifdef USE_TIME
    if (this->time_ != nullptr)
      this->time_->add_on_time_sync_callback([this]() { this->clock_set_(); });
#endif
  }
#endif
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
  this->staged_look_();
#endif
  if (global_esp32_hosted != nullptr)
    global_esp32_hosted->when_ready([this]() { this->hosted_ready_(); });
#if defined(USE_ESP32_HOSTED_UPDATE_SAFE_MODE) && defined(USE_SAFE_MODE_SPLIT)
  if (this->safe_mode_ != nullptr) {
    this->safe_mode_->add_on_safe_ready_callback([this]() {
      if (!this->await_safe_)
        return;
      this->await_safe_ = false;
      this->defer([this]() { this->safe_install_(); });
    });
    this->safe_mode_->add_on_normal_mode_callback([this]() {
      if (!this->await_safe_)
        return;
      this->await_safe_ = false;
      this->normal_after_flash_ = false;
      this->install_failed_(LOG_STR("Safe mode was left"));
    });
  }
#endif
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  if (this->method_ == UpdateMethod::STORAGE) {
    if (this->is_manifest_()) {
      this->state_ = update::UPDATE_STATE_NO_UPDATE;
      this->publish_state();
      return;
    }
    // Storage mode: no availability/version discovery — the firmware to install is whatever the
    // user placed on the configured storage path. Offer it as available; the install reads and
    // verifies (sha256) at perform() time.
    this->update_info_.latest_version = "storage";
    this->state_ = update::UPDATE_STATE_AVAILABLE;
    this->status_clear_error();
    this->publish_state();
    // Defer so the automation runs on the main loop after setup, not during App.setup()
    if (this->update_available_trigger_) {
      this->defer([this]() { this->update_available_trigger_->trigger(this->update_info_); });
    }
    return;
  }
#endif
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (this->method_ == UpdateMethod::HTTP) {
    // HTTP mode: check every 10s until network is ready (max 6 attempts)
    // Only if update interval is > 1 minute to avoid redundant checks
#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
    this->initial_check_pending_ = true;
    if (network::is_connected())
      this->on_active_interface(network::NetworkInterface::NETWORK_INTERFACE_WIFI);
    return;
#endif
    if (this->get_update_interval() > 60000) {
      this->initial_check_remaining_ = 6;
      this->set_interval(INITIAL_CHECK_INTERVAL_ID, 10000, [this]() {
        bool connected = network::is_connected();
        if (--this->initial_check_remaining_ == 0 || connected) {
          this->cancel_interval(INITIAL_CHECK_INTERVAL_ID);
          if (connected) {
            this->check();
          }
        }
      });
    }
  }
#endif
}

void Esp32HostedUpdate::update() {
#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
  if (this->initial_check_pending_)
    return;
#endif
#ifdef USE_ESP32_HOSTED_RELEASES
  // The poller's first call comes seconds after it was armed
  if (this->releases_ && millis() - this->armed_at_ < this->wait_ms_)
    return;
#endif
  this->check();
}

#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
void Esp32HostedUpdate::on_active_interface(network::NetworkInterface interface) {
  if (!this->initial_check_pending_ || interface == network::NetworkInterface::NETWORK_INTERFACE_NONE)
    return;
  this->initial_check_pending_ = false;
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_ && !this->check_wanted_())
    return;
#endif
  this->defer([this]() { this->check(); });
}
#endif

void Esp32HostedUpdate::dump_config() {
  ESP_LOGCONFIG(TAG,
                "ESP32 Hosted Update:\n"
                "  Host Library Version: %s\n"
                "  Coprocessor Version: %s\n"
                "  Latest Version: %s",
                ESP_HOSTED_VERSION_STR, this->update_info_.current_version.c_str(),
                this->update_info_.latest_version.c_str());
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (this->method_ == UpdateMethod::HTTP) {
    ESP_LOGCONFIG(TAG, "  Mode: HTTP");
    for (const std::string &url : this->list_urls_())
      ESP_LOGCONFIG(TAG, "  Source URL: %s", url.c_str());
  }
#endif
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  if (this->method_ == UpdateMethod::STORAGE)
    ESP_LOGCONFIG(TAG,
                  "  Mode: Storage\n"
                  "  Path: %s",
                  this->storage_path_.c_str());
#endif
#ifdef USE_ESP32_HOSTED_EMBEDDED_UPDATE
  if (this->method_ == UpdateMethod::EMBEDDED)
    ESP_LOGCONFIG(TAG,
                  "  Mode: Embedded\n"
                  "  Firmware Size: %zu bytes",
                  this->firmware_size_);
#endif
}

void Esp32HostedUpdate::flash_size_take_(uint8_t megabytes) {
  if (megabytes == 0 || global_esp32_hosted == nullptr)
    return;
  global_esp32_hosted->set_coprocessor_flash(megabytes);
#ifdef USE_ESP32_HOSTED_RELEASES
  if (!this->releases_ || this->saved_.flash_mb == megabytes)
    return;
  this->saved_.flash_mb = megabytes;
  this->saved_store_();
#endif
}

#ifdef USE_ESP32_HOSTED_RELEASES
static constexpr uint32_t DAY_S = 24 * 60 * 60;

std::string update_time_text(uint32_t when) {
  if (when == 0)
    return {};
  const time_t at = when;
  struct tm local {};
  localtime_r(&at, &local);
  char text[24];
  return std::string(text, strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local));
}

uint32_t Esp32HostedUpdate::period_() const {
  switch (this->get_check()) {
    case UpdateCheck::DAILY:
      return DAY_S;
    case UpdateCheck::WEEKLY:
      return 7 * DAY_S;
    default:
      return 0;
  }
}

uint32_t Esp32HostedUpdate::next_check() const {
  const uint32_t period = this->period_();
  return period != 0 && this->saved_.last_check != 0 ? this->saved_.last_check + period : 0;
}

void Esp32HostedUpdate::poller_set_() {
  const uint32_t period = this->period_();
  const time_t now = ::time(nullptr);
  const uint32_t next = this->next_check();
  uint32_t wait = period;
  if (now >= CLOCK_SET && next > static_cast<uint32_t>(now))
    wait = std::min(period, next - static_cast<uint32_t>(now));
  this->armed_at_ = millis();
  this->wait_ms_ = wait * 1000;
  this->stop_poller();
  this->set_update_interval(period != 0 ? this->wait_ms_ : SCHEDULER_DONT_RUN);
  if (period != 0)
    this->start_poller();
}

void Esp32HostedUpdate::saved_store_() { this->pref_.save(&this->saved_); }

CoprocessorFirmware Esp32HostedUpdate::get_kind() const {
  auto kind = static_cast<CoprocessorFirmware>(this->saved_.kind);
  if (kind == CoprocessorFirmware::UNKNOWN)
    kind = running_firmware();
  if (kind == CoprocessorFirmware::MINIMAL)
    kind = CoprocessorFirmware::OFFLOAD;
  return kind == CoprocessorFirmware::OFFLOAD && !takes_offload() ? CoprocessorFirmware::STOCK : kind;
}

bool Esp32HostedUpdate::is_change() const {
  const CoprocessorFirmware running = running_firmware();
  return (running == CoprocessorFirmware::STOCK && this->offload_offered_()) ||
         (running == CoprocessorFirmware::OFFLOAD && this->stock_offered_());
}

void Esp32HostedUpdate::set_settings(CoprocessorFirmware kind, UpdateCheck check, UpdateChannel channel,
                                     bool automatic) {
  if (this->busy_ || (kind == CoprocessorFirmware::OFFLOAD && !takes_offload()))
    return;
  const bool other = kind != this->get_kind() || channel != this->get_channel();
  this->saved_.kind = static_cast<uint8_t>(kind);
  this->saved_.check = static_cast<uint8_t>(check);
  this->saved_.channel = static_cast<uint8_t>(channel);
  this->saved_.automatic = automatic ? 1 : 0;
  this->saved_store_();
  this->poller_set_();
  if (other && this->method_ == UpdateMethod::HTTP) {
    this->offer_clear_();
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
    this->check();
  }
  this->publish_state();
}

#ifdef USE_TIME
void Esp32HostedUpdate::clock_set_() {
  if (this->clock_seen_ || !this->releases_)
    return;
  this->clock_seen_ = true;
  if (this->checked_ms_ != 0) {
    this->saved_.last_check = static_cast<uint32_t>(::time(nullptr)) - (millis() - this->checked_ms_) / 1000;
    this->checked_ms_ = 0;
    this->saved_store_();
    this->publish_state();
  } else if (this->check_wanted_() && !this->busy_) {
    this->check();
  }
  this->poller_set_();
}
#endif

bool Esp32HostedUpdate::check_wanted_() const {
  if (this->get_check() == UpdateCheck::NEVER)
    return false;
  const uint32_t next = this->next_check();
  const time_t now = ::time(nullptr);
#ifdef USE_TIME
  if (next != 0 && now < CLOCK_SET && this->time_ != nullptr)
    return false;
#endif
  return next == 0 || now < CLOCK_SET || static_cast<uint32_t>(now) >= next;
}
#endif

void Esp32HostedUpdate::offer_clear_() {
  this->update_info_.latest_version.clear();
  this->offer_channel_ = "";
  for (File &file : this->files_)
    file.url.clear();
}

void Esp32HostedUpdate::perform_automatic_() {
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_ && this->is_automatic() && this->slot_known_ && this->method_ == UpdateMethod::HTTP &&
      this->state_ == update::UPDATE_STATE_AVAILABLE && !this->is_change())
    this->perform(false);
#endif
}

void Esp32HostedUpdate::check() {
  if (this->busy_)
    return;
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  if (this->method_ == UpdateMethod::STORAGE) {
    if (this->is_manifest_())
      this->storage_check_();
    return;
  }
#endif
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (this->method_ == UpdateMethod::HTTP) {
    if (this->checking_)
      return;
    if (!network::is_connected()) {
      ESP_LOGD(TAG, "Network not connected, skipping update check");
      this->update_info_.summary = "No network";
      this->publish_state();
      return;
    }
    auto *job = new std::pair<Esp32HostedUpdate *, std::vector<std::string>>(this, this->list_urls_());
    this->checking_ = !job->second.empty();
    if (this->checking_ && xTaskCreate(list_task_, "c6_check", LOAD_TASK_STACK, job, 1, nullptr) == pdPASS)
      return;
    if (this->checking_)
      ESP_LOGE(TAG, "No task for the check");
    this->checking_ = false;
    delete job;
  }
#endif
}

#ifdef USE_ESP32_HOSTED_MANIFEST
void Esp32HostedUpdate::finish_check_() {
  const bool was_available = this->state_ == update::UPDATE_STATE_AVAILABLE;
  const std::string &latest = this->update_info_.latest_version;

  // Compare versions
  bool available = !latest.empty() && latest != this->update_info_.current_version;
#ifdef USE_ESP32_HOSTED_RELEASES
  Version offered;
  Version current;
  if (available && this->releases_ && this->method_ == UpdateMethod::HTTP && !this->is_change() &&
      parse_version(latest.c_str(), offered) && parse_version(this->update_info_.current_version.c_str(), current)) {
    const int order = compare_versions(offered, current);
    available = order > 0 || (order == 0 && offered.build > current.build);
  }
#endif
  available = available || (!latest.empty() && running_firmware() == CoprocessorFirmware::MINIMAL);
  this->state_ = available ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE;
#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
  if (available && !was_available)
    warn_esp32c5_partition_table(this->update_info_);
#endif

  this->update_info_.has_progress = false;
  this->update_info_.progress = 0.0f;
  if (running_firmware() != CoprocessorFirmware::MINIMAL)
    this->update_info_.summary.clear();
  this->status_clear_error();
  this->publish_state();
  if (available && !was_available && this->update_available_trigger_) {
    this->update_available_trigger_->trigger(this->update_info_);
  }
}

struct BusKey {
  const char *name;
  uint8_t at;
};

static bool entry_fits_bus(JsonObject entry) {
  static constexpr BusKey SPI_KEYS[] = {{"spi_mode", 6}, {"spi_clk", 7}, {"spi_mosi", 8}, {"spi_miso", 9},
                                        {"spi_cs", 10},  {"spi_hs", 11}, {"spi_dr", 12}};
  static constexpr BusKey SPI_HD_KEYS[] = {{"spi_mode", 6}, {"spi_clk", 7}, {"spi_d0", 8},  {"spi_d1", 9},
                                           {"spi_cs", 10},  {"spi_dr", 12}, {"spi_d2", 13}, {"spi_d3", 14},
                                           {"spi_lines", 15}};
  const Esp32Hosted *hosted = global_esp32_hosted;
  const Transport transport = hosted != nullptr ? hosted->get_transport() : Transport::SDIO;
  if (!entry["buses"].is<JsonArray>())
    return true;
  const char *bus = transport == Transport::SPI ? "spi" : transport == Transport::SPI_HD ? "spi_hd" : "sdio";
  bool listed = false;
  for (JsonVariant name : entry["buses"].as<JsonArray>())
    listed = listed || (name.is<const char *>() && strcmp(name.as<const char *>(), bus) == 0);
  if (!listed || transport == Transport::SDIO || !entry["spi_clk"].is<int>())
    return listed;
  uint8_t block[BUS_BLOCK_SIZE];
  if (!hosted->bus_block(block))
    return false;
  const BusKey *keys = transport == Transport::SPI ? SPI_KEYS : SPI_HD_KEYS;
  const size_t count = transport == Transport::SPI ? sizeof(SPI_KEYS) / sizeof(SPI_KEYS[0])
                                                   : sizeof(SPI_HD_KEYS) / sizeof(SPI_HD_KEYS[0]);
  for (size_t i = 0; i < count; i++) {
    const int want = keys[i].at == 15 ? block[keys[i].at] : static_cast<int8_t>(block[keys[i].at]);
    if (!entry[keys[i].name].is<int>() || entry[keys[i].name].as<int>() != want)
      return false;
  }
  return true;
}

// Names without an address lie beside their manifest
static std::string file_address(const char *name, const std::string &source) {
  if (name[0] == '\0' || name[0] == '/' || std::strstr(name, "://") != nullptr)
    return name;
  return source.substr(0, source.rfind('/') + 1) + name;
}

bool Esp32HostedUpdate::parse_manifest_(const std::string &json_str, const std::string &source) {
  // Parse JSON manifest
  // Format: {"versions": [{"version": "2.7.0", "url": "...", "sha256": "..."}]}
  // Only consider versions <= host library version to avoid compatibility issues
  return json::parse_json(json_str, [this, &source](JsonObject root) -> bool {
    if (!root["versions"].is<JsonArray>()) {
      ESP_LOGE(TAG, "Manifest does not contain 'versions' array");
      return false;
    }

    JsonArray versions = root["versions"].as<JsonArray>();
    if (versions.size() == 0) {
      ESP_LOGE(TAG, "Manifest 'versions' array is empty");
      return false;
    }

    // Find the highest version that is compatible with the host library
    // (version <= host version to avoid upgrading coprocessor ahead of host)
    const Version host{ESP_HOSTED_VERSION_MAJOR_1, ESP_HOSTED_VERSION_MINOR_1, ESP_HOSTED_VERSION_PATCH_1, 0};
    Version best_version;
    int best_number = 0;
    JsonObject best;

    for (JsonObject entry : versions) {
      if (!entry["version"].is<const char *>() || !entry["url"].is<const char *>() ||
          !entry["sha256"].is<const char *>()) {
        continue;  // Skip malformed entries
      }
      const char *chip = entry["chip"] | COPROCESSOR_NAME;
      if (strcmp(chip, COPROCESSOR_NAME) != 0 || !entry_fits_bus(entry))
        continue;

      const char *text = entry["version"];
      Version version;
      if (!parse_version(text, version)) {
        ESP_LOGW(TAG, "Failed to parse version: %s", text);
        continue;
      }
      const bool offload = std::strstr(text, OFFLOAD_MARK) != nullptr;
      if (offload && !takes_offload())
        continue;
      const int number = entry["number"] | 0;
#ifdef USE_ESP32_HOSTED_RELEASES
      if (this->releases_ && this->method_ == UpdateMethod::HTTP) {
        const char *channel = entry["channel"] | "stable";
        const UpdateChannel level = strcmp(channel, "stable") == 0 ? UpdateChannel::STABLE
                                    : strcmp(channel, "beta") == 0 ? UpdateChannel::BETA
                                                                   : UpdateChannel::DEV;
        const CoprocessorFirmware kind = this->get_kind();
        if (level > this->get_channel() || (kind == CoprocessorFirmware::OFFLOAD && !offload) ||
            (kind == CoprocessorFirmware::STOCK && offload))
          continue;
      }
#endif

      // Check if this version is compatible (not newer than host)
      if (compare_versions(version, host) > 0) {
        continue;
      }

      // Check if this is better than our current best
      const int order = best.isNull() ? 1 : compare_versions(version, best_version);
      if (order > 0 || (order == 0 && number > best_number)) {
        best = entry;
        best_version = version;
        best_number = number;
      }
    }

    if (best.isNull()) {
      ESP_LOGW(TAG, "No compatible firmware version found (host is %s, bus %s)", ESP_HOSTED_VERSION_STR,
               global_esp32_hosted != nullptr ? global_esp32_hosted->get_transport_name() : "SDIO");
      return false;
    }

    // Parse SHA256 hex string to bytes; a rejected manifest must not replace the stored offer
    static constexpr const char *KEYS[FILE_COUNT][2] = {
        {"url", "sha256"}, {"minimal_url", "minimal_sha256"}, {"factory_url", "factory_sha256"}};
    std::array<uint8_t, 32> sha256;
    if (!parse_hex(best["sha256"].as<std::string>(), sha256.data(), sha256.size())) {
      ESP_LOGE(TAG, "Invalid SHA256: %s", best["sha256"].as<const char *>());
      return false;
    }
    for (uint8_t i = 0; i < FILE_COUNT; i++) {
      File &file = this->files_[i];
      const char *url = best[KEYS[i][0]] | "";
      const char *hex = best[KEYS[i][1]] | "";
      file.known = url[0] != '\0' && std::strlen(hex) == 64 && parse_hex(hex, sha256.data(), sha256.size());
      file.url = file.known ? file_address(url, source) : std::string();
      if (file.known)
        file.sha256 = sha256;
    }
    this->minimal_revision_ = this->files_[FILE_MINIMAL].known ? (best["minimal_revision"] | 0) : 0;
    this->update_info_.latest_version = best["version"].as<std::string>();
    this->offer_channel_ = best["channel"] | "";

    ESP_LOGD(TAG, "Best compatible version: %s", this->update_info_.latest_version.c_str());

    return true;
  });
}
#endif

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
std::vector<std::string> Esp32HostedUpdate::list_urls_() const {
  std::vector<std::string> urls;
#if defined(USE_ESP32_HOSTED_RELEASES) && defined(USE_PACKAGE_MANAGER)
  if (this->releases_ && this->package_manager_ != nullptr) {
    this->package_manager_->for_each_repository([&urls](const package_manager::Repository &repo) {
      if (repo.enabled)
        urls.push_back(std::string(repo.url) + "/coprocessor-updates.json");
    });
  }
#endif
  for (const std::string &url : this->source_urls_) {
    if (!url.empty() && url.find("//0.0.0.0") == std::string::npos)
      urls.push_back(url);
  }
  return urls;
}

void Esp32HostedUpdate::list_task_(void *arg) {
  auto *job = static_cast<std::pair<Esp32HostedUpdate *, std::vector<std::string>> *>(arg);
  Esp32HostedUpdate *self = job->first;
  auto *found = new std::pair<std::string, std::string>();
  for (const std::string &url : job->second) {
    auto container = self->http_request_parent_->get(url);
    const size_t size = container != nullptr && container->status_code == 200 ? container->content_length : 0;
    bool ok = size > 0 && size <= LIST_LIMIT;
    if (ok) {
      found->first.resize(size);
      ok = http_request::http_read_fully(container.get(), reinterpret_cast<uint8_t *>(found->first.data()), size,
                                         LOAD_CHUNK, self->http_request_parent_->get_timeout())
               .status == http_request::HttpReadStatus::OK;
    }
    if (container != nullptr)
      container->end();
    if (ok) {
      found->second = url;
      break;
    }
    ESP_LOGW(TAG, "No update list from %s", url.c_str());
    found->first.clear();
  }
  delete job;
  self->defer([self, found]() {
    self->list_done_(found->first, found->second);
    delete found;
  });
  vTaskDelete(nullptr);
}

void Esp32HostedUpdate::list_done_(const std::string &list, const std::string &source) {
  this->checking_ = false;
  if (this->busy_ || this->method_ != UpdateMethod::HTTP)
    return;
  const bool parsed = !source.empty() && this->parse_manifest_(list, source);
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_) {
    const time_t now = ::time(nullptr);
    if (!source.empty() && now >= CLOCK_SET) {
      this->saved_.last_check = static_cast<uint32_t>(now);
      this->saved_store_();
    } else if (!source.empty()) {
      this->checked_ms_ = std::max<uint32_t>(millis(), 1);
    }
    this->poller_set_();
  }
  if (this->releases_ && !source.empty()) {
    if (!parsed)
      this->update_info_.latest_version.clear();
    this->finish_check_();
    this->perform_automatic_();
    return;
  }
#endif
  if (!parsed) {
    this->update_info_.summary = source.empty() ? "No update list" : "The update list is not readable";
    this->status_set_error(source.empty() ? LOG_STR("Failed to fetch manifest") : LOG_STR("Failed to parse manifest"));
    this->publish_state();
    return;
  }
  this->finish_check_();
}
#endif

#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
void Esp32HostedUpdate::set_storage_path(const std::string &path) {
  if (this->busy_)
    return;
  this->storage_path_ = path;
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_)
    this->method_ = path.empty() ? UpdateMethod::HTTP : UpdateMethod::STORAGE;
#endif
  bool list = this->method_ == UpdateMethod::HTTP || this->is_manifest_();
#ifdef USE_ESP32_HOSTED_RELEASES
  if (this->releases_) {
    this->update_info_.summary = list ? "" : "Choose the list of the firmware (.json)";
    list = true;
  }
#endif
  if (list) {
    this->files_free_();
    this->offer_clear_();
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
  }
}

bool Esp32HostedUpdate::is_manifest_() const {
  const size_t n = this->storage_path_.size();
  return n > 5 && strcasecmp(this->storage_path_.c_str() + n - 5, ".json") == 0;
}

void Esp32HostedUpdate::close_stream_() {
  if (this->stream_open_) {
    this->stream_open_ = false;
    storage::global_storage_worker->end_read(this->stream_, [](storage::StorageError) {});
  }
}

void Esp32HostedUpdate::storage_check_() {
  this->busy_ = true;
  const storage::StorageError err = storage::text::load(
      this->storage_path_, [this](storage::StorageError e, const char *text, size_t len) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          this->storage_check_done_(false, storage::error_to_string(e));
          return;
        }
        this->storage_check_done_(this->parse_manifest_(std::string(text, len), this->storage_path_),
                                  "no usable entry");
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->storage_check_done_(false, storage::error_to_string(err));
}

void Esp32HostedUpdate::storage_check_done_(bool ok, const char *why) {
  const bool install = this->install_after_check_;
  this->install_after_check_ = false;
  if (!ok) {
    ESP_LOGD(TAG, "No manifest at %s (%s)", this->storage_path_.c_str(), why);
    if (install) {
      this->install_failed_(LOG_STR("Manifest not readable"));
      return;
    }
    this->busy_ = false;
    this->publish_state();
    return;
  }
  this->busy_ = install;
  this->finish_check_();
  if (!install)
    return;
  bool wanted = this->force_ || this->state_ == update::UPDATE_STATE_AVAILABLE;
#ifdef USE_ESP32_HOSTED_SERIAL
  wanted = wanted || this->serial_wanted_;
#endif
  this->prev_state_ = this->state_;
  if (!wanted) {
    ESP_LOGI(TAG, "The coprocessor is up to date");
    this->install_failed_(nullptr);
    return;
  }
  this->state_ = update::UPDATE_STATE_INSTALLING;
  this->publish_state();
  this->load_start_();
}

void Esp32HostedUpdate::storage_next_() {
  if (!file_ready(this->files_[FILE_MAIN])) {
    this->storage_open_(FILE_MAIN);
    return;
  }
  if (const LogString *problem = this->route_(); problem != nullptr) {
    this->load_done_(problem);
    return;
  }
  if (this->load_minimal_ && !file_ready(this->files_[FILE_MINIMAL])) {
    this->storage_open_(FILE_MINIMAL);
  } else if (this->load_factory_ && !file_ready(this->files_[FILE_FACTORY])) {
    this->storage_open_(FILE_FACTORY);
  } else {
    this->load_done_(nullptr);
  }
}

void Esp32HostedUpdate::storage_open_(uint8_t index) {
  const std::string &path = this->is_manifest_() ? this->files_[index].url : this->storage_path_;
  ESP_LOGI(TAG, "Reading firmware from '%s'", path.c_str());
  const char *rel = nullptr;
  storage::PathStorage *ps = storage::global_storage_registry == nullptr
                                 ? nullptr
                                 : storage::global_storage_registry->resolve_path(path.c_str(), &rel);
  if (ps == nullptr || rel == nullptr || storage::global_storage_worker == nullptr) {
    this->load_done_(LOG_STR("Firmware file not readable"));
    return;
  }
  this->loading_ = index;
  this->stat_ = {};
  const std::string name = rel;
  if (storage::global_storage_worker->async_stat(ps, name.c_str(), &this->stat_,
                                                 [this, ps, name](storage::StorageError e) {
                                                   this->storage_begin_(ps, name, e);
                                                 }) != storage::StorageError::STORAGE_ERROR_OK)
    this->load_done_(LOG_STR("Firmware file not readable"));
}

void Esp32HostedUpdate::storage_begin_(storage::PathStorage *ps, const std::string &name, storage::StorageError found) {
  if (found != storage::StorageError::STORAGE_ERROR_OK || this->stat_.is_dir || this->stat_.size == 0 ||
      this->stat_.size > FILE_LIMIT) {
    ESP_LOGE(TAG, "'%s' is not a firmware file (%s)", name.c_str(), storage::error_to_string(found));
    this->load_done_(LOG_STR("Firmware file not readable"));
    return;
  }
  if (!this->file_alloc_(this->files_[this->loading_], static_cast<uint32_t>(this->stat_.size))) {
    this->load_done_(LOG_STR("Not enough free PSRAM"));
    return;
  }
  this->offset_ = 0;
  const storage::StorageError err =
      storage::global_storage_worker->begin_read(ps, name.c_str(), &this->stream_, [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK) {
          ESP_LOGE(TAG, "Opening the firmware failed (%s)", storage::error_to_string(e));
          this->load_done_(LOG_STR("Firmware read failed"));
          return;
        }
        this->storage_read_();
      });
  this->stream_open_ = err == storage::StorageError::STORAGE_ERROR_OK;
  if (!this->stream_open_)
    this->load_done_(LOG_STR("Firmware read failed"));
}

void Esp32HostedUpdate::storage_read_() {
  const File &file = this->files_[this->loading_];
  this->got_ = 0;
  const storage::StorageError err = storage::global_storage_worker->read_chunk(
      this->stream_, file.data + this->offset_, file.size - this->offset_, &this->got_,
      [this](storage::StorageError e) {
        if (e != storage::StorageError::STORAGE_ERROR_OK || this->got_ == 0) {
          ESP_LOGE(TAG, "Read failed at %" PRIu32 " (%s)", this->offset_, storage::error_to_string(e));
          this->load_done_(LOG_STR("Firmware read failed"));
          return;
        }
        this->offset_ += this->got_;
        // A network storage may give less than asked for
        if (this->offset_ < this->files_[this->loading_].size) {
          this->storage_read_();
        } else {
          this->storage_close_();
        }
      });
  if (err != storage::StorageError::STORAGE_ERROR_OK)
    this->load_done_(LOG_STR("Firmware read failed"));
}

void Esp32HostedUpdate::storage_close_() {
  this->stream_open_ = false;
  if (storage::global_storage_worker->end_read(this->stream_, [this](storage::StorageError) {
        if (xTaskCreate(storage_verify_task_, "c6_verify", LOAD_TASK_STACK, this, 1, nullptr) != pdPASS)
          this->load_done_(LOG_STR("No memory for the update"));
      }) != storage::StorageError::STORAGE_ERROR_OK)
    this->load_done_(LOG_STR("Firmware read failed"));
}

void Esp32HostedUpdate::storage_verify_task_(void *arg) {
  auto *self = static_cast<Esp32HostedUpdate *>(arg);
  const bool ok = self->file_verify_(self->files_[self->loading_]);
  self->defer([self, ok]() {
    if (!ok) {
      self->load_done_(self->load_error_);
      return;
    }
    const uint32_t size = self->files_[self->loading_].size;
    self->load_progress_(self->loading_, size, size);
    self->storage_next_();
  });
  vTaskDelete(nullptr);
}
#endif

void Esp32HostedUpdate::step_set_(UpdateStep step) {
  this->step_ = step;
  this->reported_ = 0;
  this->update_info_.has_progress = step == UpdateStep::LOAD || step == UpdateStep::WRITE;
  this->update_info_.progress = 0.0f;
  this->publish_state();
}

void Esp32HostedUpdate::install_failed_(const LogString *what) {
  if (what != nullptr) {
    ESP_LOGE(TAG, "%s", LOG_STR_ARG(what));
    this->status_set_error(what);
  }
  this->files_free_();
  this->update_info_.summary = what != nullptr ? LOG_STR_ARG(what) : "";
  this->slot_return_ = false;
#ifdef USE_ESP32_HOSTED_SERIAL
  this->serial_wanted_ = false;
#endif
  this->busy_ = false;
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
  this->lock_.release();
#endif
  this->state_ = this->prev_state_;
  this->step_set_(UpdateStep::IDLE);
  this->progress_trigger_.trigger(what != nullptr ? -1 : 100);
  this->leave_safe_();
  this->staged_next_();
}

bool Esp32HostedUpdate::stops_everything_() const {
#if defined(USE_ESP32_HOSTED_UPDATE_SAFE_MODE) && defined(USE_SAFE_MODE_SPLIT)
  return this->safe_mode_ != nullptr;
#else
  return false;
#endif
}

void Esp32HostedUpdate::enter_safe_() {
  this->step_set_(UpdateStep::SAFE_MODE);
#if defined(USE_ESP32_HOSTED_UPDATE_SAFE_MODE) && defined(USE_SAFE_MODE_SPLIT)
  if (this->safe_mode_ != nullptr && !this->is_staged_()) {
    if (this->safe_mode_->get_level() == safe_mode::LEVEL_NORMAL) {
      this->await_safe_ = true;
      this->normal_after_flash_ = true;
      if (!this->safe_mode_->switch_to_safe_mode()) {
        this->await_safe_ = false;
        this->normal_after_flash_ = false;
        ESP_LOGW(TAG, "Coprocessor update refused: %s", this->safe_mode_->get_refusal());
        this->install_failed_(LOG_STR("Safe mode refused"));
      }
      return;
    }
    if (!this->safe_mode_->is_safe_ready()) {
      this->await_safe_ = true;
      return;
    }
  }
#endif
  this->safe_install_();
}

void Esp32HostedUpdate::leave_safe_() {
#if defined(USE_ESP32_HOSTED_UPDATE_SAFE_MODE) && defined(USE_SAFE_MODE_SPLIT)
  if (!this->normal_after_flash_)
    return;
  this->normal_after_flash_ = false;
  this->safe_mode_->go_normal();
#endif
}

void Esp32HostedUpdate::safe_install_() {
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  if (!this->slot_return_ && this->method_ == UpdateMethod::STORAGE && this->is_manifest_()) {
    this->state_ = this->prev_state_;
    this->install_after_check_ = true;
    this->storage_check_();
    return;
  }
#endif
  this->load_start_();
}

#if defined(USE_ESP32_HOSTED_SERIAL) && defined(USE_ESP32_HOSTED_MANIFEST)
void Esp32HostedUpdate::perform_serial() {
  if (this->busy_) {
    ESP_LOGW(TAG, "Busy");
    return;
  }
  this->serial_wanted_ = true;
  this->perform(true);
  if (!this->busy_)
    this->serial_wanted_ = false;
}
#endif

void Esp32HostedUpdate::perform(bool force) {
  if (this->busy_) {
    ESP_LOGW(TAG, "Busy");
    return;
  }
  bool recheck = false;
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  recheck = this->method_ == UpdateMethod::STORAGE && this->is_manifest_();
#endif
  if (!recheck && this->state_ != update::UPDATE_STATE_AVAILABLE && !force) {
    ESP_LOGW(TAG, "Update not available");
    return;
  }
  if (this->method_ == UpdateMethod::HTTP && this->files_[FILE_MAIN].url.empty()) {
    ESP_LOGW(TAG, "No firmware URL available, run check first");
    return;
  }

#ifdef CONFIG_ESP_HOSTED_CP_TARGET_ESP32C5
  warn_esp32c5_partition_table(this->update_info_);
#endif

  this->prev_state_ = this->state_;
  this->force_ = force;
  this->update_info_.summary.clear();
  bool serial = false;
#ifdef USE_ESP32_HOSTED_SERIAL
  serial = this->serial_usable_();
#endif
  // Our firmware answered nothing at the start: ask it once more
  if (this->slot_known_ && !this->slot_ours_ && !this->slot_asked_twice_ && coprocessor_ready() &&
      global_esp32_hosted->runs_bluetooth_stack()) {
    this->slot_asked_twice_ = true;
    this->slot_known_ = false;
    this->slot_ask_();
  }
  if (!this->slot_known_ && global_esp32_hosted != nullptr &&
      (coprocessor_ready() || global_esp32_hosted->is_starting())) {
    this->waiting_ = true;
    ESP_LOGI(TAG, "The update starts when the coprocessor has answered");
    return;
  }
  const LogString *problem = nullptr;
  if (!serial)
    problem = coprocessor_ready() ? this->slot_problem_() : LOG_STR("The coprocessor does not answer");
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
  if (problem == nullptr && !this->lock_.try_acquire())
    problem = LOG_STR("Another update is running");
#endif
  if (problem != nullptr) {
    this->install_failed_(problem);
    return;
  }
  this->state_ = update::UPDATE_STATE_INSTALLING;
  this->busy_ = true;
  this->enter_safe_();
}

bool Esp32HostedUpdate::file_alloc_(File &file, uint32_t size) {
  this->file_free_(file);
  file.data = psram().allocate(size + BUS_TAIL_MAX);
  file.size = file.data != nullptr ? size : 0;
  return file.data != nullptr;
}

void Esp32HostedUpdate::file_free_(File &file) {
  if (file.data != nullptr)
    psram().deallocate(file.data, file.size + BUS_TAIL_MAX);
  file.data = nullptr;
  file.size = 0;
  file.loaded = {};
}

void Esp32HostedUpdate::files_free_() {
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  this->close_stream_();
#endif
  for (File &file : this->files_)
    this->file_free_(file);
}

bool Esp32HostedUpdate::app_image_ok_(const File &file) const {
  constexpr size_t desc_offset = sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t);
  if (file.data == nullptr || file.size < desc_offset + sizeof(esp_app_desc_t))
    return false;
  esp_image_header_t header;
  uint32_t magic;
  std::memcpy(&header, file.data, sizeof(header));
  std::memcpy(&magic, file.data + desc_offset + offsetof(esp_app_desc_t, magic_word), sizeof(magic));
  return header.magic == ESP_IMAGE_HEADER_MAGIC && magic == ESP_APP_DESC_MAGIC_WORD &&
         (COPROCESSOR_CHIP == ESP_CHIP_ID_INVALID || header.chip_id == COPROCESSOR_CHIP);
}

bool Esp32HostedUpdate::offload_offered_() const {
  return this->update_info_.latest_version.find(OFFLOAD_MARK) != std::string::npos;
}

bool Esp32HostedUpdate::stock_offered_() const {
  if (this->method_ == UpdateMethod::EMBEDDED)
    return false;
  const std::string &version = this->update_info_.latest_version;
  return !version.empty() && version != "storage" && version.find(OFFLOAD_MARK) == std::string::npos;
}

bool Esp32HostedUpdate::minimal_needed_() const {
  return this->offload_offered_() && this->files_[FILE_MINIMAL].known &&
         (!this->slot_ours_ || this->slot_.revision < this->minimal_revision_);
}

const LogString *Esp32HostedUpdate::slot_problem_() const {
  if (!this->slot_known_)
    return LOG_STR("The coprocessor's state is not read yet");
  if (this->offload_offered_() && !takes_offload())
    return LOG_STR("The offload firmware needs a coprocessor with 4 MB of flash");
  if (this->offload_offered_() && !this->slot_ours_ && !this->files_[FILE_MINIMAL].known)
    return LOG_STR("No minimal image for the change");
  if (this->slot_ours_ && this->slot_.minimal == 0 && this->slot_.other_valid == 0)
    return LOG_STR("The coprocessor has no minimal firmware");
  return nullptr;
}

const LogString *Esp32HostedUpdate::route_() {
  this->load_count_ = 1;
  if (this->app_image_ok_(this->files_[FILE_MAIN])) {
    const LogString *problem =
        coprocessor_ready() ? this->slot_problem_() : LOG_STR("The coprocessor does not answer");
#ifdef USE_ESP32_HOSTED_SERIAL
    this->load_factory_ = this->serial_possible_ && this->files_[FILE_FACTORY].known &&
                          (!this->offload_offered_() || takes_offload());
    if (problem != nullptr && this->load_factory_) {
      this->serial_route_ = true;
      this->serial_file_ = FILE_FACTORY;
      this->load_count_ = 2;
      return nullptr;
    }
#endif
    if (problem != nullptr)
      return problem;
    this->load_minimal_ = this->minimal_needed_();
    this->load_count_ += (this->load_minimal_ ? 1 : 0) + (this->load_factory_ ? 1 : 0);
    return nullptr;
  }
#ifdef USE_ESP32_HOSTED_SERIAL
  const File &main = this->files_[FILE_MAIN];
  if (this->serial_possible_ && C6Serial::image_ok(main.data, main.size)) {
    if (this->offload_offered_() && !takes_offload())
      return LOG_STR("The offload firmware needs a coprocessor with 4 MB of flash");
    this->serial_route_ = true;
    return nullptr;
  }
#endif
  return LOG_STR("No usable image for this coprocessor");
}

void Esp32HostedUpdate::load_start_() {
  this->load_minimal_ = false;
  this->load_factory_ = false;
  this->load_count_ = 1;
#ifdef USE_ESP32_HOSTED_SERIAL
  this->serial_route_ = false;
  this->serial_file_ = FILE_MAIN;
  this->serial_possible_ = this->serial_usable_();
#endif
  if (this->slot_return_) {
    this->update_announce_();
    return;
  }
#if defined(USE_ESP32_HOSTED_SERIAL) && defined(USE_ESP32_HOSTED_MANIFEST)
  if (this->serial_wanted_) {
    this->serial_wanted_ = false;
    File &main = this->files_[FILE_MAIN];
    const File &factory = this->files_[FILE_FACTORY];
    if (!this->serial_possible_ || !factory.known) {
      this->install_failed_(LOG_STR("No factory image or no serial connection"));
      return;
    }
    main.url = factory.url;
    main.sha256 = factory.sha256;
  }
#endif
  this->step_set_(UpdateStep::LOAD);
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  if (this->method_ == UpdateMethod::STORAGE) {
    this->storage_next_();
    return;
  }
#endif
  if (xTaskCreate(load_task_, "c6_load", LOAD_TASK_STACK, this, 1, nullptr) != pdPASS)
    this->install_failed_(LOG_STR("No memory for the update"));
}

void Esp32HostedUpdate::load_task_(void *arg) {
  auto *self = static_cast<Esp32HostedUpdate *>(arg);
  const LogString *problem = nullptr;
  self->load_error_ = nullptr;
  if (!self->load_file_(self->files_[FILE_MAIN])) {
    problem = self->load_error_;
  } else {
    problem = self->route_();
    if (problem == nullptr && self->load_minimal_ && !self->load_file_(self->files_[FILE_MINIMAL]))
      problem = self->load_error_;
    if (problem == nullptr && self->load_factory_ && !self->load_file_(self->files_[FILE_FACTORY]))
      problem = self->load_error_;
  }
  self->defer([self, problem]() { self->load_done_(problem); });
  vTaskDelete(nullptr);
}

bool Esp32HostedUpdate::load_file_(File &file) {
  if (file_ready(file))
    return true;
  this->load_error_ = LOG_STR("Failed to fetch firmware");
#ifdef USE_ESP32_HOSTED_EMBEDDED_UPDATE
  if (this->method_ == UpdateMethod::EMBEDDED) {
    if (this->firmware_data_ == nullptr || this->firmware_size_ == 0) {
      this->load_error_ = LOG_STR("No firmware data available");
      return false;
    }
    if (!this->file_alloc_(file, this->firmware_size_)) {
      this->load_error_ = LOG_STR("Not enough free PSRAM");
      return false;
    }
    std::memcpy(file.data, this->firmware_data_, this->firmware_size_);
  }
#endif
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  if (this->method_ == UpdateMethod::HTTP) {
    const auto index = static_cast<uint8_t>(&file - this->files_.data());
    auto container = this->http_request_parent_->get(file.url);
    const size_t size = container != nullptr && container->status_code == 200 ? container->content_length : 0;
    bool ok = size > 0 && size <= FILE_LIMIT;
    if (ok && !this->file_alloc_(file, size)) {
      this->load_error_ = LOG_STR("Not enough free PSRAM");
      ok = false;
    }
    for (size_t at = 0; ok && at < size; at += LOAD_PART) {
      const size_t part = std::min(LOAD_PART, size - at);
      ok = http_request::http_read_fully(container.get(), file.data + at, part, LOAD_CHUNK,
                                         this->http_request_parent_->get_timeout())
               .status == http_request::HttpReadStatus::OK;
      if (ok)
        this->load_progress_(index, at + part, size);
    }
    if (container != nullptr)
      container->end();
    if (!ok)
      return false;
  }
#endif
  return file.data != nullptr && this->file_verify_(file);
}

bool Esp32HostedUpdate::file_verify_(File &file) {
  sha256::SHA256 hasher;
  hasher.init();
  hasher.add(file.data, file.size);
  hasher.calculate();
  if (!hasher.equals_bytes(file.sha256.data())) {
    this->load_error_ = LOG_STR("SHA256 verification failed");
    return false;
  }
  file.loaded = file.sha256;
  return true;
}

void Esp32HostedUpdate::load_progress_(uint8_t file, uint32_t at, uint32_t size) {
  const uint8_t before = file == FILE_MAIN ? 0 : file == FILE_MINIMAL ? 1 : this->load_count_ - 1;
  const auto percent =
      static_cast<uint8_t>((before + static_cast<float>(at) / size) * LOADED_PERCENT / this->load_count_);
  if (percent < this->reported_ + PROGRESS_STEP)
    return;
  this->reported_ = percent;
  update_progress_(this, percent);
}

void Esp32HostedUpdate::load_done_(const LogString *problem) {
  if (problem != nullptr) {
    this->install_failed_(problem);
    return;
  }
#if defined(USE_ESP32_HOSTED_UPDATE_SAFE_MODE) && defined(USE_SAFE_MODE_SPLIT)
  if (this->safe_mode_ != nullptr && !this->is_staged_() && !this->safe_mode_->is_safe_ready()) {
    this->normal_after_flash_ = false;
    this->install_failed_(LOG_STR("Safe mode was left"));
    return;
  }
#endif
  ESP_LOGI(TAG, "All files loaded and verified");
  this->update_announce_();
}

static bool other_network() {
  return (network::addon_ethernet != nullptr && network::addon_ethernet->connected()) ||
         (network::addon_usb_ethernet != nullptr && network::addon_usb_ethernet->connected()) ||
         (network::addon_spi_ethernet != nullptr && network::addon_spi_ethernet->connected());
}

void Esp32HostedUpdate::update_announce_() {
  this->step_set_(UpdateStep::STOP);
  this->progress_trigger_.trigger(0);
  if (this->is_staged_() || other_network()) {
    this->update_start_();
    return;
  }
  ESP_LOGW(TAG, "Wi-Fi is the only network: offline during the coprocessor update, back by itself");
  this->update_info_.summary = "Coprocessor update: Wi-Fi goes down, the device comes back by itself";
  this->publish_state();
  this->set_timeout(UPDATE_NOTICE_MS, [this]() { this->update_start_(); });
}

void Esp32HostedUpdate::update_start_() {
  this->relinked_ = false;
  this->update_pause_();
  App.set_reboot_locked(true);
#ifdef USE_ESP32_HOSTED_SERIAL
  if (this->serial_route_ || this->load_factory_) {
    if (this->log_on_ || this->log_task_.is_created()) {
      this->log_after_flash_ = true;
      this->start_after_log_ = true;
      this->serial_log_stop_();
      return;
    }
    this->serial_attached_ = this->serial_.attach();
    if (this->serial_route_ && !this->serial_attached_) {
      this->update_resume_(false);
      return;
    }
  }
#endif
  this->step_set_(UpdateStep::WRITE);
  if (this->flash_task_.create(write_task_, "c6_update", UPDATE_TASK_STACK, this, UPDATE_TASK_PRIORITY, true))
    return;
  ESP_LOGE(TAG, "No task for the coprocessor update");
  this->update_resume_(false);
}

void Esp32HostedUpdate::update_pause_() {
  const WifiPause pause = get_wifi_pause();
  if (!this->wifi_after_flash_ && pause != nullptr && network::addon_wifi != nullptr &&
      network::addon_wifi->disabled != nullptr && !network::addon_wifi->disabled()) {
    this->wifi_after_flash_ = true;
    pause(true);
  }
  tunnel_pause(true);
}

void Esp32HostedUpdate::update_progress_(void *ctx, uint8_t percent) {
  auto *self = static_cast<Esp32HostedUpdate *>(ctx);
  ESP_LOGI(TAG, "Coprocessor update %u %%", percent);
  self->defer([self, percent]() {
    if (!self->busy_)
      return;
    self->update_info_.progress = percent;
    self->publish_state();
    if (self->step_ == UpdateStep::WRITE)
      self->progress_trigger_.trigger(percent);
  });
}

void Esp32HostedUpdate::slot_on_state_(uint32_t msg_id, const uint8_t *data, size_t len, void *ctx) {
  auto *self = static_cast<Esp32HostedUpdate *>(ctx);
  TaskHandle_t waiter = self->slot_waiter_;
  if (len < SLOT_STATE_MIN || waiter == nullptr)
    return;
  self->slot_ = {};
  std::memcpy(&self->slot_, data, std::min<size_t>(len, sizeof(SlotState)));
  xTaskNotifyGive(waiter);
}

bool Esp32HostedUpdate::slot_command_(uint8_t command, uint8_t arg, uint32_t wait_ms) {
  const uint8_t message[2] = {command, arg};
  const size_t len = command == SLOT_TABLE ? 2 : 1;
  esp_hosted_register_custom_callback(SLOT_MSG_STATE, slot_on_state_, this);
  this->slot_waiter_ = xTaskGetCurrentTaskHandle();
  ulTaskNotifyTake(pdTRUE, 0);
  bool answered = esp_hosted_send_custom_data(SLOT_MSG_COMMAND, message, len) == ESP_OK;
  answered = answered && ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms != 0 ? wait_ms : SLOT_ANSWER_MS)) > 0;
  this->slot_waiter_ = nullptr;
  if (!answered)
    return false;
  this->slot_ours_ = true;
  if (this->slot_.minimal != 0)
    global_esp32_hosted->set_minimal_firmware();
  if (this->slot_.result != 0)
    ESP_LOGE(TAG, "Slot command %u failed: 0x%x", command,
             static_cast<unsigned>(this->slot_.error_low | (this->slot_.error_high << 8)));
  return this->slot_.result == 0;
}

void Esp32HostedUpdate::slot_boot_task_(void *arg) {
  auto *self = static_cast<Esp32HostedUpdate *>(arg);
  bool boot_main = false;
  if (self->slot_command_(SLOT_QUERY)) {
    ESP_LOGD(TAG, "Coprocessor slot: %s, other slot %s", self->slot_.minimal != 0 ? "minimal" : "main",
             self->slot_.other_valid != 0 ? "valid" : "empty");
    if (self->slot_.minimal != 0 && self->slot_.other_valid != 0)
      boot_main = self->slot_command_(self->slot_.commands >= SLOT_BOOT_MINIMAL ? SLOT_BOOT_MAIN : SLOT_BOOT_OTHER);
  }
  self->defer([self, boot_main]() { self->task_end_([self, boot_main]() { self->slot_checked_(boot_main); }); });
  vTaskSuspend(nullptr);
}

void Esp32HostedUpdate::slot_checked_(bool boot_main) {
  this->slot_known_ = true;
  this->flash_size_take_(this->slot_.flash_mb);
  const bool waiting = this->waiting_;
  this->waiting_ = false;
  if (this->busy_)
    return;
  if (waiting && !boot_main) {
    this->perform(this->force_);
    return;
  }
  if (this->is_staged_() && !boot_main) {
    this->staged_next_();
    return;
  }
  if (this->slot_.minimal == 0) {
    this->perform_automatic_();
    return;
  }
  this->prev_state_ = this->state_;
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
  boot_main = boot_main && this->lock_.try_acquire();
#endif
  if (boot_main) {
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
    if (this->staged_ == Staged::RUNS)
      this->staged_ = Staged::FOUND;
#endif
    ESP_LOGW(TAG, "The coprocessor is in its minimal firmware: back to main");
    this->busy_ = true;
    this->slot_return_ = true;
    this->state_ = update::UPDATE_STATE_INSTALLING;
    this->enter_safe_();
    return;
  }
  ESP_LOGW(TAG, "The coprocessor has no main firmware: update it");
  this->update_info_.summary = "Coprocessor has no main firmware";
  if (!this->files_[FILE_MAIN].url.empty())
    this->state_ = update::UPDATE_STATE_AVAILABLE;
  this->status_set_error(LOG_STR("Coprocessor has no main firmware"));
  this->publish_state();
  this->staged_next_();
}

bool Esp32HostedUpdate::relink_() {
  this->relinked_ = true;
  this->slot_ = {};
  this->slot_ours_ = false;
  if (!global_esp32_hosted->reconnect())
    return false;
  return global_esp32_hosted->get_firmware() == CoprocessorFirmware::STOCK || this->slot_command_(SLOT_QUERY);
}

bool Esp32HostedUpdate::slot_switch_(bool minimal) {
  uint8_t command = SLOT_BOOT_OTHER;
  if (this->slot_.commands >= SLOT_BOOT_MINIMAL)
    command = minimal ? SLOT_BOOT_MINIMAL : SLOT_BOOT_MAIN;
  return this->slot_command_(command) && this->relink_() && (this->slot_.minimal != 0) == minimal;
}

int Esp32HostedUpdate::bus_tail_(uint32_t size, uint8_t *tail) const {
  if (this->stock_offered_())
    return 0;
  const size_t pad = (BUS_BLOCK_ALIGN - size % BUS_BLOCK_ALIGN) % BUS_BLOCK_ALIGN;
  std::memset(tail, 0xFF, pad);
  if (!global_esp32_hosted->bus_block(tail + pad)) {
    if (!this->offload_offered_())
      return 0;
    ESP_LOGE(TAG, "No C6 bus settings for the image: SPI needs the C6 pins and SPI mode 1 to 3");
    return -1;
  }
  return static_cast<int>(pad + BUS_BLOCK_SIZE);
}

bool Esp32HostedUpdate::slot_write_(const File &file) {
  uint8_t tail[BUS_TAIL_MAX];
  const int tail_len = this->bus_tail_(file.size, tail);
  if (tail_len < 0)
    return false;
  esp_err_t err = esp_hosted_slave_ota_begin();
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to begin OTA: %s", esp_err_to_name(err));
    return false;
  }
  uint8_t reported = 0;
  for (uint32_t at = 0; at < file.size;) {
    const size_t len = std::min<size_t>(CHUNK_SIZE, file.size - at);
    err = esp_hosted_slave_ota_write(file.data + at, len);
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to write OTA data at %" PRIu32 ": %s", at, esp_err_to_name(err));
      esp_hosted_slave_ota_end();
      if (!this->slot_ours_ && at <= STOCK_2MB_APP_SIZE && at + len > STOCK_2MB_APP_SIZE)
        this->slot_.flash_mb = OFFLOAD_FLASH_MB / 2;
      return false;
    }
    at += len;
    const uint8_t percent = static_cast<uint8_t>(static_cast<uint64_t>(at) * 100 / file.size);
    if (percent >= reported + PROGRESS_STEP) {
      reported = percent;
      update_progress_(this, percent);
    }
  }
  if (tail_len > 0) {
    err = esp_hosted_slave_ota_write(tail, static_cast<uint32_t>(tail_len));
    if (err != ESP_OK) {
      ESP_LOGE(TAG, "Failed to write the C6 bus settings: %s", esp_err_to_name(err));
      esp_hosted_slave_ota_end();
      return false;
    }
  }
  err = esp_hosted_slave_ota_end();
  if (err != ESP_OK)
    ESP_LOGE(TAG, "Failed to end OTA: %s", esp_err_to_name(err));
  return err == ESP_OK;
}

bool Esp32HostedUpdate::stock_ota_(const File &file) {
  // Before 2.6.0 the end of the OTA selects the slot, there is no activate
  Version running;
  const bool activates = parse_version(this->running_version_(), running) &&
                         compare_versions(running, Version{2, 6, 0, 0}) >= 0;
  if (!this->slot_write_(file))
    return false;
  if (activates) {
    const esp_err_t err = esp_hosted_slave_ota_activate();
    if (err != ESP_OK)
      ESP_LOGW(TAG, "Failed to activate the image: %s", esp_err_to_name(err));
  }
  return this->relink_();
}

bool Esp32HostedUpdate::settle_minimal_() {
  if (this->slot_.minimal == 0 || this->slot_.commands < SLOT_TABLE) {
    ESP_LOGE(TAG, "The coprocessor does not run a minimal image that can switch");
    return false;
  }
  if (this->slot_.table != SLOT_TABLE_OURS) {
    if (this->slot_.first == 0 && !this->slot_command_(SLOT_CLONE, 0, SLOT_CLONE_MS))
      return false;
    if (!this->slot_command_(SLOT_TABLE, SLOT_TABLE_OURS, SLOT_TABLE_MS) || !this->relink_())
      return false;
    if (this->slot_.table != SLOT_TABLE_OURS || this->slot_.first == 0) {
      ESP_LOGE(TAG, "The coprocessor did not come up on the new partition table");
      return false;
    }
  }
  if (this->slot_.first == 0)
    return true;
  if (!this->slot_command_(SLOT_CLONE, 0, SLOT_CLONE_MS) || !this->slot_command_(SLOT_BOOT_OTHER) || !this->relink_())
    return false;
  if (this->slot_.first != 0 || this->slot_.minimal == 0) {
    ESP_LOGE(TAG, "The coprocessor did not start its minimal image from its own slot");
    return false;
  }
  return true;
}

bool Esp32HostedUpdate::write_offload_() {
  if (!this->slot_ours_) {
    if (!this->stock_ota_(this->files_[FILE_MINIMAL]))
      return false;
  } else {
    if (this->slot_.minimal == 0 && !this->slot_switch_(true))
      return false;
    if (this->load_minimal_) {
      if (this->slot_.commands >= SLOT_TABLE && !this->settle_minimal_())
        return false;
      const uint8_t command = this->slot_.commands >= SLOT_BOOT_MINIMAL ? SLOT_BOOT_MAIN : SLOT_BOOT_OTHER;
      if (!this->slot_write_(this->files_[FILE_MINIMAL]) || !this->slot_command_(command) || !this->relink_())
        return false;
    }
  }
  if ((this->load_minimal_ || this->slot_.commands >= SLOT_TABLE) && !this->settle_minimal_())
    return false;
  return this->slot_write_(this->files_[FILE_MAIN]);
}

bool Esp32HostedUpdate::write_stock_() {
  const File &main = this->files_[FILE_MAIN];
  if (this->slot_.minimal == 0 && !this->slot_switch_(true))
    return false;
  if (this->slot_.commands < SLOT_TABLE || main.size > STOCK_APP_SIZE) {
    ESP_LOGE(TAG, "Stock firmware not written: %s",
             main.size > STOCK_APP_SIZE ? "image too large for the stock slot" : "the minimal image is too old");
    return false;
  }
  if (this->slot_.table == SLOT_TABLE_OURS) {
    if (!this->settle_minimal_() || !this->slot_write_(main) ||
        !this->slot_command_(SLOT_TABLE, SLOT_TABLE_STOCK, SLOT_TABLE_MS))
      return false;
  } else if (!this->slot_write_(main) || !this->slot_command_(SLOT_BOOT_OTHER)) {
    return false;
  }
  return this->relink_() && running_firmware() == CoprocessorFirmware::STOCK;
}

void Esp32HostedUpdate::write_task_(void *arg) {
  auto *self = static_cast<Esp32HostedUpdate *>(arg);
  bool ok = true;
  bool serial = false;
#ifdef USE_ESP32_HOSTED_SERIAL
  serial = self->serial_route_;
  if (serial)
    ok = self->serial_flash_(self->files_[self->serial_file_]);
#endif
  if (!serial && !self->slot_return_) {
    if (!self->slot_ours_ && !self->offload_offered_()) {
      ok = self->stock_ota_(self->files_[FILE_MAIN]);
    } else {
      ok = self->stock_offered_() ? self->write_stock_() : self->write_offload_();
    }
  }
  if (!serial && coprocessor_ready() && self->slot_.minimal != 0) {
    tunnel_pause(false);
    const bool main_up = self->slot_switch_(false);
    ok = ok && main_up;
  }
#ifdef USE_ESP32_HOSTED_SERIAL
  const bool small = self->offload_offered_() && self->slot_.flash_mb != 0 && self->slot_.flash_mb < OFFLOAD_FLASH_MB;
  if (!ok && !serial && !small && self->serial_attached_ && file_ready(self->files_[FILE_FACTORY])) {
    ESP_LOGW(TAG, "Coprocessor update over esp_hosted failed: factory image over serial");
    ok = self->serial_flash_(self->files_[FILE_FACTORY]);
  }
#endif
  self->defer([self, ok]() { self->task_end_([self, ok]() { self->update_resume_(ok); }); });
  vTaskSuspend(nullptr);
}

#ifdef USE_ESP32_HOSTED_SERIAL
static bool app_image_len(const uint8_t *image, uint32_t avail, uint32_t *len) {
  esp_image_header_t header;
  if (avail < sizeof(header))
    return false;
  std::memcpy(&header, image, sizeof(header));
  if (header.magic != ESP_IMAGE_HEADER_MAGIC || header.segment_count > ESP_IMAGE_MAX_SEGMENTS)
    return false;
  uint32_t at = sizeof(header);
  for (uint8_t i = 0; i < header.segment_count; i++) {
    esp_image_segment_header_t segment;
    if (avail - at < sizeof(segment))
      return false;
    std::memcpy(&segment, image + at, sizeof(segment));
    at += sizeof(segment);
    if (segment.data_len > avail - at)
      return false;
    at += segment.data_len;
  }
  at = (at + 1 + BUS_BLOCK_ALIGN - 1) & ~static_cast<uint32_t>(BUS_BLOCK_ALIGN - 1);
  if (header.hash_appended)
    at += ESP_IMAGE_HASH_LEN;
  if (at > avail)
    return false;
  *len = at;
  return true;
}

bool Esp32HostedUpdate::serial_bus_blocks_(const File &file, uint32_t *size) {
  static constexpr uint32_t TABLE_OFFSET = 0x8000;
  static constexpr uint32_t TABLE_MAX = 0xC00;
  static constexpr uint32_t ENTRY = 32;
  static constexpr uint8_t TYPE_APP = 0;
  *size = file.size;
  if (this->stock_offered_())
    return true;
  uint8_t block[BUS_BLOCK_SIZE];
  if (!global_esp32_hosted->bus_block(block)) {
    if (!this->offload_offered_())
      return true;
    ESP_LOGE(TAG, "No C6 bus settings for the image: SPI needs the C6 pins and SPI mode 1 to 3");
    return false;
  }
  const uint32_t room = file.size + BUS_TAIL_MAX;
  for (uint32_t entry = TABLE_OFFSET; entry + ENTRY <= TABLE_OFFSET + TABLE_MAX && entry + ENTRY <= *size;
       entry += ENTRY) {
    const uint8_t *e = file.data + entry;
    if (e[0] != 0xAA || e[1] != 0x50)
      break;
    if (e[2] != TYPE_APP)
      continue;
    uint32_t offset;
    uint32_t part_size;
    std::memcpy(&offset, e + 4, sizeof(offset));
    std::memcpy(&part_size, e + 8, sizeof(part_size));
    uint32_t len;
    if (offset >= *size || !app_image_len(file.data + offset, *size - offset, &len))
      continue;
    const uint32_t at = offset + ((len + BUS_BLOCK_ALIGN - 1) & ~static_cast<uint32_t>(BUS_BLOCK_ALIGN - 1));
    if (at + BUS_BLOCK_SIZE > offset + part_size || at + BUS_BLOCK_SIZE > room)
      continue;
    if (at > *size)
      std::memset(file.data + *size, 0xFF, at - *size);
    std::memcpy(file.data + at, block, BUS_BLOCK_SIZE);
    *size = std::max<uint32_t>(*size, at + BUS_BLOCK_SIZE);
    ESP_LOGD(TAG, "C6 bus settings after the image at 0x%" PRIx32, offset);
  }
  return true;
}

bool Esp32HostedUpdate::serial_flash_(const File &file) {
  uint32_t size = 0;
  if (!this->serial_bus_blocks_(file, &size))
    return false;
  global_esp32_hosted->disconnect();
  this->serial_.enter_bootloader();
  const bool ok = this->serial_.flash(file.data, size, update_progress_, this);
  this->serial_.leave_bootloader();
  const bool back = this->relink_();
  if (this->slot_.flash_mb == 0)
    this->slot_.flash_mb = static_cast<uint8_t>(this->serial_.get_flash_size() >> 20);
  return back && ok;
}
#endif

void Esp32HostedUpdate::task_end_(std::function<void()> &&next) {
  this->after_task_ = std::move(next);
  this->update_task_free_();
}

void Esp32HostedUpdate::update_task_free_() {
  if (!this->flash_task_.deallocate()) {
    this->set_timeout(UPDATE_FREE_RETRY_MS, [this]() { this->update_task_free_(); });
    return;
  }
  const std::function<void()> next = std::exchange(this->after_task_, nullptr);
  if (next)
    next();
}

void Esp32HostedUpdate::update_resume_(bool ok) {
  App.set_reboot_locked(false);
  tunnel_pause(false);
  const bool back = coprocessor_ready();
  this->slot_known_ = this->slot_known_ || back;
  const WifiPause pause = get_wifi_pause();
  if (this->wifi_after_flash_ && back && pause != nullptr) {
    this->wifi_after_flash_ = false;
    pause(false);
  }
#ifdef USE_ESP32_HOSTED_SERIAL
  this->start_after_log_ = false;
  if (this->serial_attached_)
    this->serial_.detach();
  this->serial_attached_ = false;
  if (this->log_after_flash_) {
    this->log_after_flash_ = false;
    this->serial_log_start_();
  }
#endif
  const bool returned = this->slot_return_;
  this->slot_return_ = false;
  this->version_take_();
  this->flash_size_take_(this->slot_.flash_mb);
  const std::string &latest = this->update_info_.latest_version;
  const bool minimal = back && running_firmware() == CoprocessorFirmware::MINIMAL;
  ok = ok && back && !minimal;
  if (ok && !returned && !latest.empty() && latest != "storage" && this->method_ != UpdateMethod::EMBEDDED &&
      latest != this->update_info_.current_version) {
    ESP_LOGE(TAG, "The coprocessor runs %s after the update to %s", this->update_info_.current_version.c_str(),
             latest.c_str());
    ok = false;
  }
  // Without a main firmware the loaded files stay for the next try
  if (ok || !minimal)
    this->files_free_();
  this->state_ = this->prev_state_;
  if (ok) {
    ESP_LOGI(TAG, "Coprocessor %s, version %s", returned ? "back on main" : "updated",
             this->update_info_.current_version.c_str());
    this->update_info_.summary.clear();
    if (!returned) {
      this->state_ = update::UPDATE_STATE_NO_UPDATE;
#ifdef USE_ESP32_HOSTED_RELEASES
      if (this->releases_) {
        this->saved_.kind = static_cast<uint8_t>(running_firmware());
        this->saved_store_();
      }
#endif
    }
    this->status_clear_error();
  } else {
    const bool small = this->offload_offered_() && !takes_offload();
    ESP_LOGE(TAG, "Coprocessor update failed");
    if (small) {
      this->state_ = update::UPDATE_STATE_NO_UPDATE;
      this->offer_clear_();
    } else if (minimal && !this->files_[FILE_MAIN].url.empty()) {
      this->state_ = update::UPDATE_STATE_AVAILABLE;
    }
    this->update_info_.summary = minimal ? "Coprocessor has no main firmware"
                                 : !back ? "The coprocessor does not answer"
                                 : small ? "The offload firmware needs a coprocessor with 4 MB of flash"
                                         : "Coprocessor update failed";
    this->status_set_error(LOG_STR("Coprocessor update failed"));
  }
  this->busy_ = false;
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
  this->lock_.release();
#endif
  if (global_esp32_hosted != nullptr)
    global_esp32_hosted->notify_ready();
  this->step_set_(UpdateStep::IDLE);
  this->progress_trigger_.trigger(ok ? 100 : -1);
  if (this->is_staged_()) {
    this->staged_next_();
    return;
  }
  // Wi-Fi is still paused, only a restart starts it again
  const bool wifi_lost = this->wifi_after_flash_ && !back && this->relinked_;
  if (this->stops_everything_() && !wifi_lost) {
    this->leave_safe_();
    return;
  }
  if (!wifi_lost && (returned || (!ok && !this->relinked_)))
    return;

  // Give the state publish time to reach the API clients, then restart the host
  ESP_LOGI(TAG, "Restarting in 1 second");
  this->set_timeout(1000, []() {
    App.safe_reboot();
  });
}

#ifdef USE_ESP32_HOSTED_SERIAL
static const char *const C6_WIRE_KEYS[] = {"on", "port", "boot"};

static void c6_wire_written(void *slot) { static_cast<Esp32HostedUpdate *>(slot)->serial_wire_load(); }

static uint8_t c6_wire_pins(const void *slot, int8_t *out, uint8_t max) {
  return static_cast<const Esp32HostedUpdate *>(slot)->serial_wire_pins(out, max);
}

static bool c6_wire_accept(const void *, const char *field, long value) {
  if (std::strcmp(field, "on") == 0)
    return value == 0 || value == 1;
  if (std::strcmp(field, "port") == 0)
    return true;
  return value >= -1 && value < GPIO_NUM_MAX && value != U0TXD_GPIO_NUM && value != U0RXD_GPIO_NUM;
}

static preferences::NvsSlots c6_wire{.name = "c6_wire",
                                     .keys = C6_WIRE_KEYS,
                                     .key_count = 3,
                                     .u32_key = "port",
                                     .written = c6_wire_written,
                                     .pins = c6_wire_pins,
                                     .accept = c6_wire_accept};

void Esp32HostedUpdate::set_serial_default(bool enabled) {
  this->serial_default_ = enabled;
  this->serial_enabled_ = enabled;
  this->serial_.set_owner(this);
  preferences::nvs_slots_add(&c6_wire, "c6_wire", this);
}

uint8_t Esp32HostedUpdate::serial_wire_pins(int8_t *out, uint8_t max) const {
  if (!this->serial_enabled_ || this->serial_.get_boot_pin() < 0 || max == 0)
    return 0;
  out[0] = static_cast<int8_t>(this->serial_.get_boot_pin());
  return 1;
}

void Esp32HostedUpdate::serial_wire_load() {
  if (this->busy_)
    return;
  int8_t on = this->serial_default_ ? 1 : 0;
  uint32_t port = 0;
  int8_t boot = -1;
  nvs_handle_t handle;
  if (nvs_open("c6_wire", NVS_READONLY, &handle) == ESP_OK) {
    nvs_get_i8(handle, "on", &on);
    nvs_get_u32(handle, "port", &port);
    nvs_get_i8(handle, "boot", &boot);
    nvs_close(handle);
  }
  this->serial_log_stop_();
  this->serial_enabled_ = on == 1;
  this->serial_.set_port(port);
  this->serial_.set_boot_pin(boot);
}

const char *Esp32HostedUpdate::set_serial_settings(bool enabled, uint32_t port, int boot_pin) {
  if (this->busy_)
    return "busy";
  if (enabled) {
    if (const char *problem = C6Serial::wire_problem(port, boot_pin))
      return problem;
    if (boot_pin < 0)
      return "no boot pin";
    if (preferences::nvs_slots_pin_in_use(boot_pin, this))
      return "boot pin in use";
  }
  char text[3][preferences::NvsSlots::VALUE_LEN];
  snprintf(text[0], sizeof(text[0]), "%d", enabled ? 1 : 0);
  snprintf(text[1], sizeof(text[1]), "%" PRIu32, port);
  snprintf(text[2], sizeof(text[2]), "%d", boot_pin);
  const char *values[] = {text[0], text[1], text[2]};
  return preferences::nvs_slots_save(&c6_wire, this, values, [this](const char *error, const char *const *) {
    if (error == nullptr)
      this->serial_wire_load();
  });
}

static constexpr int WIRE_PINS = 64;

// The first line of both lists stands for "none"
void Esp32HostedUpdate::serial_options(std::string &ports, int &port, std::string &pins, int &pin) const {
  const char *names[C6Serial::PORTS_MAX];
  uart::UARTComponent *uarts[C6Serial::PORTS_MAX];
  const uint8_t count = C6Serial::ports(names, uarts, C6Serial::PORTS_MAX);
  ports = "-";
  port = 0;
  for (uint8_t i = 0; i < count; i++) {
    ports.append("\n").append(names[i]);
    if (C6Serial::port_id(names[i]) == this->serial_.get_port())
      port = i + 1;
  }
  const uint64_t free = preferences::nvs_slots_free_pins(this);
  pins = "-";
  pin = 0;
  int line = 0;
  for (int i = 0; i < WIRE_PINS; i++) {
    if (((free >> i) & 1u) == 0)
      continue;
    line++;
    pins.append("\nGPIO").append(std::to_string(i));
    if (i == this->serial_.get_boot_pin())
      pin = line;
  }
}

const char *Esp32HostedUpdate::serial_choose(bool enabled, int port, int pin) {
  const char *names[C6Serial::PORTS_MAX];
  uart::UARTComponent *uarts[C6Serial::PORTS_MAX];
  const uint8_t count = C6Serial::ports(names, uarts, C6Serial::PORTS_MAX);
  const uint32_t id = port > 0 && port <= count ? C6Serial::port_id(names[port - 1]) : 0;
  const uint64_t free = preferences::nvs_slots_free_pins(this);
  int boot = -1;
  for (int i = 0, line = 0; i < WIRE_PINS && pin > 0; i++) {
    if (((free >> i) & 1u) != 0 && ++line == pin) {
      boot = i;
      break;
    }
  }
  return this->set_serial_settings(enabled, id, boot);
}

void Esp32HostedUpdate::serial_log_task_(void *arg) {
  auto *self = static_cast<Esp32HostedUpdate *>(arg);
  self->serial_.read_log(self->log_stop_);
  self->defer([self]() { self->serial_log_parked_(); });
  vTaskSuspend(nullptr);
}

void Esp32HostedUpdate::serial_log_parked_() {
  if (!this->log_task_.deallocate()) {
    this->set_timeout(UPDATE_FREE_RETRY_MS, [this]() { this->serial_log_parked_(); });
    return;
  }
  this->serial_.detach();
  this->log_on_ = false;
  if (this->start_after_log_) {
    this->start_after_log_ = false;
    this->update_start_();
    return;
  }
  if (!this->log_restart_)
    return;
  this->log_restart_ = false;
  if (this->busy_) {
    this->log_after_flash_ = true;
    return;
  }
  this->serial_log_start_();
}

bool Esp32HostedUpdate::serial_log_start_() {
  if (this->log_task_.is_created()) {
    if (this->log_stop_.load(std::memory_order_acquire))
      this->log_restart_ = true;
    return true;
  }
  if (!this->serial_usable_())
    return false;
  if (!this->serial_.attach())
    return false;
  this->log_stop_.store(false, std::memory_order_release);
  if (!this->log_task_.create(serial_log_task_, "c6_uart_log", SERIAL_LOG_STACK, this, SERIAL_LOG_PRIORITY, true)) {
    ESP_LOGE(TAG, "No task for the C6 UART log");
    this->serial_.detach();
    return false;
  }
  this->log_on_ = true;
  return true;
}

void Esp32HostedUpdate::serial_log_stop_() {
  this->log_restart_ = false;
  if (this->log_task_.is_created())
    this->log_stop_.store(true, std::memory_order_release);
}

bool Esp32HostedUpdate::set_serial_log(bool on) {
  if (this->busy_) {
    this->log_after_flash_ = on;
    return true;
  }
  if (on)
    return this->serial_log_start_();
  this->serial_log_stop_();
  return true;
}
#endif

}  // namespace esphome::esp32_hosted
#endif
