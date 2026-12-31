#pragma once

#include "esphome/core/defines.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER) && defined(USE_PACKAGE_MANAGER_UPDATE)

#include "esphome/components/http_request/http_request.h"
#include "esphome/components/network/network_component.h"
#include "esphome/components/package_manager/firmware_offer.h"
#include "esphome/components/package_manager/package_manager.h"
#ifdef USE_TIME
#include "esphome/components/time/real_time_clock.h"
#endif
#include "esphome/components/update/update_entity.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"
#include "esphome/core/preferences.h"

#include <functional>
#include <string>
#include <vector>

namespace esphome::package_manager {

enum class UpdateCheck : uint8_t { NEVER, START, DAILY, WEEKLY };

class PackageUpdate final : public update::UpdateEntity,
                            public PollingComponent,
                            public Parented<PackageManager>
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
    ,
                            public network::ActiveInterfaceListener
#endif
{
  struct CheckResult {
    PackageUpdate *update;
    std::vector<std::string> urls;
    UpdateChannel channel;
    uint16_t revision;
    uint32_t own_id;
    uint32_t own_published;
    FirmwareOffer own;
    FirmwareOffer offer;
    bool loaded;
  };

 public:
  void setup() override;
  void update() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_WIFI; }

  void check() override;
  /// As check(), a missing network becomes the shown error
  void check_now();
  void perform(bool force) override;
  /// From an update file on a storage, the same steps as perform()
  void perform_file(const std::string &path);
  using FileRead = std::function<void(const std::string &id, const std::string &revision, int size_kb, int packages,
                                      const std::string &problem)>;
  void check_file(const std::string &path, FileRead &&done);
#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
  void on_active_interface(network::NetworkInterface interface) override;
#endif

  void set_http_request(http_request::HttpRequestComponent *http) { this->http_ = http; }
#ifdef USE_TIME
  void set_time(time::RealTimeClock *clock) { this->time_ = clock; }
#endif
  void set_settings(UpdateCheck check, UpdateChannel channel, bool automatic);
  UpdateCheck get_check() const { return static_cast<UpdateCheck>(this->saved_.check); }
  UpdateChannel get_channel() const { return static_cast<UpdateChannel>(this->saved_.channel); }
  bool is_automatic() const { return this->saved_.automatic != 0; }
  bool is_checking() const { return this->checking_; }
  uint32_t last_check() const { return this->saved_.last_check; }
  uint32_t next_check() const;
  const FirmwareOffer &offer() const { return this->offer_; }
  const FirmwareOffer &installed() const { return this->own_; }
  const std::string &last_error() const { return this->error_; }
  template<typename F> void add_on_progress_callback(F &&callback) {
    this->progress_callback_.add(std::forward<F>(callback));
  }
  template<typename F> void add_on_error_callback(F &&callback) { this->error_callback_.add(std::forward<F>(callback)); }
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  ChainStep chain_step() const { return this->chain_step_now_; }
  /// Label of the build that is being installed, empty while unknown
  std::string target() const;
#endif

 protected:
  struct Saved {
    uint8_t check;
    uint8_t channel;
    uint8_t automatic;
    uint8_t unused;
    uint32_t last_check;
  };

  static void check_task(void *arg);
  static void read_updates(CheckResult *result, const std::string &url);
  void check_done_(CheckResult *result);
  void start_automatic_();
#ifdef USE_TIME
  void clock_set_();
  time::RealTimeClock *time_{nullptr};
  bool clock_seen_{false};
#endif
  void schedule_(uint32_t wait);
  void schedule_next_();
  uint32_t wait_() const;
  uint32_t period_() const;
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  void chain_step_(ChainStep step, float percent, const char *error);
  void started_(bool ok);
  ChainStep chain_step_now_{ChainStep::IDLE};
#endif
  CallbackManager<void(int)> progress_callback_;
  CallbackManager<void()> error_callback_;
  std::string error_;

  http_request::HttpRequestComponent *http_{nullptr};
  FirmwareOffer own_;
  FirmwareOffer offer_;
  ESPPreferenceObject pref_;
  Saved saved_{static_cast<uint8_t>(UpdateCheck::DAILY), static_cast<uint8_t>(UpdateChannel::STABLE), 0, 0, 0};
  uint32_t due_at_{0};
  uint32_t checked_ms_{0};
  bool start_due_{false};
  bool due_{false};
  bool checking_{false};
};

std::string update_time_text(uint32_t when);
std::string firmware_id_text(const PackageManager *manager);
std::string revision_text(const FirmwareOffer &build);

class UpdateChangeTrigger : public Trigger<> {
 public:
  explicit UpdateChangeTrigger(PackageUpdate *parent) {
    parent->add_on_state_callback([this]() { this->trigger(); });
  }
};

class UpdateProgressTrigger : public Trigger<int> {
 public:
  explicit UpdateProgressTrigger(PackageUpdate *parent) {
    parent->add_on_progress_callback([this](int percent) { this->trigger(percent); });
  }
};

class UpdateErrorTrigger : public Trigger<> {
 public:
  explicit UpdateErrorTrigger(PackageUpdate *parent) {
    parent->add_on_error_callback([this]() { this->trigger(); });
  }
};

template<typename... Ts> class UpdateReadAction : public Action<Ts...>, public Parented<PackageUpdate> {
 public:
  using ReadTrigger = Trigger<std::string, std::string, int, int, int, bool, bool, bool, int, int, std::string,
                              std::string, std::string, std::string, std::string, std::string, std::string>;
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    PackageUpdate *u = this->parent_;
    if (u == nullptr)
      return;
    const update::UpdateInfo &info = u->update_info;
    const bool offered = u->offer().valid();
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
    const int step = static_cast<int>(u->chain_step());
    const std::string target = u->target();
#else
    const int step = 0;
    const std::string target;
#endif
    this->read_trigger_.trigger(info.current_version, offered ? info.latest_version : std::string(),
                                static_cast<int>(u->offer().size / 1024), static_cast<int>(u->get_check()),
                                static_cast<int>(u->get_channel()), u->is_automatic(),
                                u->get_parent()->auto_restore(), u->is_checking(), step,
                                static_cast<int>(info.progress), update_time_text(u->last_check()),
                                update_time_text(u->next_check()), u->last_error(), firmware_id_text(u->get_parent()),
                                revision_text(u->installed()), update_time_text(u->offer().published), target);
  }

 protected:
  ReadTrigger read_trigger_;
};

template<typename... Ts> class UpdateSetAction : public Action<Ts...>, public Parented<PackageUpdate> {
 public:
  TEMPLATABLE_VALUE(int, check)
  TEMPLATABLE_VALUE(int, channel)
  TEMPLATABLE_VALUE(bool, automatic)

  void play(const Ts &...x) override {
    PackageUpdate *u = this->parent_;
    if (u == nullptr)
      return;
    const int check = this->check_.value_or(x..., static_cast<int>(u->get_check()));
    const int channel = this->channel_.value_or(x..., static_cast<int>(u->get_channel()));
    if (check < 0 || check > static_cast<int>(UpdateCheck::WEEKLY) || channel < 0 ||
        channel > static_cast<int>(UpdateChannel::DEV))
      return;
    u->set_settings(static_cast<UpdateCheck>(check), static_cast<UpdateChannel>(channel),
                    this->automatic_.value_or(x..., u->is_automatic()));
  }
};

template<typename... Ts> class UpdateCheckAction : public Action<Ts...>, public Parented<PackageUpdate> {
 public:
  void play(const Ts &...x) override {
    if (this->parent_ != nullptr)
      this->parent_->check_now();
  }
};

template<typename... Ts> class UpdateStartAction : public Action<Ts...>, public Parented<PackageUpdate> {
 public:
  TEMPLATABLE_VALUE(std::string, file)

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    if (this->file_.has_value()) {
      this->parent_->perform_file(this->file_.value(x...));
    } else {
      this->parent_->perform(false);
    }
  }
};

template<typename... Ts> class UpdateFileReadAction : public Action<Ts...>, public Parented<PackageUpdate> {
 public:
  using ReadTrigger = Trigger<std::string, std::string, int, int, std::string>;
  TEMPLATABLE_VALUE(std::string, file)
  ReadTrigger *get_read_trigger() { return &this->read_trigger_; }

  void play(const Ts &...x) override {
    if (this->parent_ == nullptr)
      return;
    this->parent_->check_file(this->file_.value(x...),
                              [this](const std::string &id, const std::string &revision, int size_kb, int packages,
                                     const std::string &problem) {
                                this->read_trigger_.trigger(id, revision, size_kb, packages, problem);
                              });
  }

 protected:
  ReadTrigger read_trigger_;
};

}

#endif
