#pragma once

#include "esphome/core/component.h"
#include "esphome/core/defines.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
#include <esp_ota_ops.h>
#endif
#ifdef USE_SAFE_MODE_OTA_SWITCH
#include "esphome/components/ota/ota_backend.h"
#endif

namespace esphome::safe_mode {

/// RTC key for storing boot loop counter - used by safe_mode and preferences backends
constexpr uint32_t RTC_KEY = 233825507UL;

#ifdef USE_SAFE_MODE_SPLIT
static constexpr uint8_t LEVEL_CORE = 1;
static constexpr uint8_t LEVEL_RECOVERY = 2;
static constexpr uint8_t LEVEL_NORMAL = 3;
class SafeModeComponent;
extern SafeModeComponent *global_safe_mode_component;
extern bool global_safe_mode_active;
extern uint8_t global_safe_level;
extern void (*recovery_setup)();
extern void (*rescue_setup)();
extern void (*normal_setup)();
#endif

/// SafeModeComponent provides a safe way to recover from repeated boot failures
class SafeModeComponent final : public Component
#ifdef USE_SAFE_MODE_OTA_SWITCH
    ,
                                 public ota::OTAGlobalStateListener
#endif
{
 public:
  // User provided, not "= default": `new(p) SafeModeComponent()` would zero-fill .bss that is already zero.
  SafeModeComponent() {}

  bool should_enter_safe_mode(uint8_t num_attempts, uint32_t enable_time, uint32_t boot_is_good_after, bool in_flash);

  /// Set to true if the next startup will enter safe mode
  void set_safe_mode_pending(const bool &pending);
  bool get_safe_mode_pending();
  /// Set safe mode pending and reboot; run by the safe mode button and switch.
  void restart_in_safe_mode();
  void leave_safe_mode();

  void dump_config() override;
  float get_setup_priority() const override;
  void loop() override;

  void clean_rtc();

  void on_safe_shutdown() override;

  void mark_successful();

#ifdef USE_SAFE_MODE_CALLBACK
  template<typename F> void add_on_safe_mode_callback(F &&callback) {
    this->safe_mode_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_normal_mode_callback(F &&callback) {
    this->normal_mode_callback_.add(std::forward<F>(callback));
  }
#endif

#ifdef USE_SAFE_MODE_SPLIT
  bool switch_to_safe_mode();
  void go_normal();
  void enter_recovery();
  uint8_t get_level() const { return global_safe_level; }
  bool is_active() const { return global_safe_mode_active; }
  uint8_t get_target_level() const { return this->target_level_; }
  bool is_safe_ready() const { return global_safe_level < LEVEL_NORMAL && !this->stopping_; }
  const char *get_refusal() const { return this->refusal_ != nullptr ? this->refusal_ : ""; }
  void packages_stopped();
  template<typename F> void add_on_safe_ready_callback(F &&callback) {
    this->safe_ready_callback_.add(std::forward<F>(callback));
  }
  bool tiers_ready() const { return global_safe_level >= this->target_level_; }
#ifdef USE_SAFE_MODE_WAIT_USB
  void set_wait_timeout(uint32_t ms) { this->wait_timeout_ms_ = ms; }
#endif
  void init_normal_only(size_t count) { this->normal_only_.init(count); }
  void add_normal_only(Component *component) { this->normal_only_.push_back(component); }
#endif
#ifdef USE_SAFE_MODE_OTA_SWITCH
  void setup() override;
  void on_ota_global_state(ota::OTAState state, float progress, uint8_t error, ota::OTAComponent *component) override;
#endif

 protected:
#ifdef USE_SAFE_MODE_SPLIT
  void bring_up_(uint8_t level);
  bool suspend_pass_();
  void finish_stop_();
#ifdef USE_SAFE_MODE_WAIT_USB
  void wait_arm_();
  void wait_check_();
  uint32_t wait_timeout_ms_{30000};
  bool wait_armed_{false};
  bool wait_done_{false};
#endif
  FixedVector<Component *> normal_only_;
  LazyCallbackManager<void()> safe_ready_callback_{};
  const char *refusal_{nullptr};
  uint8_t target_level_{LEVEL_NORMAL};
  bool paused_{false};
  bool stopping_{false};
  bool packages_left_{false};
  bool suspending_{false};
  bool rescue_up_{false};
  bool bringing_up_{false};
  bool safe_requested_{false};
  bool setup_cut_{false};
  uint8_t failed_tier_{0};
  uint8_t failed_starts_{0};
  uint8_t package_starts_{0};
  bool packages_held_{false};
  static constexpr uint32_t TIER_TAG = 0x7E000000;
  static constexpr uint32_t TIER_BRINGING = 0x100;
  static constexpr uint32_t TIER_CAPPED = 0x200;
#endif
  void write_rtc_(uint32_t val);
  uint32_t read_rtc_();
#ifdef USE_OTA_ROLLBACK
  void confirm_app_image_();
#endif

  // Group all 4-byte aligned members together to avoid padding
  uint32_t safe_mode_boot_is_good_after_{60000};  ///< The amount of time after which the boot is considered successful
  uint32_t safe_mode_enable_time_{60000};         ///< The time safe mode should remain active for
  uint32_t safe_mode_rtc_value_{0};
  uint32_t safe_mode_start_time_{0};  ///< stores when safe mode was enabled
#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
  esp_ota_img_states_t ota_state_{ESP_OTA_IMG_UNDEFINED};  // 4-byte enum
#endif
  // Group 1-byte members together to minimize padding
  bool boot_successful_{false};  ///< set to true after boot is considered successful
  uint8_t safe_mode_num_attempts_{0};
#if defined(USE_ESP32) && defined(USE_OTA_ROLLBACK)
  bool app_ota_possible_{true};
#endif
  // Larger objects at the end
  ESPPreferenceObject rtc_;
#ifdef USE_SAFE_MODE_CALLBACK
  StaticCallbackManager<ESPHOME_SAFE_MODE_CALLBACK_COUNT, void()> safe_mode_callback_;
  StaticCallbackManager<ESPHOME_SAFE_MODE_NORMAL_CALLBACK_COUNT, void()> normal_mode_callback_;
#endif

  static const uint32_t ENTER_SAFE_MODE_MAGIC =
      0x5afe5afe;  ///< a magic number to indicate that safe mode should be entered on next boot
};

}  // namespace esphome::safe_mode
