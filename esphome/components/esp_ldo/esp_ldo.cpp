#ifdef USE_ESP32_VARIANT_ESP32P4
#include "esp_ldo.h"
#include "esphome/core/log.h"
#include "esphome/core/helpers.h"

namespace esphome::esp_ldo {

ESPHOME_LOG_TAG(TAG, "esp_ldo");
void EspLdo::setup() {
  if (this->channel_ <= 0) {
    ESP_LOGD(TAG, "No channel: not set up");
    return;
  }
  const bool internal = this->channel_ == 1 || this->channel_ == 2;
  const bool voltage_ok = this->voltage_mv_ == 3300 || (this->voltage_mv_ >= 500 && this->voltage_mv_ <= 2700);
  if (this->channel_ > 4 || (internal && !this->allow_internal_) || !voltage_ok) {
    ESP_LOGE(TAG, "Channel %d with %dmV refused (channels 3-4, 1-2 only when allowed; 500-2700mV or passthrough)",
             this->channel_, this->voltage_mv_);
    this->mark_failed(LOG_STR("LDO channel / voltage refused"));
    return;
  }
  esp_ldo_channel_config_t config{};
  config.chan_id = this->channel_;
  config.voltage_mv = this->voltage_mv_;
  config.flags.adjustable = this->adjustable_;
  auto err = esp_ldo_acquire_channel(&config, &this->handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to acquire LDO channel %d with voltage %dmV", this->channel_, this->voltage_mv_);
    this->mark_failed(LOG_STR("Failed to acquire LDO channel"));
  } else {
    ESP_LOGD(TAG, "Acquired LDO channel %d with voltage %dmV", this->channel_, this->voltage_mv_);
  }
}
void EspLdo::set_voltage(const char *text) {
  if (std::strcmp(text, "passthrough") == 0) {
    this->voltage_mv_ = 3300;
    return;
  }
  const float value = std::strtof(text, nullptr);
  this->voltage_mv_ = static_cast<int>(roundf(value < 100.0f ? value * 1000.0f : value));
}

void EspLdo::dump_config() {
  if (this->channel_ <= 0) {
    ESP_LOGCONFIG(TAG, "ESP LDO: no channel");
    return;
  }
  ESP_LOGCONFIG(TAG,
                "ESP LDO Channel %d:\n"
                "  Voltage: %dmV\n"
                "  Adjustable: %s",
                this->channel_, this->voltage_mv_, YESNO(this->adjustable_));
}

void EspLdo::turn_off() {
  if (this->handle_ == nullptr)
    return;
  this->on_turn_off_.call();
  esp_err_t err = esp_ldo_release_channel(this->handle_);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to release LDO channel %d: %s", this->channel_, esp_err_to_name(err));
    return;
  }
  this->handle_ = nullptr;
}

void EspLdo::turn_on() {
  if (this->handle_ != nullptr)
    return;
  this->setup();
  if (this->handle_ != nullptr)
    this->on_turn_on_.call();
}

void EspLdo::adjust_voltage(float voltage) {
  if (!std::isfinite(voltage) || voltage < 0.5f || voltage > 2.7f) {
    ESP_LOGE(TAG, "Invalid voltage %fV for LDO channel %d (must be 0.5V-2.7V)", voltage, this->channel_);
    return;
  }
  int voltage_mv = (int) roundf(voltage * 1000.0f);
  auto err = esp_ldo_channel_adjust_voltage(this->handle_, voltage_mv);
  if (err != ESP_OK) {
    ESP_LOGE(TAG, "Failed to adjust LDO channel %d to voltage %dmV: %s", this->channel_, voltage_mv,
             esp_err_to_name(err));
  }
}

}  // namespace esphome::esp_ldo

#endif  // USE_ESP32_VARIANT_ESP32P4
