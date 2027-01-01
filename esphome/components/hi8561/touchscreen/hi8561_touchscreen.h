#pragma once

#include "esphome/components/i2c/i2c.h"
#include "esphome/components/touchscreen/touchscreen.h"
#include "esphome/core/component.h"
#include "esphome/core/hal.h"

namespace esphome::hi8561 {

class HI8561Touchscreen final : public touchscreen::Touchscreen, public i2c::I2CDevice {
 public:
  void setup() override;
  void dump_config() override;

  void set_reset_pin(GPIOPin *pin) { this->reset_pin_ = pin; }

 protected:
  void update_touches() override;
  bool read_info_();
  bool read_(uint32_t address, uint8_t *data, size_t len);

  GPIOPin *reset_pin_{nullptr};
  uint32_t report_address_{0};
  uint32_t reset_at_{0};
};

}
