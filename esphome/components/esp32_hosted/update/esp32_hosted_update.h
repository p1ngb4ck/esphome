#pragma once

#if defined(USE_ESP32_VARIANT_ESP32H2) || defined(USE_ESP32_VARIANT_ESP32P4)

#include "esphome/core/component.h"
#include "esphome/components/esp32_hosted/esp32_hosted.h"
#include "esphome/components/sha256/sha256.h"
#include "esphome/components/update/update_entity.h"
#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
#include "esphome/components/http_request/http_request.h"
#endif
#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
#include "esphome/components/network/network_component.h"
#endif

#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
#include "esphome/components/storage/storage.h"
#include "esphome/components/storage/storage_worker.h"
#include "esphome/components/storage/text_doc.h"
#endif
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
#include "esphome/components/ota/ota_backend.h"
#endif

#include "esphome/core/automation.h"
#ifdef USE_TEXT
#include "esphome/components/text/text.h"
#endif
#include "esphome/core/preferences.h"
#include "esphome/core/static_task.h"
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#ifdef USE_ESP32_HOSTED_SERIAL
#include "c6_serial.h"
#endif
#ifdef USE_ESP32_HOSTED_UPDATE_SAFE_MODE
#include "esphome/components/safe_mode/safe_mode.h"
#endif

#if defined(USE_ESP32_HOSTED_HTTP_UPDATE) || defined(USE_ESP32_HOSTED_STORAGE_UPDATE)
#define USE_ESP32_HOSTED_MANIFEST
#endif
#if defined(USE_ESP32_HOSTED_RELEASES) && defined(USE_PACKAGE_MANAGER)
#include "esphome/components/package_manager/package_manager.h"
#endif
#if defined(USE_ESP32_HOSTED_RELEASES) && defined(USE_TIME)
#include "esphome/components/time/real_time_clock.h"
#endif
#if defined(USE_ESP32_HOSTED_RELEASES) && defined(USE_ESP32_HOSTED_STORAGE_UPDATE)
#define USE_ESP32_HOSTED_STAGED_UPDATE
#endif

namespace esphome::esp32_hosted {

enum class UpdateMethod : uint8_t { EMBEDDED, HTTP, STORAGE };
enum class UpdateStep : uint8_t { IDLE, SAFE_MODE, LOAD, STOP, WRITE };
enum class UpdateCheck : uint8_t { NEVER, START, DAILY, WEEKLY };
enum class UpdateChannel : uint8_t { STABLE, BETA, DEV };

class Esp32HostedUpdate final : public update::UpdateEntity,
                                public PollingComponent
#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
    ,
                                public network::ActiveInterfaceListener
#endif
{
 public:
  void setup() override;
#ifdef USE_ESP32_HOSTED_UPDATE_NETWORK_EVENT
  void on_active_interface(network::NetworkInterface interface) override;
#endif
  void dump_config() override;
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
  // Before Wi-Fi only in the coreinstall
  float get_setup_priority() const override {
    const char *rel = nullptr;
    return staged_disk_(&rel) != nullptr ? setup_priority::WIFI + 1.0f : setup_priority::AFTER_WIFI;
  }
  bool can_proceed() override { return this->staged_ == Staged::NONE; }
#else
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }
#endif

  void update() override;
  void perform(bool force) override;
  void check() override;
  bool is_busy() const { return this->busy_; }
  bool is_waiting() const { return this->waiting_; }
#if defined(USE_ESP32_HOSTED_SERIAL) && defined(USE_ESP32_HOSTED_MANIFEST)
  void perform_serial();
#endif

  void set_method(UpdateMethod method) { this->method_ = method; }
  UpdateMethod get_method() const { return this->method_; }
  UpdateStep get_step() const { return this->step_; }
  void set_firmware_sha256(const std::array<uint8_t, 32> &sha256) { this->files_[FILE_MAIN].sha256 = sha256; }
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  void set_source_url(const char *url) { this->source_urls_.assign(1, url); }
  void set_http_request_parent(http_request::HttpRequestComponent *parent) { this->http_request_parent_ = parent; }
#endif
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  void set_storage_path(const std::string &path);
  const std::string &get_storage_path() const { return this->storage_path_; }
  bool takes_storage_path() const {
#ifdef USE_ESP32_HOSTED_RELEASES
    if (this->releases_)
      return true;
#endif
    return this->method_ == UpdateMethod::STORAGE;
  }
#endif
#ifdef USE_ESP32_HOSTED_RELEASES
  void set_releases(bool releases) { this->releases_ = releases; }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *clock) { this->time_ = clock; }
#endif
  const std::string &offer_channel() const { return this->offer_channel_; }
#ifdef USE_PACKAGE_MANAGER
  void set_package_manager(package_manager::PackageManager *manager) { this->package_manager_ = manager; }
#endif
  void set_settings(CoprocessorFirmware kind, UpdateCheck check, UpdateChannel channel, bool automatic);
  CoprocessorFirmware get_kind() const;
  UpdateCheck get_check() const { return static_cast<UpdateCheck>(this->saved_.check); }
  UpdateChannel get_channel() const { return static_cast<UpdateChannel>(this->saved_.channel); }
  bool is_automatic() const { return this->saved_.automatic != 0; }
  bool is_checking() const { return this->checking_; }
  bool is_change() const;
  uint32_t last_check() const { return this->saved_.last_check; }
  uint32_t next_check() const;
#endif
#ifdef USE_ESP32_HOSTED_EMBEDDED_UPDATE
  void set_firmware_data(const uint8_t *data) { this->firmware_data_ = data; }
  void set_firmware_size(size_t size) { this->firmware_size_ = size; }
#endif
  Trigger<float> *get_progress_trigger() { return &this->progress_trigger_; }
  Trigger<> *get_change_trigger() {
    this->add_on_state_callback([this]() { this->change_trigger_.trigger(); });
    return &this->change_trigger_;
  }
#ifdef USE_ESP32_HOSTED_UPDATE_SAFE_MODE
  void set_safe_mode(safe_mode::SafeModeComponent *safe_mode) { this->safe_mode_ = safe_mode; }
#endif
#ifdef USE_ESP32_HOSTED_SERIAL
  void set_serial_baud_rate(int baud_rate) { this->serial_.set_baud_rate(static_cast<uint32_t>(baud_rate)); }
  void set_serial_default(bool enabled);
  const char *set_serial_settings(bool enabled, uint32_t port, int boot_pin);
  void serial_wire_load();
  uint8_t serial_wire_pins(int8_t *out, uint8_t max) const;
  bool is_serial_enabled() const { return this->serial_enabled_; }
  uint32_t get_serial_port() const { return this->serial_.get_port(); }
  int get_serial_boot_pin() const { return this->serial_.get_boot_pin(); }
  void serial_options(std::string &ports, int &port, std::string &pins, int &pin) const;
  const char *serial_choose(bool enabled, int port, int pin);
  bool set_serial_log(bool on);
  void serial_defer(SchedulerCallback &&callback) { this->defer(std::move(callback)); }
#endif

 protected:
  struct SlotState {
    uint8_t command;
    uint8_t result;
    uint8_t running_subtype;
    uint8_t boot_subtype;
    uint8_t minimal;
    uint8_t other_valid;
    uint8_t commands;
    uint8_t table;
    uint8_t first;
    uint8_t error_low;
    uint8_t error_high;
    uint8_t revision;
    uint8_t flash_mb;
  };
  enum : uint8_t { FILE_MAIN, FILE_MINIMAL, FILE_FACTORY, FILE_COUNT };
  struct File {
    std::string url;
    std::array<uint8_t, 32> sha256{};
    std::array<uint8_t, 32> loaded{};
    uint8_t *data{nullptr};
    uint32_t size{0};
    bool known{false};
  };

  void version_take_();
  void hosted_ready_();
  void slot_checked_(bool boot_main);
  static void slot_boot_task_(void *arg);
  static void slot_on_state_(uint32_t msg_id, const uint8_t *data, size_t len, void *ctx);
  bool slot_command_(uint8_t command, uint8_t arg = 0, uint32_t wait_ms = 0);
  bool slot_switch_(bool minimal);
  bool relink_();
  bool slot_write_(const File &file);
  bool stock_ota_(const File &file);
  bool settle_minimal_();
  bool write_offload_();
  bool write_stock_();
  int bus_tail_(uint32_t size, uint8_t *tail) const;
  bool offload_offered_() const;
  bool stock_offered_() const;
  bool minimal_needed_() const;
  const LogString *slot_problem_() const;
  static void write_task_(void *arg);
  void flash_size_take_(uint8_t megabytes);
  void offer_clear_();
  bool stops_everything_() const;
  void perform_automatic_();

  void enter_safe_();
  void leave_safe_();
  void safe_install_();
  void load_start_();
  bool file_alloc_(File &file, uint32_t size);
  static bool file_ready(const File &file) { return file.data != nullptr && file.loaded == file.sha256; }
  void file_free_(File &file);
  void files_free_();
  const LogString *route_();
  bool app_image_ok_(const File &file) const;
  static void load_task_(void *arg);
  bool load_file_(File &file);
  bool file_verify_(File &file);
  void load_done_(const LogString *problem);
  void load_progress_(uint8_t file, uint32_t at, uint32_t size);
  void step_set_(UpdateStep step);
  void update_announce_();
  void update_start_();
  void update_pause_();
  void update_resume_(bool ok);
  void install_failed_(const LogString *what);
  static void update_progress_(void *ctx, uint8_t percent);
  void task_end_(std::function<void()> &&next);
  void update_task_free_();
  void slot_ask_();
  const char *running_version_() const;
#ifdef USE_ESP32_HOSTED_STAGED_UPDATE
  enum class Staged : uint8_t { NONE, LOOK, FOUND, RUNS };
  static storage::PathStorage *staged_disk_(const char **rel);
  void staged_look_();
  void staged_next_();
  bool is_staged_() const { return this->staged_ != Staged::NONE; }
  Staged staged_{Staged::NONE};
#else
  void staged_next_() {}
  bool is_staged_() const { return false; }
#endif

  Trigger<float> progress_trigger_;
  Trigger<> change_trigger_;
#ifdef USE_ESP32_HOSTED_UPDATE_SAFE_MODE
  safe_mode::SafeModeComponent *safe_mode_{nullptr};
  bool normal_after_flash_{false};
  bool await_safe_{false};
#endif
#ifdef USE_ESP32_HOSTED_UPDATE_LOCK
  ota::UpdateLock lock_;
#endif
  std::array<File, FILE_COUNT> files_;
  std::string offer_channel_;
  StaticTask flash_task_;
  std::function<void()> after_task_;
  SlotState slot_{};
  TaskHandle_t slot_waiter_{nullptr};
  const LogString *load_error_{nullptr};
  uint8_t load_count_{1};
  uint8_t reported_{0};
  bool load_minimal_{false};
  bool load_factory_{false};
  bool slot_known_{false};
  bool slot_ours_{false};
  bool slot_return_{false};
  bool slot_asked_twice_{false};
  bool waiting_{false};
  bool relinked_{false};
  bool wifi_after_flash_{false};
#ifdef USE_ESP32_HOSTED_SERIAL
  bool serial_usable_() const { return this->serial_enabled_ && this->serial_.has_route(); }
  bool serial_flash_(const File &file);
  bool serial_log_start_();
  void serial_log_stop_();
  void serial_log_parked_();
  bool serial_bus_blocks_(const File &file, uint32_t *size);
  static void serial_log_task_(void *arg);
  C6Serial serial_;
  StaticTask log_task_;
  std::atomic<bool> log_stop_{false};
  bool start_after_log_{false};
  bool serial_default_{false};
  bool serial_enabled_{false};
  uint8_t serial_file_{FILE_MAIN};
  bool serial_route_{false};
  bool serial_wanted_{false};
  bool serial_attached_{false};
  bool serial_possible_{false};
  bool log_on_{false};
  bool log_after_flash_{false};
  bool log_restart_{false};
#endif

#ifdef USE_ESP32_HOSTED_MANIFEST
  bool parse_manifest_(const std::string &json_str, const std::string &source);
  void finish_check_();
#endif
#ifdef USE_ESP32_HOSTED_HTTP_UPDATE
  static void list_task_(void *arg);
  void list_done_(const std::string &list, const std::string &source);
  std::vector<std::string> list_urls_() const;
  http_request::HttpRequestComponent *http_request_parent_{nullptr};
  std::vector<std::string> source_urls_;
  uint8_t initial_check_remaining_{0};
  bool initial_check_pending_{false};
#endif
  bool checking_{false};
#ifdef USE_ESP32_HOSTED_STORAGE_UPDATE
  bool is_manifest_() const;
  void close_stream_();
  void storage_check_();
  void storage_check_done_(bool ok, const char *why);
  void storage_next_();
  void storage_open_(uint8_t file);
  void storage_begin_(storage::PathStorage *ps, const std::string &name, storage::StorageError found);
  void storage_read_();
  void storage_close_();
  static void storage_verify_task_(void *arg);
  std::string storage_path_;
  storage::StreamHandle stream_{};
  storage::FileStat stat_{};
  uint32_t offset_{0};
  size_t got_{0};
  uint8_t loading_{FILE_MAIN};
  bool stream_open_{false};
  bool install_after_check_{false};
#endif
#ifdef USE_ESP32_HOSTED_RELEASES
  struct Saved {
    uint8_t kind;
    uint8_t check;
    uint8_t channel;
    uint8_t automatic;
    uint8_t flash_mb;
    uint8_t unused[3];
    uint32_t last_check;
  };
  uint32_t period_() const;
  bool check_wanted_() const;
#ifdef USE_TIME
  void clock_set_();
  time::RealTimeClock *time_{nullptr};
  bool clock_seen_{false};
#endif
  uint32_t checked_ms_{0};
  void poller_set_();
  void saved_store_();
#ifdef USE_PACKAGE_MANAGER
  package_manager::PackageManager *package_manager_{nullptr};
#endif
  ESPPreferenceObject pref_;
  Saved saved_{.kind = 0,
               .check = static_cast<uint8_t>(UpdateCheck::DAILY),
               .channel = static_cast<uint8_t>(UpdateChannel::STABLE),
               .automatic = 0,
               .flash_mb = 0,
               .unused = {},
               .last_check = 0};
  uint32_t armed_at_{0};
  uint32_t wait_ms_{0};
  bool releases_{false};
#endif
#ifdef USE_ESP32_HOSTED_EMBEDDED_UPDATE
  const uint8_t *firmware_data_{nullptr};
  size_t firmware_size_{0};
#endif

  UpdateMethod method_{UpdateMethod::EMBEDDED};
  UpdateStep step_{UpdateStep::IDLE};
  uint8_t minimal_revision_{0};
  update::UpdateState prev_state_{update::UPDATE_STATE_UNKNOWN};
  bool busy_{false};
  bool force_{false};
};

#ifdef USE_ESP32_HOSTED_COMMANDS
void register_commands(Esp32HostedUpdate *target);
#endif

#if defined(USE_ESP32_HOSTED_STORAGE_UPDATE) && defined(USE_TEXT)
template<typename... Ts> class UpdateSourceAction : public Action<Ts...>, public Parented<Esp32HostedUpdate> {
 public:
  void set_text(text::Text *text) { this->text_ = text; }
  void play(const Ts &...x) override {
    if (this->text_ != nullptr)
      this->parent_->set_storage_path(this->text_->state);
  }

 protected:
  text::Text *text_{nullptr};
};
#endif

#ifdef USE_ESP32_HOSTED_SERIAL
template<typename... Ts> class SerialReadAction : public Action<Ts...>, public Parented<Esp32HostedUpdate> {
 public:
  using ReadTrigger = Trigger<bool, std::string, int, std::string, int>;
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    std::string ports;
    std::string pins;
    int port;
    int pin;
    this->parent_->serial_options(ports, port, pins, pin);
    this->read_trigger_.trigger(this->parent_->is_serial_enabled(), ports, port, pins, pin);
  }

 protected:
  ReadTrigger read_trigger_;
};

template<typename... Ts> class SerialSetAction : public Action<Ts...>, public Parented<Esp32HostedUpdate> {
 public:
  TEMPLATABLE_VALUE(bool, enabled)
  TEMPLATABLE_VALUE(int, port)
  TEMPLATABLE_VALUE(int, pin)
  Trigger<std::string> *get_error_trigger() { return &this->error_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    const char *problem =
        this->parent_->serial_choose(this->enabled_.value(x...), this->port_.value(x...), this->pin_.value(x...));
    if (problem != nullptr)
      this->error_trigger_.trigger(problem);
  }

 protected:
  Trigger<std::string> error_trigger_;
};
#endif

#ifdef USE_ESP32_HOSTED_RELEASES
std::string update_time_text(uint32_t when);

template<typename... Ts> class UpdateReadAction : public Action<Ts...>, public Parented<Esp32HostedUpdate> {
 public:
  using ReadTrigger = Trigger<int, std::string, std::string, int, bool, bool, int, int, bool, bool, int, int,
                              std::string, std::string, std::string, bool, std::string>;
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    Esp32HostedUpdate *u = this->parent_;
    if (u == nullptr)
      return;
    const update::UpdateInfo &info = u->update_info;
    const bool offered = u->state == update::UPDATE_STATE_AVAILABLE;
    const auto running =
        global_esp32_hosted != nullptr ? global_esp32_hosted->get_firmware() : CoprocessorFirmware::UNKNOWN;
#ifdef USE_ESP32_HOSTED_SERIAL
    const bool wired = u->is_serial_enabled();
#else
    const bool wired = false;
#endif
    this->read_trigger_.trigger(static_cast<int>(running), info.current_version,
                                offered ? info.latest_version : std::string(), static_cast<int>(u->get_kind()),
                                u->is_change(), global_esp32_hosted != nullptr && global_esp32_hosted->takes_offload(),
                                static_cast<int>(u->get_check()), static_cast<int>(u->get_channel()),
                                u->is_automatic(), u->is_checking(), static_cast<int>(u->get_step()),
                                static_cast<int>(info.progress), update_time_text(u->last_check()),
                                update_time_text(u->next_check()), info.summary, wired, u->offer_channel());
  }

 protected:
  ReadTrigger read_trigger_;
};

template<typename... Ts> class UpdateSetAction : public Action<Ts...>, public Parented<Esp32HostedUpdate> {
 public:
  TEMPLATABLE_VALUE(int, kind)
  TEMPLATABLE_VALUE(int, check)
  TEMPLATABLE_VALUE(int, channel)
  TEMPLATABLE_VALUE(bool, automatic)

  void play(const Ts &...x) override {
    Esp32HostedUpdate *u = this->parent_;
    if (u == nullptr)
      return;
    const int kind = this->kind_.value_or(x..., static_cast<int>(u->get_kind()));
    const int check = this->check_.value_or(x..., static_cast<int>(u->get_check()));
    const int channel = this->channel_.value_or(x..., static_cast<int>(u->get_channel()));
    if (kind < 0 || kind > static_cast<int>(CoprocessorFirmware::OFFLOAD) || check < 0 ||
        check > static_cast<int>(UpdateCheck::WEEKLY) || channel < 0 ||
        channel > static_cast<int>(UpdateChannel::DEV))
      return;
    u->set_settings(static_cast<CoprocessorFirmware>(kind), static_cast<UpdateCheck>(check),
                    static_cast<UpdateChannel>(channel), this->automatic_.value_or(x..., u->is_automatic()));
  }
};
#endif

}  // namespace esphome::esp32_hosted

#endif
