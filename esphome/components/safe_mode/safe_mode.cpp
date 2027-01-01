#include "safe_mode.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"
#ifdef USE_PREFERENCE_SLOT_SEARCH
#include "esphome/core/preferences_rtc.h"
#endif
#include "esphome/core/util.h"

#ifdef USE_SAFE_MODE_WAIT_USB
#include "esphome/components/storage/storage.h"
#endif

#include <cerrno>
#include <cinttypes>
#include <cstdio>

#ifdef USE_OTA_ROLLBACK
#ifdef USE_ZEPHYR
#include <zephyr/dfu/mcuboot.h>
#elif defined(USE_ESP32)
#include <esp_ota_ops.h>
#include <esp_system.h>
#include <esp_image_format.h>
#include "esphome/components/esp32/system_info.h"
#endif
#endif

namespace esphome::safe_mode {

ESPHOME_LOG_TAG(TAG, "safe_mode");

#ifdef USE_SAFE_MODE_SPLIT
SafeModeComponent *global_safe_mode_component{nullptr};
bool global_safe_mode_active{false};
uint8_t global_safe_level{LEVEL_CORE};
void (*recovery_setup)(){nullptr};
void (*rescue_setup)(){nullptr};
void (*normal_setup)(){nullptr};
static const char *const LEVEL_NAMES[] = {"", "core", "recovery", "normal"};
#endif
#if defined(USE_SAFE_MODE_SPLIT) && defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
}
namespace esphome::package_manager {
bool go_safe();
void go_normal();
void hold_kept();
const char *safe_refusal();
bool safe_after_load();
bool core_ready();
}
namespace esphome::safe_mode {
#endif

#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK) && !defined(USE_OTA_PARTITIONS)
// Find a non-running app partition. If verify is true, only returns a partition
// whose image passes verification (expensive: reads flash). Returns nullptr if none found.
static const esp_partition_t *find_alternate_app_partition(bool verify) {
  const esp_partition_t *running = esp_ota_get_running_partition();
  const esp_partition_t *result = nullptr;
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  while (it != nullptr) {
    const esp_partition_t *p = esp_partition_get(it);
    if (p->address != running->address) {
      if (!verify) {
        result = p;
        break;
      }
      esp_image_metadata_t data = {};
      const esp_partition_pos_t part_pos = {
          .offset = p->address,
          .size = p->size,
      };
      if (esp_image_verify(ESP_IMAGE_VERIFY_SILENT, &part_pos, &data) == ESP_OK) {
        result = p;
        break;
      }
    }
    it = esp_partition_next(it);
  }
  esp_partition_iterator_release(it);
  return result;
}
#endif

void SafeModeComponent::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Safe Mode:\n"
                "  Successful after: %" PRIu32 "s\n"
                "  Invoke after: %u attempts\n"
                "  Duration: %" PRIu32 "s",
                this->safe_mode_boot_is_good_after_ / 1000,  // because milliseconds
                this->safe_mode_num_attempts_,
                this->safe_mode_enable_time_ / 1000);  // because milliseconds
#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
  const char *state_str = "support unknown";
  if (this->ota_state_ == ESP_OTA_IMG_PENDING_VERIFY) {
    state_str = "supported";
#ifndef USE_OTA_PARTITIONS
  } else if (this->ota_state_ == ESP_OTA_IMG_NEW) {
    state_str = "not supported";
#endif
  }
  ESP_LOGCONFIG(TAG, "  Bootloader rollback: %s", state_str);
#endif

#ifdef USE_SAFE_MODE_SPLIT
  ESP_LOGCONFIG(TAG, "  Tier: %s of %s", LEVEL_NAMES[global_safe_level], LEVEL_NAMES[this->target_level_]);
#endif
  if (this->safe_mode_rtc_value_ > 1 && this->safe_mode_rtc_value_ != SafeModeComponent::ENTER_SAFE_MODE_MAGIC &&
      (this->safe_mode_rtc_value_ & 0xFF000000) != TIER_TAG) {
    auto remaining_restarts = this->safe_mode_num_attempts_ - this->safe_mode_rtc_value_;
    if (remaining_restarts) {
      ESP_LOGW(TAG, "Last reset too quick; invoke in %" PRIu32 " restarts", remaining_restarts);
    } else {
      ESP_LOGW(TAG, "SAFE MODE IS ACTIVE");
    }
  }

#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
  const esp_partition_t *last_invalid =
      esp32::system_info::has_otadata() ? esp_ota_get_last_invalid_partition() : nullptr;
  if (last_invalid != nullptr) {
    ESP_LOGW(TAG,
             "OTA rollback detected! Rolled back from partition '%s'\n"
             " The device reset before the boot was marked successful",
             last_invalid->label);
    if (esp_reset_reason() == ESP_RST_BROWNOUT) {
      ESP_LOGW(TAG, "Last reset was due to brownout - check your power supply!\n"
                    " See https://esphome.io/guides/faq.html#brownout-detector-was-triggered");
    }
  }
  if (!this->app_ota_possible_) {
    ESP_LOGW(TAG, "OTA updates are impossible.");
#ifdef USE_OTA_PARTITIONS
    ESP_LOGW(TAG, " OTA partition table update or serial flashing is required.");
#else
    if (find_alternate_app_partition(false) != nullptr) {
      ESP_LOGW(TAG, " Activate safe mode to reboot to the recovery partition.");
    } else {
      ESP_LOGE(TAG, " No recovery partition available; serial flashing is required.");
    }
#endif
  }
#endif
}

float SafeModeComponent::get_setup_priority() const { return setup_priority::AFTER_WIFI; }

#ifdef USE_OTA_ROLLBACK
void SafeModeComponent::confirm_app_image_() {
  // Mark the running app image as valid so the bootloader will not roll back
  // to the previously flashed image
#if defined(USE_ZEPHYR)
  if (!boot_is_img_confirmed()) {
    boot_write_img_confirmed();
  }
#elif defined(USE_ESP32)
  // esp_ota_mark_app_valid_cancel_rollback() acts on the partition selected
  // for the next boot, not the running one. After an OTA update those differ:
  // the new image is already selected, and marking it valid before it has ever
  // booted would disable rollback protection for that update.
  if (esp32::system_info::has_otadata() && esp_ota_get_running_partition() == esp_ota_get_boot_partition()) {
    esp_ota_mark_app_valid_cancel_rollback();
  }
#endif
}
#endif

void SafeModeComponent::mark_successful() {
#ifdef USE_SAFE_MODE_SPLIT
  if (this->target_level_ == LEVEL_NORMAL && global_safe_level == LEVEL_NORMAL) {
    this->clean_rtc();
    Application::clear_setup_skips();
  } else if (this->package_starts_ != 0 && !this->packages_held_) {
    uint32_t val = this->read_rtc_();
    if ((val & 0xFF000000) == TIER_TAG && (val & TIER_CAPPED) != 0) {
      this->package_starts_ = 0;
      val &= ~static_cast<uint32_t>(0xF0);
      if (!this->rtc_.save(&val))
        ESP_LOGE(TAG, "Failed to clear boot loop counter");
    }
  }
#else
  this->clean_rtc();
#endif
  this->boot_successful_ = true;
#ifdef USE_OTA_ROLLBACK
  this->confirm_app_image_();
#endif
  // Disable loop since we no longer need to check
  this->disable_loop();
}

void SafeModeComponent::loop() {
#ifdef USE_SAFE_MODE_SPLIT
  if (this->suspending_) {
    if (!this->suspend_pass_())
      return;
    this->suspending_ = false;
    this->finish_stop_();
    if (this->boot_successful_) {
      this->disable_loop();
      return;
    }
  }
  if (global_safe_level < this->target_level_) {
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
    if (!package_manager::core_ready())
      return;
#endif
#ifdef USE_SAFE_MODE_WAIT_USB
    if (global_safe_level + 1 == LEVEL_NORMAL && !this->wait_done_) {
      if (!this->wait_armed_)
        this->wait_arm_();
      return;
    }
#endif
    this->bring_up_(global_safe_level + 1);
    this->safe_mode_start_time_ = App.get_loop_component_start_time();
    return;
  }
#endif
  if (!this->boot_successful_ &&
      (App.get_loop_component_start_time() - this->safe_mode_start_time_) > this->safe_mode_boot_is_good_after_) {
    // successful boot, reset counter
    ESP_LOGI(TAG, "Boot seems successful; resetting boot loop counter");
    this->mark_successful();
  }
}

void SafeModeComponent::set_safe_mode_pending(const bool &pending) {
  uint32_t current_rtc = this->read_rtc_();

  if (pending && current_rtc != SafeModeComponent::ENTER_SAFE_MODE_MAGIC) {
    ESP_LOGI(TAG, "Device will enter on next boot");
    this->write_rtc_(SafeModeComponent::ENTER_SAFE_MODE_MAGIC);
  }

  if (!pending && current_rtc == SafeModeComponent::ENTER_SAFE_MODE_MAGIC) {
    ESP_LOGI(TAG, "Safe mode pending has been cleared");
    this->clean_rtc();
  }
}

bool SafeModeComponent::get_safe_mode_pending() {
  return this->read_rtc_() == SafeModeComponent::ENTER_SAFE_MODE_MAGIC;
}

void SafeModeComponent::leave_safe_mode() {
#ifdef USE_SAFE_MODE_SPLIT
  this->go_normal();
  return;
#endif
  ESP_LOGI(TAG, "Restarting without safe mode");
  this->clean_rtc();
  App.safe_reboot();
}

#ifdef USE_SAFE_MODE_SPLIT
void SafeModeComponent::bring_up_(uint8_t level) {
  const uint32_t failed = level == this->failed_tier_ ? this->failed_starts_ : 0;
  this->write_rtc_(TIER_TAG | TIER_BRINGING | (failed << 4) | level);
  ESP_LOGI(TAG, "Starting the %s tier", LEVEL_NAMES[level]);
  const size_t first = App.component_count();
  if (level == LEVEL_RECOVERY) {
    App.set_setup_range(30, 50, first);
  } else {
    App.set_setup_range(55, 60, first);
  }
  if (level == LEVEL_RECOVERY) {
    if (recovery_setup != nullptr)
      recovery_setup();
    if (this->target_level_ == LEVEL_RECOVERY && rescue_setup != nullptr)
      rescue_setup();
  } else if (level == LEVEL_NORMAL && normal_setup != nullptr) {
    normal_setup();
  }
  this->bringing_up_ = true;
  App.set_setup_skippable(level != LEVEL_NORMAL);
  App.setup_added_components(first);
  this->bringing_up_ = false;
  global_safe_level = level;
  global_safe_mode_active = level < LEVEL_NORMAL;
  if (this->safe_requested_) {
    this->safe_requested_ = false;
    this->setup_cut_ = true;
    if (level == LEVEL_NORMAL) {
      this->switch_to_safe_mode();
      return;
    }
    this->target_level_ = level;
  }
  bool capped = false;
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
  if (level == this->target_level_ && level == LEVEL_RECOVERY) {
    if (this->package_starts_ >= this->safe_mode_num_attempts_ || this->package_starts_ >= 0x0F) {
      this->packages_held_ = true;
      ESP_LOGE(TAG, "Safe mode did not stay up %u times with its packages: they are not started",
               this->package_starts_);
      package_manager::hold_kept();
    } else {
      this->package_starts_++;
      this->write_rtc_(TIER_TAG | TIER_CAPPED | (static_cast<uint32_t>(this->package_starts_) << 4) | level);
      capped = true;
    }
  }
  if (level == LEVEL_NORMAL || (level == this->target_level_ && level == LEVEL_RECOVERY))
    package_manager::go_normal();
  if (level == this->target_level_ && level < LEVEL_NORMAL)
    App.release_boot_dump();
#else
  if (level == this->target_level_)
    App.release_boot_dump();
#endif
  if (level == this->target_level_ && level < LEVEL_NORMAL) {
    if (!capped)
      this->write_rtc_(TIER_TAG | TIER_CAPPED | (static_cast<uint32_t>(this->package_starts_) << 4) | level);
    this->status_set_error();
    ESP_LOGW(TAG, "SAFE MODE IS ACTIVE: %s tier", LEVEL_NAMES[level]);
#ifdef USE_SAFE_MODE_CALLBACK
    this->safe_mode_callback_.call();
#endif
  }
}

#ifdef USE_SAFE_MODE_WAIT_USB
static constexpr uint32_t WAIT_TIMER_ID = 1;
static constexpr uint8_t WAIT_PERCENT = 50;

void SafeModeComponent::wait_arm_() {
  this->wait_armed_ = true;
  App.set_setup_range(WAIT_PERCENT, WAIT_PERCENT, App.component_count());
  this->set_timeout(WAIT_TIMER_ID, this->wait_timeout_ms_, [this]() {
    ESP_LOGW(TAG, "USB not settled in time, starting the normal tier");
    this->wait_done_ = true;
  });
  if (storage::global_storage_registry != nullptr)
    storage::global_storage_registry->add_on_scans_done_callback([this]() { this->wait_check_(); });
  this->wait_check_();
}

void SafeModeComponent::wait_check_() {
  if (!this->wait_armed_ || this->wait_done_)
    return;
  if (storage::global_storage_registry != nullptr && !storage::global_storage_registry->removable_scans_done())
    return;
  this->cancel_timeout(WAIT_TIMER_ID);
  ESP_LOGI(TAG, "USB settled");
  this->wait_done_ = true;
}
#endif

void SafeModeComponent::enter_recovery() { this->switch_to_safe_mode(); }

void SafeModeComponent::packages_stopped() {
  this->packages_left_ = false;
  this->finish_stop_();
}

void SafeModeComponent::finish_stop_() {
  if (!this->stopping_ || this->packages_left_ || this->suspending_)
    return;
  this->stopping_ = false;
  ESP_LOGI(TAG, "Safe mode reached");
  this->safe_ready_callback_.call();
}

bool SafeModeComponent::suspend_pass_() {
  bool done = true;
  for (size_t i = this->normal_only_.size(); i > 0; i--) {
    Component *component = this->normal_only_[i - 1];
    if (component->safe_mode_suspend()) {
      component->disable_loop();
    } else {
      done = false;
    }
  }
  return done;
}

bool SafeModeComponent::switch_to_safe_mode() {
  if (this->bringing_up_) {
    this->safe_requested_ = true;
    App.stop_setup();
    return true;
  }
  if (this->target_level_ == LEVEL_RECOVERY && global_safe_level >= LEVEL_RECOVERY)
    return true;
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
  if (global_safe_level == LEVEL_NORMAL) {
    this->refusal_ = package_manager::safe_refusal();
    if (this->refusal_ != nullptr)
      return false;
    if (package_manager::safe_after_load())
      return true;
  }
#endif
  this->target_level_ = LEVEL_RECOVERY;
  if (global_safe_level < LEVEL_RECOVERY) {
    this->bring_up_(LEVEL_RECOVERY);
    return true;
  }
  if (global_safe_level == LEVEL_RECOVERY) {
#ifdef USE_SAFE_MODE_WAIT_USB
    this->wait_done_ = true;
#endif
    this->write_rtc_(TIER_TAG | TIER_CAPPED | (static_cast<uint32_t>(this->package_starts_) << 4) | LEVEL_RECOVERY);
    if (!this->rescue_up_) {
      this->rescue_up_ = true;
      const size_t first = App.component_count();
      if (rescue_setup != nullptr)
        rescue_setup();
      App.setup_added_components(first);
    }
    this->status_set_error();
    ESP_LOGW(TAG, "SAFE MODE IS ACTIVE: %s tier", LEVEL_NAMES[LEVEL_RECOVERY]);
#ifdef USE_SAFE_MODE_CALLBACK
    this->safe_mode_callback_.call();
#endif
    return true;
  }
  ESP_LOGI(TAG, "Safe mode: %u components paused", static_cast<unsigned>(this->normal_only_.size()));
  this->stopping_ = true;
  this->suspending_ = !this->suspend_pass_();
  if (this->suspending_)
    this->enable_loop();
  this->paused_ = true;
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
  this->packages_left_ = !package_manager::go_safe();
#else
  this->packages_left_ = false;
#endif
  global_safe_level = LEVEL_RECOVERY;
  global_safe_mode_active = true;
  if (!this->rescue_up_) {
    this->rescue_up_ = true;
    const size_t first = App.component_count();
    if (rescue_setup != nullptr)
      rescue_setup();
    App.setup_added_components(first);
  }
  this->status_set_error();
#ifdef USE_SAFE_MODE_CALLBACK
  this->safe_mode_callback_.call();
#endif
  this->finish_stop_();
  return true;
}

void SafeModeComponent::go_normal() {
  if (global_safe_level == LEVEL_NORMAL)
    return;
  if (App.is_reboot_locked()) {
    ESP_LOGW(TAG, "Safe mode stays on while a firmware is being written");
    return;
  }
  if (this->setup_cut_) {
    ESP_LOGI(TAG, "Restarting without safe mode");
    this->clean_rtc();
    App.safe_reboot();
    return;
  }
  if (this->target_level_ == LEVEL_RECOVERY && global_safe_level >= LEVEL_RECOVERY)
    this->rescue_up_ = true;
  this->target_level_ = LEVEL_NORMAL;
  if (this->paused_) {
    for (Component *c : this->normal_only_) {
      c->enable_loop();
      c->safe_mode_resume();
    }
    this->paused_ = false;
    this->stopping_ = false;
    this->packages_left_ = false;
    this->suspending_ = false;
    global_safe_level = LEVEL_NORMAL;
    global_safe_mode_active = false;
#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER)
    package_manager::go_normal();
#endif
  } else {
    while (global_safe_level < LEVEL_NORMAL)
      this->bring_up_(global_safe_level + 1);
  }
  this->status_clear_error();
  ESP_LOGI(TAG, "Normal mode");
#ifdef USE_SAFE_MODE_CALLBACK
  this->normal_mode_callback_.call();
#endif
}
#endif

#ifdef USE_SAFE_MODE_OTA_SWITCH
void SafeModeComponent::setup() {
  if (!global_safe_mode_active)
    ota::get_global_ota_callback()->add_global_state_listener(this);
}

void SafeModeComponent::on_ota_global_state(ota::OTAState state, float progress, uint8_t error,
                                            ota::OTAComponent *component) {
  if (state == ota::OTA_STARTED && global_safe_level == LEVEL_NORMAL)
    this->switch_to_safe_mode();
}
#endif

void SafeModeComponent::restart_in_safe_mode() {
#ifdef USE_SAFE_MODE_SPLIT
  this->switch_to_safe_mode();
  return;
#endif
  ESP_LOGI(TAG, "Restarting in safe mode");
  this->set_safe_mode_pending(true);
  App.safe_reboot();
}

bool SafeModeComponent::should_enter_safe_mode(uint8_t num_attempts, uint32_t enable_time, uint32_t boot_is_good_after,
                                               bool in_flash) {
#ifdef USE_SAFE_MODE_SPLIT
  global_safe_mode_component = this;
  Application::adopt_setup_crash();
  App.set_setup_range(10, 30, 0);
  App.hold_boot_dump();
#endif
  this->safe_mode_start_time_ = millis();
  this->safe_mode_enable_time_ = enable_time;
  this->safe_mode_boot_is_good_after_ = boot_is_good_after;
  this->safe_mode_num_attempts_ = num_attempts;
  this->rtc_ = global_preferences->make_preference<uint32_t>(RTC_KEY, in_flash);

#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
  // Check partition state to detect if bootloader supports rollback
  const esp_partition_t *running_part = esp_ota_get_running_partition();
  const esp_partition_t *next_part = esp_ota_get_next_update_partition(nullptr);
  this->app_ota_possible_ = (next_part != nullptr && next_part != running_part);
  if (esp32::system_info::has_otadata()) {
    esp_ota_get_state_partition(running_part, &this->ota_state_);
  } else {
#ifdef USE_OTA_SELF_UPDATE
    this->app_ota_possible_ = true;
#endif
  }
#endif

  uint32_t rtc_val = this->read_rtc_();
  this->safe_mode_rtc_value_ = rtc_val;

  bool is_manual = rtc_val == SafeModeComponent::ENTER_SAFE_MODE_MAGIC;

#ifdef USE_SAFE_MODE_SPLIT
  uint8_t target = LEVEL_NORMAL;
  if (is_manual) {
    target = LEVEL_RECOVERY;
    this->clean_rtc();
    ESP_LOGI(TAG, "Manual mode: up to the recovery tier");
  } else if ((rtc_val & 0xFF000000) == TIER_TAG) {
    const uint8_t tier = static_cast<uint8_t>(rtc_val & 0x0F);
    if (rtc_val & TIER_BRINGING) {
      const uint8_t failed = static_cast<uint8_t>(((rtc_val >> 4) & 0x0F) + 1);
      if (failed >= num_attempts || failed > 0x0F) {
        target = tier > LEVEL_CORE ? tier - 1 : LEVEL_CORE;
        ESP_LOGE(TAG, "The %s tier failed to start %u times: staying at the %s tier", LEVEL_NAMES[tier < 4 ? tier : 0],
                 failed, LEVEL_NAMES[target]);
      } else {
        this->failed_tier_ = tier;
        this->failed_starts_ = failed;
        if (tier == LEVEL_RECOVERY)
          App.set_setup_skip(Application::last_setup_index());
        ESP_LOGW(TAG, "The %s tier failed to start (%u of %u)", LEVEL_NAMES[tier < 4 ? tier : 0], failed,
                 num_attempts);
      }
    } else {
      target = tier >= LEVEL_CORE && tier < LEVEL_NORMAL ? tier : LEVEL_NORMAL;
      if (target == LEVEL_RECOVERY)
        this->package_starts_ = static_cast<uint8_t>((rtc_val >> 4) & 0x0F);
    }
    if (target < LEVEL_NORMAL)
      this->write_rtc_(TIER_TAG | TIER_CAPPED | (static_cast<uint32_t>(this->package_starts_) << 4) | target);
  }
  this->target_level_ = target;
  global_safe_level = LEVEL_CORE;
  global_safe_mode_active = target < LEVEL_NORMAL;
  if (target == LEVEL_CORE) {
    this->status_set_error();
    ESP_LOGW(TAG, "SAFE MODE IS ACTIVE: core tier");
#ifdef USE_SAFE_MODE_CALLBACK
    this->safe_mode_callback_.call();
#endif
  }
  return global_safe_mode_active;
#endif

  if (is_manual) {
    ESP_LOGI(TAG, "Manual mode");
  } else {
    ESP_LOGCONFIG(TAG, "Unsuccessful boot attempts: %" PRIu32, rtc_val);
  }

  if (rtc_val < num_attempts && !is_manual) {
    // increment counter
    this->write_rtc_(rtc_val + 1);
    return false;
  }

  this->clean_rtc();

  if (!is_manual) {
    ESP_LOGE(TAG, "Boot loop detected");
  }

#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK) && !defined(USE_OTA_PARTITIONS)
  // Allow recovery of soft-bricked devices
  // Instead of starting safe_mode, reboot to the other app partition if all conditions are met:
  // - app OTA is impossible (for example because the other app partition has type 'factory')
  // - the other app partition contains a valid app (for example Tasmota safeboot image or ESPHome)
  // - allow_partition_access is not configured making recovery via partition table update impossible
  // Image verification is deferred until here so the cost is only paid when entering safe mode,
  // not on every boot.
  if (!this->app_ota_possible_) {
    const esp_partition_t *rollback_part = find_alternate_app_partition(true);
    if (rollback_part != nullptr) {
      esp_err_t err = esp_ota_set_boot_partition(rollback_part);
      if (err == ESP_OK) {
        ESP_LOGW(TAG, "OTA updates are impossible. Rebooting to recovery app.");
        App.reboot();
      } else {
        ESP_LOGE(TAG, "Failed to set recovery boot partition: %s", esp_err_to_name(err));
      }
    }
  }
#endif

  this->status_set_error();
#ifdef USE_PREFERENCE_SLOT_SEARCH
  rtc_pref_set_safe_mode(true);
#endif
#ifndef USE_SAFE_MODE_SPLIT
  this->set_timeout(enable_time, []() {
    ESP_LOGW(TAG, "Timeout, restarting");
    App.reboot();
  });
#endif

  // Delay here to allow power to stabilize before Wi-Fi/Ethernet is initialised
  delay(300);  // NOLINT
#ifndef USE_SAFE_MODE_SPLIT
  App.setup();
#endif

  ESP_LOGW(TAG, "SAFE MODE IS ACTIVE");

#ifdef USE_SAFE_MODE_CALLBACK
  this->safe_mode_callback_.call();
#endif

  return true;
}

void SafeModeComponent::write_rtc_(uint32_t val) {
  if (!this->rtc_.save(&val)) {
    ESP_LOGE(TAG, "Failed to set rtc value (%" PRIu32 ")", val);
    return;
  }
  if (!global_preferences->sync()) {
    ESP_LOGE(TAG, "Failed to persist rtc value (%" PRIu32 ")", val);
  }
}

uint32_t SafeModeComponent::read_rtc_() {
  uint32_t val = 0;
  if (!this->rtc_.load(&val))
    return 0;
  return val;
}

void SafeModeComponent::clean_rtc() {
  // Save without sync - preferences will be written at shutdown or by IntervalSyncer.
  // This avoids blocking the loop for 50+ ms on flash write. If the device crashes
  // before sync, the boot wasn't really successful anyway and the counter should
  // remain incremented.
  uint32_t val = 0;
  if (!this->rtc_.save(&val)) {
    ESP_LOGE(TAG, "Failed to clear boot loop counter");
  }
}

void SafeModeComponent::on_safe_shutdown() {
#ifdef USE_SAFE_MODE_SPLIT
  Application::clear_setup_skips();
#endif
  if (this->read_rtc_() != SafeModeComponent::ENTER_SAFE_MODE_MAGIC)
    this->clean_rtc();
#if defined(USE_OTA_ROLLBACK) && defined(USE_SAFE_MODE_BOOT_IS_GOOD_ON_SHUTDOWN)
  // An orderly shutdown (deep sleep, restart, power off) means the firmware is
  // functional, so confirm the running app image even if boot_is_good_after has
  // not elapsed yet. Without this, a device that enters deep sleep shortly
  // after waking would have every OTA update rolled back by the bootloader on
  // the next wake. Can be turned off with boot_is_good_on_shutdown: false for
  // strict rollback semantics.
  this->confirm_app_image_();
#endif
}

}  // namespace esphome::safe_mode
