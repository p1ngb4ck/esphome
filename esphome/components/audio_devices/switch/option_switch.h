#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32

#include "esphome/components/switch/switch.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "../audio_devices.h"

namespace esphome::audio_devices {

class OptionSwitch : public switch_::Switch, public Component, public Parented<AudioDevices> {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }
  void set_bluetooth(bool bluetooth) { this->bluetooth_ = bluetooth; }

 protected:
  void write_state(bool state) override;
  void publish_option_();

  bool bluetooth_{false};
};

}

#endif
