#include "esphome/core/application.h"
#include "esphome/core/build_info_data.h"
#include "esphome/core/log.h"
#include "esphome/core/progmem.h"
#ifdef USE_PREFERENCE_SLOT_SEARCH
#include "esphome/core/preferences_rtc.h"
#endif
#include <cstring>

#ifdef USE_ESP8266
#include <pgmspace.h>
#endif
#ifdef USE_ESP32
#include <esp_attr.h>
#include <esp_system.h>
#endif
#include "esphome/core/version.h"
#include "esphome/core/hal.h"
#include <algorithm>
#include <ranges>

#ifdef USE_STATUS_LED
#include "esphome/components/status_led/status_led.h"
#endif
#ifdef USE_ESP32_TASK_WDT
#include "esp_task_wdt.h"
#endif

namespace esphome {

ESPHOME_LOG_TAG(TAG, "app");

// Delay after setup() finishes before trimming the scheduler freelist of its post-boot peak.
// 10 s is well past the bulk of post-setup async work (Wi-Fi/MQTT connects, first-read latency).
static constexpr uint32_t SCHEDULER_FREELIST_TRIM_DELAY_MS = 10000;

// Helper function for insertion sort of components by priority
// Using insertion sort instead of std::stable_sort saves ~1.3KB of flash
// by avoiding template instantiations (std::rotate, std::stable_sort, lambdas)
// IMPORTANT: This sort is stable (preserves relative order of equal elements),
// which is necessary to maintain user-defined component order for same priority
template<typename Iterator, float (Component::*GetPriority)() const>
static void insertion_sort_by_priority(Iterator first, Iterator last) {
  for (auto it = first + 1; it != last; ++it) {
    auto key = *it;
    float key_priority = (key->*GetPriority)();
    auto j = it - 1;

    // Using '<' (not '<=') ensures stability - equal priority components keep their order
    while (j >= first && ((*j)->*GetPriority)() < key_priority) {
      *(j + 1) = *j;
      j--;
    }
    *(j + 1) = key;
  }
}

#ifdef USE_ESP32
static __NOINIT_ATTR uint32_t s_setup_marker[3];
static constexpr uint32_t SETUP_MARKER_MAGIC = 0x53455450;
static constexpr uint32_t SETUP_MARKER_KEEP = 0x5345544B;
static constexpr uint32_t SETUP_SKIPS_MAGIC = 0x534B4E48;
static constexpr size_t SETUP_SKIPS_MAX = 8;
struct SetupSkips {
  uint32_t magic;
  uint32_t names[SETUP_SKIPS_MAX];
  uint8_t reasons[SETUP_SKIPS_MAX];
};
static __NOINIT_ATTR SetupSkips s_setup_skips;
#endif

#ifdef USE_ESP32
uint32_t Application::setup_name_(Component *component) {
  return component->component_source_index_ == 0 ? 0 : fnv1_hash(LOG_STR_ARG(component->get_component_log_str()));
}
#endif

void Application::adopt_setup_crash() {
#ifdef USE_ESP32
  const esp_reset_reason_t reason = esp_reset_reason();
  const uint32_t name = s_setup_marker[0] == SETUP_MARKER_MAGIC ? s_setup_marker[2] : 0;
  if (reason == ESP_RST_POWERON || reason == ESP_RST_EXT || reason == ESP_RST_USB || reason == ESP_RST_JTAG) {
    s_setup_marker[0] = 0;
    s_setup_skips.magic = 0;
    return;
  }
  if (name == 0)
    return;
  if (reason != ESP_RST_PANIC && reason != ESP_RST_INT_WDT && reason != ESP_RST_TASK_WDT && reason != ESP_RST_WDT) {
    s_setup_marker[0] = 0;
    return;
  }
  if (s_setup_skips.magic != SETUP_SKIPS_MAGIC) {
    std::fill(std::begin(s_setup_skips.names), std::end(s_setup_skips.names), 0);
    s_setup_skips.magic = SETUP_SKIPS_MAGIC;
  }
  for (size_t i = 0; i < SETUP_SKIPS_MAX; i++) {
    if (s_setup_skips.names[i] != 0 && s_setup_skips.names[i] != name)
      continue;
    s_setup_skips.names[i] = name;
    s_setup_skips.reasons[i] = static_cast<uint8_t>(reason);
    return;
  }
#endif
}

void Application::clear_setup_skips() {
#ifdef USE_ESP32
  s_setup_skips.magic = 0;
#endif
}

bool Application::setup_left_out_(Component *component) {
#ifdef USE_ESP32
  if (s_setup_skips.magic != SETUP_SKIPS_MAGIC)
    return false;
  const uint32_t name = setup_name_(component);
  if (name == 0)
    return false;
  for (size_t i = 0; i < SETUP_SKIPS_MAX; i++) {
    if (s_setup_skips.names[i] != name)
      continue;
    ESP_LOGE(TAG, "%s crashed during its setup (reset reason %u): left out",
             LOG_STR_ARG(component->get_component_log_str()), s_setup_skips.reasons[i]);
    component->set_component_state_(COMPONENT_STATE_FAILED);
    this->disable_component_loop_(component);
    return true;
  }
#endif
  return false;
}

void Application::register_component_impl_(Component *comp, bool has_loop) {
  if (has_loop) {
    comp->component_state_ |= COMPONENT_HAS_LOOP;
  }
  if (this->components_.capacity() == 0)
    this->components_.reserve(ESPHOME_COMPONENT_COUNT);
  this->components_.push_back(comp);
}
void Application::setup() {
  ESP_LOGI(TAG, "Running through setup()");
  ESP_LOGV(TAG, "Sorting components by setup priority");

  // Sort by setup priority using our helper function
  insertion_sort_by_priority<decltype(this->components_.begin()), &Component::get_actual_setup_priority>(
      this->components_.begin(), this->components_.end());

  // Due at once, so the first loop scans every poller armed below whatever the clock reads (host starts anywhere)
  this->next_poll_due_ = millis();

  // Initialize looping_components_ early so enable_pending_loops_() works during setup
  this->calculate_looping_components_();

  if (this->coreinstall_owner_ != nullptr) {
    this->setup_pass_(true);
    if (this->coreinstall_pending_ != nullptr && this->coreinstall_pending_()) {
#ifdef USE_ESP32
      s_setup_marker[0] = 0;
#endif
      clear_setup_skips();
      ESP_LOGI(TAG, "Waiting for the corepackages");
      this->app_state_ |= STATUS_LED_WARNING;
      do {
        this->scheduler_tick_(MillisInternal::get());
        {
          ComponentPhaseGuard phase_guard{*this};
          for (Component *part : this->coreinstall_parts_) {
            if (part == nullptr || (part->get_component_state() & COMPONENT_STATE_MASK) == COMPONENT_STATE_CONSTRUCTION)
              continue;
            this->loop_component_start_time_ = MillisInternal::get();
            part->call();
            this->feed_wdt();
          }
          if ((this->coreinstall_owner_->get_component_state() & COMPONENT_STATE_MASK) != COMPONENT_STATE_CONSTRUCTION) {
            this->loop_component_start_time_ = MillisInternal::get();
            this->coreinstall_owner_->call();
            this->feed_wdt();
          }
        }
        yield();
      } while (this->coreinstall_pending_());
    }
    if (this->coreinstall_start_ != nullptr) {
#ifdef USE_ESP32
      s_setup_marker[0] = 0;
#endif
      const size_t before = this->components_.size();
      this->coreinstall_start_();
      if (this->components_.size() != before)
        this->core_components_added_();
    }
  }
  this->setup_pass_(false);
  if (this->coreinstall_resume_ != nullptr)
    this->coreinstall_resume_();

  // Setup is complete. Reconcile STATUS_LED_WARNING: the slow-setup path
  // above may have forced it on, and any status_clear_warning() calls
  // from components during setup were intentional no-ops (gated by
  // APP_STATE_SETUP_COMPLETE). Walk components once here to pick up the
  // real state. STATUS_LED_ERROR is never artificially forced, so its
  // clear path always works and needs no reconciliation. Finally, set
  // APP_STATE_SETUP_COMPLETE so subsequent warning clears go through
  // the normal walk-and-clear path.
  if (!this->any_component_has_status_flag_(STATUS_LED_WARNING))
    this->app_state_ &= ~STATUS_LED_WARNING;
  this->app_state_ |= APP_STATE_SETUP_COMPLETE;
#ifdef USE_PREFERENCE_SLOT_SEARCH
  rtc_pref_release_snapshot();
#endif

#ifdef USE_ESP32
  s_setup_marker[0] = 0;
#endif
  ESP_LOGI(TAG, "setup() finished successfully!");

  // Trim the scheduler freelist of its post-boot peak once startup churn settles.
  this->scheduler.set_timeout(this, SCHEDULER_FREELIST_TRIM_DELAY_MS, [this]() { this->scheduler.trim_freelist(); });

#ifdef USE_SETUP_PRIORITY_OVERRIDE
  // Clear setup priority overrides to free memory
  clear_setup_priority_overrides();
#endif

  wake_setup();

  // Ensure all active looping components are in LOOP state.
  // Components after the last blocking component only got one call() during setup
  // (CONSTRUCTION→SETUP) and never received the second call() (SETUP→LOOP).
  // The main loop calls loop() directly, bypassing call()'s state machine.
  for (uint16_t i = 0; i < this->looping_components_active_end_; i++) {
    this->looping_components_[i]->set_component_state_(COMPONENT_STATE_LOOP);
  }

  if (this->boot_dump_held_) {
    this->boot_dump_pending_ = true;
  } else {
    this->schedule_dump_config();
  }
}

bool Application::coreinstall_part_(Component *component) const {
  for (uint8_t i = 0; i < this->coreinstall_count_; i++) {
    if (this->coreinstall_parts_[i] == component)
      return true;
  }
  return component == this->coreinstall_owner_;
}

void Application::setup_pass_(bool parts_only) {
  for (uint32_t i = 0; i < this->components_.size(); i++) {
    Component *component = this->components_[i];
    if (this->coreinstall_owner_ != nullptr) {
      if (parts_only && !this->coreinstall_part_(component))
        continue;
      if ((component->get_component_state() & COMPONENT_STATE_MASK) != COMPONENT_STATE_CONSTRUCTION)
        continue;
    }
    this->setup_done_ = i;
    this->setup_progressed_();
#ifdef USE_ESP32
    const bool owner = component == this->coreinstall_owner_;
    if (!owner && this->setup_left_out_(component))
      continue;
    s_setup_marker[0] = owner ? SETUP_MARKER_KEEP : SETUP_MARKER_MAGIC;
    s_setup_marker[1] = i;
    s_setup_marker[2] = setup_name_(component);
#endif
    // Update loop_component_start_time_ before calling each component during setup
    this->loop_component_start_time_ = MillisInternal::get();
    component->call();
    this->scheduler.process_to_add();
    this->feed_wdt();
    if (component->can_proceed())
      continue;

    // Force the status LED to blink WARNING while we wait for a slow
    // component to come up. Cleared after setup() finishes if no real
    // component has warning set.
    this->app_state_ |= STATUS_LED_WARNING;

    if (this->coreinstall_owner_ != nullptr) {
      this->setup_hold_(component);
      continue;
    }

    do {
      // Service scheduler and process pending loop enables to handle GPIO
      // interrupts during setup. During setup we always run the component
      // phase (no loop_interval_ gate), so call both helpers unconditionally.
      this->scheduler_tick_(MillisInternal::get());
      {
        ComponentPhaseGuard phase_guard{*this};

        for (uint32_t j = 0; j <= i; j++) {
          // Update loop_component_start_time_ right before calling each component
          this->loop_component_start_time_ = MillisInternal::get();
          this->components_[j]->call();
          this->feed_wdt();
        }
      }
      yield();
    } while (!component->can_proceed() && !component->is_failed());
  }
}

void Application::core_components_added_() {
  insertion_sort_by_priority<decltype(this->components_.begin()), &Component::get_actual_setup_priority>(
      this->components_.begin(), this->components_.end());
  size_t looping = 0;
  for (Component *component : this->components_)
    looping += component->has_overridden_loop() ? 1 : 0;
  if (looping > this->looping_components_.capacity()) {
    Component **storage = RAMAllocator<Component *>(RAMAllocator<Component *>::ALLOC_INTERNAL).allocate(looping);
    if (storage == nullptr) {
      ESP_LOGE(TAG, "No internal RAM for the loop list of %u components", static_cast<unsigned>(looping));
      return;
    }
    this->looping_components_.clear();
    this->looping_components_.init(std::span<Component *>(storage, looping));
  } else {
    this->looping_components_.clear();
  }
  this->calculate_looping_components_();
}

void Application::setup_hold_(Component *component) {
  do {
    this->scheduler_tick_(MillisInternal::get());
    {
      ComponentPhaseGuard phase_guard{*this};
      for (Component *other : this->components_) {
        if ((other->get_component_state() & COMPONENT_STATE_MASK) == COMPONENT_STATE_CONSTRUCTION)
          continue;
        this->loop_component_start_time_ = MillisInternal::get();
        other->call();
        this->feed_wdt();
      }
    }
    yield();
  } while (!component->can_proceed() && !component->is_failed());
}

uint8_t Application::setup_percent() const {
  const size_t count = this->components_.size();
  if (count <= this->setup_first_)
    return this->setup_from_;
  const size_t span = count - this->setup_first_;
  const size_t done = this->setup_done_ > this->setup_first_ ? this->setup_done_ - this->setup_first_ : 0;
  return static_cast<uint8_t>(this->setup_from_ + (this->setup_to_ - this->setup_from_) * std::min<size_t>(done, span) / span);
}

int32_t Application::last_setup_index() {
#ifdef USE_ESP32
  if (s_setup_marker[0] == SETUP_MARKER_MAGIC)
    return static_cast<int32_t>(s_setup_marker[1]);
#endif
  return -1;
}

void Application::setup_added_components(size_t first) {
  if (this->components_.size() > first + 1)
    insertion_sort_by_priority<decltype(this->components_.begin()), &Component::get_actual_setup_priority>(
        this->components_.begin() + first, this->components_.end());
  for (size_t i = first; i < this->components_.size(); i++) {
    if (this->stop_setup_) {
      for (size_t rest = i; rest < this->components_.size(); rest++)
        this->components_[rest]->set_component_state_(COMPONENT_STATE_FAILED);
      break;
    }
    if (static_cast<int32_t>(i) == this->setup_skip_) {
      ESP_LOGE(TAG, "Component %u crashed during its setup: left out", static_cast<unsigned>(i));
      this->components_[i]->set_component_state_(COMPONENT_STATE_FAILED);
      this->setup_skip_ = -1;
      continue;
    }
#ifdef USE_ESP32
    if (this->setup_skippable_ && this->setup_left_out_(this->components_[i]))
      continue;
    s_setup_marker[0] = this->setup_skippable_ ? SETUP_MARKER_MAGIC : SETUP_MARKER_KEEP;
    s_setup_marker[1] = static_cast<uint32_t>(i);
    s_setup_marker[2] = setup_name_(this->components_[i]);
#endif
    this->setup_done_ = static_cast<uint32_t>(i);
    this->setup_progressed_();
    this->loop_component_start_time_ = MillisInternal::get();
    this->components_[i]->call();
    this->scheduler.process_to_add();
    this->feed_wdt();
  }
#ifdef USE_ESP32
  s_setup_marker[0] = 0;
#endif
  this->stop_setup_ = false;
  this->looping_components_.clear();
  this->calculate_looping_components_();
  for (uint16_t i = 0; i < this->looping_components_active_end_; i++) {
    this->looping_components_[i]->set_component_state_(COMPONENT_STATE_LOOP);
  }
  if (this->boot_dump_held_) {
    this->boot_dump_pending_ = true;
  } else {
    this->schedule_dump_config();
  }
}

void Application::process_dump_config_() {
  if (this->dump_config_at_ == 0) {
    // %s reads flash on ESP8266, so the build time needs no RAM copy
    ESP_LOGI(TAG, "ESPHome version " ESPHOME_VERSION " compiled on %s", ESPHOME_BUILD_TIME_STR);
#ifdef ESPHOME_PROJECT_NAME
    ESP_LOGI(TAG, "Project " ESPHOME_PROJECT_NAME " version " ESPHOME_PROJECT_VERSION);
#endif
#ifdef USE_ESP32
    esp32::log_boot_hints();
#endif
  }

  this->components_[this->dump_config_at_]->call_dump_config_();
  this->dump_config_at_++;
}

uint32_t Application::run_due_polls_(uint32_t now) {
  now = PollingComponent::run_due_polls(this->components_, now);
#ifndef ESPHOME_THREAD_SINGLE
  // Timers set in update() wait in to_add_, where next_schedule_in() cannot see them
  this->scheduler.process_to_add();
#endif
  return now;
}

#if !defined(USE_ESP32) || defined(USE_ESP32_TASK_WDT) || defined(USE_STATUS_LED)
void Application::feed_wdt() {
  // Cold entry: callers without a millis() timestamp in hand. Fetches the
  // time and defers to the hot path.
  this->feed_wdt_with_time(MillisInternal::get());
}
#endif

void Application::feed_wdt_if_watched() {
#ifdef USE_ESP32_TASK_WDT
  if (esp_task_wdt_status(nullptr) != ESP_OK)
    return;
#elif defined(USE_ESP32) && defined(USE_STATUS_LED)
  // No watchdog, but the loop task keeps the status LED blinking through a long blocking call
  if (xTaskGetCurrentTaskHandle() != esphome_main_task_handle)
    return;
#elif defined(USE_ESP32)
  return;
#endif
  this->feed_wdt();
}

void HOT Application::feed_wdt_slow_(uint32_t time) {
  // Callers (both feed_wdt() and feed_wdt_with_time()) have already
  // confirmed the WDT_FEED_INTERVAL_MS rate limit was exceeded.
  arch_feed_wdt();
  this->last_wdt_feed_ = time;
}

#ifdef USE_STATUS_LED
void HOT Application::service_status_led_slow_(uint32_t time) {
  // Callers (feed_wdt(), feed_wdt_with_time()) have already confirmed the
  // STATUS_LED_DISPATCH_INTERVAL_MS rate limit was exceeded. Rate-limited
  // separately from arch_feed_wdt() so the LED blink pattern stays readable
  // (status_led error blink period is 250 ms) while HAL watchdog pokes can
  // still run at the much coarser WDT_FEED_INTERVAL_MS cadence.
  this->last_status_led_service_ = time;
  if (status_led::global_status_led == nullptr)
    return;
  auto *sl = status_led::global_status_led;
  uint8_t sl_state = sl->get_component_state() & COMPONENT_STATE_MASK;
  if (sl_state == COMPONENT_STATE_LOOP_DONE) {
    // status_led only transitions to LOOP_DONE from inside its own loop() (after the
    // first idle-path dispatch), so its pin is already initialized by pre_setup() and
    // its setup() has already run. Re-dispatch only if an error or warning bit has been
    // set since; otherwise skip entirely.
    if ((this->app_state_ & STATUS_LED_MASK) == 0)
      return;
    sl->enable_loop();
  } else if (sl_state != COMPONENT_STATE_LOOP) {
    // CONSTRUCTION/SETUP/FAILED: not our job — App::setup() drives the lifecycle.
    return;
  }
  sl->loop();
}
#endif

bool Application::any_component_has_status_flag_(uint8_t flag) const {
  // Walk all components (not just looping ones) so non-looping components'
  // status bits are respected. Only called from the slow-path clear helpers
  // (status_clear_warning_slow_path_ / status_clear_error_slow_path_) on an
  // actual set→clear transition, so walking O(N) here is paid once per
  // transition — not once per loop iteration.
  for (auto *component : this->components_) {
    if ((component->component_state_ & flag) != 0)
      return true;
  }
  return false;
}

bool Application::reboot_refused_() const {
  if (this->reboot_locked_)
    ESP_LOGW(TAG, "No reboot while the firmware is being written");
  return this->reboot_locked_;
}

void Application::reboot() {
  if (this->reboot_refused_())
    return;
  ESP_LOGI(TAG, "Forcing a reboot");
  for (auto &component : std::ranges::reverse_view(this->components_)) {
    component->on_shutdown();
  }
  // No teardown on a forced reboot, but still power hardware down (Wi-Fi leaves the AP)
  this->run_powerdown_hooks();
  arch_restart();
}
void Application::safe_reboot() {
  if (this->reboot_refused_())
    return;
  ESP_LOGI(TAG, "Rebooting safely");
  this->safe_shutdown(TEARDOWN_TIMEOUT_REBOOT_MS);
  arch_restart();
}

void Application::safe_shutdown(uint32_t timeout_ms) {
  this->run_safe_shutdown_hooks();
  this->teardown_components(timeout_ms);
  this->run_powerdown_hooks();
}

void Application::run_safe_shutdown_hooks() {
  for (auto &component : std::ranges::reverse_view(this->components_)) {
    component->on_safe_shutdown();
  }
  for (auto &component : std::ranges::reverse_view(this->components_)) {
    component->on_shutdown();
  }
}

void Application::run_powerdown_hooks() {
  for (auto &component : std::ranges::reverse_view(this->components_)) {
    component->on_powerdown();
  }
}

void Application::teardown_components(uint32_t timeout_ms) {
  uint32_t start_time = MillisInternal::get();

  std::vector<Component *> pending_components(this->components_.rbegin(), this->components_.rend());
  size_t num_components = pending_components.size();

  uint32_t now = start_time;
  size_t pending_count = num_components;

  // Teardown Algorithm
  // ==================
  // We iterate through pending components, calling teardown() on each.
  // Components that return false (need more time) are copied forward
  // in the array. Components that return true (finished) are skipped.
  //
  // The compaction happens in-place during iteration:
  //   - still_pending tracks the write position (where to put next pending component)
  //   - i tracks the read position (which component we're testing)
  //   - When teardown() returns false, we copy component[i] to component[still_pending]
  //   - When teardown() returns true, we just skip it (don't increment still_pending)
  //
  // Example with 4 components where B can teardown immediately:
  //
  // Start:
  //   pending_components: [A, B, C, D]
  //   pending_count: 4    ^----------^
  //
  // Iteration 1:
  //   i=0: A needs more time → keep at pos 0 (no copy needed)
  //   i=1: B finished → skip
  //   i=2: C needs more time → copy to pos 1
  //   i=3: D needs more time → copy to pos 2
  //
  // After iteration 1:
  //   pending_components: [A, C, D | D]
  //   pending_count: 3    ^--------^
  //
  // Iteration 2:
  //   i=0: A finished → skip
  //   i=1: C needs more time → copy to pos 0
  //   i=2: D finished → skip
  //
  // After iteration 2:
  //   pending_components: [C | C, D, D]  (positions 1-3 have old values)
  //   pending_count: 1    ^--^

  while (pending_count > 0 && (now - start_time) < timeout_ms) {
    // Feed watchdog during teardown to prevent triggering
    this->feed_wdt_with_time(now);

    // Process components and compact the array, keeping only those still pending
    size_t still_pending = 0;
    for (size_t i = 0; i < pending_count; ++i) {
      if (!pending_components[i]->teardown()) {
        // Component still needs time, copy it forward
        if (still_pending != i) {
          pending_components[still_pending] = pending_components[i];
        }
        ++still_pending;
      }
      // Component finished teardown, skip it (don't increment still_pending)
    }
    pending_count = still_pending;

    // Give some time for I/O operations if components are still pending
    if (pending_count > 0) {
      esphome::internal::wakeable_delay(1);
    }

    // Update time for next iteration
    now = MillisInternal::get();
  }

  if (pending_count > 0) {
    // Note: At this point, connections are either disconnected or in a bad state,
    // so this warning will only appear via serial rather than being transmitted to clients
    for (size_t i = 0; i < pending_count; ++i) {
      ESP_LOGW(TAG, "%s did not complete teardown within %" PRIu32 " ms",
               LOG_STR_ARG(pending_components[i]->get_component_log_str()), timeout_ms);
    }
  }
}

void Application::add_looping_components_by_state_(bool inactive) {
  for (auto *obj : this->components_) {
    if (!obj->has_overridden_loop()) {
      continue;
    }
    const uint8_t state = obj->get_component_state() & COMPONENT_STATE_MASK;
    if ((state == COMPONENT_STATE_LOOP_DONE || state == COMPONENT_STATE_FAILED) == inactive) {
      this->looping_components_.push_back(obj);
    }
  }
}

void Application::disable_component_loop_(Component *component) {
  // This method must be reentrant - components can disable themselves during their own loop() call
  // Linear search to find component in active section
  // Most configs have 10-30 looping components (30 is on the high end)
  // O(n) is acceptable here as we optimize for memory, not complexity
  for (uint16_t i = 0; i < this->looping_components_active_end_; i++) {
    if (this->looping_components_[i] == component) {
      // Move last active component to this position
      this->looping_components_active_end_--;
      if (i != this->looping_components_active_end_) {
        std::swap(this->looping_components_[i], this->looping_components_[this->looping_components_active_end_]);

        // If we're currently iterating and just swapped the current position
        if (this->in_loop_ && i == this->current_loop_index_) {
          // Decrement so we'll process the swapped component next
          this->current_loop_index_--;
          // Update the loop start time to current time so the swapped component
          // gets correct timing instead of inheriting stale timing.
          // This prevents integer underflow in timing calculations by ensuring
          // the swapped component starts with a fresh timing reference, avoiding
          // errors caused by stale or wrapped timing values.
          this->loop_component_start_time_ = MillisInternal::get();
        }
      }
      return;
    }
  }
}

void Application::activate_looping_component_(uint16_t index) {
  // Helper to move component from inactive to active section
  if (index != this->looping_components_active_end_) {
    std::swap(this->looping_components_[index], this->looping_components_[this->looping_components_active_end_]);
  }
  this->looping_components_active_end_++;
}

void Application::enable_component_loop_(Component *component) {
  // This method is only called when component state is LOOP_DONE, so we know
  // the component must be in the inactive section (if it exists in looping_components_)
  // Only search the inactive portion for better performance
  // With typical 0-5 inactive components, O(k) is much faster than O(n)
  const uint16_t size = this->looping_components_.size();
  for (uint16_t i = this->looping_components_active_end_; i < size; i++) {
    if (this->looping_components_[i] == component) {
      // Found in inactive section - move to active
      this->activate_looping_component_(i);
      return;
    }
  }
  // Component not found in looping_components_ - this is normal for components
  // that don't have loop() or were not included in the partitioned vector
}

void Application::enable_pending_loops_() {
  // Process components that requested enable_loop from ISR context
  // Only iterate through inactive looping_components_ (typically 0-5) instead of all components
  //
  // Race condition handling:
  // 1. We check if component is already in LOOP state first - if so, just clear the flag
  //    This handles reentrancy where enable_loop() was called between ISR and processing
  // 2. We only clear pending_enable_loop_ after checking state, preventing lost requests
  // 3. If any components aren't in LOOP_DONE state, we set has_pending_enable_loop_requests_
  //    back to true to ensure we check again next iteration
  // 4. ISRs can safely set flags at any time - worst case is we process them next iteration
  // 5. The global flag (has_pending_enable_loop_requests_) is cleared before this method,
  //    so any ISR that fires during processing will be caught in the next loop
  const uint16_t size = this->looping_components_.size();
  bool has_pending = false;

  for (uint16_t i = this->looping_components_active_end_; i < size; i++) {
    Component *component = this->looping_components_[i];
    if (!component->pending_enable_loop_) {
      continue;  // Skip components without pending requests
    }

    // Check current state
    uint8_t state = component->component_state_ & COMPONENT_STATE_MASK;

    // If already in LOOP state, nothing to do - clear flag and continue
    if (state == COMPONENT_STATE_LOOP) {
      component->pending_enable_loop_ = false;
      continue;
    }

    // If not in LOOP_DONE state, can't enable yet - keep flag set
    if (state != COMPONENT_STATE_LOOP_DONE) {
      has_pending = true;  // Keep tracking this component
      continue;            // Keep the flag set - try again next iteration
    }

    // Clear the pending flag and enable the loop
    component->pending_enable_loop_ = false;
    ESP_LOGVV(TAG, "%s loop enabled from ISR", LOG_STR_ARG(component->get_component_log_str()));
    component->set_component_state_(COMPONENT_STATE_LOOP);

    // Move to active section
    this->activate_looping_component_(i);
  }

  // If we couldn't process some requests, ensure we check again next iteration
  if (has_pending) {
    this->has_pending_enable_loop_requests_ = true;
  }
}

// App storage — asm label shares the linker symbol with "extern Application App".
// char[] is trivially destructible, so no __cxa_atexit or destructor chain is emitted.
// Constructed via placement new in the generated setup().
#ifndef __GXX_ABI_VERSION
#error "Application placement new requires Itanium C++ ABI (GCC/Clang)"
#endif
static_assert(std::is_default_constructible<Application>::value, "Application must be default-constructible");
// __USER_LABEL_PREFIX__ is "_" on Mach-O (macOS) and empty on ELF (embedded targets).
// String literal concatenation produces the correct platform-specific mangled symbol.
// Two-level macro needed: # stringifies before expansion, so the
// indirection forces __USER_LABEL_PREFIX__ to expand first.
#define ESPHOME_STRINGIFY_IMPL_(x) #x
#define ESPHOME_STRINGIFY_(x) ESPHOME_STRINGIFY_IMPL_(x)
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables)
alignas(Application) char app_storage[sizeof(Application)] asm(
    ESPHOME_STRINGIFY_(__USER_LABEL_PREFIX__) "_ZN7esphome3AppE");
#undef ESPHOME_STRINGIFY_
#undef ESPHOME_STRINGIFY_IMPL_

void Application::get_build_time_string(std::span<char, BUILD_TIME_STR_SIZE> buffer) {
  ESPHOME_strncpy_P(buffer.data(), ESPHOME_BUILD_TIME_STR, buffer.size());
  buffer[buffer.size() - 1] = '\0';
}

void Application::get_comment_string(std::span<char, ESPHOME_COMMENT_SIZE_MAX> buffer) {
  ESPHOME_strncpy_P(buffer.data(), ESPHOME_COMMENT_STR, ESPHOME_COMMENT_SIZE);
  buffer[ESPHOME_COMMENT_SIZE - 1] = '\0';
}

uint32_t Application::get_config_hash() { return ESPHOME_CONFIG_HASH; }

uint32_t Application::get_config_version_hash() { return ESPHOME_CONFIG_VERSION_HASH; }

time_t Application::get_build_time() { return ESPHOME_BUILD_TIME; }

}  // namespace esphome
