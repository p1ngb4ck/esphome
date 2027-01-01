#include "package_update.h"

#if defined(USE_ESP_IDF) && defined(USE_PACKAGE_MANAGER) && defined(USE_PACKAGE_MANAGER_UPDATE)

#include "esphome/components/json/json_util.h"
#include "esphome/components/network/util.h"
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <esp_chip_info.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cinttypes>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>

namespace esphome::package_manager {

static const char *const TAG = "package_manager.update";
static constexpr uint32_t DAY_S = 24 * 60 * 60;
static constexpr size_t UPDATES_MAX = 512 * 1024;
static constexpr size_t READ_SIZE = 4096;
// 2024-01-01, below it the clock is not set
static constexpr time_t CLOCK_SET = 1704067200;
static const char *const CHANNEL_NAMES[] = {"stable", "beta", "dev"};

const char *channel_name(UpdateChannel channel) { return CHANNEL_NAMES[static_cast<uint8_t>(channel)]; }

bool channel_from_name(const char *name, UpdateChannel &channel) {
  for (uint8_t i = 0; i < 3; i++) {
    if (std::strcmp(CHANNEL_NAMES[i], name) == 0) {
      channel = static_cast<UpdateChannel>(i);
      return true;
    }
  }
  return false;
}

std::string update_time_text(uint32_t when) {
  if (when == 0)
    return {};
  const time_t at = when;
  struct tm local {};
  localtime_r(&at, &local);
  char text[24];
  return std::string(text, strftime(text, sizeof(text), "%Y-%m-%d %H:%M", &local));
}

std::string firmware_id_text(const PackageManager *manager) {
  char text[9];
  snprintf(text, sizeof(text), "%08" PRIx32, manager->firmware_id());
  return text;
}

std::string revision_text(const FirmwareOffer &build) {
  if (build.revision_max == 0)
    return {};
  char text[24];
  snprintf(text, sizeof(text), "v%u.%02u - v%u.%02u", build.revision_min / 100, build.revision_min % 100,
           build.revision_max / 100, build.revision_max % 100);
  return text;
}

static std::string build_label(const FirmwareOffer &build, uint32_t id) {
  char text[48];
  if (build.release.empty()) {
    snprintf(text, sizeof(text), "%08" PRIx32, id);
  } else {
    snprintf(text, sizeof(text), "%s (%s)", build.release.c_str(), channel_name(build.channel));
  }
  return text;
}

void PackageUpdate::setup() {
  this->pref_ = global_preferences->make_preference<Saved>(fnv1_hash("package_manager.update"), true);
  Saved saved{};
  if (this->pref_.load(&saved) && saved.check <= static_cast<uint8_t>(UpdateCheck::WEEKLY) &&
      saved.channel <= static_cast<uint8_t>(UpdateChannel::DEV))
    this->saved_ = saved;
  this->update_info_.title = "Firmware";
  this->update_info_.current_version = build_label(this->own_, this->parent_->firmware_id());
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  this->parent_->set_update_listener(
      [this](ChainStep step, float percent, const char *error) { this->chain_step_(step, percent, error); });
  this->parent_->add_on_change_callback([this]() {
    if (this->start_due_)
      this->start_automatic_();
  });
#endif
#ifdef USE_TIME
  if (this->time_ != nullptr)
    this->time_->add_on_time_sync_callback([this]() { this->clock_set_(); });
#endif
  this->due_ = this->get_check() == UpdateCheck::START;
  this->schedule_(this->wait_());
}

void PackageUpdate::dump_config() {
  ESP_LOGCONFIG(TAG, "Firmware updates: channel %s, automatic %s", channel_name(this->get_channel()),
                YESNO(this->is_automatic()));
}

uint32_t PackageUpdate::period_() const {
  switch (this->get_check()) {
    case UpdateCheck::DAILY:
      return DAY_S;
    case UpdateCheck::WEEKLY:
      return 7 * DAY_S;
    default:
      return 0;
  }
}

uint32_t PackageUpdate::next_check() const {
  const uint32_t period = this->period_();
  return period != 0 && this->saved_.last_check != 0 ? this->saved_.last_check + period : 0;
}

// Milliseconds to the next check, 0: now or once the network is up
uint32_t PackageUpdate::wait_() const {
  const uint32_t period = this->period_();
  if (period == 0)
    return this->get_check() == UpdateCheck::START && this->due_ ? 0 : SCHEDULER_DONT_RUN;
  const time_t now = ::time(nullptr);
  const uint32_t next = this->next_check();
#ifdef USE_TIME
  if (now < CLOCK_SET && next != 0 && this->time_ != nullptr)
    return SCHEDULER_DONT_RUN;
#endif
  if (now < CLOCK_SET || static_cast<uint32_t>(now) >= next)
    return 0;
  return std::min(next - static_cast<uint32_t>(now), period) * 1000;
}

void PackageUpdate::schedule_(uint32_t wait) {
  this->stop_poller();
  this->due_ = wait == 0;
  if (this->due_) {
    this->check();
    return;
  }
  this->set_update_interval(wait);
  if (wait == SCHEDULER_DONT_RUN)
    return;
  this->due_at_ = millis() + wait;
  this->start_poller();
}

void PackageUpdate::schedule_next_() {
  const uint32_t period = this->period_();
  this->schedule_(period != 0 ? period * 1000 : SCHEDULER_DONT_RUN);
}

#ifdef USE_TIME
void PackageUpdate::clock_set_() {
  if (this->clock_seen_)
    return;
  this->clock_seen_ = true;
  if (this->checked_ms_ != 0) {
    this->saved_.last_check = static_cast<uint32_t>(::time(nullptr)) - (millis() - this->checked_ms_) / 1000;
    this->checked_ms_ = 0;
    this->pref_.save(&this->saved_);
    this->publish_state();
  } else if (this->period_() != 0 && !this->checking_) {
    this->schedule_(this->wait_());
  }
}
#endif

void PackageUpdate::update() {
  // The poller's first call comes within seconds of its start
  if (static_cast<int32_t>(millis() - this->due_at_) < 0)
    return;
  this->stop_poller();
  this->due_ = true;
  this->check();
}

void PackageUpdate::set_settings(UpdateCheck check, UpdateChannel channel, bool automatic) {
  const bool other_channel = channel != this->get_channel();
  this->saved_.check = static_cast<uint8_t>(check);
  this->saved_.channel = static_cast<uint8_t>(channel);
  this->saved_.automatic = automatic ? 1 : 0;
  this->pref_.save(&this->saved_);
  if (other_channel && this->state_ != update::UPDATE_STATE_INSTALLING) {
    this->offer_ = FirmwareOffer{};
    this->start_due_ = false;
    this->update_info_.latest_version = this->update_info_.current_version;
    this->state_ = update::UPDATE_STATE_NO_UPDATE;
    this->publish_state();
  }
  this->schedule_(this->wait_());
  if (other_channel && check != UpdateCheck::NEVER)
    this->check();
}

#ifdef NETWORK_ACTIVE_INTERFACE_LISTENER_COUNT
void PackageUpdate::on_active_interface(network::NetworkInterface interface) {
  if (interface != network::NetworkInterface::NETWORK_INTERFACE_NONE && this->due_)
    this->schedule_(this->wait_());
}
#endif

void PackageUpdate::check_now() {
  if (network::is_connected()) {
    this->check();
    return;
  }
  this->error_ = "No network";
  this->publish_state();
}

void PackageUpdate::check() {
  if (this->checking_ || this->state_ == update::UPDATE_STATE_INSTALLING)
    return;
  if (!network::is_connected()) {
    ESP_LOGD(TAG, "No network, not checked");
    return;
  }
  esp_chip_info_t chip;
  esp_chip_info(&chip);
  auto *result = new CheckResult{};
  result->update = this;
  result->channel = this->get_channel();
  result->revision = chip.revision;
  result->own_id = this->parent_->firmware_id();
  result->own_published = static_cast<uint32_t>(App.get_build_time());
#ifdef USE_PACKAGE_MANAGER_HTTP
  this->parent_->for_each_repository([result](const Repository &repo) {
    if (repo.enabled)
      result->urls.push_back(std::string(repo.url) + "/updates.json");
  });
#endif
  this->due_ = false;
  this->error_.clear();
  this->checking_ = true;
  if (xTaskCreatePinnedToCore(PackageUpdate::check_task, "fw_check", 8192, result, 1, nullptr, LOOP_TASK_CORE) !=
      pdPASS) {
    ESP_LOGE(TAG, "No memory for the check");
    this->checking_ = false;
    delete result;
    this->schedule_next_();
    return;
  }
  this->publish_state();
}

static uint32_t build_id(JsonObject build) {
  const char *text = build["id"] | "";
  return static_cast<uint32_t>(std::strtoul(text, nullptr, 16));
}

static bool build_read(JsonObject build, FirmwareOffer &out) {
  out.id = build_id(build);
  out.release = build["release"] | "";
  out.published = build["published"] | 0U;
  if (out.id == 0 || !channel_from_name(build["channel"] | "stable", out.channel))
    return false;
  JsonObject image = build["image"];
  out.revision_min = image["chip_revision"]["min"] | 0;
  out.revision_max = image["chip_revision"]["max"] | 0;
  out.url = image["url"] | "";
  out.size = image["size"] | 0U;
  const char *sha256 = image["sha256"] | "";
  return !out.url.empty() && out.size != 0 && std::strlen(sha256) == 2 * sizeof(out.sha256) &&
         parse_hex(sha256, out.sha256, sizeof(out.sha256));
}

void PackageUpdate::read_updates(CheckResult *result, const std::string &url) {
  auto container = result->update->http_->get(url);
  if (container == nullptr || container->status_code != 200) {
    if (container != nullptr)
      container->end();
    return;
  }
  const size_t size = container->content_length;
  RAMAllocator<uint8_t> bytes(RAMAllocator<uint8_t>::ALLOC_EXTERNAL);
  uint8_t *data = size > 0 && size <= UPDATES_MAX ? bytes.allocate(size) : nullptr;
  bool ok = data != nullptr && http_request::http_read_fully(container.get(), data, size, READ_SIZE,
                                                             result->update->http_->get_timeout())
                                       .status == http_request::HttpReadStatus::OK;
  container->end();
  ok = ok && json::parse_json(data, size, [result](JsonObject root) -> bool {
         JsonArray builds = root["builds"].as<JsonArray>();
         if (builds.isNull())
           return false;
         for (JsonObject build : builds) {
           if (build_id(build) != result->own_id)
             continue;
           FirmwareOffer own;
           build_read(build, own);
           if (own.published == 0 && result->own.valid())
             continue;
           if (own.published != 0)
             result->own_published = own.published;
           result->own = std::move(own);
         }
         for (JsonObject build : builds) {
           JsonObject range = build["image"]["chip_revision"];
           if (range.isNull() || result->revision < (range["min"] | UINT16_MAX) ||
               result->revision > (range["max"] | 0))
             continue;
           FirmwareOffer found;
           if (!build_read(build, found) || found.release.empty() || found.channel > result->channel ||
               found.id == result->own_id || found.published <= result->offer.published)
             continue;
           result->offer = std::move(found);
         }
         return true;
       });
  if (data != nullptr)
    bytes.deallocate(data, size);
  result->loaded = result->loaded || ok;
}

void PackageUpdate::check_task(void *arg) {
  auto *result = static_cast<CheckResult *>(arg);
  auto *self = result->update;
  for (const std::string &url : result->urls)
    read_updates(result, url);
  if (result->offer.published <= result->own_published)
    result->offer = FirmwareOffer{};
  self->defer([self, result]() { self->check_done_(result); });
  vTaskDelete(nullptr);
}

void PackageUpdate::check_done_(CheckResult *result) {
  this->checking_ = false;
  this->schedule_next_();
  if (this->state_ == update::UPDATE_STATE_INSTALLING) {
    delete result;
    this->publish_state();
    return;
  }
  if (result->channel != this->get_channel()) {
    delete result;
    this->check();
    return;
  }
  if (!result->loaded) {
    delete result;
    this->error_ = "No update list from the package repositories";
    this->status_set_error(LOG_STR("No update list from the package repositories"));
    this->publish_state();
    return;
  }
  this->status_clear_error();
  const time_t now = ::time(nullptr);
  if (now >= CLOCK_SET) {
    this->saved_.last_check = static_cast<uint32_t>(now);
    this->pref_.save(&this->saved_);
  } else {
    this->checked_ms_ = std::max<uint32_t>(millis(), 1);
  }
  const bool found = result->offer.valid() && result->offer.id != this->offer_.id;
  this->own_ = std::move(result->own);
  this->offer_ = std::move(result->offer);
  delete result;
  this->update_info_.current_version = build_label(this->own_, this->parent_->firmware_id());
  this->update_info_.latest_version =
      this->offer_.valid() ? build_label(this->offer_, this->offer_.id) : this->update_info_.current_version;
  this->update_info_.firmware_url = this->offer_.url;
  this->state_ = this->offer_.valid() ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE;
  this->publish_state();
  if (found) {
    ESP_LOGI(TAG, "Firmware %s available", this->update_info_.latest_version.c_str());
    this->get_update_available_trigger()->trigger(this->update_info_);
  }
  this->start_automatic_();
}

void PackageUpdate::start_automatic_() {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  const bool wanted =
      this->is_automatic() && this->offer_.valid() && this->state_ != update::UPDATE_STATE_INSTALLING;
  this->start_due_ = wanted && !this->parent_->update_possible();
  if (wanted && !this->start_due_)
    this->perform(false);
#endif
}

void PackageUpdate::perform(bool) {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (this->offer_.valid() && this->state_ != update::UPDATE_STATE_INSTALLING)
    this->started_(this->parent_->firmware_update(this->offer_));
#else
  ESP_LOGE(TAG, "This build cannot write its own firmware");
#endif
}

void PackageUpdate::perform_file(const std::string &path) {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  if (this->state_ != update::UPDATE_STATE_INSTALLING)
    this->started_(this->parent_->firmware_update_file(path));
#else
  ESP_LOGE(TAG, "This build cannot write its own firmware");
#endif
}

void PackageUpdate::check_file(const std::string &path, FileRead &&done) {
#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
  auto shared = std::make_shared<FileRead>(std::move(done));
  if (!this->parent_->firmware_file_check(path, [shared](FirmwareFile &&file) {
        char id[9]{};
        if (file.id != 0)
          snprintf(id, sizeof(id), "%08" PRIx32, file.id);
        FirmwareOffer range;
        range.revision_min = file.revision_min;
        range.revision_max = file.revision_max;
        (*shared)(id, revision_text(range), static_cast<int>(file.size / 1024), file.packages, file.problem);
      }))
    (*shared)("", "", 0, 0, this->parent_->last_error());
#else
  done("", "", 0, 0, "This build cannot write its own firmware");
#endif
}

#ifdef USE_PACKAGE_MANAGER_UPDATE_CHAIN
std::string PackageUpdate::target() const {
  const uint32_t id = this->chain_step_now_ != ChainStep::IDLE ? this->parent_->update_target() : 0;
  if (id == 0)
    return {};
  return id == this->offer_.id ? build_label(this->offer_, id) : build_label(FirmwareOffer{}, id);
}

void PackageUpdate::started_(bool ok) {
  if (!ok) {
    this->error_ = this->parent_->last_error();
    this->publish_state();
    this->error_callback_.call();
    return;
  }
  this->state_ = update::UPDATE_STATE_INSTALLING;
  this->publish_state();
}

void PackageUpdate::chain_step_(ChainStep step, float percent, const char *error) {
  this->chain_step_now_ = step;
  this->update_info_.has_progress = step == ChainStep::LOAD || step == ChainStep::WRITE;
  this->update_info_.progress = percent;
  if (step == ChainStep::IDLE) {
    this->error_ = error != nullptr ? error : "";
    this->state_ = this->offer_.valid() ? update::UPDATE_STATE_AVAILABLE : update::UPDATE_STATE_NO_UPDATE;
    if (this->due_)
      this->schedule_next_();
  } else {
    this->error_.clear();
    this->state_ = update::UPDATE_STATE_INSTALLING;
  }
  this->publish_state();
  if (this->update_info_.has_progress)
    this->progress_callback_.call(static_cast<int>(percent));
  if (!this->error_.empty())
    this->error_callback_.call();
}
#endif

}

#endif
