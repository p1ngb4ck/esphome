#pragma once

#include "esphome/core/defines.h"

#ifdef USE_ESP32

#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include "esphome/core/helpers.h"

#include "../audio_devices.h"

namespace esphome::audio_devices {

class PrioritySelect : public select::Select, public Component, public Parented<AudioDevices> {
 public:
  void setup() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::DATA - 1.0f; }

 protected:
  void control(size_t index) override;
  void devices_changed_();
  void publish_options_();
  void publish_priority_();
  uint8_t present_() const;

  uint8_t shown_[6]{};
  uint8_t shown_count_{0};
  uint8_t present_mask_{0};
};

}

#endif
