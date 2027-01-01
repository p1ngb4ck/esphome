#include "option_switch.h"

#ifdef USE_ESP32

#include "esphome/core/log.h"

namespace esphome::audio_devices {

static const char *const TAG = "audio_devices.switch";

void OptionSwitch::setup() {
  if (this->parent_ == nullptr)
    return;
  this->parent_->add_on_options_callback([this]() { this->publish_option_(); });
  this->publish_option_();
}

void OptionSwitch::publish_option_() {
  this->publish_state(this->bluetooth_ ? this->parent_->bluetooth_autoswitch() : this->parent_->autoswitch());
}

void OptionSwitch::dump_config() { LOG_SWITCH("", "Option", this); }

void OptionSwitch::write_state(bool state) {
  if (this->parent_ == nullptr)
    return;
  if (this->bluetooth_) {
    this->parent_->set_bluetooth_autoswitch(state);
  } else {
    this->parent_->set_autoswitch(state);
  }
  this->publish_option_();
}

}

#endif
