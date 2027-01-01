#pragma once

#include <array>

#include "esphome/components/output/float_output.h"
#include "esphome/core/helpers.h"
#include "i2c_device.h"

namespace esphome::i2c_device {

class I2CDeviceOutput final : public output::FloatOutput, public Parented<I2CDeviceComponent> {
 public:
  I2CDeviceOutput(uint8_t reg, uint8_t max_value, uint8_t set_bits)
      : reg_(reg), max_value_(max_value), set_bits_(set_bits) {}

  void init_power_on(size_t count) { this->power_on_.init(count); }
  void add_power_on(uint8_t reg, uint8_t value) { this->power_on_.push_back({reg, value}); }

 protected:
  void write_state(float state) override {
    if (!this->powered_) {
      for (const auto &step : this->power_on_) {
        if (!this->parent_->write_byte(step[0], step[1]))
          return;
      }
      this->powered_ = true;
    }
    this->parent_->write_byte(this->reg_, this->set_bits_ | static_cast<uint8_t>(state * this->max_value_));
  }

  FixedVector<std::array<uint8_t, 2>> power_on_;
  uint8_t reg_;
  uint8_t max_value_;
  uint8_t set_bits_;
  bool powered_{false};
};

}
