#pragma once

#include "esphome/components/package_manager/pin_hub.h"
#include "esphome/core/component.h"

namespace esphome::io_expander {

class IOExpander final : public Component {
 public:
  template<typename T> void set_expander(T *expander, const char *name, uint64_t pins) {
    this->expander_ = expander;
    this->hub_ = package_manager::PinHub(name, expander, &package_manager::PIN_HUB_OPS<T>, pins);
    package_manager::pin_hub_add(&this->hub_);
  }
  // "5:0,~10,5:1,7": level, wait in ms, level, pin 7 only kept from others
  void set_levels(const char *levels) { this->levels_ = levels; }

  void setup() override;
  void dump_config() override;
  // Before the coprocessor, SD card and display that use its pins
  float get_setup_priority() const override { return setup_priority::BUS; }

 protected:
  bool level_(const char *&at);

  Component *expander_{nullptr};
  package_manager::PinHub hub_{"", nullptr, nullptr, 0};
  const char *levels_{""};
};

}
